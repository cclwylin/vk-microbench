// SPDX-License-Identifier: MIT
// Optional cross-frame test. Uses the offscreen target and pipeline helpers in main.cpp.
#pragma once
#include <array>
#include <charconv>
#include <utility>
#include "overlap_intervals.h"
#include "overlap_spv.h"

namespace overlap {

static uint32_t number(const char* option,const std::string& text,uint32_t lo,uint32_t hi){
  uint32_t n=0;
  const auto end=text.data()+text.size();
  const auto parsed=std::from_chars(text.data(),end,n);
  if(parsed.ec!=std::errc{} || parsed.ptr!=end || n<lo || n>hi){
    fprintf(stderr,"%s expects an integer in [%u,%u]\n",option,lo,hi); exit(1);
  }
  return n;
}

static bool enableFeatures(VkPhysicalDeviceShaderClockFeaturesKHR& clock,VkPhysicalDeviceFeatures& feats){
  uint32_t n=0;
  VK_CHECK(vkEnumerateDeviceExtensionProperties(C.phys,nullptr,&n,nullptr));
  std::vector<VkExtensionProperties> extensions(n);
  VK_CHECK(vkEnumerateDeviceExtensionProperties(C.phys,nullptr,&n,extensions.data()));
  auto getFeatures=(PFN_vkGetPhysicalDeviceFeatures2KHR)
    vkGetInstanceProcAddr(C.inst,"vkGetPhysicalDeviceFeatures2KHR");
  if(!getFeatures || std::none_of(extensions.begin(),extensions.end(),[](const auto& e){
    return !strcmp(e.extensionName,VK_KHR_SHADER_CLOCK_EXTENSION_NAME);
  })){
    fprintf(stderr,"clock mode requires VK_KHR_shader_clock and VK_KHR_get_physical_device_properties2\n");
    return false;
  }
  VkPhysicalDeviceFeatures2KHR available{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2_KHR};
  available.pNext=&clock;
  getFeatures(C.phys,&available);
  if(!clock.shaderDeviceClock || !available.features.vertexPipelineStoresAndAtomics ||
     !available.features.fragmentStoresAndAtomics){
    fprintf(stderr,"clock mode requires shaderDeviceClock, vertexPipelineStoresAndAtomics and fragmentStoresAndAtomics\n");
    return false;
  }
  clock.shaderSubgroupClock=VK_FALSE;
  feats.vertexPipelineStoresAndAtomics=feats.fragmentStoresAndAtomics=VK_TRUE;
  return true;
}

constexpr const char* stages[]={"VS","PS","CS"};
constexpr VkShaderStageFlags stageBits[]={VK_SHADER_STAGE_VERTEX_BIT,
  VK_SHADER_STAGE_FRAGMENT_BIT,VK_SHADER_STAGE_COMPUTE_BIT};
constexpr VkShaderStageFlags allStages=stageBits[0]|stageBits[1]|stageBits[2];
// std430 Trace in overlap.glsl: a counter, padding and uvec4 clock samples.
// Round each binding up to 256 bytes (maximum minStorageBufferOffsetAlignment).
constexpr uint32_t capacity=8192, stride=256+capacity*16, traceBytes=3*stride;
constexpr uint32_t outputBytes=256*256*16;

struct Frame{
  Target target{256,256,VK_FORMAT_R8G8B8A8_UNORM,1,false,1,false,O.verifyGraphics};
  Buffer storage;
  VkDescriptorSet set{};
  ~Frame(){ freeBuffer(storage); }
};

struct Workload{
  std::vector<Frame> frames{O.frames};
  Buffer readback;
  VkDescriptorSetLayout layout;
  VkDescriptorPool pool;
  Pipeline graphics;
  VkPipeline compute;

