// SPDX-License-Identifier: MIT
#pragma once

namespace p2 {

constexpr auto hostMemory=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr auto graphicsStages=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT;

static void submit(VkQueue queue,VkCommandBuffer cb,VkFence fence=VK_NULL_HANDLE,
                   VkSemaphore signal=VK_NULL_HANDLE,VkSemaphore wait=VK_NULL_HANDLE){
  VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  info.commandBufferCount=1; info.pCommandBuffers=&cb;
  VkPipelineStageFlags stage=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  if(signal){ info.signalSemaphoreCount=1; info.pSignalSemaphores=&signal; }
  if(wait){ info.waitSemaphoreCount=1; info.pWaitSemaphores=&wait; info.pWaitDstStageMask=&stage; }
  VK_CHECK(vkQueueSubmit(queue,1,&info,fence));
}

static Buffer staging(const void* data,size_t bytes){
  auto b=makeBuffer(bytes,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,hostMemory);
  void* p;
  VK_CHECK(vkMapMemory(C.dev,b.mem,0,bytes,0,&p));
  memcpy(p,data,bytes);
  vkUnmapMemory(C.dev,b.mem);
  return b;
}

struct Texture{
  Image image;
  VkSampler sampler{};
  void init(){
    std::vector<uint8_t> data(256*256);
    for(uint32_t i=0;i<data.size();i++) data[i]=uint8_t(i+13*(i/256));
    Buffer src=staging(data.data(),data.size());
    image=makeImage(256,256,VK_FORMAT_R8_UNORM,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT);
    auto cb=beginCmd();
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    b.image=image.img; b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    b.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0,0,nullptr,0,nullptr,1,&b);
    VkBufferImageCopy region{};
    region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; region.imageExtent={256,256,1};
    vkCmdCopyBufferToImage(cb,src.buf,image.img,b.newLayout,1,&region);
    b.oldLayout=b.newLayout; b.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    b.srcAccessMask=b.dstAccessMask; b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0,0,nullptr,0,nullptr,1,&b);
    submitWait(cb);
    freeBuffer(src);
    VkSamplerCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    ci.magFilter=ci.minFilter=VK_FILTER_NEAREST;
    ci.addressModeU=ci.addressModeV=ci.addressModeW=VK_SAMPLER_ADDRESS_MODE_REPEAT;
    VK_CHECK(vkCreateSampler(C.dev,&ci,nullptr,&sampler));
  }
  ~Texture(){
    if(sampler) vkDestroySampler(C.dev,sampler,nullptr);
    freeImage(image);
  }
};

struct Slot{
  Target target{256,256,VK_FORMAT_R8G8B8A8_UNORM,1,false,1,true,baseline::opt.verify};
  Buffer output;
  VkDescriptorSet set{};
  VkFence done{};
  uint32_t lastFrame=0;
  ~Slot(){
    if(done) vkDestroyFence(C.dev,done,nullptr);
    freeBuffer(output);
  }
};

struct Batch{
  const Case& t=test;
  const bool copy=t.id==37, state=t.id==35, stream=t.mix!=Mix::alu;
  const bool readVS=t.sync==Sync::readVS;
  const bool readPS=t.sync==Sync::readPS || t.sync==Sync::semaphore;
  const uint32_t words=copy?1024*1024:t.id==36?262144:65536;
  std::vector<Slot> slots{t.slots};
  Buffer input,constants[2];
  Texture texture;
  VkQueue producer{};
  VkCommandPool producerPool{};
  VkDescriptorSetLayout layout{};
  VkDescriptorPool pool{};
  VkDescriptorSet alternate{};
  Pipeline gfx{},other{},compute{};
  uint32_t uploads=0;

