// SPDX-License-Identifier: MIT
#pragma once
#include <memory>
#include "p5_schedule_spv.h"

namespace p5 {
namespace scheduleCases {
using p2::Params;
using p2::Batch;
constexpr uint32_t pixels=256*256, vertices=24576;

static Words colors(Params pc,const Words* vs=nullptr,const Words* ps=nullptr){
  Words result(pixels);
  for(uint32_t id=0;id<pixels;id++){
    uint32_t cell=(id%256)/4+64*(id/1024);
    uint32_t seed=(cell+pc.frame)^(vs?(*vs)[cell]:0u);
    uint32_t value=Batch::chain(seed,pc.vs)^id;
    result[id]=Batch::chain(value^(ps?(*ps)[id]:0u),pc.ps);
  }
  return result;
}

static Words computed(Params pc,const Words* image=nullptr){
  Words result(pixels);
  for(uint32_t i=0;i<pixels;i++)
    result[i]=Batch::chain((i+pc.frame)^(image?(*image)[i]:0u),pc.cs);
  return result;
}

static void ready(VkCommandBuffer cb,Buffer buffer,bool ps){
  VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  b.buffer=buffer.buf; b.size=VK_WHOLE_SIZE;
  b.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
  auto dst=ps?VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
  vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,dst,0,0,nullptr,1,&b,0,nullptr);
}

// A producer is a zero-based index into the entire command_map. Prefilled
// inputs have no producer in the workload. Command indices restart per buffer.
struct Input{
  const char* source;
  const char* stage;
  int producer=-1;
};

struct Workload{
  p3::Resources r;
  std::vector<std::unique_ptr<Target>> targets;
  std::vector<Buffer> outputs;
  std::vector<VkCommandBuffer> commands;
  std::ostringstream rows;
  uint32_t frame=0,index=0;

  Workload(uint32_t draws,uint32_t dispatches){
    AttachmentOps ops;
    ops.generalColor=test.id==74;
    for(uint32_t i=0;i<draws;i++)
      targets.push_back(std::make_unique<Target>(256,256,p3::rgba,1,false,1,true,
          baseline::opt.verify,ops,ops.generalColor?VK_IMAGE_USAGE_SAMPLED_BIT:0));
    for(uint32_t i=0;i<dispatches;i++) outputs.push_back(r.output(pixels));
  }

  VkCommandBuffer begin(){
    frame=uint32_t(commands.size());
    index=0;
    commands.push_back(beginCmd());
    return commands.back();
  }

  void record(bool dispatch,Params pc,const char* role,std::initializer_list<Input> inputs){
    if(frame || index) rows<<",";
    rows<<"\n    {\"frame_id\": "<<frame<<", \"submit_id\": "<<r.uploads+frame
        <<", \"command_buffer_id\": "<<frame<<", \"command_index\": "<<index++
        <<", \"kind\": \""<<(dispatch?"dispatch":"draw")<<"\", \"role\": \""<<role<<"\"";
    if(dispatch) rows<<", \"cs_iterations\": "<<pc.cs;
    else rows<<", \"vs_iterations\": "<<pc.vs<<", \"ps_iterations\": "<<pc.ps;
    if(test.id==73 && test.b && frame) rows<<", \"execution_after_frame\": "<<frame-1;
    rows<<", \"inputs\": [";
    for(const auto& input:inputs){
      if(&input!=inputs.begin()) rows<<", ";
      rows<<"{\"source\": \""<<input.source<<"\", \"stage\": \""<<input.stage
          <<"\", \"producer\": "<<(input.producer<0?"null":std::to_string(input.producer))<<"}";
    }
    rows<<"]}";
  }

  void draw(uint32_t i,Pipeline pipe,VkDescriptorSet set,Params pc,const char* role,
            std::initializer_list<Input> inputs={}){
    auto cb=commands.back();
    targets[i]->begin(cb);
    p3::bind(cb,pipe,set);
    vkCmdPushConstants(cb,pipe.layout,p3::graphicsStages,0,sizeof(pc),&pc);
    vkCmdDraw(cb,vertices,1,0,0);
    vkCmdEndRenderPass(cb);
    record(false,pc,role,inputs);
  }

  void dispatch(Pipeline pipe,VkDescriptorSet set,Params pc,const char* role,
                std::initializer_list<Input> inputs={}){
    p3::dispatch(commands.back(),pipe,set,pc);
    record(true,pc,role,inputs);
  }

  void run(Manifest& m){
    // Finish recording the entire batch before submitting any frame.
    for(auto cb:commands) VK_CHECK(vkEndCommandBuffer(cb));
    for(auto cb:commands) p2::submit(C.queue,cb);
    VK_CHECK(vkQueueWaitIdle(C.queue));
    vkFreeCommandBuffers(C.dev,C.pool,uint32_t(commands.size()),commands.data());
    m.field("workload_submit",r.uploads); m.field("workload_submits",commands.size());
    m.field("frames",commands.size()); m.field("command_buffers",commands.size());
    m.field("draws",targets.size()); m.field("dispatches",outputs.size());
    m.field("vertices_per_draw",vertices); m.field("invocations_per_dispatch",pixels);
    m.fields<<",\n  \"command_map\": ["<<rows.str()<<"\n  ]";
  }