  Workload(){
    const bool sample=O.overlapMode=="clock";
    // The simulator shaders need only the CS output (binding 3).
    uint32_t first=sample?0:3;
    VkBufferUsageFlags usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if(O.verifyGraphics) usage|=VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if(sample){
      usage|=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      readback=makeBuffer(O.frames*traceBytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    }
    VkDescriptorSetLayoutBinding bindings[4]{};
    for(uint32_t i=0;i<4;i++)
      bindings[i]={i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,stageBits[std::min(i,2u)],nullptr};
    VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dsl.bindingCount=4-first; dsl.pBindings=bindings+first;
    VK_CHECK(vkCreateDescriptorSetLayout(C.dev,&dsl,nullptr,&layout));
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,O.frames*dsl.bindingCount};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets=O.frames; dp.poolSizeCount=1; dp.pPoolSizes=&size;
    VK_CHECK(vkCreateDescriptorPool(C.dev,&dp,nullptr,&pool));
    for(auto& frame:frames){
      frame.storage=makeBuffer((sample?traceBytes:0)+outputBytes,usage,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
      VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
      ai.descriptorPool=pool; ai.descriptorSetCount=1; ai.pSetLayouts=&layout;
      VK_CHECK(vkAllocateDescriptorSets(C.dev,&ai,&frame.set));
      for(uint32_t i=first;i<4;i++){
        VkDescriptorBufferInfo range{frame.storage.buf,(i-first)*stride,i==3?outputBytes:stride};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet=frame.set; w.dstBinding=i; w.descriptorCount=1;
        w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w.pBufferInfo=&range;
        vkUpdateDescriptorSets(C.dev,1,&w,0,nullptr);
      }
    }
    PipeCfg cfg;
    cfg.vs=sample?shader(kOverlapVert,sizeof(kOverlapVert)/4):shader(kCaptureVert,sizeof(kCaptureVert)/4);
    cfg.fs=sample?shader(kOverlapFrag,sizeof(kOverlapFrag)/4):shader(kCaptureFrag,sizeof(kCaptureFrag)/4);
    cfg.dsl=layout; cfg.pushBytes=sizeof(O.iterations); cfg.pushStages=allStages;
    graphics=makePipeline(frames[0].target.rp,cfg);
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.layout=graphics.layout;
    ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.pName="main";
    ci.stage.module=sample?shader(kOverlapComp,sizeof(kOverlapComp)/4):shader(kCaptureComp,sizeof(kCaptureComp)/4);
    VK_CHECK(vkCreateComputePipelines(C.dev,VK_NULL_HANDLE,1,&ci,nullptr,&compute));
    for(auto m:{cfg.vs,cfg.fs,ci.stage.module}) vkDestroyShaderModule(C.dev,m,nullptr);
  }
  ~Workload(){
    vkDestroyPipeline(C.dev,compute,nullptr);
    freePipeline(graphics);
    vkDestroyDescriptorPool(C.dev,pool,nullptr);
    vkDestroyDescriptorSetLayout(C.dev,layout,nullptr);
    freeBuffer(readback);
  }

  void record(VkCommandBuffer cb,Frame& f){
    vkCmdPushConstants(cb,graphics.layout,allStages,0,sizeof(O.iterations),&O.iterations);
    auto dispatch=[&]{
      vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,compute);
      vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,graphics.layout,0,1,&f.set,0,nullptr);
      vkCmdDispatch(cb,1024,1,1);
    };
    if(O.csOrder=="before") dispatch();
    f.target.begin(cb);
    vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,graphics.pipe);
    vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,graphics.layout,0,1,&f.set,0,nullptr);
    vkCmdDraw(cb,64*64*6,1,0,0);
    vkCmdEndRenderPass(cb);
    if(O.csOrder=="after") dispatch();
  }

  void resetCounters(VkCommandBuffer cb){
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    for(auto& f:frames)
      for(uint32_t s=0;s<3;s++) vkCmdFillBuffer(cb,f.storage.buf,s*stride,4,0);
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0,1,&barrier,0,nullptr,0,nullptr);
  }

  void copyStorage(VkCommandBuffer last,VkDeviceSize bytes){
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(last,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0,1,&barrier,0,nullptr,0,nullptr);
    for(uint32_t i=0;i<O.frames;i++){
      VkBufferCopy region{0,i*bytes,bytes};
      vkCmdCopyBuffer(last,frames[i].storage.buf,readback.buf,1,&region);
    }
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(last,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                         0,1,&barrier,0,nullptr,0,nullptr);
  }

  // Record the whole batch before the first submit. Each submit is one
  // offscreen frame, with no cross-frame resource reuse or mid-batch wait.
  void submit(bool serial){
    std::vector<VkCommandBuffer> cmds(O.frames);
    for(uint32_t i=0;i<O.frames;i++){
      auto cb=cmds[i]=beginCmd();
      if(O.overlapMode=="clock" && i==0) resetCounters(cb);
      if(i && serial)
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             0,0,nullptr,0,nullptr,0,nullptr);
      record(cb,frames[i]);
      if(O.overlapMode=="clock" && i+1==O.frames) copyStorage(cb,traceBytes);
      VK_CHECK(vkEndCommandBuffer(cb));
    }
    for(auto cb:cmds){
      VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      info.commandBufferCount=1; info.pCommandBuffers=&cb;
      capture::submit(C.queue,info);
    }
    VK_CHECK(vkQueueWaitIdle(C.queue));
    vkFreeCommandBuffers(C.dev,C.pool,O.frames,cmds.data());
  }

  // All frames use the same inputs. Compare full outputs within this batch,
  // without assuming identical floating-point results on other devices.
  bool verify(uint32_t& imageHash,uint32_t& computeHash){
    auto image=p1::readColor(frames[0].target,0);
    if(std::equal(image.begin()+4,image.end(),image.begin())){
      fprintf(stderr,"overlap frame 0 has a uniform RGBA8 image\n");
      return false;
    }
    imageHash=capture::checksum(image.data(),image.size());
    for(uint32_t i=1;i<O.frames;i++){
      if(p1::readColor(frames[i].target,0)!=image){
        fprintf(stderr,"overlap frame %u RGBA8 image differs from frame 0\n",i);
        return false;
      }
    }

    // Trace/serial storage starts with the CS output, without clock counters.
    readback=makeBuffer(O.frames*outputBytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    auto cb=beginCmd();
    copyStorage(cb,outputBytes);
    submitWait(cb);
    void* mapped;
    VK_CHECK(vkMapMemory(C.dev,readback.mem,0,readback.size,0,&mapped));
    auto* first=static_cast<const float*>(mapped);
    constexpr size_t count=outputBytes/sizeof(float);
    bool ok=std::all_of(first,first+count,[](float v){return std::isfinite(v) && v>=0 && v<=1;}) &&
            !std::equal(first+4,first+count,first);
    if(!ok) fprintf(stderr,"overlap frame 0 has invalid or uniform CS output\n");
    computeHash=capture::checksum(first,outputBytes);
    for(uint32_t i=1;ok && i<O.frames;i++){
      ok=!memcmp(first,first+i*count,outputBytes);
      if(!ok) fprintf(stderr,"overlap frame %u CS output differs from frame 0\n",i);
    }
    vkUnmapMemory(C.dev,readback.mem);
    return ok;
  }
};

