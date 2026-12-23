#version 450
layout(push_constant) uniform Strip {uint firstRow;} pc;
layout(location=0) out vec4 color;
void main(){
  uvec2 p=uvec2(gl_FragCoord.xy)+uvec2(0,pc.firstRow);
  color=vec4(p.x,p.y,p.x^p.y,255u)/255.0;
}
