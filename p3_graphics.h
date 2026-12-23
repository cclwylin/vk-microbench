// SPDX-License-Identifier: MIT
#pragma once
namespace p3 {
constexpr uint32_t side=256;
constexpr auto colorLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
constexpr auto stencilLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
constexpr auto readLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

static void triangle(VkCommandBuffer cb,Pipeline pipeline,VkDescriptorSet set=VK_NULL_HANDLE){
  bind(cb,pipeline,set);
  vkCmdDraw(cb,3,1,0,0);
}
static uint32_t pattern(uint32_t x,uint32_t y){
  return x|(y<<8)|((x^y)<<16)|0xff000000u;
}

static bool varying(Manifest& m){
  Target target(side,side,rgba,1,false,1,true,baseline::opt.verify);
  Resources r;
  VkShaderModule vert{},frag{};
  // Each pair exposes exactly the selected number of varying locations.
  switch(test.a*10+test.b){
    case 10: vert=module(kVS1_flat); frag=module(kPS1_flat); break;
    case 11: vert=module(kVS1_noperspective); frag=module(kPS1_noperspective); break;
    case 12: vert=module(kVS1_smooth); frag=module(kPS1_smooth); break;
    case 40: vert=module(kVS4_flat); frag=module(kPS4_flat); break;
    case 41: vert=module(kVS4_noperspective); frag=module(kPS4_noperspective); break;
    case 42: vert=module(kVS4_smooth); frag=module(kPS4_smooth); break;
    case 80: vert=module(kVS8_flat); frag=module(kPS8_flat); break;
    case 81: vert=module(kVS8_noperspective); frag=module(kPS8_noperspective); break;
    case 82: vert=module(kVS8_smooth); frag=module(kPS8_smooth); break;
    default: return false;
  }
  auto pipe=r.graphics(target.rp,vert,frag);
  auto cb=beginCmd();
  target.begin(cb);
  // Place all three vertices on the clip volume boundary and scissor the
  // enlarged viewport to the target. No clip-generated varying values.
  VkViewport viewport{0,0,512,512,0,1};
  vkCmdSetViewport(cb,0,1,&viewport);
  triangle(cb,pipe);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  m.field("workload_submit",0); m.field("varying_vec4",test.a);
  if(!baseline::opt.verify) return true;
  // The projected triangle has corners (0,0), (512,0), (0,512).
  double vertex[3][4]{};
  for(unsigned i=0;i<3;i++) for(unsigned k=0;k<4;k++)
    for(unsigned j=0;j<test.a;j++){
      unsigned a=1+k+7*i+3*j;
      vertex[i][k]+=(a*a%31)/(32.0*test.a);
    }
  return checkImage(target,[&](uint32_t x,uint32_t y){
    double u=(x+0.5)/512,v=(y+0.5)/512;
    double w[]={1-u-v,u,v};
    if(test.b==0){w[0]=1; w[1]=w[2]=0;}
    if(test.b==2){w[1]/=2; w[2]/=4;}
    uint32_t result=0;
    for(unsigned k=0;k<4;k++){
      double value=0;
      for(unsigned i=0;i<3;i++) value+=w[i]*vertex[i][k];
      result|=uint32_t(std::round(value*255/(w[0]+w[1]+w[2])))<<(8*k);
    }
    return result;
  },1);
}

static void transition(VkCommandBuffer cb,Image image,VkImageAspectFlags aspect,
                       VkImageLayout from,VkImageLayout to,
                       VkPipelineStageFlags src,VkPipelineStageFlags dst,
                       VkAccessFlags write,VkAccessFlags read,uint32_t layers=1){
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  b.image=image.img; b.subresourceRange={aspect,0,1,0,layers};
  b.oldLayout=from; b.newLayout=to;
  b.srcAccessMask=write; b.dstAccessMask=read;
  vkCmdPipelineBarrier(cb,src,dst,0,0,nullptr,0,nullptr,1,&b);
}

// A pair of color attachments in two subpasses (54), or a color
// attachment and an initialized stencil plane in one subpass (56).
struct Pass{
  VkRenderPass rp{};
  VkFramebuffer fb{};
  void create(Target& color,Image other,VkFormat format,bool stencil){
    VkAttachmentDescription attachments[2]{};
    for(auto& a:attachments){
      a.samples=VK_SAMPLE_COUNT_1_BIT;
      a.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR; a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
      a.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      a.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
      a.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED; a.finalLayout=colorLayout;
    }
    attachments[0].format=color.fmt;
    attachments[1].format=format;
    VkAttachmentReference result{0,colorLayout},intermediate{1,colorLayout};
    VkAttachmentReference input{1,readLayout},mask{1,stencilLayout};
    VkSubpassDescription pass[2]{};
    for(auto& p:pass){
      p.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
      p.colorAttachmentCount=1; p.pColorAttachments=&result;
    }
    VkSubpassDependency ready{};
    if(stencil){
      attachments[1].initialLayout=attachments[1].finalLayout=stencilLayout;
      attachments[1].stencilLoadOp=VK_ATTACHMENT_LOAD_OP_LOAD;
      pass[0].pDepthStencilAttachment=&mask;
    }else{
      attachments[1].finalLayout=readLayout;
      pass[0].pColorAttachments=&intermediate;
      pass[1].inputAttachmentCount=1; pass[1].pInputAttachments=&input;
      ready.srcSubpass=0; ready.dstSubpass=1;
      ready.srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
      // The last use also stores the intermediate color attachment.
      ready.dstStageMask=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
      ready.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      ready.dstAccessMask=VK_ACCESS_INPUT_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      ready.dependencyFlags=VK_DEPENDENCY_BY_REGION_BIT;
    }
    VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ci.attachmentCount=2; ci.pAttachments=attachments;
    ci.subpassCount=stencil?1:2; ci.pSubpasses=pass;
    if(!stencil){ci.dependencyCount=1; ci.pDependencies=&ready;}
    VK_CHECK(vkCreateRenderPass(C.dev,&ci,nullptr,&rp));
    VkImageView views[]={color.output(0).view,other.view};
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass=rp; fi.attachmentCount=2; fi.pAttachments=views;
    fi.width=fi.height=side; fi.layers=1;
    VK_CHECK(vkCreateFramebuffer(C.dev,&fi,nullptr,&fb));
  }
  void begin(VkCommandBuffer cb)const{
    VkClearValue clear[2]{};
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass=rp; bi.framebuffer=fb; bi.renderArea.extent={side,side};
    bi.clearValueCount=2; bi.pClearValues=clear;
    vkCmdBeginRenderPass(cb,&bi,VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport{0,0,side,side,0,1};
    vkCmdSetViewport(cb,0,1,&viewport);
    vkCmdSetScissor(cb,0,1,&bi.renderArea);
  }
  ~Pass(){
    if(fb) vkDestroyFramebuffer(C.dev,fb,nullptr);
    if(rp) vkDestroyRenderPass(C.dev,rp,nullptr);
  }
};

static bool images(Manifest& m){
  const bool fromCS=test.id==53 && test.a, general=test.id==53 && test.b;
  const bool subpass=test.id==54 && !test.b;
  VkFormat format=test.id==54 && test.a?VK_FORMAT_R16G16B16A16_SFLOAT:rgba;
  VkImageLayout consumer=general?VK_IMAGE_LAYOUT_GENERAL:readLayout;
  VkImageUsageFlags usage=VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
  if(test.id==53) usage|=VK_IMAGE_USAGE_STORAGE_BIT;
  Target mid(side,side,format,1,false,1,true,false,{},usage);
  Target out(side,side,rgba,1,false,1,true,baseline::opt.verify);
  Image image=mid.output(0);
  Pass pass;
  if(subpass) pass.create(out,image,format,false);
  VkSampler sampler{};
  if(!subpass){
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VK_CHECK(vkCreateSampler(C.dev,&si,nullptr,&sampler));
  }
  auto type=subpass?VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  Sets read({{0,type,1,ps}});
  read.image(type,image.view,consumer,sampler);
  Sets write({{0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,cs}});
  Resources r;
  Pipeline producer;
  if(fromCS){
    write.image(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,image.view,VK_IMAGE_LAYOUT_GENERAL);
    producer=r.kernel(module(kImageCS),write.layout);
  }else producer=r.graphics(subpass?pass.rp:mid.rp,module(kQuadVert),module(kImagePS));
  PipeCfg cfg;
  cfg.subpass=subpass?1:0;
  auto reader=r.graphics(subpass?pass.rp:out.rp,module(kQuadVert),
                         subpass?module(kSubpassPS):module(kFetchPS),read.layout,cfg);
  auto cb=beginCmd();
  if(fromCS){
    transition(cb,image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,
               VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
               0,VK_ACCESS_SHADER_WRITE_BIT);
    bind(cb,producer,write.sets[0],true);
    vkCmdDispatch(cb,side/8,side/8,1);
  }else{
    if(subpass) pass.begin(cb);
    else mid.begin(cb);
    triangle(cb,producer);
    if(!subpass) vkCmdEndRenderPass(cb);
  }
  if(subpass) vkCmdNextSubpass(cb,VK_SUBPASS_CONTENTS_INLINE);
  else{
    VkPipelineStageFlags src=fromCS?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkPipelineStageFlags dst=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    if(test.c) src=dst=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    transition(cb,image,VK_IMAGE_ASPECT_COLOR_BIT,fromCS?VK_IMAGE_LAYOUT_GENERAL:colorLayout,consumer,
               src,dst,fromCS?VK_ACCESS_SHADER_WRITE_BIT:VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
               VK_ACCESS_SHADER_READ_BIT);
    out.begin(cb);
  }
  triangle(cb,reader,read.sets[0]);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  if(sampler) vkDestroySampler(C.dev,sampler,nullptr);
  m.field("workload_submit",0); m.field("passes",subpass || fromCS?1:2);
  m.field("input_attachment",subpass); m.field("intermediate_bytes",side*side*(format==rgba?4:8));
  if(test.id==53){m.field("general",general); m.field("all_commands",test.c);}
  return !baseline::opt.verify || checkImage(out,[](uint32_t x,uint32_t y){
    return (x^y)|(y<<8)|(x<<16)|0xff000000u;
  });
}

static bool stencil(Manifest& m){
  std::vector<uint8_t> bytes(side*side);
  for(uint32_t i=0;i<bytes.size();i++){
    auto x=i%side,y=i/side;
    bytes[i]=test.a==0?1:test.a==1?0:test.a==2?x<side/2:(x^y)&1;
  }
  auto src=p2::staging(bytes.data(),bytes.size());
  auto mask=makeImage(side,side,VK_FORMAT_S8_UINT,
      VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      VK_SAMPLE_COUNT_1_BIT,VK_IMAGE_ASPECT_STENCIL_BIT);
  auto init=beginCmd();
  constexpr auto transfer=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  transition(init,mask,VK_IMAGE_ASPECT_STENCIL_BIT,VK_IMAGE_LAYOUT_UNDEFINED,transfer,
             VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,VK_ACCESS_TRANSFER_WRITE_BIT);
  VkBufferImageCopy region{};
  region.imageSubresource={VK_IMAGE_ASPECT_STENCIL_BIT,0,0,1}; region.imageExtent={side,side,1};
  vkCmdCopyBufferToImage(init,src.buf,mask.img,transfer,1,&region);
  transition(init,mask,VK_IMAGE_ASPECT_STENCIL_BIT,transfer,stencilLayout,VK_PIPELINE_STAGE_TRANSFER_BIT,
             VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
             VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|
             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
  submitWait(init);
  freeBuffer(src);
  Target out(side,side,rgba,1,false,1,true,baseline::opt.verify);
  {
    Pass pass;
    pass.create(out,mask,VK_FORMAT_S8_UINT,true);
    Resources r;
    PipeCfg cfg;
    cfg.stencil=true;
    auto pipe=r.graphics(pass.rp,module(kQuadVert),module(kImagePS),VK_NULL_HANDLE,cfg);
    auto cb=beginCmd();
    pass.begin(cb);
    triangle(cb,pipe);
    vkCmdEndRenderPass(cb);
    submitWait(cb);
  }
  freeImage(mask);
  m.field("workload_submit",1);
  m.field("expected_pass_pixels",std::accumulate(bytes.begin(),bytes.end(),0u));
  return !baseline::opt.verify || checkImage(out,[&](uint32_t x,uint32_t y){
    return bytes[x+y*side]?pattern(x,y):0;
  });
}

static bool graphics(Manifest& m){
  m.field("width",side); m.field("height",side);
  if(test.id==47) return varying(m);
  if(test.id==53 || test.id==54) return images(m);
  if(test.id==56) return stencil(m);
  Target out(side,side,rgba,4,false,1,true,baseline::opt.verify);
  Resources r;
  PipeCfg cfg;
  cfg.samples=VK_SAMPLE_COUNT_4_BIT;
  cfg.sampleShading=test.a/100.f;
  auto pipe=r.graphics(out.rp,module(kQuadVert),module(kImagePS),VK_NULL_HANDLE,cfg);
  auto cb=beginCmd();
  out.begin(cb);
  triangle(cb,pipe);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  m.field("workload_submit",0); m.field("msaa",4); m.field("min_sample_shading_pct",test.a);
  return !baseline::opt.verify || checkImage(out,pattern);
}
} // namespace p3