using Windows=std::array<Intervals,3>;
using Matrix=std::array<std::array<double,3>,3>;

// The two words of each clock value are returned in low, high order. Keep
// integer ticks for all interval operations. They are not query-pool ticks.
static bool readWindows(const uint32_t* data,Intervals& out,bool lowOnly,uint32_t reference){
  uint32_t count=data[0];
  if(!count || count>capacity){
    fprintf(stderr,"invalid trace count %u (capacity %u)\n",count,capacity); return false;
  }
  auto clock=[&](const uint32_t* p)->uint64_t{
    if(lowOnly) return rebase32(p[0],reference);
    return uint64_t(p[0])|(uint64_t(p[1])<<32);
  };
  Intervals samples;
  for(uint32_t i=0;i<count;i++){
    auto p=data+4+i*4;
    Interval s{clock(p),clock(p+2)};
    if(s.end<s.begin){ fprintf(stderr,"device clock went backwards\n"); return false; }
    if(s.end==s.begin){ fprintf(stderr,"zero-length sample, try more --iterations\n"); return false; }
    samples.push_back(s);
  }
  out=merge(std::move(samples));
  return true;
}

struct Results{
  std::vector<Matrix> matrices;
  std::vector<Windows> firstBatch;
};

static bool measure(Workload& work,bool serial,Results* results){
  auto start=std::chrono::steady_clock::now();
  work.submit(serial);
  auto elapsed=std::chrono::steady_clock::now()-start;
  void* ptr;
  VK_CHECK(vkMapMemory(C.dev,work.readback.mem,0,work.readback.size,0,&ptr));
  const auto* words=static_cast<const uint32_t*>(ptr);
  // Mesa 26.2.2 llvmpipe emit_clock() drops the high half of os_time_get_nano().
  // Use one origin across the entire batch, never a separate origin per frame.
  bool lowOnly=!strncmp(C.props.deviceName,"llvmpipe",8) && words[0] && words[5]==0;
  if(lowOnly && elapsed>=std::chrono::nanoseconds(1ull<<31)){
    fprintf(stderr,"llvmpipe clock range ambiguous, reduce --frames or --iterations\n");
    vkUnmapMemory(C.dev,work.readback.mem);
    return false;
  }
  uint32_t reference=lowOnly?words[4]:0;
  std::vector<Windows> windows(O.frames);
  bool ok=true;
  for(uint32_t f=0;f<O.frames && ok;f++)
    for(uint32_t s=0;s<3 && ok;s++){
      auto data=words+(f*traceBytes+s*stride)/4;
      ok=readWindows(data,windows[f][s],lowOnly,reference);
      if(!ok) fprintf(stderr,"frame %u %s trace invalid\n",f,stages[s]);
    }
  vkUnmapMemory(C.dev,work.readback.mem);
  if(!ok) return false;
  for(uint32_t f=1;f<O.frames;f++){
    Matrix m{};
    for(uint32_t i=0;i<3;i++) for(uint32_t j=0;j<3;j++){
      const auto& a=windows[f-1][i];
      const auto& b=windows[f][j];
      if(serial && a.back().end>b.front().begin){
        fprintf(stderr,"invalid serialized control, frame %u %s ends after frame %u %s starts\n",
                f-1,stages[i],f,stages[j]);
        return false;
      }
      m[i][j]=100.0*intersection(a,b)/std::min(duration(a),duration(b));
    }
    if(!serial && results) results->matrices.push_back(m);
  }
  if(!serial && results && results->firstBatch.empty() && !O.json.empty())
    results->firstBatch=std::move(windows);
  return true;
}

