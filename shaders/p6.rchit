#version 460
#extension GL_EXT_ray_tracing : require
layout(location = 0) rayPayloadInEXT uvec4 payload;
void main() {
  payload = uvec4(1u, uint(gl_PrimitiveID), uint(gl_InstanceID),
                  floatBitsToUint(gl_HitTEXT));
}
