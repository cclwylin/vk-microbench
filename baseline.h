// SPDX-License-Identifier: MIT
// Fixed-work simulator captures. Vulkan helpers are supplied by main.cpp.
#pragma once
#include "baseline_spv.h"
#include <sstream>

namespace baseline {
struct Options {
  std::string op;
  uint32_t commands=1, groups=64, local=64, chains=1, kib=64, requests=1, steps=0;
  uint32_t vertices=24576;
  bool verify=false;
  std::vector<std::string> options;
};
static Options opt;

static bool isTest(){
  return O.test=="command" || O.test=="stage" || O.test=="fma" || O.test=="memory";
}

static bool compute(){
  return O.test=="memory" || O.test=="fma" || (O.test=="stage" && opt.op=="cs") ||
         (O.test=="command" && opt.op.rfind("dispatch-",0)==0);
}

static bool parse(int argc,char** argv,int& i){
  std::string v,key=argv[i];
  if(argVal(argc,argv,i,"--op",v)) opt.op=v;
  else if(argVal(argc,argv,i,"--vertices",v)) opt.vertices=overlap::number("--vertices",v,3,24576);
  else if(argVal(argc,argv,i,"--commands",v)) opt.commands=overlap::number("--commands",v,1,4096);
  else if(argVal(argc,argv,i,"--groups",v)) opt.groups=overlap::number("--groups",v,1,65535);
  else if(argVal(argc,argv,i,"--local-size",v)) opt.local=overlap::number("--local-size",v,1,256);
  else if(argVal(argc,argv,i,"--chains",v)) opt.chains=overlap::number("--chains",v,1,8);
  else if(argVal(argc,argv,i,"--kib",v)) opt.kib=overlap::number("--kib",v,4,131072);
  else if(argVal(argc,argv,i,"--steps",v)) opt.steps=overlap::number("--steps",v,1,33554432);
  else if(argVal(argc,argv,i,"--requests",v)) opt.requests=overlap::number("--requests",v,1,16);
  else if(!strcmp(argv[i],"--verify")) opt.verify=true;
  else return false;
  opt.options.push_back(key.substr(0,key.find('=')));
  return true;
}

static bool fail(const char* reason){
  fprintf(stderr,"%s\n",reason);
  return false;
}

static bool validate(){
  const auto& op=opt.op;
  for(const auto& key:opt.options){
    bool valid=key=="--op" || key=="--verify";
    if(key=="--vertices") valid=O.test=="stage" && op=="vs";
    if(key=="--commands") valid=O.test=="command";
    if(key=="--chains") valid=O.test=="fma";
    if(key=="--kib") valid=O.test=="memory";
    if(key=="--steps") valid=op=="chase";
    if(key=="--requests") valid=O.test=="memory" && op!="chase";
    if(key=="--groups" || key=="--local-size")
      valid=O.test=="fma" || op=="cs" || op=="dispatch-split" ||
            (key=="--local-size" && O.test=="memory" && op!="chase");
    if(!valid){
      fprintf(stderr,"%s does not apply to %s %s\n",key.c_str(),O.test.c_str(),op.c_str());
      return false;
    }
  }
  if(O.test=="command"){
    if(op!="empty" && op!="draw-zero" && op!="draw-min" && op!="draw-split" &&
       op!="dispatch-zero" && op!="dispatch-min" && op!="dispatch-split")
      return fail("command requires --op empty, draw-zero/min/split or dispatch-zero/min/split");
    if((op=="draw-split" && 4096%opt.commands) ||
       (op=="dispatch-split" && opt.groups%opt.commands))
      return fail("--commands must evenly divide 4096 quads or --groups");
  }else if(O.test=="stage"){
    if(op!="vs" && op!="ps" && op!="cs") return fail("stage requires --op vs, ps or cs");
    if(opt.vertices%3) return fail("--vertices must be a multiple of 3");
  }else if(O.test=="memory"){
    if(op!="chase" && op!="read" && op!="write" && op!="copy")
      return fail("memory requires --op chase, read, write or copy");
    if(opt.requests!=1 && opt.requests!=4 && opt.requests!=16)
      return fail("--requests must be 1, 4 or 16");
    if((opt.kib&(opt.kib-1)) || (opt.local&(opt.local-1)))
      return fail("memory requires power-of-two --kib and --local-size");
    if(op!="chase" && opt.kib*256u%(opt.local*opt.requests))
      return fail("increase --kib to fit a whole group of requests");
  }else if(O.test=="fma"){
    if(!op.empty()) return fail("fma does not take --op");
    if((opt.chains&(opt.chains-1)) || O.iterations%opt.chains)
      return fail("--chains must be 1, 2, 4 or 8 and divide --iterations");
  }else return fail("unknown --test");
  if(opt.verify && (!compute() || op=="dispatch-zero"))
    return fail("--verify requires a compute workload with output");
  return true;
}

struct Manifest{
  std::ostringstream fields;
  void field(const char* key,uint64_t n){fields<<",\n  \""<<key<<"\": "<<n;}
  bool write(){
    std::ostringstream text;
    text<<"{";
    capture::write(text);
    text<<",\n  \"test\": \""<<O.test<<"\", \"op\": \""<<(O.test=="fma"?"fp32":opt.op)
        <<"\", \"mode\": \"trace\""<<fields.str()<<",\n  \"verified\": "
        <<(opt.verify?"true":"null")<<", \"results\": []\n}\n";
    printf("%s",text.str().c_str());
    if(!O.json.empty()){
      std::ofstream file(O.json);
      file<<text.str();
      file.close();
      if(!file) return fail("failed to write capture manifest");
    }
    return true;
  }
};

static void empty(){
  std::vector<VkCommandBuffer> cmds(opt.commands);
  for(auto& cb:cmds){
    cb=beginCmd();
    VK_CHECK(vkEndCommandBuffer(cb));
  }
  VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  info.commandBufferCount=opt.commands; info.pCommandBuffers=cmds.data();
  capture::submit(C.queue,info);
  VK_CHECK(vkQueueWaitIdle(C.queue));
  vkFreeCommandBuffers(C.dev,C.pool,opt.commands,cmds.data());
}

template<size_t N> static VkShaderModule module(const uint32_t (&code)[N]){
  return shader(code,N);
}

static void draw(Manifest& m){
  const bool ps=opt.op=="ps";
  const uint32_t draws=O.test=="stage"?1:opt.commands;
  const uint32_t vertices=opt.op=="draw-zero"?0:(opt.op=="draw-min" || ps)?3:opt.vertices/draws;
  // VS uses the grid with its varying consumed by a trivial fragment shader.
  // PS uses a single fullscreen triangle and the same arithmetic in the FS.
  Target target(ps?O.width:256,ps?O.height:256,VK_FORMAT_R8G8B8A8_UNORM,1,false);
  PipeCfg cfg;
  cfg.vs=ps?module(kQuadVert):module(kCaptureVert);
  cfg.fs=ps?module(kHeavyFrag):module(kPassFrag);
  cfg.pushStages=ps?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT;
  cfg.pushBytes=4;
  Pipeline pipeline=makePipeline(target.rp,cfg);
  uint32_t iterations=O.test=="stage"?O.iterations:0;
  auto cb=beginCmd();
  target.begin(cb);
  vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline.pipe);
  vkCmdPushConstants(cb,pipeline.layout,cfg.pushStages,0,4,&iterations);
  for(uint32_t i=0;i<draws;i++)
    vkCmdDraw(cb,vertices,1,opt.op=="draw-split"?i*vertices:0,0);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  freePipeline(pipeline);
  vkDestroyShaderModule(C.dev,cfg.fs,nullptr);
  vkDestroyShaderModule(C.dev,cfg.vs,nullptr);
  m.field("draws",draws); m.field("vertices_per_draw",vertices);
  m.field("vertices",draws*vertices); m.field("iterations",iterations);
  m.field("width",target.w); m.field("height",target.h);
}