  bool check(uint32_t i,const Words& expected){
    return p3::checkImage(*targets[i],[&](uint32_t x,uint32_t y){return expected[x+y*256];});
  }
};

static bool spike(Manifest& m){
  constexpr uint32_t count=32, peak=8;
  Workload w(count,count);
  p3::Sets sets({{0,p3::storage,1,p3::cs}},count);
  auto gfx=w.r.graphics(w.targets[0]->rp,module(kScheduleVS),module(kSchedulePS));
  auto kernel=w.r.kernel(module(kScheduleCS),sets.layout);
  std::array<Params,count> params;
  for(uint32_t i=0;i<count;i++){
    auto& pc=params[i];
    pc.frame=i;
    pc.vs=pc.ps=pc.cs=36;
    uint32_t steps=i<peak?36:i==peak?128:32;
    if(test.a==1) pc.vs=steps;
    if(test.a==2) pc.ps=steps;
    if(test.a==3) pc.cs=steps;
    sets.buffer(0,w.outputs[i],i);
    auto cb=w.begin();
    if(i && test.b) vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,0,nullptr);
    w.draw(i,gfx,VK_NULL_HANDLE,pc,"color");
    w.dispatch(kernel,sets.sets[i],pc,"compute");
  }
  m.field("spike_stage",test.a); m.field("spike_frame",peak);
  m.field("steps_per_stage",36*count); m.field("serial",test.b);
  w.run(m);
  if(!baseline::opt.verify) return true;
  for(uint32_t i=0;i<count;i++)
    if(!p3::verify(w.outputs[i],computed(params[i])) || !w.check(i,colors(params[i]))) return false;
  return true;
}

