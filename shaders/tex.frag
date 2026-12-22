#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
layout(set=0,binding=0) uniform sampler2D tex;
layout(push_constant) uniform PC { int samples; float step; } pc;
void main(){
  vec4 acc = vec4(0.0);
  vec2 p = uv;
  for(int i=0;i<pc.samples;i++){
    acc += textureLod(tex, p, 0.0);
    p += vec2(pc.step, pc.step*0.5);
  }
  color = acc / float(pc.samples);
}