// Keep all nodes in a single cycle. A shuffled successor array alone can
// leave the starting lane looping over only a small part of the buffer.
static std::vector<uint32_t> inputData(uint32_t count,bool chase){
  std::vector<uint32_t> data(count);
  uint32_t state=0x12345678;
  auto random=[&](){state^=state<<13; state^=state>>17; state^=state<<5; return state;};
  if(chase){
    data[0]=0;
    for(uint32_t i=1;i<count;i++){
      uint32_t j=random()%i;
      data[i]=data[j]; data[j]=i;
    }
  }else for(auto& word:data) word=random();
  return data;
}

struct Dispatch{
  uint32_t local=opt.local, x=opt.groups, y=1, commands=1, factor=1;
  uint32_t steps=0, outputWords=0;
  bool chase=opt.op=="chase", memory=O.test=="memory", minimal=O.test=="command";
  std::vector<uint32_t> input;

  bool setup(Manifest& m){
    const auto& lim=C.props.limits;
    if(memory){
      uint32_t words=opt.kib*256u;
      if(words*4u>lim.maxStorageBufferRange) return fail("working set exceeds maxStorageBufferRange");
      if(chase){
        x=local=outputWords=1;
        steps=opt.steps?opt.steps:words-1;
        m.field("dependent_loads",steps);
      }else{
        factor=opt.requests;
        // Keep the thread count and checksum traffic fixed across unroll factors.
        steps=std::min(64u,words/local);
        x=words/(steps*local);
        // All dimensions are powers of two. Fold large buffers into Y.
        while(x>lim.maxComputeWorkGroupCount[0]){x/=2; y*=2;}
        outputWords=opt.op=="read"?words/steps:words;
        m.field("requests_per_iteration",factor);
        m.field("words_per_invocation",steps);
      }
      if(opt.op!="write") input=inputData(words,chase);
      m.field("working_set_bytes",words*4u);
      m.field("read_bytes",chase?steps*4u:input.size()*4u);
      m.field("write_bytes",outputWords*4u);
    }else if(minimal){
      commands=opt.commands;
      if(opt.op=="dispatch-split") x/=commands;
      else {x=opt.op=="dispatch-min"?1:0; local=1;}
      outputWords=x*local*commands;
    }else{
      factor=O.test=="fma"?opt.chains:1;
      steps=O.iterations/factor;
      outputWords=x*local;
      m.field("chains",factor); m.field("fma_per_invocation",O.iterations);
      m.field("total_fma",uint64_t(outputWords)*O.iterations);
    }
    if(local>lim.maxComputeWorkGroupInvocations || local>lim.maxComputeWorkGroupSize[0] ||
       x>lim.maxComputeWorkGroupCount[0] || y>lim.maxComputeWorkGroupCount[1] ||
       outputWords*4u>lim.maxStorageBufferRange)
      return fail("requested dispatch exceeds Vulkan device limits");
    m.field("dispatches",commands); m.field("local_size",local);
    m.field("groups_x",x); m.field("groups_y",y);
    m.field("invocations",uint64_t(x)*y*local*commands);
    m.field("output_words",outputWords);
    return true;
  }

