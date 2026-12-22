#version 450
#extension GL_GOOGLE_include_directive : require
#ifdef HEAVY_PS
#include "overlap.glsl"
layout(location=0) in vec2 uv;
#else
layout(location=0) in vec4 value;
#endif
layout(location=0) out vec4 color;
void main(){
#ifdef HEAVY_PS
  color = timedWork(0u, vec4(uv, 0.25, 0.75));
#else
  color = value;
#endif
}
