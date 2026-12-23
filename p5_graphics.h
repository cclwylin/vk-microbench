// SPDX-License-Identifier: MIT
#pragma once
#include "p5_graphics_spv.h"

namespace p5 {
namespace graphicsCases {
constexpr uint32_t side=256;

static bool attributes(Manifest& m){
  const uint32_t stride=test.a,components=stride/4;
  const bool perVertex=test.b;
  const uint32_t vertices=perVertex?1536:6,instances=perVertex?1:256;
  Words data;
  for(uint32_t cell=0;cell<256;cell++){
    for(unsigned copy=0;copy<(perVertex?6u:1u);copy++)
      for(unsigned word=0;word<components;word++)
        data.push_back(p2::Batch::source(cell*components+word));
  }
  p3::Resources resources;
  auto buffer=resources.upload(data,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
  VkVertexInputBindingDescription binding{0,stride,
      perVertex?VK_VERTEX_INPUT_RATE_VERTEX:VK_VERTEX_INPUT_RATE_INSTANCE};
  VkVertexInputAttributeDescription attributes[4]{};
  for(uint32_t i=0;i<stride/16;i++) attributes[i]={i,0,VK_FORMAT_R32G32B32A32_UINT,16*i};
  VkPipelineVertexInputStateCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  layout.pVertexBindingDescriptions=&binding; layout.vertexBindingDescriptionCount=1;
  layout.pVertexAttributeDescriptions=attributes; layout.vertexAttributeDescriptionCount=stride/16;
  Target target(side,side,p3::rgba,1,false,1,true,baseline::opt.verify);
  auto shader=perVertex?(stride==16?module(kP5Vertex16):module(kP5Vertex64)):
                        (stride==16?module(kP5Instance16):module(kP5Instance64));
  PipeCfg cfg;
  cfg.vertexLayout=&layout;
  auto pipe=resources.graphics(target.rp,shader,module(kP5Flat),VK_NULL_HANDLE,cfg);
  auto cb=beginCmd();
  target.begin(cb);
  p3::bind(cb,pipe);
  VkDeviceSize offset=0;
  vkCmdBindVertexBuffers(cb,0,1,&buffer.buf,&offset);
  vkCmdDraw(cb,vertices,instances,0,0);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  m.field("attribute_bytes",stride); m.field("vertex_rate",perVertex);
  m.field("vertices_per_instance",vertices); m.field("instances",instances);
  m.field("input_bytes",data.size()*4);
  return !baseline::opt.verify || p3::checkImage(target,[&](uint32_t x,uint32_t y){
    uint32_t cell=(y/16)*16+x/16,sum=0;
    for(uint32_t k=0;k<components;k++) sum=33*sum+p2::Batch::source(cell*components+k);
    return sum;
  });
}

// Initialize the background (86) or texture (88) in a separate submission.
static void upload(Image image,const Words& data,uint32_t size,uint32_t layers,bool background){
  auto staging=p2::staging(data.data(),4*data.size());
  auto cb=beginCmd();
  constexpr auto transfer=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  p3::transition(cb,image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_UNDEFINED,transfer,
                 VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                 0,VK_ACCESS_TRANSFER_WRITE_BIT,layers);
  VkBufferImageCopy copy{};
  copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,layers};
  copy.imageExtent={size,size,1};
  vkCmdCopyBufferToImage(cb,staging.buf,image.img,transfer,1,&copy);
  // Verification also reads pixels outside the render area, untouched by the draw.
  auto dst=background?VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT:
                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  auto access=background?VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|
                         VK_ACCESS_TRANSFER_READ_BIT:VK_ACCESS_SHADER_READ_BIT;
  p3::transition(cb,image,VK_IMAGE_ASPECT_COLOR_BIT,transfer,background?p3::colorLayout:p3::readLayout,
                 VK_PIPELINE_STAGE_TRANSFER_BIT,dst,VK_ACCESS_TRANSFER_WRITE_BIT,access,layers);
  submitWait(cb);
  freeBuffer(staging);
}

static bool redraw(Manifest& m){
  AttachmentOps ops;
  ops.load=true;
  Target target(side,side,p3::rgba,1,false,1,false,baseline::opt.verify,ops,VK_IMAGE_USAGE_TRANSFER_DST_BIT);
  Words data(side*side);
  for(uint32_t i=0;i<data.size();i++) data[i]=p3::pattern(i%side,i/side);
  upload(target.color[0],data,side,1,true);
  VkExtent2D granularity{};
  vkGetRenderAreaGranularity(C.dev,target.rp,&granularity);
  p3::Resources resources;
  auto pipe=resources.graphics(target.rp,module(kQuadVert),module(kConstFrag));
  VkRect2D region{{int32_t(test.a),int32_t(test.a)},{128,128}};
  auto cb=beginCmd();
  target.begin(cb,VK_NULL_HANDLE,test.b?&region:nullptr);
  vkCmdSetScissor(cb,0,1,&region);
  float white[]={1,1,1,1};
  vkCmdPushConstants(cb,pipe.layout,p3::graphicsStages,0,sizeof(white),white);
  p3::triangle(cb,pipe);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  m.field("offset_px",test.a); m.field("tight_area",test.b);
  m.field("render_width",test.b?128:side); m.field("render_height",test.b?128:side);
  m.field("granularity_x",granularity.width); m.field("granularity_y",granularity.height);
  m.field("changed_pixels",128*128);
  return !baseline::opt.verify || p3::checkImage(target,[](uint32_t x,uint32_t y){
    bool inside=x>=test.a && y>=test.a && x<test.a+128 && y<test.a+128;
    return inside?0xffffffffu:p3::pattern(x,y);
  });
}

// Topic 87 uses this draw only for verification, topic 88 for the workload.
static void fetch(Target& target,Image image,VkShaderModule shader,bool inspect){
  VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  si.magFilter=si.minFilter=VK_FILTER_NEAREST;
  VkSampler sampler{};
  VK_CHECK(vkCreateSampler(C.dev,&si,nullptr,&sampler));
  constexpr auto type=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  p3::Sets sets({{0,type,1,p3::ps}});
  sets.image(type,image.view,p3::readLayout,sampler);
  p3::Resources resources;
  auto pipe=resources.graphics(target.rp,module(kQuadVert),shader,sets.layout);
  auto cb=beginCmd();
  if(inspect) p3::transition(cb,image,VK_IMAGE_ASPECT_COLOR_BIT,p3::colorLayout,p3::readLayout,
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
  target.begin(cb);
  if(!inspect) vkCmdPushConstants(cb,pipe.layout,p3::graphicsStages,0,4,&test.a);
  p3::triangle(cb,pipe,sets.sets[0]);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  vkDestroySampler(C.dev,sampler,nullptr);
}

static bool coverage(Manifest& m){
  AttachmentOps ops;
  ops.noResolve=true;
  Target target(side,side,p3::rgba,4,false,1,true,false,ops,VK_IMAGE_USAGE_SAMPLED_BIT);
  VkSampleMask mask=test.b?15:test.a;
  PipeCfg cfg;
  cfg.samples=target.samples;
  cfg.sampleMask=&mask;
  p3::Resources resources;
  auto pipe=resources.graphics(target.rp,module(kQuadVert),test.b?module(kP5Mask):module(kConstFrag),
                               VK_NULL_HANDLE,cfg);
  auto cb=beginCmd();
  target.begin(cb);
  struct {float color[4]; uint32_t mask;} pc{{1,1,1,1},test.a};
  vkCmdPushConstants(cb,pipe.layout,p3::graphicsStages,0,sizeof(pc),&pc);
  p3::triangle(cb,pipe);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  uint32_t active=0,reference=0;
  for(unsigned i=0;i<4;i++) if(test.a&(1u<<i)){
    active++;
    reference|=255u<<(i*8);
  }
  m.field("sample_mask",test.a); m.field("shader_mask",test.b);
  m.field("samples",4); m.field("written_samples",side*side*active);
  if(!baseline::opt.verify) return true;
  // Keep all four samples. Resolving would lose which sample bits were set.
  Target output(side,side,p3::rgba,1,false,1,true,true);
  fetch(output,target.color[0],module(kP5Inspect),true);
  return p3::checkImage(output,[reference](uint32_t,uint32_t){return reference;});
}

static uint32_t texel(uint32_t layer,uint32_t i){
  return (layer*4096+i)*2654435761u+1013904223u;
}

static bool texture(Manifest& m){
  const bool atlas=test.b;
  const uint32_t size=atlas?side:64,layers=atlas?1:16;
  auto image=makeImage(size,size,VK_FORMAT_R32_UINT,
      VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_SAMPLE_COUNT_1_BIT,
      VK_IMAGE_ASPECT_COLOR_BIT,1,layers);
  Words data(side*side);
  for(uint32_t layer=0;layer<16;layer++) for(uint32_t i=0;i<4096;i++){
    uint32_t x=(layer%4)*64+i%64,y=(layer/4)*64+i/64;
    data[atlas?y*side+x:layer*4096+i]=texel(layer,i);
  }
  upload(image,data,size,layers,false);
  Target target(side,side,p3::rgba,1,false,1,true,baseline::opt.verify);
  fetch(target,image,atlas?module(kP5Atlas):module(kP5Array),false);
  freeImage(image);
  m.field("atlas",atlas); m.field("order",test.a);
  m.field("texture_layers",layers); m.field("texture_side",size); m.field("texel_fetches",side*side);
  return !baseline::opt.verify || p3::checkImage(target,[](uint32_t x,uint32_t y){
    if(test.a==1) return texel(y%16,side*(y/16)+x);
    if(test.a==2) return texel(x%16,16*y+x/16);
    return texel((y/64)*4+x/64,(y%64)*64+x%64);
  });
}
} // namespace graphicsCases

static bool graphics(Manifest& m){
  m.field("width",graphicsCases::side); m.field("height",graphicsCases::side);
  m.field("draws",1); m.field("workload_submit",test.id==87?0:1); m.field("workload_submits",1);
  if(test.id==85) return graphicsCases::attributes(m);
  if(test.id==86) return graphicsCases::redraw(m);
  if(test.id==87) return graphicsCases::coverage(m);
  return graphicsCases::texture(m);
}
} // namespace p5