static void writeTimeline(std::ostream& file,const std::vector<Windows>& batch){
  uint64_t origin=UINT64_MAX;
  for(const auto& frame:batch) for(const auto& w:frame)
    origin=std::min(origin,w.front().begin);
  file<<",\n  \"first_batch_ticks\": [";
  for(size_t f=0;f<batch.size();f++) for(int s=0;s<3;s++){
    const auto& w=batch[f][s];
    if(f || s) file<<",";
    file<<"\n    {\"frame\": "<<f<<", \"stage\": \""<<stages[s]
        <<"\", \"sampled_ticks\": "<<duration(w)<<", \"intervals\": [";
    for(size_t k=0;k<w.size();k++)
      file<<(k?",":"")<<"["<<w[k].begin-origin<<","<<w[k].end-origin<<"]";
    file<<"]}";
  }
  file<<"\n  ]";
}

static bool report(const Results& results){
  printf("Serialized control passed. Sampled overlap (median %%, nonzero pairs/total)\n"
         "  N -> N+1              VS                PS                CS\n");
  std::ofstream file;
  if(!O.json.empty()){
    file.open(O.json);
    file<<"{";
    capture::write(file);
    file<<",\n  \"test\": \"overlap\", \"mode\": \"clock\", \"frames\": "<<O.frames<<", \"repeats\": "<<O.repeats
        <<", \"iterations\": "<<O.iterations<<", \"cs_order\": \""<<O.csOrder
        <<"\",\n  \"serialized_control_passed\": true, \"results\": [\n";
  }
  for(int i=0;i<3;i++){
    printf("  %-7s",stages[i]);
    for(int j=0;j<3;j++){
      std::vector<double> values;
      size_t hits=0;
      for(auto& m:results.matrices){
        values.push_back(m[i][j]);
        if(m[i][j]>0) hits++;
      }
      if(file.is_open()){
        if(i || j) file<<",\n";
        file<<"    {\"test\": \"overlap\", \"from\": \""<<stages[i]<<"\", \"to\": \""<<stages[j]
            <<"\", \"unit\": \"%\", \"hits\": "<<hits<<", \"samples_pct\": [";
        for(size_t k=0;k<values.size();k++) file<<(k?", ":"")<<values[k];
      }
      std::sort(values.begin(),values.end());
      size_t n=values.size();
      double median=(values[(n-1)/2]+values[n/2])/2;
      printf("    %7.3f%% %zu/%zu",median,hits,n);
      if(file.is_open()) file<<"], \"value\": "<<median<<"}";
    }
    printf("\n");
  }
  printf("0 hits means no overlap sampled. Intervals may include stalls.\n");
  if(!O.json.empty()){
    file<<"\n  ]";
    writeTimeline(file,results.firstBatch);
    file<<"\n}\n";
    file.close();
    if(!file){ fprintf(stderr,"cannot write %s\n",O.json.c_str()); return false; }
    printf("wrote %s\n",O.json.c_str());
  }
  return true;
}

