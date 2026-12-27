#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vulkan/vulkan.h>

#include "graphic_internal.h"
#include "graphic_backend.h"
#include "graphic_platform.h"
#include "graphic_pipeline.h"
#include "graphic_alloc.h"

#define GRAPHIC_MAX_SWAPCHAIN_IMAGES    8
#define GRAPHIC_INVALID_QUEUE_FAMILY    UINT32_MAX

/*
 * Per frame in flight resources. Everything the CPU writes while the
 * GPU is still reading the previous frame must be duplicated here.
 */
struct graphic_frame {
    VkCommandBuffer       command_buffer;
    VkSemaphore           image_available;
    VkFence               in_flight;

    struct graphic_buffer vertex_buffer;
    uint32_t              vertex_capacity;
};

struct graphic_backend {
    VkInstance               instance;
    VkDebugUtilsMessengerEXT debug_messenger;
    VkSurfaceKHR             surface;

    VkPhysicalDevice         physical_device;
    uint32_t                 graphics_family;
    uint32_t                 present_family;

    VkDevice                 device;
    VkQueue                  graphics_queue;
    VkQueue                  present_queue;

    VkSwapchainKHR           swapchain;
    VkFormat                 swapchain_format;
    VkExtent2D               swapchain_extent;
    uint32_t                 swapchain_image_count;

    VkImage     swapchain_images[GRAPHIC_MAX_SWAPCHAIN_IMAGES];
    VkImageView swapchain_image_views[GRAPHIC_MAX_SWAPCHAIN_IMAGES];

    /*
     * One per swapchain image, not per frame in flight: the present
     * engine gives no signal telling us when it stopped waiting on
     * this semaphore, so it may only be reused once the image it
     * belongs to comes back from acquire.
     */
    VkSemaphore render_finished[GRAPHIC_MAX_SWAPCHAIN_IMAGES];

    VkFormat depth_format;
    /*
     * One per frame in flight. A single shared image would need the
     * frame's clear ordered against the previous frame's depth
     * testing, and nothing does that implicitly: the acquire
     * semaphore covers the colour image only. A barrier would work
     * and would serialise the frames; an image each costs a few
     * megabytes and costs nothing in time.
     */
    struct graphic_gpu_image depth_images[GRAPHIC_FRAMES_IN_FLIGHT];

    /*
     * When multisampling, drawing goes into these and dynamic
     * rendering resolves them into the swapchain image for free at
     * the end of the pass. Transient, because the samples are only
     * ever read again when a frame returns to the window after
     * drawing into a render target.
     */
    VkSampleCountFlagBits    samples;
    struct graphic_gpu_image color_images     [GRAPHIC_FRAMES_IN_FLIGHT];

    VkCommandPool command_pool;
    struct graphic_frame frames[GRAPHIC_FRAMES_IN_FLIGHT];

    struct graphic_buffer quad_index_buffer;
    uint32_t              quad_index_capacity;

    uint32_t          frame_index;
    uint32_t          image_index;
    VkClearColorValue clear_color;
    bool              frame_active;
    bool              swapchain_dirty;
    VkPipeline        pipeline_bound;
    VkRect2D          scissor_bound;
    unsigned int      texture_bound;
    bool              swapchain_ready; /* window image already transitioned */
    bool              swapchain_readable; /* images allow TRANSFER_SRC */
    VkBuffer          screen_copy; /* copy the window here at frame end */
    VkExtent2D        render_extent;   /* of the block being recorded */

    bool              vsync;
    bool              validation;
};

static struct graphic_backend backend;

/* ------------------------------------------------------------------ */
/* instance                                                            */
/* ------------------------------------------------------------------ */

static VKAPI_ATTR VkBool32 VKAPI_CALL
    debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT      severity,
                   VkDebugUtilsMessageTypeFlagsEXT             types,
                   const VkDebugUtilsMessengerCallbackDataEXT *data,
                   void                                       *user_data)
{
    (void)types;
    (void)user_data;

    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
        fprintf(stderr, "[vulkan] %s\n", data->pMessage);

    return VK_FALSE;
}

static bool validation_layer_available(void)
{
    VkLayerProperties layers[64];
    uint32_t count = 64;
    uint32_t i;

    if (vkEnumerateInstanceLayerProperties(&count, layers) != VK_SUCCESS)
        return false;

    for (i = 0; i < count; i++) {
        if (strcmp(layers[i].layerName, "VK_LAYER_KHRONOS_validation") == 0)
            return true;
    }

    return false;
}

static bool instance_create(const char *title)
{
    uint32_t api_version = 0;
    if (vkEnumerateInstanceVersion(&api_version) != VK_SUCCESS ||
        api_version < VK_API_VERSION_1_3) {
        fprintf(stderr, "[graphic] loader reports no Vulkan 1.3\n");
        return false;
    }

    const char *const *platform_extensions;
    uint32_t platform_extension_count = 0;
    platform_extensions = 
        graphic_platform_instance_extensions_get(&platform_extension_count);

    if (platform_extensions == NULL)
        return false;

    const char *extensions[16];
    uint32_t count = 0;
    for (uint32_t i = 0; i < platform_extension_count && count < 15; i++)
        extensions[count++] = platform_extensions[i];

    if (backend.validation && validation_layer_available())
        extensions[count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    else
        backend.validation = false;

    VkApplicationInfo application = { 0 };
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.pApplicationName = title;
    application.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    application.pEngineName = "graphic";
    application.apiVersion = VK_API_VERSION_1_3;

    VkInstanceCreateInfo info = { 0 };
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &application;
    info.enabledExtensionCount = count;
    info.ppEnabledExtensionNames = extensions;

    if (backend.validation) {
        const char *layer = "VK_LAYER_KHRONOS_validation";
        info.enabledLayerCount = 1;
        info.ppEnabledLayerNames = &layer;
    }

    if (vkCreateInstance(&info, NULL, &backend.instance) != VK_SUCCESS) {
        fprintf(stderr, "[graphic] vkCreateInstance failed\n");
        return false;
    }

    if (backend.validation) {
        PFN_vkCreateDebugUtilsMessengerEXT create;
        VkDebugUtilsMessengerCreateInfoEXT debug = { 0 };

        debug.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;

        debug.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;

        debug.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;

        debug.pfnUserCallback = debug_callback;

        create = (PFN_vkCreateDebugUtilsMessengerEXT)
                     vkGetInstanceProcAddr(backend.instance,
                                           "vkCreateDebugUtilsMessengerEXT");
        if (create != NULL)
            create(backend.instance, &debug, NULL, &backend.debug_messenger);
    }

    fprintf(stderr, "[graphic] instance: API %u.%u, %u extensions, validation %s\n",
                    VK_API_VERSION_MAJOR(api_version),
                    VK_API_VERSION_MINOR(api_version),
                    count,
                    backend.validation ? "on" : "off");

    return true;
}

/* ------------------------------------------------------------------ */
/* physical device                                                    */
/* ------------------------------------------------------------------ */

static bool queue_families_find(VkPhysicalDevice device,
                                uint32_t        *graphics,
                                uint32_t        *present)
{
    VkQueueFamilyProperties families[16];
    uint32_t count = 16;

    *graphics = GRAPHIC_INVALID_QUEUE_FAMILY;
    *present  = GRAPHIC_INVALID_QUEUE_FAMILY;

    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families);

    for (uint32_t i = 0; i < count; i++) {
        VkBool32 supports_present = VK_FALSE;

        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
            *graphics == GRAPHIC_INVALID_QUEUE_FAMILY)
            *graphics = i;

        vkGetPhysicalDeviceSurfaceSupportKHR(device, i,
                                             backend.surface,
                                             &supports_present);

        if (supports_present && *present == GRAPHIC_INVALID_QUEUE_FAMILY)
            *present = i;

        /* prefer a single family that can do both */
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
            supports_present) {
            *graphics = i;
            *present = i;
            break;
        }
    }

    return *graphics != GRAPHIC_INVALID_QUEUE_FAMILY &&
           *present  != GRAPHIC_INVALID_QUEUE_FAMILY;
}