  Batch(){
    vkGetDeviceQueue(C.dev,family,index,&producer);
    VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    ci.queueFamilyIndex=family;
    VK_CHECK(vkCreateCommandPool(C.dev,&ci,nullptr,&producerPool));
    if(copy || stream){
      std::vector<uint32_t> values(1024*1024);
      for(uint32_t i=0;i<values.size();i++) values[i]=source(i);
      if(copy){
        // Stage on the transfer queue so the source never changes ownership.
        auto host=staging(values.data(),values.size()*4);
        input=makeBuffer(host.size,VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        auto cb=beginCmd(producerPool);
        VkBufferCopy region{0,0,host.size};
        vkCmdCopyBuffer(cb,host.buf,input.buf,1,&region);
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0,1,&b,0,nullptr,0,nullptr);
        VK_CHECK(vkEndCommandBuffer(cb));
        submit(producer,cb);
        VK_CHECK(vkQueueWaitIdle(producer));
        freeBuffer(host);
      }else input=uploadBuffer(values.data(),values.size()*4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
      uploads++;
    }
    if(t.mix==Mix::texture){texture.init(); uploads++;}
    if(state) for(uint32_t i=0;i<2;i++){
      constants[i]=uploadBuffer(&i,4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
      uploads++;
    }
    for(auto& s:slots){
      if(!state) s.output=makeBuffer(words*4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
          VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,family);
      if(t.id==34){
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VK_CHECK(vkCreateFence(C.dev,&fi,nullptr,&s.done));
      }
    }
    descriptors();
    pipelines();
  }

  static uint32_t source(uint32_t i){return (i^(i>>9))*1664525u+1013904223u;}

  void descriptors(){
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    constexpr auto storage=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    constexpr auto sampled=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    if(!state && !copy) bindings.push_back({0,storage,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    if(state || readPS || readVS)
      bindings.push_back({1,storage,1,readVS?VK_SHADER_STAGE_VERTEX_BIT:VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    if(stream) bindings.push_back({2,storage,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    if(texture.sampler) bindings.push_back({3,sampled,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    if(bindings.empty()) return;
    VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ci.bindingCount=uint32_t(bindings.size()); ci.pBindings=bindings.data();
    VK_CHECK(vkCreateDescriptorSetLayout(C.dev,&ci,nullptr,&layout));
    uint32_t sets=state?2:t.slots;
    VkDescriptorPoolSize sizes[]={{storage,sets*3},{sampled,sets}};
    VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    di.poolSizeCount=2; di.pPoolSizes=sizes; di.maxSets=sets;
    VK_CHECK(vkCreateDescriptorPool(C.dev,&di,nullptr,&pool));
    for(uint32_t i=0;i<sets;i++){
      auto& slot=slots[state?0:i];
      auto& set=state && i?alternate:slot.set;
      VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
      ai.descriptorPool=pool; ai.descriptorSetCount=1; ai.pSetLayouts=&layout;
      VK_CHECK(vkAllocateDescriptorSets(C.dev,&ai,&set));
      for(auto& binding:bindings){
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=set; write.dstBinding=binding.binding;
        write.descriptorCount=1; write.descriptorType=binding.descriptorType;
        VkDescriptorImageInfo image{texture.sampler,texture.image.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        auto& b=state?constants[i]:binding.binding==2?input:slot.output;
        VkDescriptorBufferInfo buffer{b.buf,0,b.size};
        if(binding.descriptorType==sampled) write.pImageInfo=&image;
        else write.pBufferInfo=&buffer;
        vkUpdateDescriptorSets(C.dev,1,&write,0,nullptr);
      }
    }
  }

  void pipelines(){
    PipeCfg cfg;
    cfg.vs=readVS?module(kConsumeVS):module(kScheduleVS);
    cfg.fs=state?module(kStatePS):readPS?module(kConsumePS):
           texture.sampler?module(kTexturePS):module(kSchedulePS);
    cfg.pushStages=graphicsStages; cfg.pushBytes=sizeof(Params); cfg.dsl=layout;
    gfx=makePipeline(slots[0].target.rp,cfg);
    vkDestroyShaderModule(C.dev,cfg.fs,nullptr);
    if(t.state==State::pipeline){
      cfg.fs=module(kAlternatePS);
      other=makePipeline(slots[0].target.rp,cfg);
      vkDestroyShaderModule(C.dev,cfg.fs,nullptr);
    }
    vkDestroyShaderModule(C.dev,cfg.vs,nullptr);
    if(state || copy) return;
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Params)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount=1; li.pSetLayouts=&layout;
    li.pushConstantRangeCount=1; li.pPushConstantRanges=&range;
    VK_CHECK(vkCreatePipelineLayout(C.dev,&li,nullptr,&compute.layout));
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.layout=compute.layout;
    ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module=stream?module(kStreamCS):module(kScheduleCS);
    ci.stage.pName="main";
    VK_CHECK(vkCreateComputePipelines(C.dev,VK_NULL_HANDLE,1,&ci,nullptr,&compute.pipe));
    vkDestroyShaderModule(C.dev,ci.stage.module,nullptr);
  }

  ~Batch(){
    vkDestroyCommandPool(C.dev,producerPool,nullptr);
    freePipeline(gfx);
    if(other.pipe) freePipeline(other);
    if(compute.pipe) freePipeline(compute);
    if(pool) vkDestroyDescriptorPool(C.dev,pool,nullptr);
    if(layout) vkDestroyDescriptorSetLayout(C.dev,layout,nullptr);
    freeBuffer(input);
    for(auto& b:constants) freeBuffer(b);
  }

  void produce(VkCommandBuffer cb,Slot& s,Params pc,uint32_t chunk=0){
    if(copy){
      VkBufferCopy region{0,0,input.size};
      vkCmdCopyBuffer(cb,input.buf,s.output.buf,1,&region);
      return;
    }
    pc.base=chunk*(words/t.chunks);
    vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,compute.pipe);
    vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,compute.layout,0,1,&s.set,0,nullptr);
    vkCmdPushConstants(cb,compute.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(pc),&pc);
    vkCmdDispatch(cb,words/(64*t.chunks),1,1);
  }

  void draw(VkCommandBuffer cb,Slot& s,Params pc){
    s.target.begin(cb);
    for(uint32_t i=0;i<(state?32u:1u);i++){
      if(i==0 || t.state==State::pipeline || (state && t.state==State::repeat)){
        auto pipeline=(i%2 && other.pipe)?other.pipe:gfx.pipe;
        vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
      }
      if(layout && (i==0 || t.state==State::descriptor)){
        auto set=i%2?alternate:s.set;
        vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,gfx.layout,0,1,&set,0,nullptr);
      }
      if(i==0 || t.state==State::push){
        pc.bias=i%2;
        vkCmdPushConstants(cb,gfx.layout,graphicsStages,0,sizeof(pc),&pc);
      }
      if(state || t.id==36){
        VkRect2D rect{{int32_t(i*8),0},{state?8u:4u,state?256u:4u}};
        vkCmdSetScissor(cb,0,1,&rect);
      }
      vkCmdDraw(cb,t.id==36?6:24576,1,0,0);
    }
    vkCmdEndRenderPass(cb);
  }

  void dependency(VkCommandBuffer cb,const Slot& s){
    if(t.sync==Sync::none) return;
    VkPipelineStageFlags src=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    VkPipelineStageFlags dst=t.sync==Sync::vs || readVS?VK_PIPELINE_STAGE_VERTEX_SHADER_BIT:
                                                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    if(t.sync==Sync::all) src=dst=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer=s.output.buf; barrier.size=s.output.size;
    vkCmdPipelineBarrier(cb,src,dst,0,0,nullptr,readVS || readPS?1:0,&barrier,0,nullptr);
  }

  // End all command buffers before submitting. Queue waits occur only on
  // explicit resource reuse and at batch completion.
  void run(Manifest& m){
    bool pair=t.id==33 || copy;
    uint32_t count=pair?2:t.frames;
    std::vector<VkCommandBuffer> commands;
    for(uint32_t i=0;i<count;i++){
      auto& s=slots[i%t.slots];
      Params pc=t.params;
      if(t.id==30 || t.id==34) pc.frame=i;
      s.lastFrame=pc.frame;
      auto cb=beginCmd(pair && !i?producerPool:C.pool);
      if(pair || t.split){
        if((i==0)!=t.reverse) produce(cb,s,pc);
        else draw(cb,s,pc);
      }else if(state) draw(cb,s,pc);
      else{
        if(t.reverse) draw(cb,s,pc);
        produce(cb,s,pc);
        dependency(cb,s);
        if(!t.reverse) draw(cb,s,pc);
        for(uint32_t j=1;j<t.chunks;j++) produce(cb,s,pc,j);
      }
      VK_CHECK(vkEndCommandBuffer(cb));
      commands.push_back(cb);
    }
    VkSemaphore ready{};
    if(t.sync==Sync::semaphore){
      VkSemaphoreCreateInfo ci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
      VK_CHECK(vkCreateSemaphore(C.dev,&ci,nullptr,&ready));
    }
    for(uint32_t i=0;i<count;i++){
      auto fence=slots[i%t.slots].done;
      if(fence && i>=t.slots){
        VK_CHECK(vkWaitForFences(C.dev,1,&fence,VK_TRUE,UINT64_MAX));
        VK_CHECK(vkResetFences(C.dev,1,&fence));
      }
      if(pair && i==0) submit(producer,commands[i],fence,ready);
      else submit(C.queue,commands[i],fence,VK_NULL_HANDLE,ready);
    }
    VK_CHECK(vkDeviceWaitIdle(C.dev));
    if(ready) vkDestroySemaphore(C.dev,ready,nullptr);
    if(pair) vkFreeCommandBuffers(C.dev,producerPool,1,commands.data());
    vkFreeCommandBuffers(C.dev,C.pool,count-uint32_t(pair),commands.data()+uint32_t(pair));
    m.field("workload_submit",uploads); m.field("workload_submits",count);
    m.field("frames",t.frames); m.field("slots",t.slots);
    m.field("producer_family",family); m.field("producer_queue_index",index);
    m.field("vs_iterations",t.params.vs); m.field("ps_iterations",texture.sampler?0:t.params.ps);
    m.field("draws",state?32:t.id==31?1:t.frames);
    if(copy) m.field("copy_bytes",input.size);
    if(!copy && !state){
      m.field("cs_iterations",stream?0:t.params.cs);
      m.field("cs_invocations",words); m.field("dispatch_chunks",t.chunks);
    }
    if(t.id==31){
      m.field("graphics_first",t.reverse); m.field("loads_per_lane",stream?16:0);
      m.field("samples_per_pixel",texture.sampler?16:0);
    }
    if(t.id==34) m.field("reuse_waits",t.frames-t.slots);
    if(pair) m.field("semaphore",t.sync==Sync::semaphore);
  }

  static uint32_t chain(uint32_t x,uint32_t n){
    for(uint32_t i=0;i<n;i++) x=(x^(x>>13))*1664525u+1013904223u;
    return x;
  }
  uint32_t expected(uint32_t i,uint32_t frame) const{
    if(copy) return source(i);
    if(!stream) return chain(i+frame,t.params.cs);
    uint32_t sum=0;
    for(uint32_t j=0;j<16;j++) sum+=source(i+65536*j);
    return sum;
  }

  // Read on the producing queue after all work has drained. A transfer-only
  // family never receives a graphics or compute stage mask.
  bool checkBuffer(Slot& s){
    auto host=makeBuffer(s.output.size,VK_BUFFER_USAGE_TRANSFER_DST_BIT,hostMemory);
    auto cb=beginCmd(producerPool);
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask=copy?VK_ACCESS_TRANSFER_WRITE_BIT:VK_ACCESS_SHADER_WRITE_BIT;
    b.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cb,copy?VK_PIPELINE_STAGE_TRANSFER_BIT:VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&b,0,nullptr,0,nullptr);
    VkBufferCopy region{0,0,s.output.size};
    vkCmdCopyBuffer(cb,s.output.buf,host.buf,1,&region);
    b.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                         0,1,&b,0,nullptr,0,nullptr);
    VK_CHECK(vkEndCommandBuffer(cb));
    submit(producer,cb);
    VK_CHECK(vkQueueWaitIdle(producer));
    void* p;
    VK_CHECK(vkMapMemory(C.dev,host.mem,0,host.size,0,&p));
    bool ok=true;
    for(uint32_t i=0;i<words;i++) if(static_cast<uint32_t*>(p)[i]!=expected(i,s.lastFrame)){
      fprintf(stderr,"buffer mismatch at word %u\n",i);
      ok=false; break;
    }
    vkUnmapMemory(C.dev,host.mem);
    freeBuffer(host);
    return ok;
  }

  bool check(Manifest& m){
    uint32_t checksum=0;
    for(auto& s:slots){
      if(!state && !checkBuffer(s)) return false;
      auto pixels=p1::readColor(s.target,0);
      for(uint32_t y=0;y<256;y++) for(uint32_t x=0;x<256;x++){
        uint32_t id=x+256*y,cell=x/4+64*(y/4);
        uint32_t seed=cell+s.lastFrame;
        if(readVS) seed^=expected(cell,s.lastFrame);
        uint32_t v=chain(seed,t.params.vs)^id;
        if(readPS) v^=expected(id,s.lastFrame);
        if(state && t.state!=State::repeat) v+=(x/8)%2;
        if(texture.sampler){
          for(uint32_t i=0;i<16;i++) v+=uint8_t(x+i+13*y);
        }else v=chain(v,t.params.ps);
        if(t.id==36 && cell!=0) v=0;
        if(!matches(&pixels[4*id],v)){
          fprintf(stderr,"frame %u pixel mismatch (%u,%u)\n",s.lastFrame,x,y);
          return false;
        }
        if(t.id==32) checksum=checksum*31u+v;
      }
    }
    if(t.id==32) m.field("color_checksum",checksum);
    return true;
  }
};

static bool schedule(Manifest& m){
  Batch batch;
  batch.run(m);
  return !baseline::opt.verify || batch.check(m);
}
} // namespace p2
