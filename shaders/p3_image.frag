#version 450
#ifdef FETCH
layout(binding=0) uniform sampler2D image;
#elif defined(SUBPASS)
layout(input_attachment_index=0,binding=0) uniform subpassInput image;
#endif
layout(location=0) out vec4 color;
void main(){
  uvec2 p=uvec2(gl_FragCoord.xy);
#ifdef FETCH
  color=texelFetch(image,ivec2(p),0).bgra;
#elif defined(SUBPASS)
  color=subpassLoad(image).bgra;
#else
  color=vec4(p.x,p.y,p.x^p.y,255u)/255.0;
#endif
}
