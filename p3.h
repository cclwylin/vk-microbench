// SPDX-License-Identifier: MIT
#pragma once
#include "p3_spv.h"
#include <numeric>

namespace p3 {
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
static std::string offsetsFile;
static uint32_t width=0;

static std::vector<Case> cases(){
  std::vector<Case> all;
  auto add=[&](uint32_t id,std::string name,uint32_t a=0,uint32_t b=0,uint32_t c=0){
    all.push_back({id,to_string(id)+"-"+name,a,b,c});
  };
  for(auto ps:{0,1}){
    uint32_t mode=0;
    for(auto label:{"independent","execution","precise","all"})
      add(41,std::string(ps?"ps-":"vs-")+label,ps,mode++);
  }
  add(42,"graphics");
  for(auto stream:{0,1}){
    uint32_t mode=1;
    for(auto label:{"solo","serial","pair"})
      add(42,std::string(stream?"stream-":"alu-")+label,stream,mode++);
  }
  uint32_t n=0;
  for(auto label:{"even","head","tail","spread"}) add(43,label,n++);
  for(auto cs:{0,1}){
    n=0;
    for(auto label:{"direct","prefilled","generated"})
      add(44,std::string(cs?"dispatch-":"draw-")+label,cs,n++);
  }
  for(auto factor:{1,4,16,64}) add(45,"unroll-"+to_string(factor),factor);
  for(auto shared:{0,1}) for(auto mask:{1,2,0})
    add(46,std::string(shared?"shared-":"shuffle-")+(mask?to_string(mask):"half"),mask,shared);
  for(auto count:{1,4,8}){
    n=0;
    for(auto mode:{"flat","noperspective","smooth"}) add(47,std::string(mode)+"-"+to_string(count),count,n++);
  }
  add(48,"fixed",1);
  for(auto count:{4,16}) for(auto stripe:{0,1})
    add(48,std::string(stripe?"striped-":"grouped-")+to_string(count),count,stripe);
  for(auto kib:{64,8192}) for(auto chains:{1,2,4,8})
    add(49,to_string(kib)+"k-c"+to_string(chains),kib,chains);
  for(auto lines:{4,8,16,32}) for(auto spread:{0,1})
    add(50,std::string(spread?"spread-":"same-")+to_string(lines),lines,spread);
  add(51,"row"); add(51,"alternate",1); add(51,"banks",2);
  for(auto burst:{1,4,16}) add(52,"burst-"+to_string(burst),burst);
  for(auto cs:{0,1}) for(auto general:{0,1}) for(auto broad:{0,1})
    add(53,std::string(cs?"cs":"ps")+(general?"-general":"-readonly")+
        (broad?"-all":"-precise"),cs,general,broad);
  for(auto half:{0,1}) for(auto split:{0,1})
    add(54,std::string(split?"fetch-":"subpass-")+(half?"rgba16f":"rgba8"),half,split);
  add(55,"off"); add(55,"half",50); add(55,"full",100);
  n=0;
  for(auto label:{"pass","reject","half","checker"}) add(56,label,n++);
  return all;
}

static bool select(){
  for(auto& c:cases()) if(c.name==baseline::opt.op){test=c; return true;}
  return baseline::fail("use --list-p3 to select a P3 --op");
}

static uint32_t api(){
  return test.id==46?VK_API_VERSION_1_3:test.id==48?VK_API_VERSION_1_2:VK_API_VERSION_1_0;
}
static VkQueueFlags queues(){
  if(test.id==41 || test.id==42 || test.id==44 || (test.id==53 && test.a))
    return VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
  if(test.id==47 || test.id>=53) return VK_QUEUE_GRAPHICS_BIT;
  return VK_QUEUE_COMPUTE_BIT;
}

static const char* configure(VkDeviceCreateInfo& device,VkPhysicalDeviceFeatures& enabled){
  if(C.props.apiVersion<api()) return "requires newer Vulkan API";
  VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  if(test.id==46){
    VkPhysicalDeviceSubgroupProperties sg{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    props.pNext=&sg;
    vkGetPhysicalDeviceProperties2(C.phys,&props);
    width=sg.subgroupSize;
    static VkPhysicalDeviceSubgroupSizeControlFeatures full{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES};
    features.pNext=&full;
    vkGetPhysicalDeviceFeatures2(C.phys,&features);
    if(!(sg.supportedStages&VK_SHADER_STAGE_COMPUTE_BIT) ||
       !(sg.supportedOperations&VK_SUBGROUP_FEATURE_SHUFFLE_BIT) || !full.computeFullSubgroups ||
       width<8 || 128%width) return "needs full compute subgroups with shuffle and width >= 8";
    full.subgroupSizeControl=VK_FALSE;
    device.pNext=&full;
  }else if(test.id==48){
    static VkPhysicalDeviceDescriptorIndexingFeatures indexing{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
    features.pNext=&indexing;
    vkGetPhysicalDeviceFeatures2(C.phys,&features);
    if(!indexing.shaderStorageBufferArrayNonUniformIndexing ||
       C.props.limits.maxPerStageDescriptorStorageBuffers<17 ||
       C.props.limits.maxDescriptorSetStorageBuffers<17) return "needs nonuniform indexing and 17 SSBOs";
    indexing={VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES};
    indexing.shaderStorageBufferArrayNonUniformIndexing=VK_TRUE;
    device.pNext=&indexing;
  }else if(test.id==55){
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(C.phys,&supported);
    if(test.a && !supported.sampleRateShading) return "sampleRateShading unavailable";
    if(!(C.props.limits.framebufferColorSampleCounts&VK_SAMPLE_COUNT_4_BIT)) return "4x MSAA unavailable";
    enabled.sampleRateShading=test.a!=0;
  }else if(test.id==56){
    VkImageFormatProperties props{};
    if(vkGetPhysicalDeviceImageFormatProperties(C.phys,VK_FORMAT_S8_UINT,VK_IMAGE_TYPE_2D,
          VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|
          VK_IMAGE_USAGE_TRANSFER_DST_BIT,0,&props)!=VK_SUCCESS) return "S8 stencil unavailable";
  }
  return nullptr;
}

static bool compute(Manifest& m);
static bool schedule(Manifest& m);
static bool graphics(Manifest& m);
static bool run(){
  Manifest m;
  m.field("topic",test.id); m.field("queue_family",C.qfam);
  m.field("workload_submits",test.id==41?4:1);
  bool ok=test.id==41 || test.id==42 || test.id==44?schedule(m):
          test.id==47 || test.id>=53?graphics(m):compute(m);
  if(!ok) return baseline::fail("P3 workload or output check failed");
  return m.write();
}
} // namespace p3
