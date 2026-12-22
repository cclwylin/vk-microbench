#version 450
layout(push_constant) uniform Params { uint leg, spread, pattern; } pc;
layout(location=0) out vec4 color;
void main(){
  uvec2 p=uvec2(gl_FragCoord.xy);
  uint v=0xff4080c0u;
  if(pc.pattern==1u) v=0xff400000u|(p.y<<8)|p.x;
  if(pc.pattern==2u){
    uint a=p.x+p.y*256u;
    a=(a^(a>>7))*2654435761u;
    v=0xff000000u|(((a^(a>>16))*2246822519u)&0xffffffu);
  }
  color=unpackUnorm4x8(v);
}
