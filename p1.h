// SPDX-License-Identifier: MIT
#pragma once
#include "p1_compute_spv.h"

namespace p1 {
using baseline::module;
using baseline::Manifest;
using std::to_string;

struct Case{
  uint32_t id=0;
  std::string name;
  uint32_t a=0,b=0,c=0;
};
static Case selected;
static uint32_t wave=32;

// Keep the CLI, runner and application on one list of fixed workloads.
static std::vector<Case> cases(){
  std::vector<Case> all;
  auto add=[&](uint32_t id,std::string name,uint32_t a=0,uint32_t b=0,uint32_t c=0){
    all.push_back({id,to_string(id)+"-"+name,a,b,c});
  };
  add(11,"fp16"); add(11,"fp32",1); add(11,"int32",2); add(11,"mixed",3);
  uint32_t op=4;
  for(std::string fn:{"rcp","rsqrt","sin","exp2"}){
    for(auto n:{1,4}) add(12,fn+"-c"+to_string(n),op,n);
    op++;
  }
  for(auto n:{1,4,8}) for(auto bytes:{256,4096,16384})
    add(13,"vec"+to_string(n)+"-shared"+to_string(bytes),n,bytes/4);
  add(14,"uniform"); add(14,"half",1); add(14,"odd",2); add(14,"random",3);
  for(auto stride:{4,8,16,64,128}) for(auto off:{0,4,16})
    add(15,"stride"+to_string(stride)+"-offset"+to_string(off),stride/4,off/4);
  add(16,"hot",1); add(16,"rotate",4); add(16,"evict",256);
  for(auto lines:{1,4,16}) for(auto step:{1,2,4})
    add(17,"lines"+to_string(lines)+"-pages"+to_string(step),lines,step);
  for(auto n:{0,1,2,4,8,16,32,33}) add(18,"stride"+to_string(n),n);
  for(auto shared:{0,1}){
    std::string prefix=shared?"shared-":"ssbo-";
    add(19,prefix+"lane",1,shared); add(19,prefix+"wave",wave,shared);
    add(19,prefix+"group",64,shared);
  }
  add(19,"ssbo-global",4096);
  for(auto n:{0,1,4,16}) for(auto skew:{0,1})
    add(20,std::string(skew?"skew-":"even-")+to_string(n),n,skew);
  for(auto size:{1,2,4,8,16}){
    add(21,"list-"+to_string(size),size,0);
    add(21,"strip-"+to_string(size),size,1);
    add(21,"indexed-"+to_string(size),size,2);
  }
  for(auto attrs:{1,2,4}) for(auto stride:{8,16,32,64}){
    if(stride>=attrs*8) add(22,"aos"+to_string(attrs)+"-s"+to_string(stride),attrs,stride,1);
    if(attrs>1) add(22,"soa"+to_string(attrs)+"-s"+to_string(stride),attrs,stride,2);
  }
  for(auto dist:{1,16,256}) add(22,"reuse-"+to_string(dist),1,8,dist+2);
  uint32_t shape=0;
  for(auto label:{"front","back","outside","clip","degenerate","subpixel"}) add(23,label,shape++);
  for(auto ratio:{1,2,4}) for(auto phase:{0,1}) for(auto pitch:{16,32})
    add(24,"aspect"+to_string(ratio*ratio)+"-q"+to_string(phase)+"-pitch"+to_string(pitch),ratio,phase,pitch);
  for(auto nearFirst:{0,1}) for(auto percent:{0,50,100}){
    uint32_t variant=0;
    for(auto label:{"plain","discard","depth"})
      add(25,std::string(nearFirst?"near-":"far-")+to_string(percent)+"-"+label,nearFirst,percent,variant++);
  }
  for(auto colors:{1,2,4}) for(auto msaa:{1,4}) for(auto flags:{0,1,2,3})
    add(26,"mrt"+to_string(colors)+(flags&1?"-rgba16f":"-rgba8")+(flags&2?"-blend":"-opaque")+
        "-ms"+to_string(msaa),colors,msaa,flags);
  for(auto size:{256,1024,4096}) for(auto linear:{0,1})
    add(27,to_string(size)+(linear?"-linear":"-nearest"),size,linear);
  add(28,"fixed"); add(28,"dependent",1);
  for(auto lod:{0,1,2}) for(auto tri:{0,1}){
    for(auto pattern:{0,2,3})
      add(29,std::string(pattern==0?"row":pattern==2?"column":"random")+"-lod"+to_string(lod)+
          (tri?"-trilinear":"-linear"),pattern,lod,tri);
  }
  return all;
}

static bool select(){
  const auto& op=baseline::opt.op;
  for(const auto& c:cases()) if(c.name==op){selected=c; return true;}
  // Extra sweeps are opt-in and do not expand the fixed preset catalog.
  if(op.rfind("14-prefix-",0)==0){
    for(uint32_t n=0;n<=wave;n++) if(op=="14-prefix-"+to_string(n)){
      selected={14,op,n,0,1};
      return true;
    }
    return baseline::fail("14-prefix-N requires 0 <= N <= --wave-size");
  }
  if(op.rfind("18-stride",0)==0){
    // shared.comp reads through word 63*stride+31 in a 64*33-word tile.
    for(uint32_t n=0;n<=33;n++) if(op=="18-stride"+to_string(n)){
      selected={18,op,n};
      return true;
    }
    return baseline::fail("shared stride must be an integer from 0 to 33 words");
  }
  for(uint32_t shared:{0u,1u}){
    std::string prefix=shared?"19-shared-fan-":"19-ssbo-fan-";
    if(op.rfind(prefix,0)!=0) continue;
    for(uint32_t n=1;n<=64;n++) if(op==prefix+to_string(n)){
      selected={19,op,n,shared};
      return true;
    }
    return baseline::fail("atomic fan-in must be an integer from 1 to 64");
  }
  return baseline::fail("use --list-p1 to select a P1 --op");
}

static bool half(){return selected.id==11 && selected.a==0;}

struct Compute{
  Case test=selected;
  uint32_t x=64,y=1,local=64,commands=1,steps=0,outputWords=4096;
  std::vector<uint32_t> input;
  bool clear=false;

