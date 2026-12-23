// SPDX-License-Identifier: MIT
#pragma once
namespace p3 {
constexpr auto cs=VK_SHADER_STAGE_COMPUTE_BIT, vs=VK_SHADER_STAGE_VERTEX_BIT, ps=VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto storage=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto rgba=VK_FORMAT_R8G8B8A8_UNORM;
using p2::graphicsStages;
using p2::Batch;

struct Resources{
  std::vector<Buffer> buffers;
  std::vector<Pipeline> pipes;
  uint32_t uploads=0;
  Buffer output(size_t words,VkBufferUsageFlags extra=0){
    auto b=makeBuffer(words*4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|extra,
                      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    buffers.push_back(b);
    return b;
  }
  Buffer upload(const Words& data,VkBufferUsageFlags extra=0){
    auto b=uploadBuffer(data.data(),data.size()*4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|extra);
    uploads++;
    buffers.push_back(b);
    return b;
  }
  Pipeline kernel(VkShaderModule module,VkDescriptorSetLayout layout,bool full=false,
                  const VkSpecializationInfo* spec=nullptr){
    Pipeline p{};
    VkPushConstantRange range{cs,0,sizeof(p2::Params)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount=1; li.pSetLayouts=&layout;
    li.pushConstantRangeCount=1; li.pPushConstantRanges=&range;
    VK_CHECK(vkCreatePipelineLayout(C.dev,&li,nullptr,&p.layout));
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.layout=p.layout;
    ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage=cs; ci.stage.module=module; ci.stage.pName="main";
    ci.stage.pSpecializationInfo=spec;
    if(full) ci.stage.flags=VK_PIPELINE_SHADER_STAGE_CREATE_REQUIRE_FULL_SUBGROUPS_BIT;
    VK_CHECK(vkCreateComputePipelines(C.dev,VK_NULL_HANDLE,1,&ci,nullptr,&p.pipe));
    vkDestroyShaderModule(C.dev,module,nullptr);
    pipes.push_back(p);
    return p;
  }
  Pipeline graphics(VkRenderPass rp,VkShaderModule vert,VkShaderModule frag,
                    VkDescriptorSetLayout layout=VK_NULL_HANDLE,PipeCfg cfg={}){
    cfg.vs=vert; cfg.fs=frag; cfg.dsl=layout;
    cfg.pushStages=graphicsStages; cfg.pushBytes=sizeof(p2::Params);
    auto p=makePipeline(rp,cfg);
    vkDestroyShaderModule(C.dev,vert,nullptr); vkDestroyShaderModule(C.dev,frag,nullptr);
    pipes.push_back(p);
    return p;
  }
  ~Resources(){
    for(auto& p:pipes) freePipeline(p);
    for(auto& b:buffers) freeBuffer(b);
  }
};

struct Sets{
  VkDescriptorSetLayout layout{};
  VkDescriptorPool pool{};
  std::vector<VkDescriptorSet> sets;
  Sets(std::initializer_list<VkDescriptorSetLayoutBinding> bindings,uint32_t count=1):sets(count){
    VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ci.bindingCount=uint32_t(bindings.size()); ci.pBindings=bindings.begin();
    VK_CHECK(vkCreateDescriptorSetLayout(C.dev,&ci,nullptr,&layout));
    std::vector<VkDescriptorPoolSize> sizes;
    for(auto& b:bindings) sizes.push_back({b.descriptorType,b.descriptorCount*count});
    VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    di.poolSizeCount=uint32_t(sizes.size()); di.pPoolSizes=sizes.data(); di.maxSets=count;
    VK_CHECK(vkCreateDescriptorPool(C.dev,&di,nullptr,&pool));
    std::vector<VkDescriptorSetLayout> layouts(count,layout);
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool=pool; ai.descriptorSetCount=count; ai.pSetLayouts=layouts.data();
    VK_CHECK(vkAllocateDescriptorSets(C.dev,&ai,sets.data()));
  }
  void buffer(uint32_t binding,Buffer b,uint32_t slot=0,uint32_t count=1){
    std::vector<VkDescriptorBufferInfo> infos(count,{b.buf,0,b.size});
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet=sets[slot]; w.dstBinding=binding; w.descriptorType=storage;
    w.descriptorCount=count; w.pBufferInfo=infos.data();
    vkUpdateDescriptorSets(C.dev,1,&w,0,nullptr);
  }
  void image(VkDescriptorType type,VkImageView view,VkImageLayout imageLayout,VkSampler sampler=VK_NULL_HANDLE,
             uint32_t slot=0){
    VkDescriptorImageInfo info{sampler,view,imageLayout};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet=sets[slot]; w.descriptorCount=1; w.descriptorType=type; w.pImageInfo=&info;
    vkUpdateDescriptorSets(C.dev,1,&w,0,nullptr);
  }
  ~Sets(){
    vkDestroyDescriptorPool(C.dev,pool,nullptr);
    vkDestroyDescriptorSetLayout(C.dev,layout,nullptr);
  }
};

static void bind(VkCommandBuffer cb,Pipeline p,VkDescriptorSet set=VK_NULL_HANDLE,bool compute=false){
  auto point=compute?VK_PIPELINE_BIND_POINT_COMPUTE:VK_PIPELINE_BIND_POINT_GRAPHICS;
  vkCmdBindPipeline(cb,point,p.pipe);
  if(set) vkCmdBindDescriptorSets(cb,point,p.layout,0,1,&set,0,nullptr);
}
static bool verify(Buffer b,const Words& expected){
  struct Reference{
    const Words& values;
    bool check(const uint32_t* data)const{
      for(size_t i=0;i<values.size();i++) if(data[i]!=values[i]){
        fprintf(stderr,"word %zu: got %u expected %u\n",i,data[i],values[i]); return false;
      }
      return true;
    }
  };
  return b.size==expected.size()*4 && baseline::verify(Reference{expected},b);
}
template<class F> static bool checkImage(Target& target,F reference,int tolerance=0){
  auto data=p1::readColor(target,0);
  for(uint32_t y=0;y<target.h;y++) for(uint32_t x=0;x<target.w;x++){
    uint32_t expected=reference(x,y);
    for(unsigned k=0;k<4;k++){
      int actual=data[4*(x+target.w*y)+k],want=(expected>>(8*k))&255;
      if(std::abs(actual-want)>tolerance){
        fprintf(stderr,"pixel (%u,%u) component %u: got %d expected %d\n",x,y,k,actual,want);
        return false;
      }
    }
  }
  return true;
}
} // namespace p3
