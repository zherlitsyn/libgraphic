#version 450

/*
 * There is only one fragment shader. Untextured geometry samples the
 * built in white 1x1 texture, so the multiply below leaves the vertex
 * colour untouched and no second pipeline is needed.
 */
layout(set = 0, binding = 0) uniform sampler2D texture0;

layout(location = 0) in vec4 in_color;
layout(location = 1) in vec2 in_texcoord;

layout(location = 0) out vec4 out_color;

void main()
{
    out_color = in_color * texture(texture0, in_texcoord);
}