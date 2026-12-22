#version 450
layout(push_constant) uniform PC { vec4 color; float z; } pc;
layout(location=0) out vec4 color;
#if MRT >= 2
layout(location=1) out vec4 second;
#endif
#if MRT >= 4
layout(location=2) out vec4 third;
layout(location=3) out vec4 fourth;
#endif
void main(){
#ifdef KILL
  if(pc.z<0.5 && ((int(gl_FragCoord.x)^int(gl_FragCoord.y))&1)==0) discard;
#endif
#ifdef DEPTH
  gl_FragDepth=pc.z;
#endif
  color=pc.color;
#if MRT >= 2
  second=pc.color*vec4(0.75,1,1,1);
#endif
#if MRT >= 4
  third=pc.color*vec4(0.5,1,1,1);
  fourth=pc.color*vec4(0.25,1,1,1);
#endif
}
