// SPDX-License-Identifier: MIT
#pragma once

namespace p2 {

// Use the same instance API for all three paths, including the control.
// A 1.0 loader can still run the control without the version query.
static uint32_t renderingApi(){
  auto enumerate=reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
      vkGetInstanceProcAddr(VK_NULL_HANDLE,"vkEnumerateInstanceVersion"));
  uint32_t version=VK_API_VERSION_1_0;
  if(enumerate) VK_CHECK(enumerate(&version));
  return std::min(version,uint32_t(VK_API_VERSION_1_3));
}

static const char* configureRendering(uint32_t instanceApi,VkDeviceCreateInfo& device){
  if(test.rendering==Rendering::renderpass) return nullptr;
  const auto api=std::min(instanceApi,C.props.apiVersion);
  if(test.rendering==Rendering::khr){
    // Vulkan 1.2 provides the renderpass2 and depth/stencil resolve dependencies.
    if(api<VK_API_VERSION_1_2) return "KHR path requires Vulkan 1.2";
    static const char* extension=VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME;
    uint32_t count=0;
    VK_CHECK(vkEnumerateDeviceExtensionProperties(C.phys,nullptr,&count,nullptr));
    std::vector<VkExtensionProperties> extensions(count);
    VK_CHECK(vkEnumerateDeviceExtensionProperties(C.phys,nullptr,&count,extensions.data()));
    if(std::none_of(extensions.begin(),extensions.end(),[](const auto& item){
         return !strcmp(item.extensionName,extension);
       })) return "VK_KHR_dynamic_rendering unavailable";
    device.enabledExtensionCount=1;
    device.ppEnabledExtensionNames=&extension;
  }else if(api<VK_API_VERSION_1_3) return "core dynamic rendering requires Vulkan 1.3";

  static VkPhysicalDeviceDynamicRenderingFeatures dynamic{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
  VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  features.pNext=&dynamic;
  vkGetPhysicalDeviceFeatures2(C.phys,&features);
  if(!dynamic.dynamicRendering) return "dynamicRendering feature unavailable";
  device.pNext=&dynamic;
  return nullptr;
}

// 64 disjoint four-column strips. Every pass contributes unique pixels to
// the final image, so missing a STORE or clearing on resume is observable.
static bool renderBoundaries(Manifest& m){
  constexpr uint32_t side=256,draws=64;
  constexpr VkFormat format=VK_FORMAT_R8G8B8A8_UNORM;
  const bool dynamic=test.rendering!=Rendering::renderpass;
  const bool khr=test.rendering==Rendering::khr;
  const uint32_t passes=test.renderPasses,perPass=draws/passes;
  PFN_vkCmdBeginRendering begin=nullptr;
  PFN_vkCmdEndRendering end=nullptr;
  if(dynamic){
    begin=reinterpret_cast<PFN_vkCmdBeginRendering>(
        vkGetDeviceProcAddr(C.dev,khr?"vkCmdBeginRenderingKHR":"vkCmdBeginRendering"));
    end=reinterpret_cast<PFN_vkCmdEndRendering>(
        vkGetDeviceProcAddr(C.dev,khr?"vkCmdEndRenderingKHR":"vkCmdEndRendering"));
    if(!begin || !end) return baseline::fail("missing dynamic rendering device commands");
  }

  AttachmentOps ops{};
  ops.explicitLayout=true;
  ops.dynamic=dynamic;
  Target target(side,side,format,1,false,1,true,baseline::opt.verify,ops);
  // The compatible second pass only changes CLEAR to LOAD.
  VkRenderPass resume=!dynamic && passes>1?target.pass(false,{true}):VK_NULL_HANDLE;
  PipeCfg cfg;
  cfg.vs=module(kTileVS);
  cfg.fs=module(kTilePS);
  cfg.pushStages=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT;
  cfg.pushBytes=12;
  if(dynamic) cfg.dynamicColor=format;
  auto pipe=makePipeline(target.rp,cfg);

  VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  attachment.imageView=target.color[0].view;
  attachment.imageLayout=target.colorLayout;
  attachment.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea.extent={side,side};
  info.layerCount=1;
  info.colorAttachmentCount=1;
  info.pColorAttachments=&attachment;

  auto cb=beginCmd();
  // Transition explicitly even for the classic render pass. Both paths use
  // identical layouts and barriers before the first pass and between passes.
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;
  barrier.newLayout=target.colorLayout;
  barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  barrier.image=target.color[0].img;
  barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
  barrier.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,0,nullptr,0,nullptr,1,&barrier);
  // State persists across inline render passes. Vary only the boundaries,
  // keeping the viewport, pipeline bind and push constants once per batch.
  target.viewport(cb);
  vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pipe.pipe);
  const uint32_t pc[]={0,0,1};
  vkCmdPushConstants(cb,pipe.layout,cfg.pushStages,0,sizeof(pc),pc);
  for(uint32_t i=0;i<passes;i++){
    if(i) attachmentReady(cb);
    if(dynamic){
      attachment.loadOp=i?VK_ATTACHMENT_LOAD_OP_LOAD:VK_ATTACHMENT_LOAD_OP_CLEAR;
      begin(cb,&info);
    }else target.beginPass(cb,i?resume:target.rp);
    for(uint32_t j=0;j<perPass;j++){
      constexpr uint32_t width=side/draws;
      VkRect2D strip{{int32_t((i*perPass+j)*width),0},{width,side}};
      vkCmdSetScissor(cb,0,1,&strip);
      vkCmdDraw(cb,3,1,0,0);
    }
    if(dynamic) end(cb);
    else vkCmdEndRenderPass(cb);
  }
  submitWait(cb);
  if(resume) vkDestroyRenderPass(C.dev,resume,nullptr);
  p1::release(pipe,cfg);

  m.fields<<",\n  \"rendering_path\": "<<capture::quote(renderingName(test.rendering));
  m.field("workload_submit",0); m.field("workload_submits",1);
  m.field("width",side); m.field("height",side); m.field("msaa",1);
  m.field("passes",passes); m.field("draws",draws); m.field("draws_per_pass",perPass);
  m.field("clear_passes",1); m.field("load_passes",passes-1); m.field("store_passes",passes);
  m.field("inter_pass_barriers",passes-1); m.field("covered_pixels",side*side);
  if(!baseline::opt.verify) return true;
  const auto bytes=p1::readColor(target,0);
  for(uint32_t y=0;y<side;y++) for(uint32_t x=0;x<side;x++){
    if(!matches(&bytes[4*(x+y*side)],pixel(1,x,y))){
      fprintf(stderr,"pixel mismatch (%u,%u) in %s\n",x,y,test.name.c_str());
      return false;
    }
  }
  m.field("image_checksum",capture::checksum(bytes.data(),bytes.size()));
  return true;
}

} // namespace p2
