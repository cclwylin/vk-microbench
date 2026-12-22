#version 450
layout(location=0) in vec2 pos;
#if ATTR >= 2
layout(location=1) in vec2 a;
#endif
#if ATTR >= 4
layout(location=2) in vec2 b;
layout(location=3) in vec2 c;
#endif
layout(location=0) out vec4 value;
void main(){
  gl_Position=vec4(pos,0.0,1.0);
  vec2 v=vec2(0.125);
#if ATTR >= 2
  v+=a;
#endif
#if ATTR >= 4
  v+=b+c;
#endif
  value=vec4(v,0.5,1.0);
}
