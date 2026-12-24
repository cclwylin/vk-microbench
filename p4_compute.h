// SPDX-License-Identifier: MIT
#pragma once
#include "p4_compute_spv.h"

namespace p4 {
// All inputs are uploaded before the workload and held through readback.
struct ComputeInput{
  VkBufferView texels{};
  VkSampler sampler{};
  Image image;

  void uploadImage(const Words& data){
    image=makeImage(1024,1024,VK_FORMAT_R32_UINT,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto host=p2::staging(data.data(),data.size()*4);
    auto cb=beginCmd();
    constexpr auto transfer=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    p3::transition(cb,image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_UNDEFINED,transfer,
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; region.imageExtent={1024,1024,1};
    vkCmdCopyBufferToImage(cb,host.buf,image.img,transfer,1,&region);
    p3::transition(cb,image,VK_IMAGE_ASPECT_COLOR_BIT,transfer,p3::readLayout,
        VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
    submitWait(cb);
    freeBuffer(host);
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter=si.minFilter=VK_FILTER_NEAREST;
    VK_CHECK(vkCreateSampler(C.dev,&si,nullptr,&sampler));
  }

  void bind(p3::Resources& r,VkDescriptorSet set,VkDescriptorType type,const Words& data){
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet=set; w.dstBinding=1; w.descriptorCount=1; w.descriptorType=type;
    VkDescriptorImageInfo ii{};
    VkDescriptorBufferInfo bi{};
    if(type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER){
      uploadImage(data);
      r.uploads++;
      ii={sampler,image.view,p3::readLayout};
      w.pImageInfo=&ii;
    }else{
      bool texel=type==VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
      VkBufferUsageFlags extra=0;
      if(type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) extra=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
      if(texel) extra=VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT;
      auto b=r.upload(data,extra);
      if(texel){
        VkBufferViewCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
        ci.buffer=b.buf; ci.format=VK_FORMAT_R32G32B32A32_UINT; ci.range=b.size;
        VK_CHECK(vkCreateBufferView(C.dev,&ci,nullptr,&texels));
        w.pTexelBufferView=&texels;
      }else{
        bi={b.buf,0,b.size};
        w.pBufferInfo=&bi;
      }
    }
    vkUpdateDescriptorSets(C.dev,1,&w,0,nullptr);
  }

  ~ComputeInput(){
    if(texels) vkDestroyBufferView(C.dev,texels,nullptr);
    if(sampler) vkDestroySampler(C.dev,sampler,nullptr);
    freeImage(image);
  }
};

struct ComputeJob{
  const Case& t=test;
  uint32_t groups=64,x=64,y=1,outputWords=4096;
  VkDescriptorType type=p3::storage;
  Words input;

  void fill(uint32_t size){
    input.resize(size);
    for(uint32_t i=0;i<size;i++) input[i]=p2::Batch::source(i);
  }

  VkShaderModule setup(Manifest& m){
    switch(t.id){
      case 61:
        groups=2048; outputWords=groups*x;
        fill(t.a*256);
        m.field("working_set_kib",t.a); m.field("gap",t.b); m.field("updates_per_lane",64);
        return module(kP4Gap);
      case 62:
        groups=256; x=width*t.a+t.b-1; outputWords=groups*x;
        m.field("subgroup_size",width); m.field("tail_lanes",1+(x-1)%width);
        return module(kP4Tail);
      case 63:
        input.resize(4096);
        // Unique payloads with low bits encoding the four fixed selection masks.
        for(uint32_t i=0;i<4096;i++) input[i]=((i+1)<<6)|(i%64);
        outputWords=4097;
        m.field("ballot",t.b); m.field("kept",t.a==0?512:t.a==3?4096:2048);
        if(t.b) m.field("subgroup_size",width);
        return t.b?module(kP4Ballot):module(kP4Compact);
      case 64:
        outputWords=8192;
        m.field("atomic_adds",4096*32); m.field("counters",t.a==0?4096:t.a==1?64:1);
        m.field("use_old",t.b);
        return t.b?module(kP4Old):module(kP4Atomic);
      case 65:
        fill(4096);
        type=t.a==0?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:t.a==1?p3::storage:VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
        m.field("table_bytes",16384); m.field("loads_per_lane",16);
        return t.a==0?module(kP4Ubo):t.a==1?module(kP4Ssbo):module(kP4Texel);
      case 66:
        groups=16384; outputWords=groups*x;
        m.field("write_bytes",4*outputWords); m.field("words_per_line",t.a);
        return module(kP4Store);
      case 67:
        groups=16384; x=t.a; y=64/x; outputWords=1024*1024;
        fill(outputWords);
        type=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        m.field("local_x",x); m.field("local_y",y); m.field("width",1024); m.field("height",1024);
        return module(kP4Stencil);
      case 68:
        groups=1024; outputWords=groups;
        fill(1024*16);
        m.field("unique_lines",1024/t.a); m.field("groups_per_line",t.a); m.field("active_lanes",1024);
        return module(kP4Merge);
      default: return VK_NULL_HANDLE;
    }
  }

  bool checkCompact(const uint32_t* data)const{
    Words expected;
    for(uint32_t i=0;i<4096;i++){
      bool keep=t.a==0?i%8==0:t.a==1?i%64<32:t.a==2?i%2==0:true;
      if(keep) expected.push_back(input[i]);
    }
    if(data[0]!=expected.size()) return false;
    Words actual(data+1,data+1+data[0]);
    std::sort(actual.begin(),actual.end());
    return actual==expected;
  }

  bool checkAtomic(const uint32_t* data)const{
    const uint32_t fan=t.a==0?1:t.a==1?64:4096;
    const uint64_t n=fan*32;
    for(uint32_t k=0;k<4096;k++){
      if(data[k]!=(k<4096/fan?n:0)) return false;
    }
    // Ordering is unspecified. Per-lane sums fit in 32 bits but a global
    // counter returns a permutation of 0..131071, requiring a 64-bit total.
    for(uint32_t base=0;base<4096;base+=fan){
      uint64_t sum=0;
      for(uint32_t i=base;i<base+fan;i++) sum+=data[4096+i]^i;
      if(sum!=(t.b?n*(n-1)/2:0)) return false;
    }
    return true;
  }

  uint32_t expected(uint32_t i)const{
    switch(t.id){
      case 61: return p2::Batch::chain(i,64)^input[(i*2654435761u%(16*t.a))*16];
      case 62: return p2::Batch::chain(i,64);
      case 65:{
        uint32_t sum=0;
        for(uint32_t j=0;j<16;j++){
          uint32_t k=t.b==0?i/64*16+j:64*j+i%64;
          if(t.b==2) k=(k*313+19)%1024;
          for(unsigned c=0;c<4;c++){
            // Reduce each vec4 with the same linear weights as the shader.
            if(c==0) sum*=33;
            sum+=input[k*4+c]*(2*c+1);
          }
        }
        return sum;
      }
      case 66:{
        // Invert the shader permutation from the destination word index.
        uint32_t span=256/t.a;
        uint32_t rank=((i%16)/t.a)*16+((i%span)/16)*t.a+i%t.a;
        return i-i%span+rank+1;
      }
      case 67:{
        uint32_t l=i%1024?i-1:i, r=i%1024==1023?i:i+1;
        uint32_t u=i<1024?i:i-1024, d=i>=1024*1023?i:i+1024;
        return input[i]*5+input[l]+input[r]*3+input[u]*7+input[d]*11;
      }
      case 68: return input[i/t.a*16+i%t.a];
      default: return 0;
    }
  }

  bool check(const uint32_t* data)const{
    if(t.id==63) return checkCompact(data);
    if(t.id==64) return checkAtomic(data);
    for(uint32_t i=0;i<outputWords;i++){
      if(data[i]!=expected(i)){
        fprintf(stderr,"word %u: got %u expected %u\n",i,data[i],expected(i));
        return false;
      }
    }
    return true;
  }
};

static bool compute(Manifest& m){
  ComputeJob job;
  auto shader=job.setup(m);
  if(!shader) return false;
  p3::Resources r;
  ComputeInput source;
  p3::Sets sets({{0,p3::storage,1,p3::cs},{1,job.type,1,p3::cs}});
  bool counters=test.id==63 || test.id==64;
  auto out=counters?r.upload(Words(job.outputWords),VK_BUFFER_USAGE_TRANSFER_SRC_BIT):r.output(job.outputWords);
  sets.buffer(0,out);
  if(!job.input.empty()) source.bind(r,sets.sets[0],job.type,job.input);
  VkSpecializationMapEntry entries[]={{0,0,4},{1,4,4}};
  uint32_t shape[]={job.x,job.y};
  VkSpecializationInfo spec{2,entries,sizeof(shape),shape};
  auto pipe=r.kernel(shader,sets.layout,false,test.id==62 || test.id==67?&spec:nullptr);
  auto cb=beginCmd();
  p3::bind(cb,pipe,sets.sets[0],true);
  uint32_t params[]={test.a,test.b};
  vkCmdPushConstants(cb,pipe.layout,p3::cs,0,sizeof(params),params);
  vkCmdDispatch(cb,job.groups,1,1);
  submitWait(cb);
  m.field("workload_submit",r.uploads); m.field("workload_submits",1);
  m.field("groups_x",job.groups); m.field("local_size",job.x*job.y);
  m.field("invocations",job.groups*job.x*job.y); m.field("output_words",job.outputWords);
  return !baseline::opt.verify || baseline::verify(job,out);
}
} // namespace p4
