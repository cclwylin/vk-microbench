#version 450
layout(push_constant) uniform Params { uint leg, spread, pattern; } pc;
void main(){
  if(pc.leg==0u){
    vec2 p=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2);
    gl_Position=vec4(p*2.0-1.0,0,1);
    return;
  }
  uint id=uint(gl_VertexIndex)/3u;
  // 4x4 anchors at multiples of 128. Cluster all primitives at anchor zero.
  vec2 anchor=pc.spread==1u?vec2(id%4u,id/4u)*128.0:vec2(0);
  vec2 p=vec2(gl_VertexIndex%3==1,gl_VertexIndex%3==2)*float(pc.leg);
  // Put the diagonal between pixel centers, including the final column.
  gl_Position=vec4((anchor+p+0.25)/256.0-1.0,0,1);
}
