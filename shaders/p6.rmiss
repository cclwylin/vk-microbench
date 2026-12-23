#version 460
#extension GL_EXT_ray_tracing : require
layout(location = 0) rayPayloadInEXT uvec4 payload;
void main() { payload = uvec4(0u, 0xffffffffu, 0xffffffffu, 0u); }
