#version 450
#extension GL_GOOGLE_include_directive : require
#define LOG_BINDING 1
#include "overlap.glsl"
layout(location=0) in vec4 value;
layout(location=0) out vec4 color;
void main(){
  uvec2 p = uvec2(gl_FragCoord.xy);
  // Stagger the sampled columns across rows to cover the full target.
  color = timedWork(p.x + 13u * p.y, value);
}
