// SPDX-License-Identifier: MIT
#pragma once
#include "p4_schedule_spv.h"
#include <memory>

namespace p4 {
// Command indices count draws and dispatches in one primary command buffer.
// Setup submits have host IDs, but no frame IDs or completion records.
struct CommandMap{
  std::ostringstream rows;
  unsigned count=0;
  void add(uint32_t frame,uint32_t submit,uint32_t buffer,uint32_t command,
           bool dispatch,int strip=-1){
    if(count++) rows<<",";
    rows<<"\n    {\"frame_id\": "<<frame<<", \"submit_id\": "<<submit
        <<", \"command_buffer_id\": "<<buffer<<", \"command_index\": "<<command
        <<", \"kind\": \""<<(dispatch?"dispatch":"draw")<<"\"";
    if(strip>=0) rows<<", \"strip\": "<<strip;
    rows<<"}";
  }
  void write(Manifest& m)const{
    m.fields<<",\n  \"command_map\": ["<<rows.str()<<"\n  ]";
  }
};

static bool strips(Manifest& m){
  constexpr uint32_t count=16,rows=16,cols=256;
  const uint32_t batch=test.a;
  std::array<std::unique_ptr<Target>,count> images;
  std::array<Buffer,count> outputs;
  p3::Resources r;
  p3::Sets sets({{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,p3::cs},
                 {1,p3::storage,1,p3::cs}},count);
  VkSampler sampler{};
  VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  VK_CHECK(vkCreateSampler(C.dev,&sci,nullptr,&sampler));
  for(uint32_t i=0;i<count;i++){
    images[i]=std::make_unique<Target>(cols,rows,p3::rgba,1,false,1,true,false,
                                       AttachmentOps{},VK_IMAGE_USAGE_SAMPLED_BIT);
    outputs[i]=r.output(rows*cols);
    sets.image(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,images[i]->color[0].view,
               p3::readLayout,sampler,i);
    sets.buffer(1,outputs[i],i);
  }
  auto gfx=r.graphics(images[0]->rp,module(kQuadVert),module(kStripPS));
  auto kernel=r.kernel(module(kStripCS),sets.layout);
  CommandMap map;
  auto cb=beginCmd();
  VkPipelineStageFlags src=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  VkPipelineStageFlags dst=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  if(test.b) src=dst=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  for(uint32_t block=0;block<count;block+=batch){
    for(uint32_t i=block;i<block+batch;i++){
      uint32_t y=i*rows;
      images[i]->begin(cb);
      vkCmdPushConstants(cb,gfx.layout,p3::graphicsStages,0,sizeof(y),&y);
      p3::triangle(cb,gfx);
      vkCmdEndRenderPass(cb);
      map.add(0,0,0,map.count,false,i);
    }
    for(uint32_t i=block;i<block+batch;i++){
      p3::transition(cb,images[i]->color[0],VK_IMAGE_ASPECT_COLOR_BIT,p3::colorLayout,p3::readLayout,
                     src,dst,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
      p3::bind(cb,kernel,sets.sets[i],true);
      vkCmdDispatch(cb,cols/8,rows/8,1);
      map.add(0,0,0,map.count,true,i);
    }
  }
  submitWait(cb);
  vkDestroySampler(C.dev,sampler,nullptr);
  m.field("workload_submit",0); m.field("workload_submits",1);
  m.field("frames",1); m.field("command_buffers",1); m.field("strips_per_batch",batch);
  m.field("strip_height",rows); m.field("width",cols); m.field("height",rows*count);
  m.field("draws",count); m.field("dispatches",count); m.field("all_commands",test.b);
  map.write(m);
  if(!baseline::opt.verify) return true;
  Words expected(rows*cols);
  for(uint32_t i=0;i<count;i++){
    for(uint32_t k=0;k<expected.size();k++) expected[k]=p3::pattern(k%cols,i*rows+k/cols);
    if(!p3::verify(outputs[i],expected)) return false;
  }
  return true;
}

struct FrameBatch{
  const uint32_t frames=test.id==57?32:16;
  const uint32_t buffers=test.id==60?test.a:frames;
  const uint32_t submits=test.id==60?test.b:frames;
  const uint32_t lag=test.id==58?test.b:0;
  const bool serial=test.id==57 && test.b, events=lag && test.c;
  const bool readVS=lag && !test.a, readPS=lag && test.a;
  std::vector<p2::Slot> slots{frames};
  std::vector<VkEvent> signals=std::vector<VkEvent>(events?frames-lag:0);
  p3::Resources r;
  p3::Sets sets{{{0,p3::storage,1,p3::cs},{1,p3::storage,1,readPS?p3::ps:p3::vs}},frames};
  p2::Params pc;
  Pipeline gfx,kernel;
  CommandMap map;

  FrameBatch(){
    if(test.id==57){
      if(test.a==1) pc.vs=128;
      if(test.a==2) pc.ps=128;
      if(test.a==3) pc.cs=128;
    }
    VkEventCreateInfo ci{VK_STRUCTURE_TYPE_EVENT_CREATE_INFO};
    for(auto& signal:signals) VK_CHECK(vkCreateEvent(C.dev,&ci,nullptr,&signal));
    for(uint32_t i=0;i<frames;i++){
      auto& slot=slots[i];
      slot.output=makeBuffer(65536*4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
                             VK_BUFFER_USAGE_TRANSFER_SRC_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
      slot.set=sets.sets[i];
      sets.buffer(0,slot.output,i);
      if(lag){
        // History before frame zero has unique, reproducible seeds.
        auto prior=i<lag?r.upload(p3::results(frames+i)):slots[i-lag].output;
        sets.buffer(1,prior,i);
      }
    }
    gfx=r.graphics(slots[0].target.rp,readVS?module(kConsumeVS):module(kScheduleVS),
                   readPS?module(kConsumePS):module(kSchedulePS),sets.layout);
    kernel=r.kernel(module(kScheduleCS),sets.layout);
  }
  ~FrameBatch(){
    for(auto signal:signals) vkDestroyEvent(C.dev,signal,nullptr);
  }

  void wait(VkCommandBuffer cb,uint32_t producer)const{
    constexpr auto src=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    auto dst=readVS?VK_PIPELINE_STAGE_VERTEX_SHADER_BIT:VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer=slots[producer].output.buf; barrier.size=VK_WHOLE_SIZE;
    barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    if(events) vkCmdWaitEvents(cb,1,&signals[producer],src,dst,0,nullptr,1,&barrier,0,nullptr);
    else vkCmdPipelineBarrier(cb,src,dst,0,0,nullptr,1,&barrier,0,nullptr);
  }

  void record(VkCommandBuffer cb,uint32_t i){
    if(i && serial) vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,0,nullptr);
    if(lag && i>=lag) wait(cb,i-lag);
    pc.frame=i;
    auto& slot=slots[i];
    slot.target.begin(cb);
    p3::bind(cb,gfx,slot.set);
    vkCmdPushConstants(cb,gfx.layout,p3::graphicsStages,0,sizeof(pc),&pc);
    vkCmdDraw(cb,24576,1,0,0);
    vkCmdEndRenderPass(cb);
    p3::dispatch(cb,kernel,slot.set,pc);
    if(i<signals.size()) vkCmdSetEvent(cb,signals[i],VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
  }

  void run(Manifest& m){
    std::vector<VkCommandBuffer> commands(buffers);
    uint32_t perBuffer=frames/buffers,perSubmit=buffers/submits;
    for(uint32_t b=0;b<buffers;b++){
      auto cb=commands[b]=beginCmd();
      for(uint32_t j=0;j<perBuffer;j++){
        uint32_t frame=b*perBuffer+j;
        record(cb,frame);
        map.add(frame,r.uploads+b/perSubmit,b,2*j,false);
        map.add(frame,r.uploads+b/perSubmit,b,2*j+1,true);
      }
      VK_CHECK(vkEndCommandBuffer(cb));
    }
    for(uint32_t i=0;i<submits;i++){
      VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      info.commandBufferCount=perSubmit; info.pCommandBuffers=commands.data()+perSubmit*i;
      VK_CHECK(vkQueueSubmit(C.queue,1,&info,VK_NULL_HANDLE));
    }
    VK_CHECK(vkQueueWaitIdle(C.queue));
    vkFreeCommandBuffers(C.dev,C.pool,buffers,commands.data());
    m.field("workload_submit",r.uploads); m.field("workload_submits",submits);
    m.field("frames",frames); m.field("command_buffers",buffers); m.field("serial",serial);
    m.field("draws",frames); m.field("dispatches",frames);
    m.field("vertices_per_draw",24576); m.field("invocations_per_dispatch",65536);
    m.field("vs_iterations",pc.vs); m.field("ps_iterations",pc.ps); m.field("cs_iterations",pc.cs);
    if(lag){
      m.field("frame_delta",lag); m.field("events",signals.size());
      m.field("dependencies",frames-lag);
    }
    map.write(m);
  }

  bool verify(){
    for(uint32_t i=0;i<frames;i++){
      Words expected(65536);
      for(uint32_t j=0;j<expected.size();j++) expected[j]=p2::Batch::chain(j+i,pc.cs);
      if(!p3::verify(slots[i].output,expected)) return false;
      Words prior;
      if(lag) prior=p3::results(i<lag?frames+i:i-lag);
      if(!p3::checkImage(slots[i].target,[&](uint32_t x,uint32_t y){
        uint32_t id=x+y*256,cell=x/4+(y/4)*64;
        uint32_t seed=(cell+i)^(readVS?prior[cell]:0);
        uint32_t value=p2::Batch::chain(seed,pc.vs)^id;
        return p2::Batch::chain(value^(readPS?prior[id]:0),pc.ps);
      })) return false;
    }
    return true;
  }
};

static bool schedule(Manifest& m){
  if(test.id==59) return strips(m);
  FrameBatch batch;
  batch.run(m);
  return !baseline::opt.verify || batch.verify();
}
} // namespace p4
