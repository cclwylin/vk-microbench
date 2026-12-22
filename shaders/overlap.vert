#version 450
#extension GL_GOOGLE_include_directive : require
#define LOG_BINDING 0
#include "overlap.glsl"
layout(location=0) out vec4 value;
void main(){
  // 64 x 64 cells, each covering 4 x 4 pixels with two triangles.
  const vec2 corners[6] = vec2[6](vec2(0,0),vec2(1,0),vec2(0,1),
                                 vec2(0,1),vec2(1,0),vec2(1,1));
  int cell = gl_VertexIndex / 6;
  vec2 p = vec2(cell % 64, cell / 64) + corners[gl_VertexIndex % 6];
  gl_Position = vec4(p / 32.0 - 1.0, 0.0, 1.0);
  value = timedWork(uint(gl_VertexIndex), vec4(p, 0.25, 0.75));
}
