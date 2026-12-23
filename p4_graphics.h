// SPDX-License-Identifier: MIT
#pragma once
#include "p4_graphics_spv.h"

namespace p4 {
namespace graphicsCases {

constexpr uint32_t side=256, texSide=1024;

// Shared staging path for D32 initialization and 2D texture uploads. The
// workload starts at submit 1, with the requested image layout established.
static void upload(Image dst,VkImageAspectFlags aspect,uint32_t size,
                   const void* data,size_t bytes){
  bool depth=aspect==VK_IMAGE_ASPECT_DEPTH_BIT;
  auto staging=p2::staging(data,bytes);
  auto cb=beginCmd();
  constexpr auto transfer=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  p3::transition(cb,dst,aspect,VK_IMAGE_LAYOUT_UNDEFINED,transfer,
                 VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                 0,VK_ACCESS_TRANSFER_WRITE_BIT);
  VkBufferImageCopy copy{};
  copy.imageSubresource={aspect,0,0,1};
  copy.imageExtent={size,size,1};
  vkCmdCopyBufferToImage(cb,staging.buf,dst.img,transfer,1,&copy);
  p3::transition(cb,dst,aspect,transfer,depth?p3::stencilLayout:p3::readLayout,
                 VK_PIPELINE_STAGE_TRANSFER_BIT,
                 depth?VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT:
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                 VK_ACCESS_TRANSFER_WRITE_BIT,
                 depth?VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT:
                       VK_ACCESS_SHADER_READ_BIT);
  submitWait(cb);
  freeBuffer(staging);
}

static bool depth(Manifest& m){
  AttachmentOps ops;
  ops.loadDepth=true;
  Target target(side,side,p3::rgba,1,true,1,true,baseline::opt.verify,ops);
  const uint32_t tile=test.a;
  auto pass=[tile](uint32_t x,uint32_t y){
    return tile?((x/tile+y/tile)&1u)!=0:x<side/2;
  };
  std::vector<float> plane(side*side);
  for(uint32_t y=0;y<side;y++) for(uint32_t x=0;x<side;x++)
    plane[y*side+x]=pass(x,y)?0.75f:0.25f;
  upload(target.depthImg,VK_IMAGE_ASPECT_DEPTH_BIT,side,plane.data(),plane.size()*sizeof(float));
  p3::Resources resources;
  PipeCfg cfg;
  cfg.depthTest=cfg.depthReadOnly=true;
  auto pipe=resources.graphics(target.rp,module(kLayers),module(kLayer1),VK_NULL_HANDLE,cfg);
  auto cb=beginCmd();
  target.begin(cb);
  p3::bind(cb,pipe);
  float pc[]={1.f,1.f,1.f,1.f,0.5f};
  vkCmdPushConstants(cb,pipe.layout,p3::graphicsStages,0,sizeof(pc),pc);
  vkCmdDraw(cb,3,1,0,0);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  m.field("checker_px",tile); m.field("expected_pass_pixels",side*side/2);
  return !baseline::opt.verify || p3::checkImage(target,[&](uint32_t x,uint32_t y){
    return pass(x,y)?0xffffffffu:0u;
  });
}

static uint8_t channel(uint32_t strip,uint32_t layer,uint32_t component){
  constexpr uint32_t scales[]={71,119,47};
  return uint8_t((strip+1)*(component+3)*23+layer*scales[component]);
}

static bool layers(Manifest& m){
  Target target(side,side,p3::rgba,1,false,1,true,baseline::opt.verify);
  p3::Resources resources;
  PipeCfg cfg;
  cfg.blend=test.b!=0;
  auto pipe=resources.graphics(target.rp,module(kLayers),module(kLayer1),VK_NULL_HANDLE,cfg);
  auto cb=beginCmd();
  target.begin(cb);
  p3::bind(cb,pipe);
  // Keep command count and per-pixel layer order fixed across all bursts.
  for(unsigned base=0;base<16;base+=test.a) for(unsigned strip=0;strip<16;strip++){
    for(unsigned i=base;i<base+test.a;i++){
      VkRect2D rect{{0,int32_t(strip*16)},{side,16}};
      vkCmdSetScissor(cb,0,1,&rect);
      float pc[]={0.f,0.f,0.f,128.f/255.f,0.5f};
      for(unsigned k=0;k<3;k++) pc[k]=channel(strip,i,k)/255.f;
      vkCmdPushConstants(cb,pipe.layout,p3::graphicsStages,0,sizeof(pc),pc);
      vkCmdDraw(cb,3,1,0,0);
    }
  }
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  m.field("draws",256); m.field("layers_per_burst",test.a); m.field("blend",test.b);
  if(!baseline::opt.verify) return true;
  uint32_t expected[16][4]{};
  for(unsigned strip=0;strip<16;strip++){
    for(unsigned i=0;i<16;i++) for(unsigned k=0;k<3;k++){
      auto& dst=expected[strip][k];
      unsigned src=channel(strip,i,k);
      dst=cfg.blend?(src*128+dst*127+127)/255:src;
    }
    expected[strip][3]=128;
  }
  // A UNORM blend may round the two terms individually. Also expose an exact
  // checksum to compare different burst schedules on the same implementation.
  auto bytes=p1::readColor(target,0);
  uint32_t checksum=0;
  for(size_t i=0;i<bytes.size();i++){
    int ref=int(expected[i/(4*side*16)][i%4]);
    if(std::abs(int(bytes[i])-ref)>(cfg.blend && i%4!=3?2:0)) return false;
    checksum=checksum*31u+bytes[i];
  }
  m.field("image_checksum",checksum);
  return true;
}

static uint32_t hash(uint32_t i){
  uint32_t n=i*1664525u+1013904223u;
  return (n^(n>>16))*2654435761u;
}

static uint32_t texel(uint32_t x,uint32_t y){
  return hash(y*texSide+x)>>24;
}

static uint32_t quad(uint32_t x,uint32_t y){
  if(test.b){
    uint32_t n=hash(x+side*y);
    x=(n&65535u)%1023u;
    y=(n>>16)%1023u;
  }
  return 0xff000000u|(texel(x,y+1)+2*texel(x+1,y+1)+4*texel(x+1,y)+8*texel(x,y));
}

// All four encodings describe the same opaque source pattern of solid 4x4
// blocks. ETC2's table-0 modifier raises a zero channel to 2 on decode.
static std::vector<uint8_t> blocks(uint32_t format){
  uint32_t stride=format==0?64:format==3?16:8;
  std::vector<uint8_t> bytes(side*side*stride);
  for(uint32_t i=0;i<side*side;i++){
    uint32_t bits=hash(i)>>29;
    uint8_t rgb[]={uint8_t(bits&1?255:0),uint8_t(bits&2?255:0),uint8_t(bits&4?255:0)};
    auto dst=bytes.data()+i*stride;
    if(format==0){
      for(unsigned y=0;y<4;y++) for(unsigned x=0;x<4;x++){
        auto p=bytes.data()+4*((i/side*4+y)*texSide+i%side*4+x);
        memcpy(p,rgb,3); p[3]=255;
      }
    }else if(format==1){
      // BC1: all selectors zero, endpoint 0 is the exact RGB565 color.
      uint32_t endpoint=(bits&1?0xf800u:0u)|(bits&2?0x07e0u:0u)|(bits&4?31u:0u);
      dst[0]=uint8_t(endpoint); dst[1]=uint8_t(endpoint>>8);
    }else if(format==2){
      // ETC2 individual mode, identical four-bit bases in both subblocks,
      // table 0, selector 0 (+2) at every pixel.
      memcpy(dst,rgb,3);
    }else{
      // ASTC LDR void-extent block with all coordinates set to ones.
      dst[0]=0xfc; dst[1]=0xfd;
      memset(dst+2,0xff,14);
      for(unsigned k=0;k<3;k++) dst[8+2*k]=dst[9+2*k]=rgb[k];
    }
  }
  return bytes;
}

static uint32_t filtered(uint32_t x,uint32_t y){
  uint32_t value=0xff000000u;
  for(unsigned k=0;k<3;k++){
    auto decoded=[k](uint32_t u,uint32_t v){
      uint32_t block=std::min(u,texSide-1)/4+side*(std::min(v,texSide-1)/4);
      return ((hash(block)>>29)&(1u<<k))?255u:test.a==2?2u:0u;
    };
    uint32_t c=decoded(x,y);
    if(test.b) c=(9*c+3*decoded(x+1,y)+3*decoded(x,y+1)+decoded(x+1,y+1)+8)/16;
    value|=c<<(8*k);
  }
  return value;
}

static bool sampling(Manifest& m){
  constexpr VkFormat formats[]={p3::rgba,VK_FORMAT_BC1_RGB_UNORM_BLOCK,
      VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK,VK_FORMAT_ASTC_4x4_UNORM_BLOCK};
  const bool compressedTest=test.id==72;
  VkFormat format=compressedTest?formats[test.a]:VK_FORMAT_R32_SFLOAT;
  auto image=makeImage(texSide,texSide,format,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT);
  if(compressedTest){
    auto bytes=blocks(test.a);
    upload(image,VK_IMAGE_ASPECT_COLOR_BIT,texSide,bytes.data(),bytes.size());
    m.field("texture_bytes",bytes.size()); m.field("format",format); m.field("linear",test.b);
  }else{
    std::vector<float> data(texSide*texSide);
    for(uint32_t i=0;i<data.size();i++) data[i]=float(texel(i%texSide,i/texSide));
    upload(image,VK_IMAGE_ASPECT_COLOR_BIT,texSide,data.data(),data.size()*sizeof(float));
    m.field("gather",!test.a); m.field("random",test.b); m.field("samples_per_pixel",4);
  }
  m.field("texture_side",texSide);
  const uint32_t size=compressedTest?texSide:side;
  Target target(size,size,p3::rgba,1,false,1,true,baseline::opt.verify);
  VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  info.magFilter=info.minFilter=compressedTest && test.b?VK_FILTER_LINEAR:VK_FILTER_NEAREST;
  info.addressModeU=info.addressModeV=info.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  VkSampler sampler;
  VK_CHECK(vkCreateSampler(C.dev,&info,nullptr,&sampler));
  {
    constexpr auto type=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    p3::Sets sets({{0,type,1,p3::ps}});
    sets.image(type,image.view,p3::readLayout,sampler);
    p3::Resources resources;
    auto shader=compressedTest?module(kP4Blocks):test.a?module(kP4Fetch):module(kP4Gather);
    auto pipe=resources.graphics(target.rp,module(kQuadVert),shader,sets.layout);
    auto cb=beginCmd();
    target.begin(cb);
    p3::bind(cb,pipe,sets.sets[0]);
    if(!compressedTest) vkCmdPushConstants(cb,pipe.layout,p3::graphicsStages,0,4,&test.b);
    vkCmdDraw(cb,3,1,0,0);
    vkCmdEndRenderPass(cb);
    submitWait(cb);
  }
  vkDestroySampler(C.dev,sampler,nullptr);
  freeImage(image);
  return !baseline::opt.verify || p3::checkImage(target,compressedTest?filtered:quad,compressedTest && test.b?1:0);
}
} // namespace graphicsCases

static bool graphics(Manifest& m){
  uint32_t size=test.id==72?graphicsCases::texSide:graphicsCases::side;
  m.field("width",size); m.field("height",size);
  m.field("workload_submit",test.id==70?0:1); m.field("workload_submits",1);
  if(test.id==69) return graphicsCases::depth(m);
  if(test.id==70) return graphicsCases::layers(m);
  return graphicsCases::sampling(m);
}
} // namespace p4