  bool setup(Manifest& m){
    auto [id,name,a,b,c]=test;
    uint32_t words=0;
    switch(id){
      case 11: m.field("ops_per_lane",64); break;
      case 12: m.field("ops_per_lane",64); m.field("chains",b); break;
      case 13: m.field("live_vec4",a); m.field("shared_bytes",4*b); break;
      case 14:
        m.field("logical_wave",wave);
        if(c) m.field("first_branch_lanes",a);
        break;
      case 15: words=4096*a+b; m.field("stride_bytes",a*4); m.field("offset_bytes",b*4); break;
      case 16: x=128; outputWords=8192; words=a*8192; m.field("planes",a);
               m.field("loads_per_lane",256); break;
      case 17: words=4096/a*b*1024; m.field("lines_per_page",a); m.field("page_stride",b); break;
      case 18:
        m.field("stride_words",a); m.field("stride_bytes",4*a);
        m.field("loads_per_lane",32); m.field("shared_bytes",64*33*4); break;
      case 19:{
        clear=!b;
        const uint32_t scope=b?local:x*local;
        m.field("fan_in",a); m.field("atomic_adds",x*local*32);
        m.field("scope_lanes",scope); m.field("full_counters_per_scope",scope/a);
        m.field("tail_lanes",scope%a); break;
      }
      case 20: m.field("barriers",a); m.field("skew",b); break;
    }
    if(words){
      if(words*4u>C.props.limits.maxStorageBufferRange) return baseline::fail("input exceeds maxStorageBufferRange");
      input=baseline::inputData(words,false);
      m.field("buffer_bytes",words*4);
    }
    m.field("groups_x",x); m.field("local_size",local); m.field("invocations",x*local);
    return true;
  }