  bool clear=false;
  std::vector<uint32_t> specialization() const{
    if(minimal || chase) return {local};
    return {local,factor};
  }

  VkShaderModule createShader() const{
    if(minimal) return module(kMinimalComp);
    if(!memory) return module(kFmaComp);
    if(chase) return module(kChaseComp);
    if(opt.op=="read") return module(kReadComp);
    if(opt.op=="write") return module(kWriteComp);
    return module(kCopyComp);
  }

  bool check(const uint32_t* data) const{
    if(chase){
      uint32_t index=0;
      for(uint32_t i=0;i<steps;i++) index=input[index];
      return data[0]==index;
    }
    float ref[256]{};
    if(!minimal && !memory){
      for(int i=0;i<256;i++) for(uint32_t n=0;n<factor;n++){
        float a=i/256.0f+n;
        for(uint32_t j=0;j<steps;j++) a=std::fma(a,0.999755859375f,0.0009765625f);
        ref[i]+=a;
      }
    }
    for(uint32_t i=0;i<outputWords;i++){
      if(!minimal && !memory){
        float v;
        memcpy(&v,data+i,sizeof(v));
        // Vulkan permits separate multiplication/addition for GLSL fma.
        if(!std::isfinite(v) || std::abs(v-ref[i%256])>0.0002f*std::max(1.f,ref[i%256])) return false;
      }else if(opt.op=="read"){
        uint32_t sum=0;
        for(uint32_t j=0;j<steps;j++) sum+=input[(i/local*steps+j)*local+i%local];
        if(data[i]!=sum) return false;
      }else if(data[i]!=(opt.op=="copy"?input[i]:i+1)) return false;
    }
    return true;
  }
};

// Verification is an extra submit, outside the dispatch under test.
template<class Job> static bool verify(const Job& d,const Buffer& output){
  auto host=makeBuffer(output.size,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  auto cb=beginCmd();
  VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
  barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
  vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                       0,1,&barrier,0,nullptr,0,nullptr);
  VkBufferCopy region{0,0,output.size};
  vkCmdCopyBuffer(cb,output.buf,host.buf,1,&region);
  barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
  vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                       0,1,&barrier,0,nullptr,0,nullptr);
  submitWait(cb);
  void* ptr;
  VK_CHECK(vkMapMemory(C.dev,host.mem,0,host.size,0,&ptr));
  bool ok=d.check(static_cast<const uint32_t*>(ptr));
  vkUnmapMemory(C.dev,host.mem);
  freeBuffer(host);
  if(!ok) return fail("compute result differs from CPU reference");
  return true;
}

