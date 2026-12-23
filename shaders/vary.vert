#version 450
layout(location=0) MODE out vec4 values[COUNT];
void main(){
  int i=gl_VertexIndex;
  vec2 p=vec2((i<<1)&2,i&2);
  float w=float(1<<i);
  gl_Position=vec4((p-1.0)*w,0,w);
  for(int j=0;j<COUNT;j++){
    vec4 a=vec4(1,2,3,4)+float(i*7+j*3);
    values[j]=mod(a*a,31.0)/32.0;
  }
}
