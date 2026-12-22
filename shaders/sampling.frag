#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
layout(set=0,binding=0) uniform sampler2D tex;
layout(push_constant) uniform PC { int samples; float step; int pattern; float lod; } pc;
void main(){
  vec4 acc=vec4(0);
  vec2 p=uv;
  if(pc.pattern==1 || pc.pattern==4) p+=vec2(pc.step*0.25);
  uint seed=uint(gl_FragCoord.x)+256u*uint(gl_FragCoord.y)+1u;
  for(int i=0;i<pc.samples;i++){
    vec4 t=textureLod(tex,p,pc.lod);
    acc+=t;
    if(pc.pattern==1) p=(floor(t.rg*255.0+0.5)*4.0+0.5)*pc.step;
    else if(pc.pattern==2) p+=vec2(0,pc.step);
    else if(pc.pattern==3){
      seed=seed*1664525u+1013904223u;
      p=vec2(seed&65535u,seed>>16u)/65536.0;
    }else p+=vec2(pc.step,0);
  }
  color=acc/float(pc.samples);
}
