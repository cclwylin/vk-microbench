#version 450
layout(binding=0) uniform sampler2D tex;
layout(location=0) out vec4 color;
#ifdef BLOCKS
void main(){
  // One identical, quarter-texel offset in both filter modes. Linear samples
  // on the final row / column of each 4x4 block cross a block boundary.
  color=textureLod(tex,(gl_FragCoord.xy+0.25)/1024.0,0.0);
}
#else
layout(push_constant) uniform Params { uint scattered; } pc;
void main(){
  ivec2 p=ivec2(gl_FragCoord.xy);
  if(pc.scattered!=0u){
    uint n=uint(p.x+256*p.y)*1664525u+1013904223u;
    n=(n^(n>>16))*2654435761u;
    p=ivec2(uvec2(n&65535u,n>>16)%1023u);
  }
#ifdef GATHER
  vec4 v=textureGather(tex,(vec2(p)+1.0)/1024.0,0);
#else
  // Match the specified gather component order at the center of the quad.
  vec4 v=vec4(texelFetch(tex,p+ivec2(0,1),0).r,
              texelFetch(tex,p+ivec2(1,1),0).r,
              texelFetch(tex,p+ivec2(1,0),0).r,
              texelFetch(tex,p,0).r);
#endif
  uint sum=uint(dot(v,vec4(1.0,2.0,4.0,8.0)));
  color=unpackUnorm4x8(0xff000000u|sum);
}
#endif
