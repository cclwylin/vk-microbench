// SPDX-License-Identifier: MIT
#pragma once
#include "p5_compute_spv.h"

namespace p5 {
namespace computeCases {

static void permute(Words& data,uint32_t seed){
  for(uint32_t i=uint32_t(data.size());i>1;i--){
    seed=seed*1664525u+1013904223u;
    std::swap(data[i-1],data[(uint64_t(seed)*i)>>32]);
  }
}

struct Job{
  const uint32_t id=test.id,a=test.a,b=test.b;
  const uint32_t phases=id==81?3:id==83 || id==84?2:1;
  const uint32_t local=id==81?1:64;
  uint32_t groupsX=256,groupsY=1,words=16384;
  Words input;

  // One node per 64-byte line. Both closed rings use absolute word indices
  // in a single allocation, with independent, deterministic visit orders.
  void rings(){
    uint32_t lines=16*a;
    input.resize(2*16*lines);
    for(uint32_t k=0;k<2;k++){
      Words nodes(lines);
      for(uint32_t i=0;i<lines;i++) nodes[i]=16*(k*lines+i);
      permute(nodes,12345+k);
      for(uint32_t i=0;i<lines;i++) input[nodes[i]]=nodes[(i+1)%lines];
    }
  }

  VkShaderModule setup(Manifest& m){
    switch(id){
      case 77:
        input.resize(64);
        for(uint32_t i=0;i<64;i++){
          bool heavy=a==2?i%2==0:i<32;
          input[i]=a==0?64:heavy?112:16;
        }
        if(a==3) permute(input,12345);
        m.field("updates_per_group",4096); m.field("total_updates",4096*groupsX);
        m.fields<<",\n  \"lane_steps\": [";
        for(unsigned i=0;i<64;i++) m.fields<<(i?",":"")<<input[i];
        m.fields<<"]";
        return module(kP5Exit);
      case 78:
        words=groupsX;
        input=baseline::inputData(groupsX*a,false);
        m.field("inputs_per_group",a); m.field("subgroup",b==2);
        if(b==2) m.field("subgroup_size",subgroupSize);
        return b==0?module(kP5Halve):b==1?module(kP5Stride):module(kP5Subgroups);
      case 79:
        input=baseline::inputData(words*64,false);
        m.field("loads_per_lane",64); m.field("lookahead",a);
        switch(a){
          case 1: return module(kP5Ahead1);
          case 2: return module(kP5Ahead2);
          case 4: return module(kP5Ahead4);
          case 8: return module(kP5Ahead8);
          case 16: return module(kP5Ahead16);
          case 32: return module(kP5Ahead32);
          default: return VK_NULL_HANDLE;
        }
      case 80:
        groupsX=groupsY=1024/a; words=1024*1024;
        input=baseline::inputData(words,false);
        m.field("tile",a); m.field("shared_pitch",b?a+(b==2):0);
        m.field("read_bytes",words*4); m.field("write_bytes",words*4);
        return b?module(kP5Shared):module(kP5Direct);
      case 81:
        groupsX=words=1;
        rings();
        m.field("working_set_kib",a); m.field("line_bytes",64); m.field("loads_per_phase",16*a);
        return module(kP5Reuse);
      case 82:
        groupsX=64; words=4096;
        m.field("atomic_adds",words*32); m.field("counters",words); m.field("stride_words",a);
        return module(kP5Atomic);
      case 83:
        words=a*256; groupsX=words/local;
        input.resize(words);
        for(uint32_t i=0;i<words;i++) input[i]=p2::Batch::source(i);
        m.field("working_set_kib",a); m.field("read_produced",b);
        return module(kP5Produce);
      case 84:
        groupsX=words=a;
        input=baseline::inputData(words*32,false);
        m.field("block_bytes",128); m.field("blocks",a); m.field("probe_offset_bytes",b);
        return module(kP5Sector);
      default: return VK_NULL_HANDLE;
    }
  }

  const char* phase(uint32_t i)const{
    if(id==81){
      static constexpr const char* order[][3]={{"A1","A2","B"},{"A1","B","A2"},{"B","A1","A2"}};
      return order[b][i];
    }
    if(id==83) return i?"consume":"produce";
    return i?"second":"first";
  }

  uint32_t start(uint32_t i)const{
    return phase(i)[0]=='B'?a*256:0;
  }

