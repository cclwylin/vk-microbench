// SPDX-License-Identifier: MIT
#pragma once

namespace p2 {
static uint32_t pixel(uint32_t pattern,uint32_t x,uint32_t y){
  if(pattern==0) return 0xff4080c0u;
  if(pattern==1) return 0xff400000u|(y<<8)|x;
  uint32_t a=x+y*256;
  a=(a^(a>>7))*2654435761u;
  return 0xff000000u|(((a^(a>>16))*2246822519u)&0xffffffu);
}

static bool matches(const uint8_t* bytes,uint32_t value){
  for(unsigned i=0;i<4;i++) if(bytes[i]!=uint8_t(value>>(8*i))) return false;
  return true;
}

static void attachmentReady(VkCommandBuffer cb){
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  barrier.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  barrier.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,1,&barrier,0,nullptr,0,nullptr);
}

static bool tiles(Manifest& m){
  const auto& t=test;
  uint32_t side=t.id==38?512:256;
  // The last pass may discard the multisampled image. Always store the resolve.
  Target target(side,side,VK_FORMAT_R8G8B8A8_UNORM,t.samples,false,1,true,baseline::opt.verify,
                {t.load || t.split,t.discard,t.transient});
  PipeCfg cfg;
  cfg.vs=module(kTileVS);
  cfg.fs=module(kTilePS);
  cfg.samples=sampleCount(t.samples);
  cfg.pushStages=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT;
  cfg.pushBytes=12;
  Pipeline pipe=makePipeline(target.rp,cfg);
  auto draw=[&](VkCommandBuffer cb,uint32_t pattern,uint32_t x,uint32_t width){
    uint32_t pc[]={t.leg,t.spread,pattern};
    VkRect2D scissor{{int32_t(x),0},{width,side}};
    vkCmdSetScissor(cb,0,1,&scissor);
    vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pipe.pipe);
    vkCmdPushConstants(cb,pipe.layout,cfg.pushStages,0,sizeof(pc),pc);
    vkCmdDraw(cb,t.id==38?48:3,1,0,0);
  };
  if(t.load){
    // Initialize all samples before the measured LOAD. Untouched stripes
    // distinguish preserved data from a clear in both split and single cases.
    VkRenderPass init=target.pass(true);
    auto cb=beginCmd();
    target.begin(cb,init);
    draw(cb,0,0,side);
    vkCmdEndRenderPass(cb);
    attachmentReady(cb);
    submitWait(cb);
    vkDestroyRenderPass(C.dev,init,nullptr);
  }
  auto cb=beginCmd();
  VkRenderPass first=t.split?target.pass(true,{t.load,false,false}):VK_NULL_HANDLE;
  target.begin(cb,first);
  if(t.id==39){
    draw(cb,1,0,64);
    if(t.split){
      vkCmdEndRenderPass(cb);
      attachmentReady(cb);
      target.begin(cb);
    }
    draw(cb,1,128,64);
  }else draw(cb,t.pattern,0,side);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  if(first) vkDestroyRenderPass(C.dev,first,nullptr);
  p1::release(pipe,cfg);
  m.field("workload_submit",t.load); m.field("workload_submits",1);
  m.field("width",side); m.field("height",side);
  if(t.id==38){
    m.field("leg_px",t.leg); m.field("triangles",16); m.field("spread",t.spread);
  }else if(t.id==39){
    m.field("passes",t.split?2:1); m.field("msaa",t.samples); m.field("load",t.load);
    m.field("discard_msaa",t.discard); m.field("transient",t.transient);
  }else m.field("pattern",t.pattern);
  if(!baseline::opt.verify) return true;
  auto bytes=p1::readColor(target,0);
  for(uint32_t y=0;y<side;y++) for(uint32_t x=0;x<side;x++){
    uint32_t expected=pixel(t.pattern,x,y);
    if(t.id==38){
      // Quarter-pixel phase gives exactly leg columns and rows.
      if((!t.spread && (x>=128 || y>=128)) || x%128+y%128>=t.leg) expected=0;
    }else if(t.id==39) expected=x%128<64?pixel(1,x,y):t.load?pixel(0,x,y):0;
    if(!matches(&bytes[4*(x+y*side)],expected)){
      fprintf(stderr,"pixel mismatch (%u,%u) in %s\n",x,y,t.name.c_str());
      return false;
    }
  }
  return true;
}
} // namespace p2
