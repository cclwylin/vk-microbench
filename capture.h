// SPDX-License-Identifier: MIT
#pragma once

#include <iomanip>
#include <set>
#include <sstream>

// One device and one capture per process. Keep the actual submit count separate
// from each workload's interval, since setup and verification can also submit.
namespace capture {
static uint32_t submits=0;
static std::set<std::string> hashes,features,extensions;
static std::vector<const char*> instanceExtensions;
static std::string uuid;
static bool uuidViaExtension=false;

static void submit(VkQueue queue,const VkSubmitInfo& info,VkFence fence=VK_NULL_HANDLE){
  VK_CHECK(vkQueueSubmit(queue,1,&info,fence));
  ++submits;
}

static uint32_t checksum(const void* data,size_t bytes){
  const auto* src=static_cast<const uint8_t*>(data);
  uint32_t hash=2166136261u;
  for(size_t i=0;i<bytes;i++) hash=(hash^src[i])*16777619u;
  return hash;
}

static void recordShader(const uint32_t* words,size_t count){
  // FNV-1a over the module's little-endian bytes, independent of host endian.
  uint64_t hash=14695981039346656037ull;
  for(size_t i=0;i<count;++i){
    for(unsigned shift=0;shift<32;shift+=8){
      hash^=(words[i]>>shift)&255;
      hash*=1099511628211ull;
    }
  }
  std::ostringstream text;
  text<<std::hex<<std::setfill('0')<<std::setw(16)<<hash;
  hashes.insert(text.str());
}

static void configureInstance(VkInstanceCreateInfo& info,bool clock,bool manifest){
  const char* properties=VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
  const char* external=VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME;
  if(clock) instanceExtensions.push_back(properties);
  // Keep the Vulkan 1.0 path usable even on loaders without UUID support.
  if(manifest && info.pApplicationInfo->apiVersion<VK_API_VERSION_1_1){
    uint32_t count=0;
    VK_CHECK(vkEnumerateInstanceExtensionProperties(nullptr,&count,nullptr));
    std::vector<VkExtensionProperties> available(count);
    VK_CHECK(vkEnumerateInstanceExtensionProperties(nullptr,&count,available.data()));
    auto has=[&](const char* name){
      return std::any_of(available.begin(),available.end(),[&](const auto& p){
        return !strcmp(p.extensionName,name);
      });
    };
    if(has(properties) && has(external)){
      if(!clock) instanceExtensions.push_back(properties);
      instanceExtensions.push_back(external);
      // ID properties are shared by several Vulkan 1.0 extensions. VVL
      // 1.3.275 checks the external-fence parent even for a device UUID.
      const char* fence=VK_KHR_EXTERNAL_FENCE_CAPABILITIES_EXTENSION_NAME;
      if(has(fence)) instanceExtensions.push_back(fence);
      uuidViaExtension=true;
    }
  }
  info.enabledExtensionCount=uint32_t(instanceExtensions.size());
  info.ppEnabledExtensionNames=instanceExtensions.data();
}

static void recordDevice(uint32_t api,const VkDeviceCreateInfo& info){
  const char* proc=nullptr;
  if(api>=VK_API_VERSION_1_1 && C.props.apiVersion>=VK_API_VERSION_1_1)
    proc="vkGetPhysicalDeviceProperties2";
  else if(uuidViaExtension)
    proc="vkGetPhysicalDeviceProperties2KHR";
  if(proc){
    auto getProps=(PFN_vkGetPhysicalDeviceProperties2)vkGetInstanceProcAddr(C.inst,proc);
    if(getProps){
      VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
      VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
      props.pNext=&id;
      getProps(C.phys,&props);
      std::ostringstream hex;
      hex<<std::hex<<std::setfill('0');
      for(auto byte:id.deviceUUID) hex<<std::setw(2)<<unsigned(byte);
      uuid=hex.str();
    }
  }
  for(uint32_t i=0;i<info.enabledExtensionCount;i++)
    extensions.insert(info.ppEnabledExtensionNames[i]);
  // Read only the feature bits requested at device creation. Keep this list
  // aligned with the feature structs used by the suite configure() functions.
  auto add=[](const char* name,VkBool32 enabled){ if(enabled) features.insert(name); };
  const auto& core=*info.pEnabledFeatures;
  add("samplerAnisotropy",core.samplerAnisotropy);
  add("sampleRateShading",core.sampleRateShading);
  add("textureCompressionBC",core.textureCompressionBC);
  add("textureCompressionETC2",core.textureCompressionETC2);
  add("textureCompressionASTC_LDR",core.textureCompressionASTC_LDR);
  add("vertexPipelineStoresAndAtomics",core.vertexPipelineStoresAndAtomics);
  add("fragmentStoresAndAtomics",core.fragmentStoresAndAtomics);
  for(auto* next=static_cast<const VkBaseInStructure*>(info.pNext);next;next=next->pNext){
    switch(next->sType){
#define FEATURE(type,structure,member) case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_##type: \
      add(#member,reinterpret_cast<const VkPhysicalDevice##structure*>(next)->member); break
      FEATURE(DYNAMIC_RENDERING_FEATURES,DynamicRenderingFeatures,dynamicRendering);
      FEATURE(SHADER_FLOAT16_INT8_FEATURES,ShaderFloat16Int8Features,shaderFloat16);
      FEATURE(SHADER_CLOCK_FEATURES_KHR,ShaderClockFeaturesKHR,shaderDeviceClock);
      FEATURE(SUBGROUP_SIZE_CONTROL_FEATURES,SubgroupSizeControlFeatures,computeFullSubgroups);
      FEATURE(DESCRIPTOR_INDEXING_FEATURES,DescriptorIndexingFeatures,shaderStorageBufferArrayNonUniformIndexing);
      FEATURE(BUFFER_DEVICE_ADDRESS_FEATURES,BufferDeviceAddressFeatures,bufferDeviceAddress);
      FEATURE(ACCELERATION_STRUCTURE_FEATURES_KHR,AccelerationStructureFeaturesKHR,accelerationStructure);
      FEATURE(RAY_QUERY_FEATURES_KHR,RayQueryFeaturesKHR,rayQuery);
      FEATURE(RAY_TRACING_PIPELINE_FEATURES_KHR,RayTracingPipelineFeaturesKHR,rayTracingPipeline);
#undef FEATURE
      default: break;
    }
  }
}

static std::string quote(const std::string& value){
  std::ostringstream text;
  text<<'"'<<std::hex<<std::setfill('0');
  for(unsigned char c:value){
    if(c<32) text<<"\\u00"<<std::setw(2)<<unsigned(c);
    else{
      if(c=='"' || c=='\\') text<<'\\';
      text<<c;
    }
  }
  text<<'"';
  return text.str();
}

static void write(std::ostream& out){
  auto array=[&](const char* key,const auto& values){
    out<<",\n  \""<<key<<"\": [";
    bool first=true;
    for(const auto& value:values){
      out<<(first?"":", ")<<quote(value);
      first=false;
    }
    out<<"]";
  };
  out<<"\n  \"device\": "<<quote(C.props.deviceName)
     <<", \"device_uuid\": "<<(uuid.empty()?"null":quote(uuid))
     <<",\n  \"driver_version\": "<<C.props.driverVersion
     <<", \"queue_family\": "<<C.qfam<<", \"submit_count\": "<<submits;
  if(!O.caseId.empty()) out<<",\n  \"case_id\": "<<quote(O.caseId);
  if(!O.profile.empty()) out<<",\n  \"profile\": "<<quote(O.profile);
  array("enabled_features",features);
  array("enabled_extensions",extensions);
  array("enabled_instance_extensions",instanceExtensions);
  out<<",\n  \"spirv_hash_algorithm\": \"fnv1a64-le\"";
  array("spirv_hashes",hashes);
}
} // namespace capture