  void metadata(Manifest& m,uint32_t uploads)const{
    uint32_t invocations=groupsX*groupsY*local;
    m.field("workload_submit",uploads); m.field("workload_submits",1);
    m.field("dispatches",phases); m.field("output_words",words*phases);
    m.field("groups_x",groupsX); m.field("groups_y",groupsY); m.field("local_size",local);
    m.field("invocations_per_dispatch",invocations); m.field("invocations",invocations*phases);
    if(phases==1) return;
    m.field("frames",1); m.field("command_buffers",1);
    m.fields<<",\n  \"command_map\": [";
    for(uint32_t i=0;i<phases;i++){
      if(i) m.fields<<",";
      m.fields<<"\n    {\"frame_id\": 0, \"submit_id\": "<<uploads
              <<", \"command_buffer_id\": 0, \"command_index\": "<<i
              <<", \"kind\": \"dispatch\", \"phase\": \""<<phase(i)<<"\"}";
    }
    m.fields<<"\n  ]";
  }

  bool check(const std::vector<Buffer>& outputs)const{
    Words ref(words);
    for(uint32_t k=0;k<phases;k++){
      for(uint32_t i=0;i<words;i++){
        switch(id){
          case 77: ref[i]=p2::Batch::chain(i,input[i%64]); break;
          case 78:
            for(uint32_t j=0;j<a;j++) ref[i]+=input[i*a+j];
            break;
          case 79:
            ref[i]=i;
            for(uint32_t j=0;j<64;j++) ref[i]=33*ref[i]+input[j*words+i];
            break;
          case 80: ref[i]=input[(i%1024)*1024+i/1024]; break;
          case 81:{
            uint32_t node=start(k),sum=0;
            for(uint32_t j=0;j<16*a;j++){
              node=input[node];
              sum=sum*33+node;
            }
            if(node!=start(k)) return false;
            ref[i]=sum;
            break;
          }
          case 82: ref[i]=32; break;
          case 83: ref[i]=k?p2::Batch::chain(input[i],1):input[i]; break;
          case 84: ref[i]=input[((i*2654435761u+17u)%a)*32+(k?b/4:0)]; break;
        }
      }
      if(!p3::verify(outputs[k],ref)) return false;
    }
    return true;
  }

  void dependency(VkCommandBuffer cb,Buffer produced)const{
    // Separate read-only probes need only execution order. Both variants
    // of 83 apply the same memory dependency to the producer's output.
    constexpr auto cs=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer=produced.buf; barrier.size=produced.size;
    vkCmdPipelineBarrier(cb,cs,cs,0,0,nullptr,id==83?1:0,&barrier,0,nullptr);
  }

  bool run(Manifest& m){
    auto shader=setup(m);
    if(!shader) return false;
    p3::Resources r;
    p3::Sets sets({{0,p3::storage,1,p3::cs},{1,p3::storage,1,p3::cs}},phases);
    std::vector<Buffer> outputs(phases);
    Buffer source;
    if(!input.empty()) source=r.upload(input);
    for(uint32_t k=0;k<phases;k++){
      outputs[k]=id==82?r.upload(Words(words),VK_BUFFER_USAGE_TRANSFER_SRC_BIT):r.output(words);
      sets.buffer(0,outputs[k],k);
      if(source.buf) sets.buffer(1,id==83 && b && k?outputs[0]:source,k);
    }
    VkSpecializationMapEntry entries[]={{0,0,4},{1,4,4}};
    uint32_t shape[]={a,a+(b==2)};
    VkSpecializationInfo spec{b?2u:1u,entries,sizeof(shape),shape};
    auto kernel=r.kernel(shader,sets.layout,false,id==80?&spec:nullptr);
    auto consumer=id==83?r.kernel(module(kP5Consume),sets.layout):kernel;
    auto cb=beginCmd();
    for(uint32_t k=0;k<phases;k++){
      if(k) dependency(cb,outputs[0]);
      auto pipe=k?consumer:kernel;
      p3::bind(cb,pipe,sets.sets[k],true);
      uint32_t pc[]={a,b};
      if(id==81){pc[0]=16*a; pc[1]=start(k);}
      if(id==84) pc[1]=k?b/4:0;
      vkCmdPushConstants(cb,pipe.layout,p3::cs,0,sizeof(pc),pc);
      vkCmdDispatch(cb,groupsX,groupsY,1);
    }
    submitWait(cb);
    metadata(m,r.uploads);
    return !baseline::opt.verify || check(outputs);
  }
};
} // namespace computeCases

static bool compute(Manifest& m){
  return computeCases::Job{}.run(m);
}
} // namespace p5
