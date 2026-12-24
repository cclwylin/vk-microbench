// SPDX-License-Identifier: MIT
#pragma once

namespace p5 {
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
static uint32_t subgroupSize=0;

static std::vector<Case> cases(){
  std::vector<Case> all;
  auto add=[&](uint32_t id,std::string label,uint32_t a=0,uint32_t b=0,uint32_t c=0){
    all.push_back({id,to_string(id)+"-"+label,a,b,c});
  };

  const std::string stages[]={"uniform","vs","ps","cs"};
  for(unsigned stage=0;stage<4;stage++) for(auto serial:{0,1})
    add(73,stages[stage]+(serial?"-serial":"-free"),stage,serial);
  for(auto ps:{0,1}) for(auto image:{0,1}) for(auto history:{0,1})
    add(74,std::string(ps?"ps":"vs")+(image?"-image":"-copy")+(history?"-history":"-copy"),
        ps,image,history);
  for(auto consumer:{2,5,8}) for(auto late:{0,1})
    add(75,"draw"+to_string(consumer)+(late?"-late":"-early"),consumer,late);
  for(auto ps:{0,1}) for(auto skew:{0,1}) for(auto late:{0,1})
    add(76,std::string(ps?"ps-first":"vs-first")+(skew?"-skew":"-even")+(late?"-late":"-early"),
        ps,skew,late);

  const std::string loops[]={"uniform","contiguous","even","shuffled"};
  for(unsigned i=0;i<4;i++) add(77,loops[i],i);
  const std::string reductions[]={"halve","stride","subgroup"};
  for(auto count:{64,256}) for(unsigned i=0;i<3;i++)
    add(78,to_string(count)+"-"+reductions[i],count,i);
  for(auto n:{1,2,4,8,16,32}) add(79,"ahead-"+to_string(n),n);
  const std::string transposes[]={"direct","shared","padded"};
  for(auto side:{8,16,32}) for(unsigned i=0;i<3;i++)
    add(80,to_string(side)+"-"+transposes[i],side,i);

  const std::string sequences[]={"aab","aba","baa"};
  for(auto kib:{64,512,4096}) for(unsigned i=0;i<3;i++)
    add(81,to_string(kib)+"k-"+sequences[i],kib,i);
  for(auto stride:{1,4,16,64}) add(82,"stride-"+to_string(stride),stride);
  for(auto kib:{64,1024,8192}) for(auto real:{0,1})
    add(83,to_string(kib)+(real?"k-written":"k-prefill"),kib,real);
  for(auto groups:{256,4096}) for(auto offset:{0,4,16,32,64})
    add(84,to_string(groups)+"-offset"+to_string(offset),groups,offset);

  for(auto bytes:{16,64}) for(auto vertex:{0,1})
    add(85,to_string(bytes)+(vertex?"-vertex":"-instance"),bytes,vertex);
  for(auto offset:{0,1,8}) for(auto tight:{0,1})
    add(86,"offset"+to_string(offset)+(tight?"-tight":"-full"),offset,tight);
  for(auto mask:{1,5,15}) for(auto ps:{0,1})
    add(87,"mask"+to_string(mask)+(ps?"-ps":"-pipeline"),mask,ps);
  const std::string orders[]={"block","row","column"};
  for(unsigned i=0;i<3;i++) for(auto atlas:{0,1})
    add(88,orders[i]+(atlas?"-atlas":"-array"),i,atlas);
  return all;
}

static bool select(){
  for(const auto& item:cases()) if(item.name==baseline::opt.op){test=item; return true;}
  return baseline::fail("use --list-p5 to select a P5 --op");
}
static uint32_t api(){
  return test.id==78 && test.b==2?VK_API_VERSION_1_1:VK_API_VERSION_1_0;
}
static VkQueueFlags queues(){
  if(test.id<=76) return VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
  return test.id<=84?VK_QUEUE_COMPUTE_BIT:VK_QUEUE_GRAPHICS_BIT;
}
static const char* configure(){
  if(api()==VK_API_VERSION_1_1){
    if(C.props.apiVersion<api()) return "Vulkan 1.1 subgroup queries unavailable";
    VkPhysicalDeviceSubgroupProperties sg{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    props.pNext=&sg;
    vkGetPhysicalDeviceProperties2(C.phys,&props);
    subgroupSize=sg.subgroupSize;
    constexpr auto ops=VK_SUBGROUP_FEATURE_BASIC_BIT|VK_SUBGROUP_FEATURE_ARITHMETIC_BIT;
    if(!(sg.supportedStages&VK_SHADER_STAGE_COMPUTE_BIT) || (sg.supportedOperations&ops)!=ops)
      return "compute subgroup arithmetic unavailable";
  }
  if(test.id==87){
    const auto& limits=C.props.limits;
    VkImageFormatProperties props{};
    if(vkGetPhysicalDeviceImageFormatProperties(C.phys,p3::rgba,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,
          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,0,&props)!=VK_SUCCESS ||
       !(props.sampleCounts & limits.framebufferColorSampleCounts & limits.sampledImageColorSampleCounts &
         VK_SAMPLE_COUNT_4_BIT)) return "sampled 4x RGBA8 color attachments unavailable";
  }
  return nullptr;
}

static bool schedule(Manifest& m);
static bool compute(Manifest& m);
static bool graphics(Manifest& m);
static bool run(){
  Manifest m;
  m.field("topic",test.id);
  bool ok=test.id<=76?schedule(m):test.id<=84?compute(m):graphics(m);
  if(!ok) return baseline::fail("P5 workload or output check failed");
  return m.write();
}
} // namespace p5
