// SPDX-License-Identifier: MIT
#pragma once

namespace p6 {
using baseline::Manifest;
using baseline::module;
using std::to_string;
struct Case{
  uint32_t id;
  std::string name;
  uint32_t a,b,c;
};
static Case test{};

static std::vector<Case> cases(){
  std::vector<Case> all;
  auto add=[&](uint32_t id,std::string label,uint32_t a=0,uint32_t b=0,uint32_t c=0){
    all.push_back({id,to_string(id)+"-"+label,a,b,c});
  };

  // 89: coherent primary rays, scene triangle count sweep (grid plane).
  for(auto n:{16,64,256,512}) add(89,to_string(2*n*n)+"tris",n);
  // 90: ray coherence at a fixed scene and ray count.
  const std::string coherence[]={"coherent","jitter","random","bounce"};
  for(unsigned i=0;i<4;i++) add(90,coherence[i],i);
  // 91: closest-hit vs terminate-on-first-hit, hit-heavy vs miss-heavy.
  for(auto any:{0,1}) for(auto quarter:{0,1})
    add(91,std::string(any?"any":"closest")+(quarter?"-quarter":"-full"),any,quarter);
  // 92: opaque geometry vs alpha-tested candidates at accept densities.
  add(92,"opaque",100);
  for(auto density:{75,50,25}) add(92,"alpha"+to_string(density),density);
  // 93: TLAS instance count sweep at a fixed total triangle count.
  for(auto instances:{1,16,256,4096}) add(93,to_string(instances)+"inst",instances);
  // 94: acceleration structure build, rebuild and update in the capture.
  const std::string builds[]={"build","rebuild","update","animated"};
  for(unsigned i=0;i<4;i++) add(94,builds[i],i);
  // 95: the same scene and rays through ray query and the ray pipeline.
  add(95,"query",0);
  add(95,"pipeline",1);
  add(95,"pipeline-anyhit",2);
  // 96: scene layouts that change BVH shape at a fixed triangle count.
  const std::string layouts[]={"grid","clustered","longthin","overlap"};
  for(unsigned i=0;i<4;i++) add(96,layouts[i],i);
  return all;
}

static bool select(){
  for(const auto& item:cases()) if(item.name==baseline::opt.op){test=item; return true;}
  return baseline::fail("use --list-p6 to select a P6 --op");
}
static uint32_t api(){ return VK_API_VERSION_1_2; }
static VkQueueFlags queues(){ return VK_QUEUE_COMPUTE_BIT; }
static bool pipeline(){ return test.id==95 && test.a>0; }

// Extension and feature state lives until vkCreateDevice consumes it.
static VkPhysicalDeviceBufferDeviceAddressFeatures bufferAddress{
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
static VkPhysicalDeviceAccelerationStructureFeaturesKHR accelFeatures{
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
static VkPhysicalDeviceRayQueryFeaturesKHR rayQueryFeatures{
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
static VkPhysicalDeviceRayTracingPipelineFeaturesKHR pipelineFeatures{
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
static std::vector<const char*> extensions;

static bool hasExtension(const char* name){
  uint32_t count=0;
  vkEnumerateDeviceExtensionProperties(C.phys,nullptr,&count,nullptr);
  std::vector<VkExtensionProperties> props(count);
  vkEnumerateDeviceExtensionProperties(C.phys,nullptr,&count,props.data());
  for(auto& prop:props) if(!strcmp(prop.extensionName,name)) return true;
  return false;
}

static const char* configure(VkDeviceCreateInfo& dci,VkPhysicalDeviceFeatures&){
  if(C.props.apiVersion<VK_API_VERSION_1_2)
    return "P6 needs Vulkan 1.2 buffer device address";
  extensions={VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
              VK_KHR_RAY_QUERY_EXTENSION_NAME,
              VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};
  if(pipeline()){
    extensions.push_back(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
    extensions.push_back(VK_KHR_SPIRV_1_4_EXTENSION_NAME);
    extensions.push_back(VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME);
  }
  for(auto* name:extensions)
    if(!hasExtension(name)) return "ray tracing extensions unavailable";

  VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  supported.pNext=&bufferAddress;
  bufferAddress.pNext=&accelFeatures;
  accelFeatures.pNext=&rayQueryFeatures;
  rayQueryFeatures.pNext=pipeline()?&pipelineFeatures:nullptr;
  vkGetPhysicalDeviceFeatures2(C.phys,&supported);
  if(!bufferAddress.bufferDeviceAddress) return "bufferDeviceAddress unavailable";
  if(!accelFeatures.accelerationStructure) return "accelerationStructure unavailable";
  if(!rayQueryFeatures.rayQuery) return "rayQuery unavailable";
  if(pipeline() && !pipelineFeatures.rayTracingPipeline)
    return "rayTracingPipeline unavailable";
  // Enable only the features this suite uses.
  bufferAddress.bufferDeviceAddressCaptureReplay=VK_FALSE;
  bufferAddress.bufferDeviceAddressMultiDevice=VK_FALSE;
  accelFeatures.accelerationStructureCaptureReplay=VK_FALSE;
  accelFeatures.accelerationStructureIndirectBuild=VK_FALSE;
  accelFeatures.accelerationStructureHostCommands=VK_FALSE;
  accelFeatures.descriptorBindingAccelerationStructureUpdateAfterBind=VK_FALSE;
  pipelineFeatures.rayTracingPipelineShaderGroupHandleCaptureReplay=VK_FALSE;
  pipelineFeatures.rayTracingPipelineShaderGroupHandleCaptureReplayMixed=VK_FALSE;
  pipelineFeatures.rayTracingPipelineTraceRaysIndirect=VK_FALSE;
  pipelineFeatures.rayTraversalPrimitiveCulling=VK_FALSE;
  dci.enabledExtensionCount=(uint32_t)extensions.size();
  dci.ppEnabledExtensionNames=extensions.data();
  dci.pNext=&bufferAddress;
  return nullptr;
}

static bool runRt(Manifest& m);
static bool run(){
  Manifest m;
  m.field("topic",test.id); m.field("queue_family",C.qfam);
  if(!runRt(m)) return baseline::fail("P6 workload or output check failed");
  return m.write();
}
} // namespace p6