template<class Job=Dispatch> static bool dispatch(Manifest& m){
  Job d;
  if(!d.setup(m)) return false;
  Buffer buffers[2];
  if(d.clear){
    std::vector<uint32_t> zeros(d.outputWords);
    buffers[0]=uploadBuffer(zeros.data(),zeros.size()*4u,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
  }else buffers[0]=makeBuffer(std::max(1u,d.outputWords)*4u,
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if(!d.input.empty())
    buffers[1]=uploadBuffer(d.input.data(),d.input.size()*4u,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  m.field("workload_submit",unsigned(!d.input.empty())+unsigned(d.clear));

  uint32_t count=d.input.empty()?1:2;
  VkDescriptorSetLayoutBinding bindings[2]{};
  for(uint32_t i=0;i<count;i++)
    bindings[i]={i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
  VkDescriptorSetLayout layout;
  VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  li.bindingCount=count; li.pBindings=bindings;
  VK_CHECK(vkCreateDescriptorSetLayout(C.dev,&li,nullptr,&layout));
  VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,count};
  VkDescriptorPool pool;
  VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pi.maxSets=1; pi.poolSizeCount=1; pi.pPoolSizes=&size;
  VK_CHECK(vkCreateDescriptorPool(C.dev,&pi,nullptr,&pool));
  VkDescriptorSet set;
  VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  ai.descriptorPool=pool; ai.descriptorSetCount=1; ai.pSetLayouts=&layout;
  VK_CHECK(vkAllocateDescriptorSets(C.dev,&ai,&set));
  for(uint32_t i=0;i<count;i++){
    VkDescriptorBufferInfo info{buffers[i].buf,0,buffers[i].size};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet=set; w.dstBinding=i; w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w.descriptorCount=1; w.pBufferInfo=&info;
    vkUpdateDescriptorSets(C.dev,1,&w,0,nullptr);
  }
  VkPushConstantRange pc{VK_SHADER_STAGE_COMPUTE_BIT,0,8};
  VkPipelineLayout pl;
  VkPipelineLayoutCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pci.setLayoutCount=1; pci.pSetLayouts=&layout;
  pci.pushConstantRangeCount=1; pci.pPushConstantRanges=&pc;
  VK_CHECK(vkCreatePipelineLayout(C.dev,&pci,nullptr,&pl));
  auto values=d.specialization();
  std::vector<VkSpecializationMapEntry> entries;
  for(uint32_t i=0;i<values.size();i++) entries.push_back({i,i*4,4});
  VkSpecializationInfo spec{uint32_t(entries.size()),entries.data(),values.size()*4,values.data()};
  VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  ci.layout=pl;
  ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module=d.createShader();
  ci.stage.pName="main"; ci.stage.pSpecializationInfo=&spec;
  VkPipeline pipeline;
  VK_CHECK(vkCreateComputePipelines(C.dev,VK_NULL_HANDLE,1,&ci,nullptr,&pipeline));

  auto cb=beginCmd();
  vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
  vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,pl,0,1,&set,0,nullptr);
  for(uint32_t i=0;i<d.commands;i++){
    // Split dispatches own disjoint ranges of the same output buffer.
    uint32_t params[]={i*d.x*d.local,d.steps};
    vkCmdPushConstants(cb,pl,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(params),params);
    vkCmdDispatch(cb,d.x,d.y,1);
  }
  submitWait(cb);
  bool ok=!opt.verify || verify(d,buffers[0]);
  vkDestroyPipeline(C.dev,pipeline,nullptr);
  vkDestroyShaderModule(C.dev,ci.stage.module,nullptr);
  vkDestroyPipelineLayout(C.dev,pl,nullptr);
  vkDestroyDescriptorPool(C.dev,pool,nullptr);
  vkDestroyDescriptorSetLayout(C.dev,layout,nullptr);
  for(auto& b:buffers) freeBuffer(b);
  return ok;
}

static bool run(){
  Manifest manifest;
  manifest.field("workload_submits",1);
  if(!compute()) manifest.field("workload_submit",0);
  if(opt.op=="empty"){
    empty();
    manifest.field("empty_command_buffers",opt.commands);
  }else if(compute()){
    if(!dispatch(manifest)) return false;
  }else draw(manifest);
  return manifest.write();
}
} // namespace baseline
