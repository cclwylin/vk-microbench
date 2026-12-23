// SPDX-License-Identifier: MIT
#pragma once

namespace p4 {
using baseline::Manifest;
using baseline::module;
using std::to_string;
using Words=std::vector<uint32_t>;
struct Case{
  uint32_t id;
  std::string name;
  uint32_t a,b,c;
};
static Case test{};
static uint32_t width=0;

static std::vector<Case> cases(){
  std::vector<Case> all;
  auto add=[&](uint32_t id,std::string name,uint32_t a=0,uint32_t b=0,uint32_t c=0){
    all.push_back({id,to_string(id)+"-"+name,a,b,c});
  };
  uint32_t stage=0;
  for(std::string label:{"balanced","vs","ps","cs"}){
    for(auto serial:{0,1}) add(57,label+(serial?"-serial":"-free"),stage,serial);
    stage++;
  }
  for(auto ps:{0,1}) for(auto lag:{1,2,4}) for(auto event:{0,1})
    add(58,std::string(ps?"ps-d":"vs-d")+to_string(lag)+(event?"-event":"-barrier"),ps,lag,event);
  for(auto count:{1,4,16}) for(auto broad:{0,1})
    add(59,"batch"+to_string(count)+(broad?"-all":"-precise"),count,broad);
  for(auto cb:{1,4,16}) for(auto submits:{1,4,16})
    if(cb==16 || submits==1) add(60,"cb"+to_string(cb)+"-submit"+to_string(submits),cb,submits);
  for(auto kib:{64,8192}) for(auto gap:{0,4,16,64})
    add(61,to_string(kib)+"k-gap"+to_string(gap),kib,gap);
  for(auto n:{1,2}) for(auto delta:{0,1,2})
    add(62,to_string(n)+"w"+(delta==0?"-minus1":delta==2?"-plus1":""),n,delta);
  uint32_t mask=0;
  for(std::string label:{"eighth","half","even","all"}){
    for(auto ballot:{0,1}) add(63,label+(ballot?"-ballot":"-lane"),mask,ballot);
    mask++;
  }
  uint32_t scope=0;
  for(std::string label:{"lane","group","global"}){
    for(auto use:{0,1}) add(64,label+(use?"-use":"-discard"),scope,use);
    scope++;
  }
  uint32_t path=0;
  for(std::string label:{"ubo","ssbo","texel"}){
    uint32_t pattern=0;
    for(auto mode:{"same","linear","permuted"}) add(65,label+"-"+mode,path,pattern++);
    path++;
  }
  for(auto words:{1,4,8,16}) add(66,"words-"+to_string(words),words);
  for(auto x:{8,16,32}){
    uint32_t order=0;
    for(auto mode:{"row","column","block"}) add(67,to_string(x)+"x"+to_string(64/x)+"-"+mode,x,order++);
  }
  for(auto groups:{1,2,4,8}) add(68,"groups-"+to_string(groups),groups);
  add(69,"half");
  for(auto edge:{16,4,1}) add(69,"checker-"+to_string(edge),edge);
  for(auto burst:{1,4,16}) for(auto blend:{0,1})
    add(70,"burst"+to_string(burst)+(blend?"-blend":"-opaque"),burst,blend);
  for(auto fetch:{0,1}) for(auto random:{0,1})
    add(71,std::string(fetch?"fetch":"gather")+(random?"-random":"-adjacent"),fetch,random);
  uint32_t format=0;
  for(std::string label:{"rgba8","bc1","etc2","astc"}){
    for(auto linear:{0,1}) add(72,label+(linear?"-linear":"-nearest"),format,linear);
    format++;
  }
  return all;
}

static bool select(){
  for(const auto& item:cases()) if(item.name==baseline::opt.op){test=item; return true;}
  return baseline::fail("use --list-p4 to select a P4 --op");
}
static uint32_t api(){
  return test.id==62 || (test.id==63 && test.b)?VK_API_VERSION_1_1:VK_API_VERSION_1_0;
}
static VkQueueFlags queues(){
  if(test.id<=60) return VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
  return test.id<=68?VK_QUEUE_COMPUTE_BIT:VK_QUEUE_GRAPHICS_BIT;
}

static const char* configure(VkPhysicalDeviceFeatures& enabled){
  if(C.props.apiVersion<api()) return "Vulkan 1.1 subgroup queries unavailable";
  if(api()==VK_API_VERSION_1_1){
    VkPhysicalDeviceSubgroupProperties sg{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    props.pNext=&sg;
    vkGetPhysicalDeviceProperties2(C.phys,&props);
    width=sg.subgroupSize;
    if(!(sg.supportedStages&VK_SHADER_STAGE_COMPUTE_BIT) ||
       !(sg.supportedOperations&VK_SUBGROUP_FEATURE_BASIC_BIT)) return "compute subgroups unavailable";
    if(test.id==63 && !(sg.supportedOperations&VK_SUBGROUP_FEATURE_BALLOT_BIT))
      return "subgroup ballot unavailable";
    if(test.id==62){
      const auto& limits=C.props.limits;
      uint32_t local=width*test.a+test.b-1;
      if(!local || local>limits.maxComputeWorkGroupSize[0] || local>limits.maxComputeWorkGroupInvocations)
        return "local size outside device limits";
    }
  }
  if(test.id==65 && test.a==2){
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(C.phys,VK_FORMAT_R32G32B32A32_UINT,&props);
    if(!(props.bufferFeatures&VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT))
      return "RGBA32_UINT texel buffers unavailable";
  }
  if(test.id==69){
    VkImageFormatProperties props{};
    if(vkGetPhysicalDeviceImageFormatProperties(C.phys,VK_FORMAT_D32_SFLOAT,VK_IMAGE_TYPE_2D,
        VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|
        VK_IMAGE_USAGE_TRANSFER_DST_BIT,0,&props)!=VK_SUCCESS) return "D32 transfer unavailable";
  }
  if(test.id==72){
    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures(C.phys,&features);
    if(test.a==1){
      if(!features.textureCompressionBC) return "BC compression unavailable";
      enabled.textureCompressionBC=VK_TRUE;
    }else if(test.a==2){
      if(!features.textureCompressionETC2) return "ETC2 compression unavailable";
      enabled.textureCompressionETC2=VK_TRUE;
    }else if(test.a==3){
      if(!features.textureCompressionASTC_LDR) return "ASTC LDR unavailable";
      enabled.textureCompressionASTC_LDR=VK_TRUE;
    }
    constexpr VkFormat formats[]={VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_BC1_RGB_UNORM_BLOCK,
                                  VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK,VK_FORMAT_ASTC_4x4_UNORM_BLOCK};
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(C.phys,formats[test.a],&props);
    auto flags=props.optimalTilingFeatures;
    if(!(flags&VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ||
       (test.b && !(flags&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)))
      return "texture format/filter unavailable";
  }
  return nullptr;
}

static bool schedule(Manifest& m);
static bool compute(Manifest& m);
static bool graphics(Manifest& m);
static bool run(){
  Manifest m;
  m.field("topic",test.id); m.field("queue_family",C.qfam);
  bool ok=test.id<=60?schedule(m):test.id<=68?compute(m):graphics(m);
  if(!ok) return baseline::fail("P4 workload or output check failed");
  return m.write();
}
} // namespace p4
