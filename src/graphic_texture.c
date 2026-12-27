#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vulkan/vulkan.h>

#include "graphic_internal.h"
#include "graphic_texture.h"
#include "graphic_backend.h"
#include "graphic_pipeline.h"
#include "graphic_alloc.h"

/*
 * GPU textures. Handles are indices into the table below rather than
 * Vulkan objects, which is what keeps graphic_texture.h free of
 * vulkan.h and lets the whole backend be swapped later.
 *
 * Slot 0 is the built in white 1x1 texture, created at startup and
 * never freed. Every draw call names a texture, so untextured
 * geometry names slot 0 and multiplies its vertex colour by white.
 */

#define MAX_TEXTURES            256
#define SAMPLER_FILTER_COUNT    6
#define SAMPLER_WRAP_COUNT      4

struct texture_slot {
    bool            used;
    VkImage         image;
    VkImageView     view;
    void           *allocation;       /* VmaAllocation */
    VkDescriptorSet descriptor;
    VkFormat        vulkan_format;
    bool            bgr_order;        /* the memory layout, not the view */
    int             filter;
    int             wrap;
    int             width;
    int             height;
    int             mipmaps;
    int             format;           /* enum graphic_pixel_format */
};

static struct {
    VkDevice            device;
    VkPhysicalDevice    physical_device;
    VkDescriptorPool    descriptor_pool;
    VkSampler           samplers[SAMPLER_FILTER_COUNT][SAMPLER_WRAP_COUNT];
    float               max_anisotropy;
    struct texture_slot slots            [MAX_TEXTURES];
    bool                ready;
} textures;

/* ------------------------------------------------------------------ */
/* formats                                                            */
/* ------------------------------------------------------------------ */

/*
 * Three channel formats are the trap here: R8G8B8 and its friends are
 * optional in Vulkan and missing on a great many drivers. Rather than
 * fail, the loader converts those images to four channels, so the
 * only formats reaching the GPU are ones that are widely supported.
 */
static VkFormat vulkan_format_get(int format)
{
    switch (format) {
        case GRAPHIC_PIXEL_UNCOMPRESSED_GRAYSCALE:
            return VK_FORMAT_R8_UNORM;
        case GRAPHIC_PIXEL_UNCOMPRESSED_GRAY_ALPHA:
            return VK_FORMAT_R8G8_UNORM;
        case GRAPHIC_PIXEL_UNCOMPRESSED_R5G6B5:
            return VK_FORMAT_R5G6B5_UNORM_PACK16;
        case GRAPHIC_PIXEL_UNCOMPRESSED_R5G5B5A1:
            return VK_FORMAT_R5G5B5A1_UNORM_PACK16;
        case GRAPHIC_PIXEL_UNCOMPRESSED_R4G4B4A4:
            return VK_FORMAT_R4G4B4A4_UNORM_PACK16;
        case GRAPHIC_PIXEL_UNCOMPRESSED_R8G8B8A8:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case GRAPHIC_PIXEL_UNCOMPRESSED_R32:
            return VK_FORMAT_R32_SFLOAT;
        case GRAPHIC_PIXEL_UNCOMPRESSED_R32G32B32A32:
            return VK_FORMAT_R32G32B32A32_SFLOAT;
        case GRAPHIC_PIXEL_UNCOMPRESSED_R16:
            return VK_FORMAT_R16_SFLOAT;
        case GRAPHIC_PIXEL_UNCOMPRESSED_R16G16B16A16:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        default:
            return VK_FORMAT_UNDEFINED;
    }
}

/*
 * One and two channel formats sample as (v, 0, 0, 1) and (v, a, 0, 1),
 * so a grey image would come out red. The view spreads them the way
 * graphic_pixel_color_get() reads them: the first channel into all
 * three colours, and a second one into alpha.
 */
static VkComponentMapping components_get(int format)
{
    VkComponentMapping mapping = {
        VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
        VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
    };

    switch (format) {
        case GRAPHIC_PIXEL_UNCOMPRESSED_GRAYSCALE:
        case GRAPHIC_PIXEL_UNCOMPRESSED_R32:
        case GRAPHIC_PIXEL_UNCOMPRESSED_R16:
            mapping.r = VK_COMPONENT_SWIZZLE_R;
            mapping.g = VK_COMPONENT_SWIZZLE_R;
            mapping.b = VK_COMPONENT_SWIZZLE_R;
            mapping.a = VK_COMPONENT_SWIZZLE_ONE;
            break;
        case GRAPHIC_PIXEL_UNCOMPRESSED_GRAY_ALPHA:
            mapping.r = VK_COMPONENT_SWIZZLE_R;
            mapping.g = VK_COMPONENT_SWIZZLE_R;
            mapping.b = VK_COMPONENT_SWIZZLE_R;
            mapping.a = VK_COMPONENT_SWIZZLE_G;
            break;
        default:
            break;
    }

    return mapping;
}

static bool format_supported(VkFormat format, VkFormatFeatureFlags features)
{
    if (format == VK_FORMAT_UNDEFINED)
        return false;

    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(textures.physical_device,
                                        format,
                                        &properties);

    return (properties.optimalTilingFeatures & features) == features;
}

/* ------------------------------------------------------------------ */
/* samplers                                                           */
/* ------------------------------------------------------------------ */

