#version 450
#extension GL_GOOGLE_include_directive : require
#include "schedule.glsl"

// The VS consumes binding 1. The PS input comes from a separate dispatch.
layout(std430,binding=2) readonly buffer Input { uint source[]; };
layout(location=0) flat in uint value;
layout(location=0) out vec4 color;

void main(){
  uvec2 p=uvec2(gl_FragCoord.xy);
  uint id=p.x+256u*p.y;
  color=unpackUnorm4x8(chain(value^id^source[id],pc.ps));
}
