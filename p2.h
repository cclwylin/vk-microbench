// SPDX-License-Identifier: MIT
#pragma once
#include "p2_spv.h"

namespace p2 {
using baseline::Manifest;
using baseline::module;
using std::to_string;

enum class Rendering { renderpass, core, khr };
enum class Queue { single, dual, compute, transfer };
enum class Sync { none, vs, ps, all, readVS, readPS, semaphore };
enum class Mix { alu, memory, texture };
enum class State { repeat, pipeline, descriptor, push };
struct Params {uint32_t vs=32,ps=32,cs=32,frame=0,base=0,bias=0;};
struct Case{
  uint32_t id;
  std::string name;
  Params params;
  Queue queue=Queue::single;
  Sync sync=Sync::none;
  Mix mix=Mix::alu;
  State state=State::repeat;
  uint32_t frames=1,slots=1,chunks=1;
  bool reverse=false,split=false;
  uint32_t leg=0,pattern=0,samples=1;
  bool spread=false,load=false,discard=false,transient=false;
  uint32_t renderPasses=0;
  Rendering rendering=Rendering::renderpass;
};
static Case test{};

static std::vector<Case> cases(){
  std::vector<Case> all;
  auto add=[&](uint32_t id,const std::string& name)->Case&{
    all.push_back({id,to_string(id)+"-"+name});
    return all.back();
  };
  for(uint32_t n:{8u,32u,128u}){
    auto& balanced=add(30,"balanced-"+to_string(n));
    balanced.frames=balanced.slots=4;
    balanced.params={n,n,n};
    if(n==32) continue;
    for(std::string stage:{"vs","ps","cs"}){
      auto& c=add(30,stage+"-"+to_string(n));
      c.frames=c.slots=4;
      if(stage=="vs") c.params.vs=n;
      if(stage=="ps") c.params.ps=n;
      if(stage=="cs") c.params.cs=n;
    }
  }
  for(auto mix:{Mix::alu,Mix::memory,Mix::texture}) for(bool split:{false,true})
    for(bool reverse:{false,true}){
      std::string label=mix==Mix::alu?"alu-alu":mix==Mix::memory?"alu-mem":"tex-mem";
      auto& c=add(31,label+(split?"-cross":"-same")+(reverse?"-ba":"-ab"));
      c.mix=mix; c.split=split; c.reverse=reverse; c.frames=split?2:1;
    }
  for(auto pair:{std::pair{"none",Sync::none},{"vs",Sync::vs},{"ps",Sync::ps},
                 {"all",Sync::all},{"read-vs",Sync::readVS},{"read-ps",Sync::readPS}})
    add(32,pair.first).sync=pair.second;
  for(auto q:{Queue::single,Queue::dual,Queue::compute,Queue::transfer}){
    std::string label=q==Queue::single?"single":q==Queue::dual?"dual":q==Queue::compute?"compute":"transfer";
    for(auto sync:{Sync::none,Sync::semaphore}){
      for(auto id:{33,37}){
        if(id==33?q==Queue::transfer:q==Queue::dual || q==Queue::compute) continue;
        auto& c=add(id,label+(sync==Sync::none?"-independent":"-dependent"));
        c.queue=q; c.sync=sync;
      }
    }
  }
  for(auto slots:{1,2,3,4}){
    auto& c=add(34,"slots-"+to_string(slots));
    c.slots=slots; c.frames=8;
  }
  add(35,"repeat");
  add(35,"pipeline").state=State::pipeline;
  add(35,"descriptor").state=State::descriptor;
  add(35,"push").state=State::push;
  for(auto n:{1,4,16}){
    auto& c=add(36,"chunks-"+to_string(n));
    c.chunks=n; c.params={1,1,128};
  }
  for(auto edge:{16,32,64}) for(auto delta:{-1,0,1}) for(bool spread:{false,true}){
    auto& c=add(38,std::string(spread?"spread-":"cluster-")+to_string(edge+delta));
    c.leg=edge+delta; c.spread=spread;
  }
  for(bool load:{false,true}) for(bool split:{false,true}) for(auto mode:{0,1,2}){
    std::string label=load?"load":"clear";
    auto& c=add(39,label+(split?"-split":"-single")+
                (mode==0?"-1x-store":mode==1?"-4x-store":"-4x-discard"));
    c.samples=mode?4:1; c.load=load; c.split=split; c.discard=mode==2;
  }
  auto& transient=add(39,"clear-single-4x-transient");
  transient.samples=4; transient.discard=transient.transient=true;
  add(40,"solid"); add(40,"gradient").pattern=1; add(40,"random").pattern=2;
  std::stable_sort(all.begin(),all.end(),[](const Case& a,const Case& b){return a.id<b.id;});
  return all;
}

static const char* renderingName(Rendering path){
  return path==Rendering::core?"dynamic":path==Rendering::khr?"dynamic-khr":"renderpass";
}

static bool select(){
  for(auto& c:cases()) if(c.name==baseline::opt.op){test=c; return true;}
  // Opt-in controls keep the original 82-case catalog intact.
  for(auto path:{Rendering::renderpass,Rendering::core,Rendering::khr}){
    for(uint32_t passes:{1u,4u,16u,64u}){
      std::string op="39-"+std::string(renderingName(path))+"-"+to_string(passes);
      if(op==baseline::opt.op){
        test={39,op};
        test.renderPasses=passes;
        test.rendering=path;
        return true;
      }
    }
  }
  return baseline::fail("use --list-p2 for presets or 39-{renderpass,dynamic,dynamic-khr}-{1,4,16,64}");
}

// Producer queue topology is part of the experiment. Never silently alias
// a requested second queue to the graphics queue.
static uint32_t family,index;
static bool configure(const std::vector<VkQueueFamilyProperties>& props,
                      VkDeviceQueueCreateInfo* queues,VkDeviceCreateInfo& device){
  family=C.qfam;
  index=0;
  if(test.queue==Queue::dual){
    constexpr auto required=VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
    for(uint32_t i=0;i<props.size();i++) if(props[i].queueCount>=2 &&
        (props[i].queueFlags&required)==required){
      family=C.qfam=queues[0].queueFamilyIndex=i;
      break;
    }
    if(props[family].queueCount<2) return false;
    queues[0].queueCount=2;
    index=1;
  }else if(test.queue!=Queue::single){
    bool copy=test.queue==Queue::transfer;
    for(uint32_t i=0;i<props.size();i++){
      auto bits=props[i].queueFlags;
      if(bits&VK_QUEUE_GRAPHICS_BIT) continue;
      if(copy?(!(bits&VK_QUEUE_TRANSFER_BIT) || (bits&VK_QUEUE_COMPUTE_BIT)):!(bits&VK_QUEUE_COMPUTE_BIT)) continue;
      family=i;
      queues[1]=queues[0]; queues[1].queueFamilyIndex=i;
      device.queueCreateInfoCount=2;
      return true;
    }
    return false;
  }
  return true;
}

static bool schedule(Manifest& m);
static bool tiles(Manifest& m);
static bool renderBoundaries(Manifest& m);
static bool run(){
  Manifest m;
  m.field("topic",test.id);
  bool ok=test.renderPasses?renderBoundaries(m):test.id<38?schedule(m):tiles(m);
  if(!ok) return baseline::fail("P2 workload or output check failed");
  return m.write();
}
} // namespace p2
