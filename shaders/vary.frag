#version 450
layout(location=0) MODE in vec4 values[COUNT];
layout(location=0) out vec4 color;
void main(){
  vec4 v=vec4(0);
  for(int i=0;i<COUNT;i++) v+=values[i];
  color=v/float(COUNT);
}
