// SPDX-License-Identifier: MIT
#pragma once
namespace p3 {
using p2::Params;
static Words results(uint32_t frame,bool stream=false){
  Words data(65536);
  for(uint32_t i=0;i<data.size();i++){
    if(stream) for(unsigned j=0;j<16;j++) data[i]+=Batch::source(i+65536*j);
    else data[i]=Batch::chain(i+frame,32);
  }
  return data;
}

static void dispatch(VkCommandBuffer cb,Pipeline pipe,VkDescriptorSet set,Params pc){
  bind(cb,pipe,set,true);
  vkCmdPushConstants(cb,pipe.layout,cs,0,sizeof(pc),&pc);
  vkCmdDispatch(cb,1024,1,1);
}

static bool frames(Manifest& m){
  const bool fragment=test.a;
  const bool dependent=test.b>=2;
  Resources r;
  Sets sets({{0,storage,1,cs},{1,storage,1,fragment?ps:vs}},4);
  std::array<p2::Slot,4> slots;
  std::array<VkCommandBuffer,4> cmds;
  // Identical setup traffic in all variants. Frame zero uses a separate seed.
  for(uint32_t i=0;i<4;i++){
    slots[i].output=makeBuffer(65536*4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    slots[i].set=sets.sets[i];
    auto prefilled=r.upload(results(i?i-1:4));
    sets.buffer(0,slots[i].output,i);
    sets.buffer(1,i && dependent?slots[i-1].output:prefilled,i);
  }
  auto gfx=r.graphics(slots[0].target.rp,fragment?module(kScheduleVS):module(kConsumeVS),
                      fragment?module(kConsumePS):module(kSchedulePS),sets.layout);
  auto kernel=r.kernel(module(kScheduleCS),sets.layout);
  for(uint32_t i=0;i<4;i++){
    auto cb=cmds[i]=beginCmd();
    if(i && test.b){
      VkPipelineStageFlags src=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
      VkPipelineStageFlags dst=fragment?VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
      if(test.b==3) src=dst=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
      VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
      b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
      b.buffer=slots[i-1].output.buf; b.size=VK_WHOLE_SIZE;
      b.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
      vkCmdPipelineBarrier(cb,src,dst,0,0,nullptr,dependent?1:0,&b,0,nullptr);
    }
    Params pc;
    pc.frame=i;
    slots[i].target.begin(cb);
    bind(cb,gfx,slots[i].set);
    vkCmdPushConstants(cb,gfx.layout,graphicsStages,0,sizeof(pc),&pc);
    vkCmdDraw(cb,24576,1,0,0);
    vkCmdEndRenderPass(cb);
    dispatch(cb,kernel,slots[i].set,pc);
    VK_CHECK(vkEndCommandBuffer(cb));
  }
  for(auto cb:cmds) p2::submit(C.queue,cb);
  VK_CHECK(vkQueueWaitIdle(C.queue));
  vkFreeCommandBuffers(C.dev,C.pool,4,cmds.data());
  m.field("workload_submit",r.uploads); m.field("frames",4);
  m.field("draw_vertices",24576); m.field("cs_invocations",65536);
  m.field("iterations",32); m.field("previous_frame_read",dependent);
  if(!baseline::opt.verify) return true;
  for(uint32_t i=0;i<4;i++){
    if(!verify(slots[i].output,results(i))) return false;
    auto input=results(i?i-1:4);
    if(!checkImage(slots[i].target,[&](uint32_t x,uint32_t y){
      uint32_t id=x+256*y,cell=x/4+64*(y/4);
      uint32_t v=Batch::chain((cell+i)^(fragment?0:input[cell]),32)^id;
      return Batch::chain(v^(fragment?input[id]:0),32);
    })) return false;
  }
  return true;
}

static bool contention(Manifest& m){
  bool withCS=test.b!=0, withPS=test.b!=1, stream=test.a;
  Resources r;
  Target target(256,256,rgba,1,false,1,true,baseline::opt.verify);
  Sets sets({{0,storage,1,cs},{1,storage,1,ps},{2,storage,1,cs}});
  Words data(1048576);
  for(uint32_t i=0;i<data.size();i++) data[i]=Batch::source(i);
  // Keep the uploads and allocations identical in both solos and all pairs.
  auto out=r.output(65536);
  sets.buffer(0,out); sets.buffer(1,r.upload(data)); sets.buffer(2,r.upload(data));
  auto gfx=r.graphics(target.rp,module(kQuadVert),module(kStreamPS),sets.layout);
  auto kernel=r.kernel(stream?module(kStreamCS):module(kScheduleCS),sets.layout);
  auto cb=beginCmd();
  if(withCS) dispatch(cb,kernel,sets.sets[0],{});
  if(test.b==2) vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
      VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,0,nullptr);
  if(withPS){
    target.begin(cb);
    bind(cb,gfx,sets.sets[0]);
    vkCmdDraw(cb,3,1,0,0);
    vkCmdEndRenderPass(cb);
  }
  submitWait(cb);
  m.field("workload_submit",r.uploads); m.field("serial",test.b==2);
  m.field("cs_invocations",withCS?65536:0); m.field("draws",withPS);
  m.field("ps_read_bytes",withPS?data.size()*4:0); m.field("cs_read_bytes",stream?data.size()*4:0);
  if(!baseline::opt.verify) return true;
  if(withCS && !verify(out,results(0,stream))) return false;
  if(!withPS) return true;
  auto sums=results(0,true);
  return checkImage(target,[&](uint32_t x,uint32_t y){return sums[x+256*y];});
}

static bool indirect(Manifest& m){
  bool dispatches=test.a, generated=test.b==2;
  Resources r;
  Target target(256,256,rgba,1,false,1,true,baseline::opt.verify);
  Sets sets({{0,storage,1,cs}},2);
  Words args;
  for(uint32_t i=0;i<64;i++){
    if(dispatches) args.insert(args.end(),{16,1,1});
    else args.insert(args.end(),{384,1,384*i,0});
  }
  auto out=r.output(65536);
  sets.buffer(0,out);
  Buffer commands;
  Pipeline generator{};
  if(generated){
    commands=r.output(args.size(),VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    sets.buffer(0,commands,1);
    generator=r.kernel(module(kArgs),sets.layout);
  }else if(test.b){
    commands=r.upload(args,VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
  }
  auto pipe=dispatches?r.kernel(module(kScheduleCS),sets.layout):
                       r.graphics(target.rp,module(kScheduleVS),module(kSchedulePS));
  auto cb=beginCmd();
  if(generated){
    bind(cb,generator,sets.sets[1],true);
    vkCmdPushConstants(cb,generator.layout,cs,0,4,&test.a);
    vkCmdDispatch(cb,1,1,1);
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT; b.dstAccessMask=VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                         0,1,&b,0,nullptr,0,nullptr);
  }
  Params pc;
  if(dispatches) bind(cb,pipe,sets.sets[0],true);
  else{
    target.begin(cb);
    bind(cb,pipe);
    vkCmdPushConstants(cb,pipe.layout,graphicsStages,0,sizeof(pc),&pc);
  }
  for(uint32_t i=0;i<64;i++){
    if(dispatches){
      // VkDispatchIndirectCommand has no base. Select a disjoint output range
      // with the same push constant in all three variants.
      pc.base=1024*i;
      vkCmdPushConstants(cb,pipe.layout,cs,0,sizeof(pc),&pc);
      if(test.b) vkCmdDispatchIndirect(cb,commands.buf,i*sizeof(VkDispatchIndirectCommand));
      else vkCmdDispatch(cb,16,1,1);
    }else if(test.b) vkCmdDrawIndirect(cb,commands.buf,i*sizeof(VkDrawIndirectCommand),1,16);
    else vkCmdDraw(cb,384,1,i*384,0);
  }
  if(!dispatches) vkCmdEndRenderPass(cb);
  submitWait(cb);
  m.field("workload_submit",r.uploads); m.field("commands",64); m.field("generator_dispatches",generated);
  m.field("indirect_bytes",commands.size); m.field(dispatches?"invocations":"vertices",dispatches?65536:24576);
  if(!baseline::opt.verify) return true;
  if(test.b && !verify(commands,args)) return false;
  if(dispatches) return verify(out,results(0));
  return checkImage(target,[](uint32_t x,uint32_t y){
    return Batch::chain(Batch::chain(x/4+64*(y/4),32)^(x+256*y),32);
  });
}

static bool schedule(Manifest& m){
  if(test.id==41) return frames(m);
  if(test.id==42) return contention(m);
  return indirect(m);
}
} // namespace p3