  std::vector<uint32_t> specialization() const{
    auto [id,name,a,b,c]=test;
    if(half()) return {64};
    if(id>=15 && id<=17) return {64,id,a,b};
    if(id==18 || id==19) return {64,a};
    if(id==11) b=1;
    if(id==14) b=wave;
    return {64,a,b};
  }

  VkShaderModule createShader() const{
    switch(test.id){
      case 11: case 12: return half()?module(kHalf):module(kAlu);
      case 13: return module(kPressure);
      case 14: return test.c?module(kBranchPrefix):module(kBranch);
      case 15: case 16: case 17: return module(kAccess);
      case 18: return module(kShared);
      case 19: return test.b?module(kLocalAtomic):module(kAtomic);
      default: return module(kSync);
    }
  }

  bool check(const uint32_t* data) const{
    auto [id,name,a,b,c]=test;
    for(uint32_t i=0;i<outputWords;i++){
      uint32_t lane=i%64, expected=0, bits=data[i];
      float ref=0;
      switch(id){
        case 11:{
          uint32_t n=i;
          ref=(1+(i&255))/256.f;
          for(int j=0;j<(a==3?32:64);j++){
            ref=ref*0.984375f+0.03125f;
            n=n*1664525u+1013904223u;
          }
          if(a==2) expected=n;
          if(a==3) bits^=n;
          break;
        }
        case 12:
          for(uint32_t k=0;k<b;k++){
            float v=(1+(i&255))/256.f+0.25f*k;
            for(uint32_t j=0;j<64/b;j++)
              v=a==4?1/(1+v):a==5?1/std::sqrt(1+v):a==6?std::sin(0.5f*v+0.5f):std::exp2(-v);
            ref+=v;
          }
          break;
        case 13:{
          uint32_t j=(i*17+1)%b;
          bits^=(i-lane)+(j%64)+j;
          for(uint32_t k=0;k<4*a;k++){
            float v=lane+k*0.25f;
            for(uint32_t it=0;it<128/a;it++) v=v*0.9921875f+0.0625f;
            ref+=v;
          }
          break;
        }
        case 14:{
          bool first=c?i%wave<a:a==0?(i/wave)%2==0:a==1?i%wave<wave/2:a==2?i%2==0:
                     ((i*2654435761u)^(i*780291637u))<0x80000000u;
          expected=i;
          for(int j=0;j<64;j++) expected=first?expected*1664525u+1013904223u:(expected+17u)*22695477u;
          break;
        }
        case 15: expected=input[i*a+b]; break;
        case 16:
          for(uint32_t j=0;j<256;j++) expected+=input[i+8192*((a==256 && j==255)?0:j%a)];
          break;
        case 17: expected=input[(i/a)*b*1024+(i%a)*16]; break;
        case 18: expected=32*lane*a+528; break;
        case 19:{
          // Shared counters restart per workgroup. SSBO counters can span
          // workgroups. The final counter may have a partial group.
          const uint32_t scope=b?local:x*local, first=(b?lane:i)*a;
          if(first<scope) expected=32*std::min(a,scope-first);
          break;
        }
        case 20:
          expected=i;
          for(int j=0;j<(b?(lane<32?32:96):64);j++) expected=expected*1664525u+1013904223u;
          break;
      }
      if(id<=13 && !(id==11 && a==2)){
        float value;
        memcpy(&value,&bits,4);
        if(!std::isfinite(value) || std::abs(value-ref)>(half()?0.015f:0.0005f)*std::max(1.f,ref))
          return false;
      }else if(bits!=expected) return false;
    }
    return true;
  }
};

static bool graphics(Manifest& m);
static bool run(){
  Manifest m;
  m.field("topic",selected.id);
  m.field("workload_submits",1);
  bool ok=selected.id<=20?baseline::dispatch<Compute>(m):graphics(m);
  return ok && m.write();
}
} // namespace p1
