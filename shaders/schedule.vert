#version 450
#extension GL_GOOGLE_include_directive : require
#include "schedule.glsl"
#ifdef CONSUME
layout(std430,binding=1) readonly buffer Input {uint source[];};
#endif
layout(location=0) flat out uint value;
void main(){
  const vec2 corners[6]=vec2[6](vec2(0,0),vec2(1,0),vec2(0,1),
                               vec2(0,1),vec2(1,0),vec2(1,1));
  uint cell=uint(gl_VertexIndex)/6u;
  vec2 p=vec2(cell%64u,cell/64u)+corners[gl_VertexIndex%6];
  gl_Position=vec4(p/32.0-1.0,0,1);
  uint seed=cell+pc.frame;
#ifdef CONSUME
  seed^=source[cell];
#endif
  value=chain(seed,pc.vs);
}
