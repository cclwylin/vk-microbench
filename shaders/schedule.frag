#version 450
#extension GL_GOOGLE_include_directive : require
#include "schedule.glsl"
#if defined(CONSUME) || defined(STATE)
layout(std430,binding=1) readonly buffer Input {uint source[];};
#endif
#ifdef SAMPLE
layout(binding=3) uniform sampler2D tex;
#endif
layout(location=0) flat in uint value;
layout(location=0) out vec4 color;
void main(){
  uvec2 p=uvec2(gl_FragCoord.xy);
  uint id=p.x+256u*p.y;
  uint v=value^id;
#ifdef CONSUME
  v^=source[id];
#endif
#ifdef STATE
  v+=source[0]+pc.bias;
#ifdef ALTERNATE
  v++;
#endif
#endif
#ifdef SAMPLE
  for(uint i=0u;i<16u;i++){
    vec2 uv=(vec2(p+uvec2(i,0))+0.5)/256.0;
    v+=uint(textureLod(tex,uv,0.0).r*255.0+0.5);
  }
#else
  v=chain(v,pc.ps);
#endif
  color=unpackUnorm4x8(v);
}
