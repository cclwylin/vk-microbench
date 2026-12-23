#version 450
layout(location=0) in uvec4 payload[ATTRS];
layout(location=0) flat out uint checksum;
void main(){
  const vec2 corners[6]=vec2[](vec2(0,0),vec2(1,0),vec2(0,1),
                               vec2(0,1),vec2(1,0),vec2(1,1));
#ifdef VERTEX
  int cell=gl_VertexIndex/6;
#else
  int cell=gl_InstanceIndex;
#endif
  vec2 p=vec2(cell%16,cell/16)+corners[gl_VertexIndex%6];
  gl_Position=vec4(p/8.0-1.0,0.0,1.0);
  uint sum=0u;
  for(int i=0;i<ATTRS;i++){
    uvec4 v=payload[i];
    sum=sum*33u+v.x;
    sum=sum*33u+v.y;
    sum=sum*33u+v.z;
    sum=sum*33u+v.w;
  }
  checksum=sum;
}