// Sample both real and prefilled images in GENERAL throughout the workload.
// Upload all copies in all four variants, even if both real edges are enabled.
struct ImageCopies{
  std::vector<Image> images;
  VkSampler sampler{};
  ImageCopies(){
    VkSamplerCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VK_CHECK(vkCreateSampler(C.dev,&ci,nullptr,&sampler));
  }
  Image upload(p3::Resources& r,const Words& data){
    auto image=makeImage(256,256,p3::rgba,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT);
    images.push_back(image);
    auto host=p2::staging(data.data(),data.size()*4);
    auto cb=beginCmd();
    constexpr auto transfer=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    p3::transition(cb,image,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_UNDEFINED,transfer,
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; region.imageExtent={256,256,1};
    vkCmdCopyBufferToImage(cb,host.buf,image.img,transfer,1,&region);
    p3::transition(cb,image,VK_IMAGE_ASPECT_COLOR_BIT,transfer,VK_IMAGE_LAYOUT_GENERAL,
        VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
    submitWait(cb);
    freeBuffer(host);
    r.uploads++;
    return image;
  }
  ~ImageCopies(){
    vkDestroySampler(C.dev,sampler,nullptr);
    for(auto& image:images) freeImage(image);
  }
};

static bool feedback(Manifest& m){
  constexpr uint32_t count=16;
  constexpr auto sampled=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  const bool ps=test.a, realImage=test.b, realHistory=test.c;
  Workload w(count,count);
  ImageCopies copies;
  p3::Sets draws({{1,p3::storage,1,ps?p3::ps:p3::vs}},count);
  p3::Sets dispatches({{0,sampled,1,p3::cs},{1,p3::storage,1,p3::cs}},count);
  std::array<Words,count> color,history;
  Words seed=p3::results(count);
  for(uint32_t i=0;i<count;i++){
    Params pc; pc.frame=i;
    auto& prior=i?history[i-1]:seed;
    color[i]=colors(pc,ps?nullptr:&prior,ps?&prior:nullptr);
    history[i]=computed(pc,&color[i]);
    auto prefill=w.r.upload(prior);
    auto image=copies.upload(w.r,color[i]);
    draws.buffer(1,i && realHistory?w.outputs[i-1]:prefill,i);
    dispatches.image(sampled,realImage?w.targets[i]->color[0].view:image.view,
                     VK_IMAGE_LAYOUT_GENERAL,copies.sampler,i);
    dispatches.buffer(1,w.outputs[i],i);
  }
  auto gfx=w.r.graphics(w.targets[0]->rp,ps?module(kScheduleVS):module(kConsumeVS),
                        ps?module(kConsumePS):module(kSchedulePS),draws.layout);
  auto kernel=w.r.kernel(module(kP5History),dispatches.layout);
  for(uint32_t i=0;i<count;i++){
    Params pc; pc.frame=i;
    auto cb=w.begin();
    bool readPrevious=i && realHistory;
    if(readPrevious) ready(cb,w.outputs[i-1],ps);
    w.draw(i,gfx,draws.sets[i],pc,"color",
           {{!i?"seed":readPrevious?"history":"prefill_history",ps?"PS":"VS",
             readPrevious?int(2*i)-1:-1}});
    if(realImage)
      p3::transition(cb,w.targets[i]->color[0],VK_IMAGE_ASPECT_COLOR_BIT,
          VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,
          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
    w.dispatch(kernel,dispatches.sets[i],pc,"history",
               {{realImage?"color":"prefill_color","CS",realImage?int(2*i):-1}});
  }
  m.field("history_ps",ps); m.field("real_image",realImage); m.field("real_history",realHistory);
  m.field("image_dependencies",realImage?count:0); m.field("history_dependencies",realHistory?count-1:0);
  w.run(m);
  if(!baseline::opt.verify) return true;
  for(uint32_t i=0;i<count;i++)
    if(!p3::verify(w.outputs[i],history[i]) || !w.check(i,color[i])) return false;
  return true;
}

static bool lateConsumer(Manifest& m){
  constexpr uint32_t count=8;
  Workload w(count,1);
  p3::Sets dispatch({{0,p3::storage,1,p3::cs}});
  p3::Sets draws({{1,p3::storage,1,p3::ps}},count);
  auto expected=computed({});
  auto prefill=w.r.upload(expected);
  dispatch.buffer(0,w.outputs[0]);
  for(uint32_t i=0;i<count;i++) draws.buffer(1,i+1==test.a?w.outputs[0]:prefill,i);
  auto gfx=w.r.graphics(w.targets[0]->rp,module(kScheduleVS),module(kConsumePS),draws.layout);
  auto kernel=w.r.kernel(module(kScheduleCS),dispatch.layout);
  uint32_t barrier=test.b?test.a:1;
  auto cb=w.begin();
  w.dispatch(kernel,dispatch.sets[0],{},"producer");
  for(uint32_t i=0;i<count;i++){
    Params pc; pc.frame=i;
    bool consume=i+1==test.a;
    if(i+1==barrier) ready(cb,w.outputs[0],true);
    w.draw(i,gfx,draws.sets[i],pc,consume?"consumer":"independent",
           {{consume?"producer":"prefill","PS",consume?0:-1}});
  }
  m.field("consumer_draw",test.a); m.field("late_barrier",test.b);
  m.field("barrier_before_draw",barrier);
  w.run(m);
  if(!baseline::opt.verify) return true;
  if(!p3::verify(w.outputs[0],expected)) return false;
  for(uint32_t i=0;i<count;i++){
    Params pc; pc.frame=i;
    if(!w.check(i,colors(pc,nullptr,&expected))) return false;
  }
  return true;
}

static bool twoProducers(Manifest& m){
  Workload w(1,2);
  p3::Sets dispatch({{0,p3::storage,1,p3::cs}},2);
  p3::Sets draw({{1,p3::storage,1,p3::vs},{2,p3::storage,1,p3::ps}});
  auto gfx=w.r.graphics(w.targets[0]->rp,module(kConsumeVS),module(kP5ConsumeBothPS),draw.layout);
  auto kernel=w.r.kernel(module(kScheduleCS),dispatch.layout);
  uint32_t vs=test.a,ps=1-vs;
  draw.buffer(1,w.outputs[vs]); draw.buffer(2,w.outputs[ps]);
  std::array<Params,2> params;
  auto cb=w.begin();
  for(uint32_t i=0;i<2;i++){
    params[i].cs=test.b?(i?128:8):68;
    params[i].frame=i==ps; // Distinct seeds tied to the consumer stage.
    dispatch.buffer(0,w.outputs[i],i);
    w.dispatch(kernel,dispatch.sets[i],params[i],i==ps?"ps_input":"vs_input");
    if(!i && !test.c) ready(cb,w.outputs[0],test.a);
  }
  if(test.c) ready(cb,w.outputs[0],test.a);
  ready(cb,w.outputs[1],!test.a);
  w.draw(0,gfx,draw.sets[0],{},"consumer",
         {{"vs_input","VS",int(vs)},{"ps_input","PS",int(ps)}});
  m.field("ps_first",test.a); m.field("skew",test.b); m.field("late_barrier",test.c);
  w.run(m);
  if(!baseline::opt.verify) return true;
  Words values[]={computed(params[0]),computed(params[1])};
  return p3::verify(w.outputs[0],values[0]) && p3::verify(w.outputs[1],values[1]) &&
         w.check(0,colors({},&values[vs],&values[ps]));
}
} // namespace scheduleCases

static bool schedule(Manifest& m){
  switch(test.id){
    case 73: return scheduleCases::spike(m);
    case 74: return scheduleCases::feedback(m);
    case 75: return scheduleCases::lateConsumer(m);
    case 76: return scheduleCases::twoProducers(m);
    default: return false;
  }
}
} // namespace p5
