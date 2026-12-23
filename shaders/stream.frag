#version 450
layout(std430,binding=1) readonly volatile buffer Input {uint data[];};
layout(location=0) out vec4 color;
void main(){
  uint id=uint(gl_FragCoord.x)+256u*uint(gl_FragCoord.y);
  uint v=0u;
  for(uint i=0u;i<16u;i++) v+=data[id+65536u*i];
  color=unpackUnorm4x8(v);
}