static VkSampler sampler_get(int filter, int wrap)
{
    if (filter < 0 || filter >= SAMPLER_FILTER_COUNT)
        filter = GRAPHIC_TEXTURE_FILTER_BILINEAR;
    if (wrap < 0 || wrap >= SAMPLER_WRAP_COUNT)
        wrap = GRAPHIC_TEXTURE_WRAP_REPEAT;

    if (textures.samplers[filter][wrap] != VK_NULL_HANDLE)
        return textures.samplers[filter][wrap];

    VkSamplerCreateInfo info = { 0 };
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;

    if (filter == GRAPHIC_TEXTURE_FILTER_POINT) {
        info.magFilter  = VK_FILTER_NEAREST;
        info.minFilter  = VK_FILTER_NEAREST;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    } else {
        info.magFilter = VK_FILTER_LINEAR;
        info.minFilter = VK_FILTER_LINEAR;
        info.mipmapMode = (filter == GRAPHIC_TEXTURE_FILTER_BILINEAR) ?
                          VK_SAMPLER_MIPMAP_MODE_NEAREST :

                  VK_SAMPLER_MIPMAP_MODE_LINEAR;
    }

    switch (wrap) {
        case GRAPHIC_TEXTURE_WRAP_CLAMP:
            info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            break;
        case GRAPHIC_TEXTURE_WRAP_MIRROR_REPEAT:
            info.addressModeU = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
            break;
        case GRAPHIC_TEXTURE_WRAP_MIRROR_CLAMP:
            info.addressModeU = VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
            break;
        default:
            info.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            break;
    }

    info.addressModeV = info.addressModeU;
    info.addressModeW = info.addressModeU;
    info.borderColor  = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
    info.maxLod       = VK_LOD_CLAMP_NONE;

    if (filter >= GRAPHIC_TEXTURE_FILTER_ANISOTROPIC_4X &&
        textures.max_anisotropy > 1.0f) {
        float wanted = 4.0f;

        if (filter == GRAPHIC_TEXTURE_FILTER_ANISOTROPIC_8X)
            wanted = 8.0f;
        if (filter == GRAPHIC_TEXTURE_FILTER_ANISOTROPIC_16X)
            wanted = 16.0f;

        info.anisotropyEnable = VK_TRUE;
        info.maxAnisotropy = (wanted < textures.max_anisotropy) ?
                             wanted :
                             textures.max_anisotropy;
    }

    VkSampler sampler;
    if (vkCreateSampler(textures.device, &info, NULL, &sampler) != VK_SUCCESS)
        return VK_NULL_HANDLE;

    textures.samplers[filter][wrap] = sampler;

    return sampler;
}

/* ------------------------------------------------------------------ */
/* slots and descriptors                                              */
/* ------------------------------------------------------------------ */

static int slot_allocate(void)
{
    /* slot 0 is reserved for the default texture */
    for (int i = 1; i < MAX_TEXTURES; i++) {
        if (!textures.slots[i].used)
            return i;
    }

    return -1;
}

static bool descriptor_write(int slot)
{
    struct texture_slot *entry = &textures.slots[slot];

    VkSampler sampler = sampler_get(entry->filter, entry->wrap);
    if (sampler == VK_NULL_HANDLE)
        return false;

    VkDescriptorImageInfo image = { 0 };
    image.sampler     = sampler;
    image.imageView   = entry->view;
    image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet write = { 0 };
    write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet          = entry->descriptor;
    write.dstBinding      = 0;
    write.descriptorCount = 1;
    write.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo      = &image;

    vkUpdateDescriptorSets(textures.device, 1, &write, 0, NULL);

    return true;
}

void *graphic_texture_descriptor_get(unsigned int texture_id)
{
    if (texture_id >= MAX_TEXTURES || !textures.slots[texture_id].used)
        return (void *)textures.slots[0].descriptor;

    return (void *)textures.slots[texture_id].descriptor;
}

/* ------------------------------------------------------------------ */
/* barriers and upload                                                */
/* ------------------------------------------------------------------ */

static void image_barrier(VkCommandBuffer       command_buffer,
                          VkImage               image,
                          uint32_t              base_level,
                          uint32_t              level_count,
                          VkImageLayout         old_layout,
                          VkImageLayout         new_layout,
                          VkPipelineStageFlags2 source_stage,
                          VkAccessFlags2        source_access,
                          VkPipelineStageFlags2 destination_stage,
                          VkAccessFlags2        destination_access)
{
    VkImageMemoryBarrier2 barrier = { 0 };
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask                  = source_stage;
    barrier.srcAccessMask                 = source_access;
    barrier.dstStageMask                  = destination_stage;
    barrier.dstAccessMask                 = destination_access;
    barrier.oldLayout                     = old_layout;
    barrier.newLayout                     = new_layout;
    barrier.srcQueueFamilyIndex           = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex           = VK_QUEUE_FAMILY_IGNORED;
    barrier.image                         = image;
    barrier.subresourceRange.aspectMask   = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = base_level;
    barrier.subresourceRange.levelCount   = level_count;
    barrier.subresourceRange.layerCount   = 1;

    VkDependencyInfo dependency = { 0 };
    dependency.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers    = &barrier;

    vkCmdPipelineBarrier2(command_buffer, &dependency);
}

/*
 * Each level is blitted from the one above, so every step needs the
 * source moved to TRANSFER_SRC first. The whole chain ends up in
 * SHADER_READ_ONLY.
 *
 * Level 0 was written by a copy and every other level by a blit, so
 * the barriers wait on all transfer work rather than naming one stage.
 * Naming the copy alone let each blit race the one before it.
 */