static bool run(){
  printf("overlap: %s, %u offscreen frames, one queue, CS %s graphics, %u iterations\n",
         O.overlapMode.c_str(),O.frames,O.csOrder.c_str(),O.iterations);
  Workload work;
  if(O.overlapMode!="clock"){
    work.submit(O.overlapMode=="serial");
    uint32_t imageHash=0,computeHash=0;
    if(O.verifyGraphics){
      if(!work.verify(imageHash,computeHash)) return false;
      printf("Verified all frames. RGBA8 checksum %u, CS checksum %u.\n",imageHash,computeHash);
    }
    printf("Capture complete. Submit i = frame i. Inspect VS/PS/CS overlap in the simulator.\n");
    if(!O.json.empty()){
      std::ofstream file(O.json);
      file<<"{";
      capture::write(file);
      file<<",\n  \"test\": \"overlap\", \"mode\": \""<<O.overlapMode
          <<"\", \"frames\": "<<O.frames<<", \"workload_submit\": 0, \"workload_submits\": "<<O.frames
          <<", \"iterations\": "<<O.iterations<<", \"cs_order\": \""<<O.csOrder
          <<"\",\n  \"verified\": "<<(O.verifyGraphics?"true":"null");
      if(O.verifyGraphics)
        file<<", \"image_checksum\": "<<imageHash<<", \"compute_checksum\": "<<computeHash;
      file<<",\n  \"submits_per_frame\": 1, \"draw_vertices\": 24576, \"dispatch_groups\": 1024, "
          <<"\"local_size_x\": 64, \"results\": []\n}\n";
      file.close();
      if(!file){ fprintf(stderr,"cannot write %s\n",O.json.c_str()); return false; }
    }
    return true;
  }
  if(C.props.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU)
    printf("CPU Vulkan device: samples describe software execution only.\n");
  Results results;
  // Warm up both paths. Alternate order to reduce systematic drift.
  if(!measure(work,true,nullptr) || !measure(work,false,nullptr)) return false;
  for(int r=0;r<O.repeats;r++)
    if(!measure(work,r%2==0,&results) || !measure(work,r%2!=0,&results)) return false;
  return report(results);
}

} // namespace overlap
