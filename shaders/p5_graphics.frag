#version 450
layout(location=0) out vec4 color;
#ifdef FLAT
layout(location=0) flat in uint checksum;
void main(){
  color=unpackUnorm4x8(checksum);
}
#elif defined(MASK)
layout(push_constant) uniform Params { vec4 c; int mask; } pc;
void main(){
  gl_SampleMask[0]=pc.mask;
  color=pc.c;
}
#elif defined(INSPECT)
// Verification pass only. A channel of 0.5 flags an unexpected sample value.
layout(binding=0) uniform sampler2DMS samples;
void main(){
  for(int i=0;i<4;i++){
    vec4 v=texelFetch(samples,ivec2(gl_FragCoord.xy),i);
    color[i]=v==vec4(1.0)?1.0:v==vec4(0.0)?0.0:0.5;
  }
}
#else
#ifdef ATLAS
layout(binding=0) uniform usampler2D dataTex;
#else
layout(binding=0) uniform usampler2DArray dataTex;
#endif
layout(push_constant) uniform Params { int order; } pc;
void main(){
  ivec2 p=ivec2(gl_FragCoord.xy);
  int layer=(p.y/64)*4+p.x/64;
  ivec2 uv=p%64;
  if(pc.order!=0){
    bool row=pc.order==1;
    layer=(row?p.y:p.x)%16;
    int i=row?256*(p.y/16)+p.x:16*p.y+p.x/16;
    uv=ivec2(i%64,i/64);
  }
#ifdef ATLAS
  uint value=texelFetch(dataTex,64*ivec2(layer%4,layer/4)+uv,0).r;
#else
  uint value=texelFetch(dataTex,ivec3(uv,layer),0).r;
#endif
  color=unpackUnorm4x8(value);
}
#endif