static bool device_suitable(VkPhysicalDevice device,
                            uint32_t        *graphics,
                            uint32_t        *present)
{
    VkPhysicalDeviceVulkan13Features features13 = { 0 };
    VkPhysicalDeviceFeatures2 features = { 0 };
    VkPhysicalDeviceProperties properties;

    vkGetPhysicalDeviceProperties(device, &properties);

    if (properties.apiVersion < VK_API_VERSION_1_3)
        return false;

    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features.sType   = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features.pNext   = &features13;

    vkGetPhysicalDeviceFeatures2(device, &features);

    if (!features13.dynamicRendering || !features13.synchronization2)
        return false;

    return queue_families_find(device, graphics, present);
}

static bool physical_device_pick(void)
{
    VkPhysicalDeviceProperties properties;
    VkPhysicalDevice devices[16];
    uint32_t count = 16;
    int best_score = -1;

    if (vkEnumeratePhysicalDevices(backend.instance,
                                   &count,
                                   devices) != VK_SUCCESS || count == 0)
        return false;

    for (uint32_t i = 0; i < count; i++) {
        uint32_t graphics;
        uint32_t present;

        if (!device_suitable(devices[i], &graphics, &present))
            continue;

        vkGetPhysicalDeviceProperties(devices[i], &properties);

        int score = 1;
        if (properties.deviceType ==
            VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
            score = 100;
        else if (properties.deviceType ==
                 VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
            score = 50;

        if (score > best_score) {
            best_score = score;
            backend.physical_device = devices[i];
            backend.graphics_family = graphics;
            backend.present_family = present;
        }
    }

    if (best_score < 0) {
        fprintf(stderr, "[graphic] no device with Vulkan 1.3 core "
                        "dynamic rendering found\n");
        return false;
    }

    vkGetPhysicalDeviceProperties(backend.physical_device,
                                  &properties);

    fprintf(stderr, "[graphic] device: %s, queue families: "
                    "graphics %u, present %u\n",
                    properties.deviceName,
                    backend.graphics_family,
                    backend.present_family);

    return true;
}

/* ------------------------------------------------------------------ */
/* logical device                                                     */
/* ------------------------------------------------------------------ */

static bool device_create(void)
{
    VkDeviceQueueCreateInfo queues[2] = { { 0 } };
    uint32_t queue_count = 1;
    const float priority = 1.0f;

    queues[0].sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queues[0].queueFamilyIndex = backend.graphics_family;
    queues[0].queueCount       = 1;
    queues[0].pQueuePriorities = &priority;

    if (backend.present_family != backend.graphics_family) {
        queues[1]                  = queues[0];
        queues[1].queueFamilyIndex = backend.present_family;
        queue_count                = 2;
    }

    VkPhysicalDeviceVulkan13Features features13 = { 0 };
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.dynamicRendering = VK_TRUE;
    features13.synchronization2 = VK_TRUE;

    VkPhysicalDeviceFeatures2 features = { 0 };
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features.pNext = &features13;

    /*
     * Anisotropic filtering is optional hardware, switched on whenever
     * it is there. A sampler asking for it without the feature enabled
     * is invalid even on a device that has it, so the texture module
     * checks the same flag before it does.
     */
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(backend.physical_device, &supported);
    features.features.samplerAnisotropy = supported.samplerAnisotropy;

    const char *extensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkDeviceCreateInfo info = { 0 };
    info.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.pNext                   = &features; /* pEnabledFeatures stays NULL */
    info.queueCreateInfoCount    = queue_count;
    info.pQueueCreateInfos       = queues;
    info.enabledExtensionCount   = 1;
    info.ppEnabledExtensionNames = extensions;

    if (vkCreateDevice(backend.physical_device, &info, NULL,
                       &backend.device) != VK_SUCCESS) {
        fprintf(stderr, "[graphic] vkCreateDevice failed\n");
        return false;
    }

    vkGetDeviceQueue(backend.device, backend.graphics_family, 0,
                     &backend.graphics_queue);
    vkGetDeviceQueue(backend.device, backend.present_family, 0,
                     &backend.present_queue);

    return true;
}

/* ------------------------------------------------------------------ */
/* swapchain and depth                                                */
/* ------------------------------------------------------------------ */

static VkSurfaceFormatKHR surface_format_pick(void)
{
    VkSurfaceFormatKHR formats[32];
    uint32_t count = 32;

    vkGetPhysicalDeviceSurfaceFormatsKHR(backend.physical_device,
                                         backend.surface,
                                         &count,
                                         formats);

    for (uint32_t i = 0; i < count; i++) {
        if (formats[i].format     == VK_FORMAT_B8G8R8A8_UNORM &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
            return formats[i];
    }

    return formats[0];
}

static VkPresentModeKHR present_mode_pick(void)
{
    VkPresentModeKHR modes[8];
    uint32_t count = 8;

    if (backend.vsync)
        return VK_PRESENT_MODE_FIFO_KHR; /* always supported */

    vkGetPhysicalDeviceSurfacePresentModesKHR(backend.physical_device,
                                              backend.surface,
                                              &count,
                                              modes);

    for (uint32_t i = 0; i < count; i++) {
        if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
            return modes[i];
    }

    return VK_PRESENT_MODE_FIFO_KHR;
}

/*
 * What the caller asked for, reduced to what the device can actually
 * do for both colour and depth. Asking for four and getting two is
 * better than refusing to start, and asking for four on a device that
 * offers none quietly means none.
 */
static VkSampleCountFlagBits sample_count_pick(void)
{
    VkPhysicalDeviceProperties properties;
    VkSampleCountFlags         supported;
    VkSampleCountFlagBits      wanted;

    if ((graphic_platform_window_flags_get() & GRAPHIC_WINDOW_MSAA_4X) == 0)
        return VK_SAMPLE_COUNT_1_BIT;

    vkGetPhysicalDeviceProperties(backend.physical_device, &properties);

    supported = properties.limits.framebufferColorSampleCounts &
                properties.limits.framebufferDepthSampleCounts;

    for (wanted = VK_SAMPLE_COUNT_4_BIT;
         wanted > VK_SAMPLE_COUNT_1_BIT;
         wanted = (VkSampleCountFlagBits)(wanted >> 1)) {
        if (supported & wanted)
            return wanted;
    }

    fprintf(stderr, "[graphic] multisampling asked for but not available\n");

    return VK_SAMPLE_COUNT_1_BIT;
}

int graphic_window_msaa_samples_get(void)
{
    return (int)backend.samples;
}

static VkFormat depth_format_pick(void)
{
    const VkFormat candidates[] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_X8_D24_UNORM_PACK32,
        VK_FORMAT_D16_UNORM,
    };

    for (uint32_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        VkFormatProperties properties;

        vkGetPhysicalDeviceFormatProperties(backend.physical_device,
                                            candidates[i],
                                            &properties);

        if (properties.optimalTilingFeatures &
            VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
            return candidates[i];
    }

    return VK_FORMAT_UNDEFINED;
}

static bool swapchain_create(void)
{
    VkSurfaceCapabilitiesKHR capabilities;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(backend.physical_device,
                                              backend.surface,
                                              &capabilities);

    uint32_t width;
    uint32_t height;
    graphic_platform_framebuffer_size_get(&width, &height);
    if (width == 0 || height == 0)
        return false; /* minimised, retry later */

    if (capabilities.currentExtent.width != UINT32_MAX) {
        backend.swapchain_extent = capabilities.currentExtent;
    } else {
        backend.swapchain_extent.width  = width;
        backend.swapchain_extent.height = height;
    }

    uint32_t image_count = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 &&
        image_count > capabilities.maxImageCount)
        image_count = capabilities.maxImageCount;

    if (image_count > GRAPHIC_MAX_SWAPCHAIN_IMAGES)
        image_count = GRAPHIC_MAX_SWAPCHAIN_IMAGES;

    VkSurfaceFormatKHR format = surface_format_pick();

    VkSwapchainCreateInfoKHR info = { 0 };
    info.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface          = backend.surface;
    info.minImageCount    = image_count;
    info.imageFormat      = format.format;
    info.imageColorSpace  = format.colorSpace;
    info.imageExtent      = backend.swapchain_extent;
    info.imageArrayLayers = 1;
    info.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

    /*
     * Reading the window back is a copy out of the swapchain image,
     * and a copy needs TRANSFER_SRC. Only COLOR_ATTACHMENT is
     * guaranteed, so without it the window simply cannot be read.
     */
    if (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
        info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.preTransform     = capabilities.currentTransform;
    info.compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode      = present_mode_pick();
    info.clipped          = VK_TRUE;

    uint32_t families[2] = { backend.graphics_family,
                             backend.present_family };

    if (backend.graphics_family != backend.present_family) {
        info.imageSharingMode      = VK_SHARING_MODE_CONCURRENT;
        info.queueFamilyIndexCount = 2;
        info.pQueueFamilyIndices   = families;
    } else {
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }

    if (vkCreateSwapchainKHR(backend.device,
                             &info,
                             NULL,
                             &backend.swapchain) != VK_SUCCESS)
        return false;

    backend.swapchain_format      = format.format;
    backend.swapchain_readable = (info.imageUsage &
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    backend.swapchain_image_count = GRAPHIC_MAX_SWAPCHAIN_IMAGES;
    vkGetSwapchainImagesKHR(backend.device,
                            backend.swapchain,
                            &backend.swapchain_image_count,
                            backend.swapchain_images);

    VkSemaphoreCreateInfo semaphore = { 0 };
    semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    for (uint32_t i = 0; i < backend.swapchain_image_count; i++) {
        VkImageViewCreateInfo view = { 0 };
        view.sType                       = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image                       = backend.swapchain_images[i];
        view.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
        view.format                      = backend.swapchain_format;
        view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view.subresourceRange.levelCount = 1;
        view.subresourceRange.layerCount = 1;

        if (vkCreateImageView(backend.device,
                              &view,
                              NULL,
                              &backend.swapchain_image_views[i]) != VK_SUCCESS)
            return false;

        if (vkCreateSemaphore(backend.device,
                              &semaphore,
                              NULL,
                              &backend.render_finished[i]) != VK_SUCCESS)
            return false;
    }

    for (uint32_t i = 0; i < GRAPHIC_FRAMES_IN_FLIGHT; i++) {
        /*
         * Transient: the contents never outlive the render pass
         * that produced them, which lets a tiled GPU keep the
         * buffer on chip and never write it to memory at all.
         */
        if (!graphic_gpu_image_create(&backend.depth_images[i],
                                backend.swapchain_extent.width,
                                backend.swapchain_extent.height,
                                backend.depth_format,
                                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                                VK_IMAGE_ASPECT_DEPTH_BIT,
                        backend.samples))
            return false;

        if (backend.samples == VK_SAMPLE_COUNT_1_BIT)
            continue;

        if (!graphic_gpu_image_create(&backend.color_images[i],
                                      backend.swapchain_extent.width,
                                      backend.swapchain_extent.height,
                                      backend.swapchain_format,
                                      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                      VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                                      VK_IMAGE_ASPECT_COLOR_BIT,
                                      backend.samples))
            return false;
    }

    fprintf(stderr, "[graphic] swapchain: %ux%u, %u images, format %d, "
                    "present mode %d\n",
                    backend.swapchain_extent.width,
                    backend.swapchain_extent.height,
                    backend.swapchain_image_count,
                    (int)format.format,
                    (int)info.presentMode);

    return true;
}

static void swapchain_destroy(void)
{
    for (uint32_t i = 0; i < GRAPHIC_FRAMES_IN_FLIGHT; i++) {
        graphic_gpu_image_destroy(&backend.depth_images[i]);
        graphic_gpu_image_destroy(&backend.color_images[i]);
    }

    for (uint32_t i = 0; i < backend.swapchain_image_count; i++) {
        if (backend.swapchain_image_views[i] != VK_NULL_HANDLE)
            vkDestroyImageView(backend.device,
                               backend.swapchain_image_views[i],
                               NULL);

        if (backend.render_finished[i] != VK_NULL_HANDLE)
            vkDestroySemaphore(backend.device,
                               backend.render_finished[i],
                               NULL);

        backend.swapchain_image_views[i] = VK_NULL_HANDLE;
        backend.render_finished[i]       = VK_NULL_HANDLE;
    }

    if (backend.swapchain != VK_NULL_HANDLE)
        vkDestroySwapchainKHR(backend.device, backend.swapchain, NULL);

    backend.swapchain             = VK_NULL_HANDLE;
    backend.swapchain_image_count = 0;
}

bool graphic_backend_swapchain_recreate(void)
{
    vkDeviceWaitIdle(backend.device);
    swapchain_destroy();

    return swapchain_create();
}

/* ------------------------------------------------------------------ */
/* per frame resources                                                 */
/* ------------------------------------------------------------------ */

static bool quad_index_buffer_create(uint32_t vertex_capacity)
{    
    graphic_buffer_destroy(&backend.quad_index_buffer);

    uint32_t quad_count  = vertex_capacity / 4;
    uint32_t index_count = quad_count * 6;

    if (!graphic_buffer_create(&backend.quad_index_buffer,
                               (VkDeviceSize)index_count * sizeof(uint32_t),
                               VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                               true))
        return false;

    uint32_t *indices = backend.quad_index_buffer.mapped;

    for (uint32_t i = 0; i < quad_count; i++) {
        uint32_t base = i * 4;

        indices[i * 6 + 0] = base + 0;
        indices[i * 6 + 1] = base + 1;
        indices[i * 6 + 2] = base + 2;
        indices[i * 6 + 3] = base + 0;
        indices[i * 6 + 4] = base + 2;
        indices[i * 6 + 5] = base + 3;
    }

    backend.quad_index_capacity = vertex_capacity;

    return true;
}

static bool frames_create(void)
{
    VkCommandPoolCreateInfo pool = { 0 };
    pool.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = backend.graphics_family;

    if (vkCreateCommandPool(backend.device,
                            &pool,
                            NULL,
                            &backend.command_pool) != VK_SUCCESS)
        return false;

    VkSemaphoreCreateInfo semaphore = { 0 };
    semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    VkFenceCreateInfo fence = { 0 };
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT; /* no deadlock first frame */

    for (uint32_t i = 0; i < GRAPHIC_FRAMES_IN_FLIGHT; i++) {
        struct graphic_frame *frame = &backend.frames[i];

        VkCommandBufferAllocateInfo allocate = { 0 };
        allocate.sType       = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocate.commandPool = backend.command_pool;
        allocate.level       = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;

        if (vkAllocateCommandBuffers(backend.device,
                                     &allocate,
                                     &frame->command_buffer) != VK_SUCCESS)
            return false;

        if (vkCreateSemaphore(backend.device,
                              &semaphore,
                              NULL,
                              &frame->image_available) != VK_SUCCESS)
            return false;

        if (vkCreateFence(backend.device,
                          &fence,
                          NULL,
                          &frame->in_flight) != VK_SUCCESS)
            return false;

        if (!graphic_buffer_create(&frame->vertex_buffer,
                                   (VkDeviceSize)GRAPHIC_BATCH_VERTICES_DEFAULT *
                                   sizeof(struct graphic_vertex),
                                   VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                   true))
            return false;

        frame->vertex_capacity = GRAPHIC_BATCH_VERTICES_DEFAULT;
    }

    if (!quad_index_buffer_create(GRAPHIC_BATCH_VERTICES_DEFAULT))
        return false;

    /* last, because these need the command pool for their uploads */
    if (!graphic_texture_system_init())
        return false;

    return true;
}

/* ------------------------------------------------------------------ */
/* initialisation                                                     */
/* ------------------------------------------------------------------ */

 bool graphic_backend_init(int         width,
                           int         height,
                           const char *title,
                           uint32_t    flags)
 {
    backend.vsync      = (flags & GRAPHIC_WINDOW_VSYNC)      != 0;
    backend.validation = (flags & GRAPHIC_WINDOW_VALIDATION) != 0;

    if (!graphic_platform_window_create(width, height, title, flags))
        return false;
 
    if (!instance_create(title))
        return false;

    if (!graphic_platform_surface_create(backend.instance, &backend.surface))
        return false;

    if (!physical_device_pick())
        return false;

    if (!device_create())
        return false;

    if (!graphic_alloc_init(backend.instance,
                            backend.physical_device,
                            backend.device,
                            VK_API_VERSION_1_3))
        return false;

    backend.samples      = sample_count_pick();
    backend.depth_format = depth_format_pick();
    if (backend.depth_format == VK_FORMAT_UNDEFINED)
        return false;

    if (!swapchain_create())
        return false;

    if (!graphic_pipeline_init(backend.device,
                               backend.swapchain_format,
                               backend.depth_format,
                               backend.samples))
        return false;

    if (!frames_create())
        return false;

    return true;
}

/* ------------------------------------------------------------------ */
/* handles for the texture module                                     */
/* ------------------------------------------------------------------ */

void *graphic_backend_device_get(void)
{
    return (void*)backend.device;
}

void *graphic_backend_physical_device_get(void)
{
    return (void*)backend.physical_device;
}

void *graphic_backend_graphics_queue_get(void)
{
    return (void*)backend.graphics_queue;
}

uint32_t graphic_backend_graphics_family_get(void)
{
    return backend.graphics_family;
}

/*
 * Uploads are rare and happen at load time, so this takes the simple
 * road: allocate, record, submit, wait, free. A transfer queue and a
 * ring of staging buffers would be faster and is not worth it until
 * something streams textures during a frame.
 */
void *graphic_backend_command_once_begin(void)
{
    if (backend.device == VK_NULL_HANDLE)
        return NULL;

    VkCommandBufferAllocateInfo allocate = { 0 };
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool        = backend.command_pool;
    allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;

    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(backend.device,
                                 &allocate,
                                 &command_buffer) != VK_SUCCESS)
        return NULL;

    VkCommandBufferBeginInfo begin = { 0 };
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    vkBeginCommandBuffer(command_buffer, &begin);

    return (void *)command_buffer;
}

void graphic_backend_command_once_end(void *handle)
{
    VkCommandBuffer command_buffer = (VkCommandBuffer)handle;
    
    if (command_buffer == VK_NULL_HANDLE)
        return;

    vkEndCommandBuffer(command_buffer);

    VkFenceCreateInfo fence_info     = { 0 };
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;

    VkFence fence = VK_NULL_HANDLE;
    vkCreateFence(backend.device, &fence_info, NULL, &fence);

    VkCommandBufferSubmitInfo command = { 0 };
    command.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    command.commandBuffer = command_buffer;

    VkSubmitInfo2 submit = { 0 };
    submit.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos    = &command;

    vkQueueSubmit2(backend.graphics_queue, 1, &submit, fence);
    vkWaitForFences(backend.device, 1, &fence, VK_TRUE, UINT64_MAX);

    vkDestroyFence(backend.device, fence, NULL);
    vkFreeCommandBuffers(backend.device,
                         backend.command_pool,
                         1,
                         &command_buffer);
}

/*
 * Once presented, a swapchain image belongs to the presentation engine
 * until it is acquired again, and what it holds by then is undefined.
 * The window can therefore only be read while its frame is still
 * being recorded: the copy goes into the frame's own command buffer,
 * after the last draw and before the present barrier.
 */
bool graphic_backend_screen_get(uint32_t *width,
                                uint32_t *height,
                                bool     *bgr_order)
{
    if (!backend.frame_active || !backend.swapchain_readable)
        return false;

    *width  = backend.swapchain_extent.width;
    *height = backend.swapchain_extent.height;
    *bgr_order = backend.swapchain_format == VK_FORMAT_B8G8R8A8_UNORM ||
                 backend.swapchain_format == VK_FORMAT_B8G8R8A8_SRGB;

    return true;
}

void graphic_backend_screen_copy_request(const struct graphic_buffer *buffer)
{
    if (backend.frame_active)
        backend.screen_copy = buffer->handle;
}

/* ------------------------------------------------------------------ */
/* barriers                                                            */
/* ------------------------------------------------------------------ */

/*
 * synchronization2 barrier. Both stage and access masks are 64 bit
 * here, and NONE is a real value rather than the TOP_OF_PIPE hack the
 * original API forced on us.
 */
static void image_barrier(VkCommandBuffer       command_buffer,
                          VkImage               image,
                          VkImageAspectFlags    aspect,
                          VkImageLayout         old_layout,
                          VkImageLayout         new_layout,
                          VkPipelineStageFlags2 source_stage,
                          VkAccessFlags2        source_access,
                          VkPipelineStageFlags2 destination_stage,
                          VkAccessFlags2        destination_access)
{
    VkImageMemoryBarrier2 barrier = { 0 };
    barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask        = source_stage;
    barrier.srcAccessMask       = source_access;
    barrier.dstStageMask        = destination_stage;
    barrier.dstAccessMask       = destination_access;
    barrier.oldLayout           = old_layout;
    barrier.newLayout           = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image               = image;

    barrier.subresourceRange.aspectMask = aspect;
    barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
    barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;

    VkDependencyInfo dependency = { 0 };
    dependency.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers    = &barrier;

    vkCmdPipelineBarrier2(command_buffer, &dependency);
}

/* ------------------------------------------------------------------ */
/* frame begin                                                         */
/* ------------------------------------------------------------------ */

/*
 * Called right after the fence for this frame was signalled, so the
 * GPU is provably done with the old buffer and it can be destroyed
 * without any extra synchronisation.
 */
static bool frame_vertex_buffer_fit(struct graphic_frame *frame,
                                    uint32_t              vertices_required)
{
    uint32_t capacity = frame->vertex_capacity;

    if (vertices_required <= capacity)
        return true;

    while (capacity < vertices_required)
        capacity *= 2;

    graphic_buffer_destroy(&frame->vertex_buffer);

    if (!graphic_buffer_create(&frame->vertex_buffer,
                        (VkDeviceSize)capacity * sizeof(struct graphic_vertex),
                        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, true)) {
        frame->vertex_capacity = 0;
        return false;
    }

    frame->vertex_capacity = capacity;

    if (capacity > backend.quad_index_capacity) {
        vkDeviceWaitIdle(backend.device);
        if (!quad_index_buffer_create(capacity))
            return false;
    }

    return true;
}

void graphic_backend_clear_color_set(graphic_color_t color)
{
    backend.clear_color.float32[0] = (float)color.r / 255.0f;
    backend.clear_color.float32[1] = (float)color.g / 255.0f;
    backend.clear_color.float32[2] = (float)color.b / 255.0f;
    backend.clear_color.float32[3] = (float)color.a / 255.0f;
}

bool graphic_backend_frame_begin(struct graphic_vertex **vertices,
                                 uint32_t               *capacity)
{
    struct graphic_frame *frame = &backend.frames[backend.frame_index];
    
    *vertices = NULL;
    *capacity = 0;

    if (backend.swapchain_dirty) {
        if (!graphic_backend_swapchain_recreate())
            return false;
        backend.swapchain_dirty = false;
    }

    vkWaitForFences(backend.device,
                    1,
                    &frame->in_flight,
                    VK_TRUE,
                    UINT64_MAX);

    if (!frame_vertex_buffer_fit(frame, graphic_batch_capacity_required_get()))
        return false;

    VkResult result;
    result = vkAcquireNextImageKHR(backend.device,
                                   backend.swapchain,
                                   UINT64_MAX,
                                   frame->image_available,
                                   VK_NULL_HANDLE,
                                   &backend.image_index);

    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        backend.swapchain_dirty = true;
        return false;
    }

    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        return false;

    /* reset only now: an early return above must leave it signalled */
    vkResetFences(backend.device, 1, &frame->in_flight);

    VkCommandBufferBeginInfo begin = { 0 };
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    vkResetCommandBuffer(frame->command_buffer, 0);
    vkBeginCommandBuffer(frame->command_buffer, &begin);

    backend.frame_active    = true;
    backend.swapchain_ready = false;
    backend.texture_bound   = UINT_MAX;
    backend.pipeline_bound  = VK_NULL_HANDLE;

    memset(&backend.scissor_bound, 0, sizeof(backend.scissor_bound));

    *vertices = frame->vertex_buffer.mapped;
    *capacity = frame->vertex_capacity;

    return true;
}

/* ------------------------------------------------------------------ */
/* recording                                                          */
/* ------------------------------------------------------------------ */

/*
 * At the start of a frame the window's multisampled image holds
 * nothing worth keeping, and the fence at the top of the frame has
 * already waited for the last frame that used it: nothing to
 * preserve and nothing to wait for.
 */
static void samples_prepare(VkCommandBuffer command_buffer)
{
    if (backend.samples == VK_SAMPLE_COUNT_1_BIT)
        return;

    image_barrier(command_buffer,
                  backend.color_images[backend.frame_index].handle,
                  VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_NONE,
                  VK_ACCESS_2_NONE,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}

/*
 * One rendering block per contiguous run of draw calls sharing a
 * target. The window is target 0; anything else is a render texture,
 * whose colour attachment has to be moved out of the layout the
 * fragment shader reads it in and back again afterwards.
 */
static void rendering_begin(VkCommandBuffer   command_buffer,
                            uint32_t          target_id,
                            bool              clear,
                            VkClearColorValue clear_color,
                            bool              keep)
{
    VkExtent2D  extent;
    VkImageView color_view;
    VkImageView depth_view;
    VkImageView               resolve_view = VK_NULL_HANDLE;

    if (target_id == 0) {
        extent     = backend.swapchain_extent;
        color_view = backend.swapchain_image_views[backend.image_index];
        depth_view = backend.depth_images[backend.frame_index].view;

        if (backend.samples != VK_SAMPLE_COUNT_1_BIT) {
            /*
             * Draw into the multisampled image and let the
             * pass resolve it into the swapchain image on
             * the way out. Doing it as part of the pass is
             * what makes this nearly free on a tiler: the
             * samples never leave on chip memory.
             */
            resolve_view = color_view;
            color_view   = backend.color_images[backend.frame_index].view;
        }

        /*
         * UNDEFINED as the old layout says the previous contents
         * are not needed, which lets a tiled GPU skip loading the
         * tile. Only correct because the window's first block in
         * a frame always clears.
         */
        if (!backend.swapchain_ready) {
            /*
             * The source stage must be the one the acquire
             * semaphore is waited on at. With NONE the transition
             * is not ordered after that wait, and may write the
             * image while the presentation engine still reads
             * it; only synchronization validation notices.
             */
            image_barrier(command_buffer,
                          backend.swapchain_images[backend.image_index],
                          VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_NONE,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

            /*
             * No wait needed. This frame's depth image was
             * last used by this same frame index, and the
             * fence at the top of the frame already
             * guarantees that work is done.
             */
            image_barrier(command_buffer,
                          backend.depth_images[backend.frame_index].handle,
                          VK_IMAGE_ASPECT_DEPTH_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                          VK_PIPELINE_STAGE_2_NONE,
                          VK_ACCESS_2_NONE,
                          VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

            samples_prepare(command_buffer);

            backend.swapchain_ready = true;
        }
    } else {
        uint32_t width  = 0;
        uint32_t height = 0;

        if (!graphic_texture_target_size_get(target_id, &width, &height))
            return;

        extent.width  = width;
        extent.height = height;
        color_view = (VkImageView)
            graphic_texture_target_color_view_get(target_id);
        resolve_view = (VkImageView)
            graphic_texture_target_resolve_view_get(target_id);
        depth_view = (VkImageView)
            graphic_texture_target_depth_view_get(target_id);

        graphic_texture_target_layout_prepare(command_buffer,
                                              target_id,
                                              true,
                                              !clear);
    }

    if (color_view == VK_NULL_HANDLE)
        return;

    VkRenderingAttachmentInfo color = { 0 };
    color.sType            = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color.imageView        = color_view;
    color.imageLayout      = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp           = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR :
                                     VK_ATTACHMENT_LOAD_OP_LOAD;
    color.clearValue.color = clear_color;

    if (resolve_view != VK_NULL_HANDLE) {
        color.resolveMode        = VK_RESOLVE_MODE_AVERAGE_BIT;
        color.resolveImageView   = resolve_view;
        color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        /*
         * Usually only the average is read again, and then the
         * samples need not be stored. A later block that loads
         * them is the exception: a window the frame returns to
         * (keep), or any render target, which one image serves
         * across frames and which carries on from its previous
         * contents when it is not cleared.
         */
        color.storeOp = (keep || target_id != 0) ?
                        VK_ATTACHMENT_STORE_OP_STORE :

                VK_ATTACHMENT_STORE_OP_DONT_CARE;
    } else {
    color.storeOp          = VK_ATTACHMENT_STORE_OP_STORE;
    }

    VkRenderingAttachmentInfo depth = { 0 };
    depth.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depth.imageView   = depth_view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth.loadOp      = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR :
                                VK_ATTACHMENT_LOAD_OP_LOAD;
    /* stored only when a later block will load it again */
    depth.storeOp = (keep || target_id != 0) ? VK_ATTACHMENT_STORE_OP_STORE :
            VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil.depth = 1.0f;

    VkRenderingInfo rendering = { 0 };
    rendering.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea.extent    = extent;
    rendering.layerCount           = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments    = &color;
    rendering.pDepthAttachment     = (depth_view != VK_NULL_HANDLE) ? 
                                     &depth : NULL;

    vkCmdBeginRendering(command_buffer, &rendering);

    /*
     * Negative height flips Vulkan's Y down NDC back to Y up, which
     * keeps graphic_linalg.c free of any flip and makes counter
     * clockwise winding the front face. Render targets use the same
     * convention, so their contents are not stored upside down.
     */
    VkViewport viewport;
    viewport.x        = 0.0f;
    viewport.y        = (float)extent.height;
    viewport.width    = (float)extent.width;
    viewport.height   = -(float)extent.height;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;

    VkRect2D scissor;
    scissor.offset.x = 0;
    scissor.offset.y = 0;
    scissor.extent   = extent;

    vkCmdSetViewport(command_buffer, 0, 1, &viewport);
    vkCmdSetScissor(command_buffer, 0, 1, &scissor);

    backend.scissor_bound = scissor;
    backend.render_extent = extent;

    /* a new block invalidates everything bound in the previous one */
    backend.pipeline_bound = VK_NULL_HANDLE;
    backend.texture_bound  = UINT_MAX;
}

static void rendering_end(VkCommandBuffer command_buffer,
                          uint32_t        target_id)
{
    vkCmdEndRendering(command_buffer);

    /* hand the target back to the fragment shader so it can be drawn */
    if (target_id != 0)
        graphic_texture_target_layout_prepare(command_buffer,
                                              target_id,
                                              false,
                                              false);
}

/*
 * Whether a later block of the frame draws into the same target again
 * without clearing it first. Only then does the block that begins at
 * calls[first] have to store what it leaves behind.
 */
static bool target_continued(const struct graphic_draw_call *calls,
                             uint32_t                        count,
                             uint32_t                        first)
{
    uint32_t target_id = calls[first].target_id;
    bool     left      = false;
    uint32_t i;

    for (i = first + 1; i < count; i++) {
        if (calls[i].target_id != target_id) {
            left = true;
            continue;
        }

        if (calls[i].clear)
            return false;
        if (left)
            return true;
    }

    return false;
}

/*
 * A scissor rectangle reaching outside the attachment is invalid in
 * Vulkan and the validation layers will say so, but callers routinely
 * pass a rectangle in window coordinates that a resize, or a smaller
 * render target, has just made too large. Clamping is friendlier than
 * crashing.
 */
static VkRect2D scissor_clamp(VkRect2D scissor)
{
    int32_t max_width  = (int32_t)backend.render_extent.width;
    int32_t max_height = (int32_t)backend.render_extent.height;
    int32_t right;
    int32_t bottom;

    right  = scissor.offset.x + (int32_t)scissor.extent.width;
    bottom = scissor.offset.y + (int32_t)scissor.extent.height;

    if (scissor.offset.x < 0)
        scissor.offset.x = 0;

    if (scissor.offset.y < 0)
        scissor.offset.y = 0;

    if (right > max_width)
        right = max_width;

    if (bottom > max_height)
        bottom = max_height;

    scissor.extent.width  = (right > scissor.offset.x) ? 
                            (uint32_t)(right - scissor.offset.x) : 0;

    scissor.extent.height = (bottom > scissor.offset.y) ?
                            (uint32_t)(bottom - scissor.offset.y) : 0;

    return scissor;
}

/*
 * Compiling a pipeline here, while the batch is still being built, is
 * what keeps graphic_pipeline_get() a pure lookup during recording.
 */
void graphic_backend_blend_mode_prepare(int blend_mode)
{
    graphic_pipeline_blend_mode_prepare(blend_mode);
}

void graphic_backend_draw_calls_record(const struct graphic_draw_call *calls,
                                       uint32_t                        count)
{
    struct graphic_frame *frame = &backend.frames[backend.frame_index];
    VkCommandBuffer command_buffer = frame->command_buffer;
    uint32_t current_target = 0;

    if (!backend.frame_active)
        return;

    bool rendering_active    = false;
    bool batch_buffers_bound = false;

    for (uint32_t i = 0; i < count; i++) {
        const struct graphic_draw_call *call = &calls[i];
        
        /*
         * A change of target, or a clear, ends the current
         * rendering block and opens a new one. A clear cannot
         * be folded into a running block: loadOp only applies
         * when the block begins. The window's first block
         * clears whatever the frame asked for, because its
         * image arrives with undefined contents.
         */
        if (!rendering_active ||
            call->target_id != current_target ||
            call->clear) {
            VkClearColorValue clear_color = backend.clear_color;

            if (rendering_active)
                rendering_end(command_buffer, current_target);

            if (call->clear) {
                clear_color.float32[0] = (float)call->clear_color.r / 255.0f;
                clear_color.float32[1] = (float)call->clear_color.g / 255.0f;
                clear_color.float32[2] = (float)call->clear_color.b / 255.0f;
                clear_color.float32[3] = (float)call->clear_color.a / 255.0f;
            }

            rendering_begin(command_buffer,
                            call->target_id,
                            call->clear ||
                            (call->target_id == 0 && !backend.swapchain_ready),
                            clear_color,
                            target_continued(calls, count, i));

            current_target   = call->target_id;
            rendering_active = true;

            vkCmdSetFrontFace(command_buffer, VK_FRONT_FACE_COUNTER_CLOCKWISE);
            batch_buffers_bound = false;
        }

        /* a clear carries no geometry of its own */
        if (call->vertex_count == 0)
            continue;

        VkPipeline pipeline;
        pipeline = graphic_pipeline_get(call->mode, call->blend_mode);

        VkPipelineLayout layout;
        layout = graphic_pipeline_layout_get();

        /*
         * Never compiled, which can only happen if the prepare
         * call failed. Dropping the geometry beats stalling the
         * command buffer to build a pipeline here.
         */
        if (pipeline == VK_NULL_HANDLE)
            continue;

        VkRect2D scissor_full;
        scissor_full.offset.x = 0;
        scissor_full.offset.y = 0;
        scissor_full.extent   = backend.render_extent;

        VkRect2D scissor;
        scissor = scissor_full;

        if (call->scissor) {
            scissor.offset.x = call->scissor_x;
            scissor.offset.y = call->scissor_y;
            scissor.extent.width = (uint32_t)call->scissor_width;
            scissor.extent.height = (uint32_t)call->scissor_height;
            scissor = scissor_clamp(scissor);
        }

        if (scissor.offset.x != backend.scissor_bound.offset.x ||
            scissor.offset.y != backend.scissor_bound.offset.y ||
            scissor.extent.width !=
            backend.scissor_bound.extent.width ||
            scissor.extent.height !=
            backend.scissor_bound.extent.height) {
            vkCmdSetScissor(command_buffer, 0, 1, &scissor);
            backend.scissor_bound = scissor;
        }

        if (pipeline != backend.pipeline_bound) {
            vkCmdBindPipeline(command_buffer,
                              VK_PIPELINE_BIND_POINT_GRAPHICS,
                              pipeline);
            backend.pipeline_bound = pipeline;

            /*
             * A new pipeline may use a different layout,
             * so the texture set has to be bound again.
             */
            backend.texture_bound = UINT_MAX;
        }

        if (call->texture_id != backend.texture_bound) {
            VkDescriptorSet set = (VkDescriptorSet)
                graphic_texture_descriptor_get(call->texture_id);

            if (set != VK_NULL_HANDLE) {
                vkCmdBindDescriptorSets(command_buffer,
                                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        layout,
                                        0,
                                        1,
                                        &set,
                                        0,
                                        NULL);
                backend.texture_bound = call->texture_id;
            }
        }

        vkCmdSetDepthTestEnable(command_buffer,
                                call->depth_test ? VK_TRUE : VK_FALSE);

        vkCmdSetDepthWriteEnable(command_buffer,
                                 call->depth_test ? VK_TRUE : VK_FALSE);

        /*
         * Culling follows the depth test, which is the same
         * thing as saying it follows 2D versus 3D. A flat shape
         * has no facing, and the winding a caller happens to use
         * for a triangle or a fan is not something to police.
         */
        vkCmdSetCullMode(command_buffer,
                         call->depth_test ? VK_CULL_MODE_BACK_BIT :
                                            VK_CULL_MODE_NONE);

        struct graphic_push_constants constants;
        memcpy(constants.view_projection,
               call->view_projection.m,
               sizeof(constants.view_projection));

        vkCmdPushConstants(command_buffer,
                           layout,
                           VK_SHADER_STAGE_VERTEX_BIT, 0,
                           sizeof(constants),
                           &constants);

        if (!batch_buffers_bound) {
            VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(command_buffer, 0, 1,
                                   &frame->vertex_buffer.handle,
                                   &offset);

            vkCmdBindIndexBuffer(command_buffer,
                                 backend.quad_index_buffer.handle, 0,
                                 VK_INDEX_TYPE_UINT32);

            batch_buffers_bound = true;
        }

        if (call->mode == GRAPHIC_DRAW_QUADS) {
            /*
             * The index pattern is generated from zero, so
             * the base vertex is passed as vertexOffset
             * rather than baked into the indices.
             */
            vkCmdDrawIndexed(command_buffer, call->index_count, 1, 0,
                             (int32_t)call->vertex_offset, 0);
        } else {
            vkCmdDraw(command_buffer,
                      call->vertex_count, 1,
                      call->vertex_offset, 0);
        }
    }

    /*
     * The window image has to reach PRESENT_SRC even on a frame that
     * drew nothing into it, so an empty block is opened rather than
     * skipped. A window that has had its block is not opened again:
     * that would load samples and depth nobody stored.
     */
    if (rendering_active)
        rendering_end(command_buffer, current_target);

    if (!backend.swapchain_ready) {
        rendering_begin(command_buffer, 0, true, backend.clear_color, false);
        rendering_end(command_buffer, 0);
    }
}

/* ------------------------------------------------------------------ */
/* submit and present                                                  */
/* ------------------------------------------------------------------ */

/*
 * The image goes back to COLOR_ATTACHMENT_OPTIMAL after the copy, so
 * the present barrier stays the same whether or not the window was
 * read. The extra transition is paid only on the frame being read.
 */
static void screen_copy_record(VkCommandBuffer command_buffer)
{
    VkImage image = backend.swapchain_images[backend.image_index];
    VkBufferImageCopy region     = { 0 };
    VkMemoryBarrier2  host       = { 0 };
    VkDependencyInfo  dependency = { 0 };

    image_barrier(command_buffer,
                  image,
                  VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT);

    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent.width           = backend.swapchain_extent.width;
    region.imageExtent.height          = backend.swapchain_extent.height;
    region.imageExtent.depth           = 1;

    vkCmdCopyImageToBuffer(command_buffer,
                           image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           backend.screen_copy,
                           1,
                           &region);

    /* a read needs only to finish before the layout changes again */
    image_barrier(command_buffer,
                  image,
                  VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_NONE,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

    /*
     * A fence only orders device accesses. The copy's writes still
     * have to be made visible to the host, which waits on the fence
     * and then reads the buffer.
     */
    host.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    host.srcStageMask  = VK_PIPELINE_STAGE_2_COPY_BIT;
    host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    host.dstStageMask  = VK_PIPELINE_STAGE_2_HOST_BIT;
    host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;

    dependency.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers    = &host;

    vkCmdPipelineBarrier2(command_buffer, &dependency);

    backend.screen_copy = VK_NULL_HANDLE;
}

void graphic_backend_frame_end(void)
{
    struct graphic_frame *frame          = &backend.frames[backend.frame_index];
    VkCommandBuffer       command_buffer = frame->command_buffer;

    if (!backend.frame_active)
        return;

    if (backend.screen_copy != VK_NULL_HANDLE)
        screen_copy_record(command_buffer);

    image_barrier(command_buffer,
                  backend.swapchain_images[backend.image_index],
                  VK_IMAGE_ASPECT_COLOR_BIT,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_NONE,
                  VK_ACCESS_2_NONE);

    vkEndCommandBuffer(command_buffer);

    VkSemaphoreSubmitInfo wait = { 0 };
    wait.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    wait.semaphore = frame->image_available;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

    VkSemaphoreSubmitInfo signal = { 0 };
    signal.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signal.semaphore = backend.render_finished[backend.image_index];
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkCommandBufferSubmitInfo command = { 0 };
    command.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    command.commandBuffer = command_buffer;

    VkSubmitInfo2 submit = { 0 };
    submit.sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.waitSemaphoreInfoCount   = 1;
    submit.pWaitSemaphoreInfos      = &wait;
    submit.commandBufferInfoCount   = 1;
    submit.pCommandBufferInfos      = &command;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos    = &signal;

    vkQueueSubmit2(backend.graphics_queue, 1, &submit, frame->in_flight);

    VkPresentInfoKHR present = { 0 };
    present.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores    = &backend.render_finished[backend.image_index];
    present.swapchainCount     = 1;
    present.pSwapchains        = &backend.swapchain;
    present.pImageIndices      = &backend.image_index;

    VkResult result;
    result = vkQueuePresentKHR(backend.present_queue, &present);

    if (result == VK_ERROR_OUT_OF_DATE_KHR ||
        result == VK_SUBOPTIMAL_KHR)
        backend.swapchain_dirty = true;

    backend.frame_active = false;
    backend.frame_index  = (backend.frame_index + 1) % GRAPHIC_FRAMES_IN_FLIGHT;
}

/* ------------------------------------------------------------------ */
/* shutdown                                                           */
/* ------------------------------------------------------------------ */

void graphic_backend_shutdown(void)
{
    if (backend.device != VK_NULL_HANDLE)
        vkDeviceWaitIdle(backend.device);

    graphic_texture_system_shutdown();
    graphic_pipeline_shutdown();

    graphic_buffer_destroy(&backend.quad_index_buffer);

    for (uint32_t i = 0; i < GRAPHIC_FRAMES_IN_FLIGHT; i++) {
        struct graphic_frame *frame = &backend.frames[i];

        graphic_buffer_destroy(&frame->vertex_buffer);

        if (frame->image_available != VK_NULL_HANDLE)
            vkDestroySemaphore(backend.device,
                               frame->image_available,
                               NULL);

        if (frame->in_flight != VK_NULL_HANDLE)
            vkDestroyFence(backend.device,
                           frame->in_flight,
                           NULL);
    }

    if (backend.command_pool != VK_NULL_HANDLE)
        vkDestroyCommandPool(backend.device,
                             backend.command_pool,
                             NULL);

    swapchain_destroy();
    graphic_alloc_shutdown();

    if (backend.device != VK_NULL_HANDLE)
        vkDestroyDevice(backend.device, NULL);

    if (backend.surface != VK_NULL_HANDLE)
        vkDestroySurfaceKHR(backend.instance, backend.surface, NULL);

    if (backend.debug_messenger != VK_NULL_HANDLE) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy;

        destroy = (PFN_vkDestroyDebugUtilsMessengerEXT)
                      vkGetInstanceProcAddr(backend.instance,
                                           "vkDestroyDebugUtilsMessengerEXT");
        if (destroy != NULL)
            destroy(backend.instance, backend.debug_messenger, NULL);
    }

    if (backend.instance != VK_NULL_HANDLE)
        vkDestroyInstance(backend.instance, NULL);

    graphic_platform_window_destroy();

    memset(&backend, 0, sizeof(backend));
}