static void mipmaps_generate(VkCommandBuffer command_buffer,
                             VkImage         image,
                             int             width,
                             int             height,
                             int             levels)
{
    int level;
    int mip_width  = width;
    int mip_height = height;

    for (level = 1; level < levels; level++) {
        VkImageBlit blit        = { 0 };
        int         next_width  = (mip_width > 1) ? mip_width / 2 : 1;
        int         next_height = (mip_height > 1) ? mip_height / 2 : 1;

        image_barrier(command_buffer,
                      image,
                      (uint32_t)(level - 1),
                      1,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                      VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_BLIT_BIT,
                      VK_ACCESS_2_TRANSFER_READ_BIT);

        blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.srcSubresource.mipLevel   = (uint32_t)(level - 1);
        blit.srcSubresource.layerCount = 1;
        blit.srcOffsets[1].x           = mip_width;
        blit.srcOffsets[1].y           = mip_height;
        blit.srcOffsets[1].z           = 1;

        blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.dstSubresource.mipLevel   = (uint32_t)level;
        blit.dstSubresource.layerCount = 1;
        blit.dstOffsets[1].x           = next_width;
        blit.dstOffsets[1].y           = next_height;
        blit.dstOffsets[1].z           = 1;

        vkCmdBlitImage(command_buffer,
                       image,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1,
                       &blit,
                       VK_FILTER_LINEAR);

        image_barrier(command_buffer,
                      image,
                      (uint32_t)(level - 1),
                      1,
                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_BLIT_BIT,
                      VK_ACCESS_2_TRANSFER_READ_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

        mip_width  = next_width;
        mip_height = next_height;
    }

    image_barrier(command_buffer,
                  image,
                  (uint32_t)(levels - 1),
                  1,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static bool pixels_upload(int         slot,
                          const void *pixels,
                          int         x,
                          int         y,
                          int         width,
                          int         height,
                          bool        build_mipmaps)
{
    struct texture_slot *entry = &textures.slots[slot];
    
    int size = graphic_pixel_data_size_get(width, height, entry->format);
    if (pixels == NULL || size <= 0)
        return false;

    struct graphic_buffer staging;
    if (!graphic_buffer_create(&staging,
                               (VkDeviceSize)size,
                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               true))
        return false;

    memcpy(staging.mapped, pixels, (size_t)size);

    /*
     * A render target holds the swapchain's byte order, so pixels
     * handed over as rgba have to be swapped on the way in, exactly
     * as reading one back swaps them on the way out.
     */
    if (entry->bgr_order &&
        entry->format == GRAPHIC_PIXEL_UNCOMPRESSED_R8G8B8A8) {
        unsigned char *bytes = (unsigned char *)staging.mapped;
        int            i;

        for (i = 0; i + 3 < size; i += 4) {
            unsigned char swap = bytes[i];

            bytes[i]     = bytes[i + 2];
            bytes[i + 2] = swap;
        }
    }

    VkCommandBuffer command_buffer = (VkCommandBuffer)graphic_backend_command_once_begin();
    if (command_buffer == VK_NULL_HANDLE) {
        graphic_buffer_destroy(&staging);
        return false;
    }

    /*
     * A partial update has to keep the rest of the image, which
     * UNDEFINED as the old layout would let the driver discard. A
     * whole image, first upload or not, has nothing worth keeping.
     * The mip levels are written by blits, not by the copy, hence
     * all transfer work as the stage that waits.
     */
    VkImageLayout old_layout = (x      == 0 &&
                                y      == 0 &&
                                width  == entry->width &&
                                height == entry->height) ?
                               VK_IMAGE_LAYOUT_UNDEFINED :
                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    image_barrier(command_buffer,
                  entry->image,
                  0,
                  (uint32_t)entry->mipmaps,
                  old_layout,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_PIPELINE_STAGE_2_NONE,
                  VK_ACCESS_2_NONE,
                  VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT);

    VkBufferImageCopy region = { 0 };
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageOffset.x               = x;
    region.imageOffset.y               = y;
    region.imageExtent.width           = (uint32_t)width;
    region.imageExtent.height          = (uint32_t)height;
    region.imageExtent.depth           = 1;

    vkCmdCopyBufferToImage(command_buffer,
                           staging.handle,
                           entry->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1,
                           &region);

    if (build_mipmaps && entry->mipmaps > 1) {
        mipmaps_generate(command_buffer,
                         entry->image,
                         entry->width,
                         entry->height,
                         entry->mipmaps);
    } else {
        image_barrier(command_buffer,
                      entry->image,
                      0,
                      (uint32_t)entry->mipmaps,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COPY_BIT,
                      VK_ACCESS_2_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    graphic_backend_command_once_end(command_buffer);
    graphic_buffer_destroy(&staging);

    return true;
}

/* ------------------------------------------------------------------ */
/* creation                                                           */
/* ------------------------------------------------------------------ */

static int mip_levels_get(int width, int height)
{
    int levels = 1;

    while (width > 1 || height > 1) {
        width  /= 2;
        height /= 2;
        if (width < 1)
            width = 1;
        if (height < 1)
            height = 1;
        levels++;
    }

    return levels;
}

static graphic_texture_t texture_create(graphic_image_t image,
                                        bool            want_mipmaps)
{
    graphic_texture_t texture = { 0, 0, 0, 0, 0 };
    int               levels  = 1;
    VkFormatFeatureFlags blit_features;
    bool can_blit;

    if (!textures.ready || !graphic_image_is_valid(image))
        return texture;

    int slot = slot_allocate();
    if (slot < 0) {
        fprintf(stderr, "[graphic] texture table is full\n");
        return texture;
    }

    /*
     * A copy, because the format may have to change: three channel
     * formats are optional in Vulkan and absent on many drivers, so
     * they are widened to four rather than gambling on support.
     */
    graphic_image_t source = graphic_image_copy(image);
    if (source.data == NULL)
        return texture;

    VkFormat vulkan_format = vulkan_format_get(source.format);

    if (!format_supported(vulkan_format, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
        graphic_image_format(&source, GRAPHIC_PIXEL_UNCOMPRESSED_R8G8B8A8);
        vulkan_format = VK_FORMAT_R8G8B8A8_UNORM;
    }

    /*
     * Mipmaps are produced by blitting, which the format has to
     * support filtering for. Where it does not, the texture simply
     * has one level instead of failing to load.
     */
    blit_features = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                    VK_FORMAT_FEATURE_BLIT_DST_BIT |
                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    can_blit = format_supported(vulkan_format, blit_features);

    if (want_mipmaps && can_blit)
        levels = mip_levels_get(source.width, source.height);

    struct texture_slot *entry = &textures.slots[slot];
    memset(entry, 0, sizeof(*entry));

    entry->width         = source.width;
    entry->height        = source.height;
    entry->mipmaps       = levels;
    entry->format        = source.format;
    entry->vulkan_format = vulkan_format;
    entry->filter        = GRAPHIC_TEXTURE_FILTER_BILINEAR;
    entry->wrap          = GRAPHIC_TEXTURE_WRAP_REPEAT;

    VkImageCreateInfo image_info = { 0 };
    image_info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image_info.imageType     = VK_IMAGE_TYPE_2D;
    image_info.format        = vulkan_format;
    image_info.extent.width  = (uint32_t)source.width;
    image_info.extent.height = (uint32_t)source.height;
    image_info.extent.depth  = 1;
    image_info.mipLevels     = (uint32_t)levels;
    image_info.arrayLayers   = 1;
    image_info.samples       = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling        = VK_IMAGE_TILING_OPTIMAL;
    /* TRANSFER_SRC as well, because generating mips reads it back */
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                       VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                       VK_IMAGE_USAGE_SAMPLED_BIT;
    image_info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (!graphic_gpu_image_raw_create(&image_info,
                                      &entry->image,
                                      &entry->allocation)) {
        graphic_image_free(source);
        return texture;
    }

    VkImageViewCreateInfo view_info = { 0 };
    view_info.sType                       = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_info.image                       = entry->image;
    view_info.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format                      = vulkan_format;
    view_info.components                  = components_get(source.format);
    view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_info.subresourceRange.levelCount = (uint32_t)levels;
    view_info.subresourceRange.layerCount = 1;

    if (vkCreateImageView(textures.device,
                          &view_info,
                          NULL,
                          &entry->view) != VK_SUCCESS) {
        graphic_gpu_image_raw_destroy(entry->image, entry->allocation);
        graphic_image_free(source);
        return texture;
    }

    VkDescriptorSetLayout layout = graphic_pipeline_descriptor_layout_get();

    VkDescriptorSetAllocateInfo allocate = { 0 };
    allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate.descriptorPool     = textures.descriptor_pool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts        = &layout;

    if (vkAllocateDescriptorSets(textures.device,
                                 &allocate,
                                 &entry->descriptor) != VK_SUCCESS) {
        vkDestroyImageView(textures.device, entry->view, NULL);
        graphic_gpu_image_raw_destroy(entry->image, entry->allocation);
        graphic_image_free(source);
        return texture;
    }

    entry->used = true;

    if (!pixels_upload(slot,
                       source.data,
                       0,
                       0,
                       source.width,
                       source.height,
                       levels > 1) || !descriptor_write(slot)) {
        entry->used = false;
        vkDestroyImageView(textures.device, entry->view, NULL);
        graphic_gpu_image_raw_destroy(entry->image, entry->allocation);
        graphic_image_free(source);
        return texture;
    }

    texture.id      = (unsigned int)slot;
    texture.width   = entry->width;
    texture.height  = entry->height;
    texture.mipmaps = entry->mipmaps;
    texture.format  = entry->format;

    graphic_image_free(source);

    return texture;
}

/* ------------------------------------------------------------------ */
/* lifetime of the module                                             */
/* ------------------------------------------------------------------ */

static void render_targets_release(void);

bool graphic_texture_system_init(void)
{
    memset(&textures, 0, sizeof(textures));

    textures.device         = (VkDevice)graphic_backend_device_get();
    textures.physical_device = (VkPhysicalDevice)graphic_backend_physical_device_get();

    if (textures.device == VK_NULL_HANDLE)
        return false;

    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(textures.physical_device, &properties);
    textures.max_anisotropy = properties.limits.maxSamplerAnisotropy;

    /* the device enables the feature exactly when it is supported */
    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures(textures.physical_device, &features);
    if (!features.samplerAnisotropy)
        textures.max_anisotropy = 1.0f;

    VkDescriptorPoolSize size = { 0 };
    size.type            = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    size.descriptorCount = MAX_TEXTURES;

    VkDescriptorPoolCreateInfo pool_info = { 0 };
    pool_info.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_info.maxSets       = MAX_TEXTURES;
    pool_info.poolSizeCount = 1;
    pool_info.pPoolSizes    = &size;
    pool_info.flags         = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;

    if (vkCreateDescriptorPool(textures.device,
                               &pool_info,
                               NULL,
                               &textures.descriptor_pool) != VK_SUCCESS)
        return false;

    textures.ready = true;

    /*
     * Slot 0 is built here by borrowing the normal path and then
     * moving the result down, so there is exactly one creation
     * routine rather than a special case for one pixel.
     */
    graphic_color_t   opaque_white = { 255, 255, 255, 255 };
    graphic_image_t   white        = graphic_image_generate_color(1, 1, opaque_white);
    graphic_texture_t texture      = texture_create(white, false);
    graphic_image_free(white);

    if (texture.id == 0)
        return false;

    textures.slots[0]               = textures.slots[texture.id];
    textures.slots[texture.id].used = false;

    return true;
}

void graphic_texture_system_shutdown(void)
{
    if (!textures.ready)
        return;

    vkDeviceWaitIdle(textures.device);
    render_targets_release();

    for (int i = 0; i < MAX_TEXTURES; i++) {
        struct texture_slot *entry = &textures.slots[i];

        if (i != 0 && !entry->used)
            continue;

        if (entry->view != VK_NULL_HANDLE)
            vkDestroyImageView(textures.device, entry->view, NULL);
        if (entry->image != VK_NULL_HANDLE)
            graphic_gpu_image_raw_destroy(entry->image, entry->allocation);

        entry->used = false;
    }

    for (int i = 0; i < SAMPLER_FILTER_COUNT; i++)
        for (int j = 0; j < SAMPLER_WRAP_COUNT; j++)
            if (textures.samplers[i][j] != VK_NULL_HANDLE)
                vkDestroySampler(textures.device,
                                 textures.samplers[i][j],
                                 NULL);

    vkDestroyDescriptorPool(textures.device, textures.descriptor_pool, NULL);

    textures.ready = false;
}

/* ------------------------------------------------------------------ */
/* public interface                                                   */
/* ------------------------------------------------------------------ */

graphic_texture_t graphic_texture_load_from_image(graphic_image_t image)
{
    return texture_create(image, true);
}

graphic_texture_t graphic_texture_load_from_image_ex(graphic_image_t image,
                                                     bool            generate_mipmaps)
{
    return texture_create(image, generate_mipmaps);
}

graphic_texture_t graphic_texture_load(const char *file_name)
{
    graphic_texture_t texture = { 0, 0, 0, 0, 0 };
    graphic_image_t   image   = graphic_image_load(file_name);

    if (!graphic_image_is_valid(image))
        return texture;

    texture = texture_create(image, true);
    graphic_image_free(image);

    return texture;
}

bool graphic_texture_is_valid(graphic_texture_t texture)
{
    if (texture.id >= MAX_TEXTURES)
        return false;

    return texture.id == 0 || textures.slots[texture.id].used;
}

void graphic_texture_free(graphic_texture_t texture)
{
    struct texture_slot *entry;

    /* freeing the default texture would break every later draw */
    if (!textures.ready || texture.id == 0 || texture.id >= MAX_TEXTURES)
        return;

    entry = &textures.slots[texture.id];
    if (!entry->used)
        return;

    /*
     * A texture may still be referenced by a frame in flight, and
     * there is no cheap way to know. Waiting is correct and costs
     * nothing outside a streaming workload.
     */
    vkDeviceWaitIdle(textures.device);

    vkFreeDescriptorSets(textures.device,
                         textures.descriptor_pool,
                         1,
                         &entry->descriptor);

    vkDestroyImageView(textures.device, entry->view, NULL);
    graphic_gpu_image_raw_destroy(entry->image, entry->allocation);

    memset(entry, 0, sizeof(*entry));
}

void graphic_texture_update(graphic_texture_t texture, const void *pixels)
{
    struct texture_slot *entry;

    if (!textures.ready || texture.id == 0 || texture.id >= MAX_TEXTURES)
        return;

    entry = &textures.slots[texture.id];
    if (!entry->used)
        return;

    vkDeviceWaitIdle(textures.device);
    pixels_upload((int)texture.id,
                  pixels,
                  0,
                  0,
                  entry->width,
                  entry->height,
                  entry->mipmaps > 1);
}

void graphic_texture_update_rec(graphic_texture_t texture,
                                rect_t            rectangle,
                                const void       *pixels)
{
    struct texture_slot *entry;
    int                  width  = (int)rectangle.width;
    int                  height = (int)rectangle.height;

    if (!textures.ready || texture.id == 0 || texture.id >= MAX_TEXTURES)
        return;

    entry = &textures.slots[texture.id];
    if (!entry->used || width <= 0 || height <= 0)
        return;

    /*
     * The pixels are laid out for exactly this rectangle, so it can
     * be neither clipped nor moved; one that leaves the texture is
     * refused, as a copy outside the image is invalid in Vulkan.
     */
    if (rectangle.x < 0.0f ||
        rectangle.y < 0.0f ||
        (int)rectangle.x + width > entry->width ||
        (int)rectangle.y + height > entry->height)
        return;

    /*
     * A partial update cannot regenerate the mip chain from one
     * region, so the lower levels are left stale. Call
     * graphic_texture_generate_mipmaps() afterwards if they matter.
     */
    vkDeviceWaitIdle(textures.device);
    pixels_upload((int)texture.id,
                  pixels,
                  (int)rectangle.x,
                  (int)rectangle.y,
                  width,
                  height,
                  false);
}

void graphic_texture_generate_mipmaps(graphic_texture_t *texture)
{
    struct texture_slot *entry;
    VkCommandBuffer      command_buffer;

    if (texture == NULL ||
        !textures.ready ||
        texture->id == 0 ||
        texture->id >= MAX_TEXTURES)
        return;

    entry = &textures.slots[texture->id];
    if (!entry->used || entry->mipmaps <= 1)
        return;

    vkDeviceWaitIdle(textures.device);

    command_buffer = (VkCommandBuffer)graphic_backend_command_once_begin();
    if (command_buffer == VK_NULL_HANDLE)
        return;

    /*
     * Every level, not only the first: the blits write the lower
     * levels, which are sitting in SHADER_READ_ONLY until now.
     */
    image_barrier(command_buffer,
                  entry->image,
                  0,
                  (uint32_t)entry->mipmaps,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                  VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT);

    mipmaps_generate(command_buffer,
                     entry->image,
                     entry->width,
                     entry->height,
                     entry->mipmaps);

    graphic_backend_command_once_end(command_buffer);

    texture->mipmaps = entry->mipmaps;
}

void graphic_texture_filter_set(graphic_texture_t texture, int filter)
{
    struct texture_slot *entry;

    if (!textures.ready || texture.id >= MAX_TEXTURES)
        return;

    entry = &textures.slots[texture.id];
    if (texture.id != 0 && !entry->used)
        return;

    /* the descriptor may be in use by a frame in flight */
    vkDeviceWaitIdle(textures.device);

    entry->filter = filter;
    descriptor_write((int)texture.id);
}

void graphic_texture_wrap_set(graphic_texture_t texture, int wrap)
{
    struct texture_slot *entry;

    if (!textures.ready || texture.id >= MAX_TEXTURES)
        return;

    entry = &textures.slots[texture.id];
    if (texture.id != 0 && !entry->used)
        return;

    vkDeviceWaitIdle(textures.device);

    entry->wrap = wrap;
    descriptor_write((int)texture.id);
}

/* ------------------------------------------------------------------ */
/* render targets                                                     */
/* ------------------------------------------------------------------ */

#define MAX_RENDER_TARGETS    16

struct render_target_slot {
    bool         used;
    unsigned int color_texture; /* a normal slot, so it can be drawn */

    /*
     * When the window is multisampled these pipelines are too, and
     * a pipeline's sample count is fixed, so a target has to match.
     * Drawing goes into this image and the pass resolves it into
     * the sampled texture above.
     */
    VkImage     multisampled_image;
    VkImageView multisampled_view;
    void       *multisampled_allocation;
    VkImage      depth_image;
    VkImageView  depth_view;
    void        *depth_allocation;
    VkFormat     depth_format;
    uint32_t     width;
    uint32_t     height;
    bool         ever_rendered; /* a block has been recorded into it */
};

static struct render_target_slot targets[MAX_RENDER_TARGETS];

static VkFormat depth_format_pick(void)
{
    static const VkFormat candidates[] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_X8_D24_UNORM_PACK32,
        VK_FORMAT_D16_UNORM,
    };
    const VkFormatFeatureFlags depth_feature =
            VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    size_t i;

    for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (format_supported(candidates[i], depth_feature))
            return candidates[i];
    }

    return VK_FORMAT_UNDEFINED;
}

/*
 * A target can be drawn before anything has been rendered into it, and
 * its descriptor promises SHADER_READ_ONLY from the start. So it starts
 * out cleared to transparent black and in that layout, the way a fresh
 * OpenGL framebuffer texture reads as zeros.
 */
static bool color_attachment_clear(VkImage image)
{
    VkClearColorValue       transparent = { { 0.0f, 0.0f, 0.0f, 0.0f } };
    VkImageSubresourceRange range       = { 0 };
    VkCommandBuffer         command_buffer;

    command_buffer = (VkCommandBuffer)graphic_backend_command_once_begin();
    if (command_buffer == VK_NULL_HANDLE)
        return false;

    image_barrier(command_buffer,
                  image,
                  0,
                  1,
                  VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_PIPELINE_STAGE_2_NONE,
                  VK_ACCESS_2_NONE,
                  VK_PIPELINE_STAGE_2_CLEAR_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT);

    range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    range.levelCount = 1;
    range.layerCount = 1;

    vkCmdClearColorImage(command_buffer,
                         image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         &transparent,
                         1,
                         &range);

    image_barrier(command_buffer,
                  image,
                  0,
                  1,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_PIPELINE_STAGE_2_CLEAR_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    graphic_backend_command_once_end(command_buffer);

    return true;
}

/*
 * The colour attachment is created through the ordinary texture path
 * so that it lands in the texture table with a descriptor set, which
 * is what lets a finished target be drawn like any other texture. It
 * only needs two extra usage bits, hence the flag.
 */
static int color_attachment_create(int width, int height)
{
    struct texture_slot        *entry;
    VkImageCreateInfo           image_info = { 0 };
    VkImageViewCreateInfo       view_info  = { 0 };
    VkDescriptorSetAllocateInfo allocate   = { 0 };
    VkDescriptorSetLayout       layout;
    int                         slot       = slot_allocate();

    if (slot < 0)
        return -1;

    entry = &textures.slots[slot];
    memset(entry, 0, sizeof(*entry));

    entry->width   = width;
    entry->height  = height;
    entry->mipmaps = 1;
    entry->format  = GRAPHIC_PIXEL_UNCOMPRESSED_R8G8B8A8;

    /*
     * The format has to be the one the pipelines were built with.
     * Dynamic rendering checks that the attachment matches
     * VkPipelineRenderingCreateInfo exactly, and the swapchain is
     * commonly BGRA while an image in memory here is RGBA. Taking
     * it from the pipeline rather than naming a format makes the
     * mismatch impossible rather than merely unlikely.
     */
    entry->vulkan_format = graphic_pipeline_color_format_get();
    entry->bgr_order = entry->vulkan_format == VK_FORMAT_B8G8R8A8_UNORM ||
                       entry->vulkan_format == VK_FORMAT_B8G8R8A8_SRGB;
    entry->filter = GRAPHIC_TEXTURE_FILTER_BILINEAR;
    entry->wrap   = GRAPHIC_TEXTURE_WRAP_CLAMP;

    image_info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image_info.imageType     = VK_IMAGE_TYPE_2D;
    image_info.format        = entry->vulkan_format;
    image_info.extent.width  = (uint32_t)width;
    image_info.extent.height = (uint32_t)height;
    image_info.extent.depth  = 1;
    image_info.mipLevels     = 1;
    image_info.arrayLayers   = 1;
    image_info.samples       = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling        = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                       VK_IMAGE_USAGE_SAMPLED_BIT |
                       VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                       VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    image_info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (!graphic_gpu_image_raw_create(&image_info,
                                      &entry->image,
                                      &entry->allocation))
        return -1;

    view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_info.image                       = entry->image;
    view_info.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format                      = entry->vulkan_format;
    view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_info.subresourceRange.levelCount = 1;
    view_info.subresourceRange.layerCount = 1;

    if (vkCreateImageView(textures.device,
                          &view_info,
                          NULL,
                          &entry->view) != VK_SUCCESS) {
        graphic_gpu_image_raw_destroy(entry->image, entry->allocation);
        return -1;
    }

    layout                      = graphic_pipeline_descriptor_layout_get();
    allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate.descriptorPool     = textures.descriptor_pool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts        = &layout;

    if (vkAllocateDescriptorSets(textures.device,
                                 &allocate,
                                 &entry->descriptor) != VK_SUCCESS) {
        vkDestroyImageView(textures.device, entry->view, NULL);
        graphic_gpu_image_raw_destroy(entry->image, entry->allocation);
        return -1;
    }

    entry->used = true;
    descriptor_write(slot);

    if (!color_attachment_clear(entry->image)) {
        graphic_texture_free((graphic_texture_t){
                (unsigned int)slot, width, height, 1,
                GRAPHIC_PIXEL_UNCOMPRESSED_R8G8B8A8 });
        return -1;
    }

    return slot;
}

graphic_render_texture_t graphic_render_texture_load(int width, int height)
{
    graphic_render_texture_t target = { 0,
                                        { 0, 0, 0, 0, 0 },
                                        { 0, 0, 0, 0, 0 } };
    struct render_target_slot *slot       = NULL;
    VkImageCreateInfo          depth_info = { 0 };
    VkImageViewCreateInfo      view_info  = { 0 };
    int                        color;
    int                        i;

    if (!textures.ready || width <= 0 || height <= 0)
        return target;

    for (i = 1; i < MAX_RENDER_TARGETS; i++) {
        if (!targets[i].used) {
            slot = &targets[i];
            break;
        }
    }

    if (slot == NULL) {
        fprintf(stderr, "[graphic] render target table is full\n");
        return target;
    }

    color = color_attachment_create(width, height);
    if (color < 0)
        return target;

    memset(slot, 0, sizeof(*slot));
    slot->color_texture = (unsigned int)color;
    slot->width         = (uint32_t)width;
    slot->height        = (uint32_t)height;
    if (graphic_pipeline_samples_get() != VK_SAMPLE_COUNT_1_BIT) {
        VkImageCreateInfo     color_info = { 0 };
        VkImageViewCreateInfo color_view = { 0 };

        color_info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        color_info.imageType     = VK_IMAGE_TYPE_2D;
        color_info.format        = graphic_pipeline_color_format_get();
        color_info.extent.width  = (uint32_t)width;
        color_info.extent.height = (uint32_t)height;
        color_info.extent.depth  = 1;
        color_info.mipLevels     = 1;
        color_info.arrayLayers   = 1;
        color_info.samples       = graphic_pipeline_samples_get();
        color_info.tiling        = VK_IMAGE_TILING_OPTIMAL;
        color_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                           VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
        color_info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        color_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (graphic_gpu_image_raw_create(&color_info,
                                         &slot->multisampled_image,
                                         &slot->multisampled_allocation)) {
            color_view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            color_view.image                       = slot->multisampled_image;
            color_view.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
            color_view.format = graphic_pipeline_color_format_get();
            color_view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            color_view.subresourceRange.levelCount = 1;
            color_view.subresourceRange.layerCount = 1;

            vkCreateImageView(textures.device,
                              &color_view,
                              NULL,
                              &slot->multisampled_view);
        }
    }

    /* same rule for depth: the pipeline named one format only */
    slot->depth_format = graphic_pipeline_depth_format_get();

    if (slot->depth_format == VK_FORMAT_UNDEFINED)
        slot->depth_format = depth_format_pick();

    if (slot->depth_format != VK_FORMAT_UNDEFINED) {
        depth_info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        depth_info.imageType     = VK_IMAGE_TYPE_2D;
        depth_info.format        = slot->depth_format;
        depth_info.extent.width  = (uint32_t)width;
        depth_info.extent.height = (uint32_t)height;
        depth_info.extent.depth  = 1;
        depth_info.mipLevels     = 1;
        depth_info.arrayLayers   = 1;
        depth_info.samples       = graphic_pipeline_samples_get();
        depth_info.tiling        = VK_IMAGE_TILING_OPTIMAL;
        depth_info.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        depth_info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
        depth_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (graphic_gpu_image_raw_create(&depth_info,
                                         &slot->depth_image,
                                         &slot->depth_allocation)) {
            view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view_info.image                       = slot->depth_image;
            view_info.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
            view_info.format                      = slot->depth_format;
            view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            view_info.subresourceRange.levelCount = 1;
            view_info.subresourceRange.layerCount = 1;

            vkCreateImageView(textures.device,
                              &view_info,
                              NULL,
                              &slot->depth_view);
        }
    }

    slot->used = true;

    target.id              = (unsigned int)(slot - targets);
    target.texture.id      = slot->color_texture;
    target.texture.width   = width;
    target.texture.height  = height;
    target.texture.mipmaps = 1;
    target.texture.format  = GRAPHIC_PIXEL_UNCOMPRESSED_R8G8B8A8;
    target.depth.width     = width;
    target.depth.height    = height;

    return target;
}

bool graphic_render_texture_is_valid(graphic_render_texture_t target)
{
    if (target.id == 0 || target.id >= MAX_RENDER_TARGETS)
        return false;

    return targets[target.id].used;
}

void graphic_render_texture_free(graphic_render_texture_t target)
{
    struct render_target_slot *slot;

    if (!graphic_render_texture_is_valid(target))
        return;

    slot = &targets[target.id];

    vkDeviceWaitIdle(textures.device);

    if (slot->multisampled_view != VK_NULL_HANDLE)
        vkDestroyImageView(textures.device, slot->multisampled_view, NULL);
    if (slot->multisampled_image != VK_NULL_HANDLE)
        graphic_gpu_image_raw_destroy(slot->multisampled_image,
                                      slot->multisampled_allocation);

    if (slot->depth_view != VK_NULL_HANDLE)
        vkDestroyImageView(textures.device, slot->depth_view, NULL);
    if (slot->depth_image != VK_NULL_HANDLE)
        graphic_gpu_image_raw_destroy(slot->depth_image,
                                      slot->depth_allocation);

    graphic_texture_free(target.texture);

    memset(slot, 0, sizeof(*slot));
}

/*
 * Targets the program did not free, at shutdown. Without this their
 * own images would outlive the device, and the table would hand a
 * window opened later slots that point into the one that is gone.
 */
static void render_targets_release(void)
{
    unsigned int i;

    for (i = 1; i < MAX_RENDER_TARGETS; i++) {
        graphic_render_texture_t target = { 0 };

        if (!targets[i].used)
            continue;

        target.id         = i;
        target.texture.id = targets[i].color_texture;
        graphic_render_texture_free(target);
    }
}

/* ------------------------------------------------------------------ */
/* what the backend asks of a target                                  */
/* ------------------------------------------------------------------ */

/*
 * The view drawing goes into. Multisampled when the pipelines are, in
 * which case the sampled texture is the resolve target instead.
 */
void *graphic_texture_target_color_view_get(unsigned int target_id)
{
    if (target_id == 0 ||
        target_id >= MAX_RENDER_TARGETS ||
        !targets[target_id].used)
        return NULL;

    if (targets[target_id].multisampled_view != VK_NULL_HANDLE)
        return (void *)targets[target_id].multisampled_view;

    return (void *)textures.slots[targets[target_id].color_texture].view;
}

/* NULL when there is nothing to resolve into */
void *graphic_texture_target_resolve_view_get(unsigned int target_id)
{
    if (target_id == 0 ||
        target_id >= MAX_RENDER_TARGETS ||
        !targets[target_id].used ||
        targets[target_id].multisampled_view == VK_NULL_HANDLE)
        return NULL;

    return (void *)textures.slots[targets[target_id].color_texture].view;
}

void *graphic_texture_target_depth_view_get(unsigned int target_id)
{
    if (target_id == 0 ||
        target_id >= MAX_RENDER_TARGETS ||
        !targets[target_id].used)
        return NULL;

    return (void *)targets[target_id].depth_view;
}

bool graphic_texture_target_size_get(unsigned int target_id,
                                     uint32_t    *width,
                                     uint32_t    *height)
{
    if (target_id == 0 ||
        target_id >= MAX_RENDER_TARGETS ||
        !targets[target_id].used)
        return false;

    *width  = targets[target_id].width;
    *height = targets[target_id].height;

    return true;
}

/*
 * Moves the colour attachment between the layout the shader samples in
 * and the one rendering writes in. preserve says the block loads what
 * the target already holds rather than clearing it, so its previous
 * contents must survive the transition.
 */
void graphic_texture_target_layout_prepare(void        *command_buffer_handle,
                                           unsigned int target_id,
                                           bool         for_rendering,
                                           bool         preserve)
{
    VkCommandBuffer command_buffer = (VkCommandBuffer)
        command_buffer_handle;
    const VkPipelineStageFlags2 output =
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    struct render_target_slot *slot;
    struct texture_slot       *color;
    VkAccessFlags2             color_access;
    VkAccessFlags2             depth_access;
    bool                       keep;

    if (target_id == 0 ||
        target_id >= MAX_RENDER_TARGETS ||
        !targets[target_id].used)
        return;

    slot  = &targets[target_id];
    color = &textures.slots[slot->color_texture];

    /*
     * Loading what the target holds reads the attachments as well as
     * writing them, and needs the layout they were left in. The
     * colour texture always has contents, cleared at creation; the
     * samples and depth only once a block has been rendered.
     */
    keep         = preserve && slot->ever_rendered;
    color_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    depth_access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    if (preserve)
        color_access |= VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
    if (keep)
        depth_access |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

    if (for_rendering) {
        image_barrier(command_buffer,
                      color->image,
                      0,
                      1,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                      output,
                      color_access);

        /*
         * A target's multisampled image is one image for all
         * frames, unlike the window's, so the previous frame may
         * still be writing it: the barrier waits for that. It
         * stays in COLOR_ATTACHMENT_OPTIMAL between blocks, and
         * UNDEFINED is used only when the block clears anyway.
         */
        if (slot->multisampled_image != VK_NULL_HANDLE)
            image_barrier(command_buffer,
                          slot->multisampled_image,
                          0,
                          1,
                          keep ?
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL :
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          output,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                          output,
                          keep ?
                          (VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                           VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT) :
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

        if (slot->depth_image != VK_NULL_HANDLE) {
            VkImageMemoryBarrier2 barrier    = { 0 };
            VkDependencyInfo      dependency = { 0 };

            /*
             * A target keeps one depth image whatever the
             * frame, unlike the window, so this block does
             * have to wait for the previous frame's depth
             * testing. Giving every target a depth image per
             * frame in flight would cost more memory than
             * the wait costs time.
             */
            barrier.sType        = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
            barrier.srcAccessMask =
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
            barrier.dstAccessMask = depth_access;
            barrier.oldLayout = keep ?
                                VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL :

                VK_IMAGE_LAYOUT_UNDEFINED;
            barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            barrier.srcQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
            barrier.image                       = slot->depth_image;
            barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            barrier.subresourceRange.levelCount = 1;
            barrier.subresourceRange.layerCount = 1;

            dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            dependency.imageMemoryBarrierCount = 1;
            dependency.pImageMemoryBarriers    = &barrier;

            vkCmdPipelineBarrier2(command_buffer, &dependency);
        }

        slot->ever_rendered = true;
    } else {
        image_barrier(command_buffer,
                      color->image,
                      0,
                      1,
                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
}

/* ------------------------------------------------------------------ */
/* reading back from the GPU                                          */
/* ------------------------------------------------------------------ */

/*
 * Turns pixels copied back from the GPU into a CPU image.
 *
 * The swapchain is usually BGRA while graphic_image_t is RGBA.
 * Swapping here beats teaching every image operation about a second
 * channel order.
 */
static graphic_image_t image_from_pixels(const void *pixels,
                                         uint32_t    width,
                                         uint32_t    height,
                                         int         format,
                                         bool        swizzle_bgr)
{
    graphic_image_t result = { NULL, 0, 0, 0, 0 };
    int size = graphic_pixel_data_size_get((int)width, (int)height, format);

    if (size <= 0)
        return result;

    result.data = malloc((size_t)size);
    if (result.data == NULL)
        return result;

    memcpy(result.data, pixels, (size_t)size);
    result.width   = (int)width;
    result.height  = (int)height;
    result.mipmaps = 1;
    result.format  = format;

    if (swizzle_bgr) {
        uint8_t *bytes = (uint8_t *)result.data;

        for (int i = 0; i < size; i += 4) {
            uint8_t swap = bytes[i];

            bytes[i]     = bytes[i + 2];
            bytes[i + 2] = swap;
        }
    }

    return result;
}

/*
 * Copies an image into a host visible buffer and rebuilds a CPU image
 * from it. This drains the queue, so it is a debugging and screenshot
 * tool, not something to do every frame.
 */
static graphic_image_t image_read_back(VkImage       image,
                                       VkImageLayout layout,
                                       uint32_t      width,
                                       uint32_t      height,
                                       int           format,
                                       bool          swizzle_bgr)
{
    graphic_image_t result = { NULL, 0, 0, 0, 0 };
    
    int size = graphic_pixel_data_size_get((int)width, (int)height, format);
    if (size <= 0 || image == VK_NULL_HANDLE)
        return result;

    struct graphic_buffer staging;
    if (!graphic_buffer_create(&staging,
                               (VkDeviceSize)size,
                               VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               true))
        return result;

    VkCommandBuffer command_buffer = (VkCommandBuffer)graphic_backend_command_once_begin();
    if (command_buffer == VK_NULL_HANDLE) {
        graphic_buffer_destroy(&staging);
        return result;
    }

    image_barrier(command_buffer,
                  image,
                  0,
                  1,
                  layout,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                  VK_ACCESS_2_MEMORY_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT);

    VkBufferImageCopy region = { 0 };
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent.width           = width;
    region.imageExtent.height          = height;
    region.imageExtent.depth           = 1;

    vkCmdCopyImageToBuffer(command_buffer,
                           image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           staging.handle,
                           1,
                           &region);

    /* put it back where it was, so the frame loop is undisturbed */
    image_barrier(command_buffer,
                  image,
                  0,
                  1,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  layout,
                  VK_PIPELINE_STAGE_2_COPY_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT,
                  VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                  VK_ACCESS_2_MEMORY_READ_BIT);

    /*
     * A fence only orders device accesses. The copy's writes still
     * have to be made visible to the host, which reads the buffer
     * once the fence is signalled.
     */
    VkMemoryBarrier2 host = { 0 };
    host.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    host.srcStageMask  = VK_PIPELINE_STAGE_2_COPY_BIT;
    host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    host.dstStageMask  = VK_PIPELINE_STAGE_2_HOST_BIT;
    host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;

    VkDependencyInfo dependency = { 0 };
    dependency.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers    = &host;

    vkCmdPipelineBarrier2(command_buffer, &dependency);

    graphic_backend_command_once_end(command_buffer);

    result = image_from_pixels(staging.mapped,
                               width,
                               height,
                               format,
                               swizzle_bgr);

    graphic_buffer_destroy(&staging);

    return result;
}

graphic_image_t graphic_image_load_from_texture(graphic_texture_t texture)
{
    graphic_image_t result = { NULL, 0, 0, 0, 0 };

    if (!textures.ready || texture.id >= MAX_TEXTURES)
        return result;

    struct texture_slot *entry = &textures.slots[texture.id];
    if (!entry->used && texture.id != 0)
        return result;

    if (entry->format != GRAPHIC_PIXEL_UNCOMPRESSED_R8G8B8A8) {
        fprintf(stderr, "[graphic] read back needs an rgba8 texture\n");
        return result;
    }

    vkDeviceWaitIdle(textures.device);

    /*
     * A render target is stored in the swapchain's byte order, so
     * reading one back needs the same swap the screen does.
     */
    return image_read_back(entry->image,
                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           (uint32_t)entry->width,
                           (uint32_t)entry->height,
                           entry->format,
                           entry->bgr_order);
}

/*
 * The frame is ended here rather than in graphic_drawing_end(): a
 * swapchain image cannot be read once it is presented, so the copy is
 * recorded into the frame itself, after its last draw and before its
 * present. graphic_drawing_end() then finds nothing left to submit,
 * and anything drawn in between is dropped.
 */
graphic_image_t graphic_image_load_from_screen(void)
{
    graphic_image_t       result = { NULL, 0, 0, 0, 0 };
    struct graphic_buffer staging;
    uint32_t              width  = 0;
    uint32_t              height = 0;
    bool                  bgr    = false;
    int                   size;

    if (!textures.ready)
        return result;

    if (!graphic_backend_screen_get(&width, &height, &bgr)) {
        fprintf(stderr,
                "[graphic] the screen can only be read inside a frame\n");
        return result;
    }

    size = graphic_pixel_data_size_get((int)width,
                                       (int)height,
                                       GRAPHIC_PIXEL_UNCOMPRESSED_R8G8B8A8);

    if (!graphic_buffer_create(&staging,
                               (VkDeviceSize)size,
                               VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               true))
        return result;

    graphic_backend_screen_copy_request(&staging);
    graphic_batch_frame_end();
    graphic_backend_frame_end();

    vkDeviceWaitIdle(textures.device);

    result = image_from_pixels(staging.mapped,
                               width,
                               height,
                               GRAPHIC_PIXEL_UNCOMPRESSED_R8G8B8A8,
                               bgr);

    graphic_buffer_destroy(&staging);

    return result;
}
