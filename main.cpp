// vk-microbench: triangle, pixel and texel rates, cross-frame shader overlap
// SPDX-License-Identifier: MIT
#include <vulkan/vulkan.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <fstream>
#include <set>
#include <string>
#include <vector>
#include "shaders_spv.h"
#include "p1_graphics_spv.h"

#define VK_CHECK(x) do{ VkResult r=(x); if(r!=VK_SUCCESS){ \
  fprintf(stderr,"Vulkan error %d at %s:%d\n",(int)r,__FILE__,__LINE__); exit(1);} }while(0)

struct Options{
  std::string test="all", json, caseId, profile, topology="list", format="rgba8", filter="linear";
  int device=-1, repeats=5;
  double targetMs=200.0;
  uint32_t triangles=1000000, width=1920, height=1080, layers=16;
  uint32_t triSize=2, triRT=1024, msaa=1, samples=16, texSize=1024;
  uint32_t frames=2, iterations=128, fixedPasses=0;
  std::string csOrder="after", overlapMode="trace";
  float aniso=1.0f;
  bool depth=false, blend=false, sweep=true, verifyGraphics=false;
};
static Options O;

static bool argVal(int argc,char**argv,int&i,const char*name,std::string&out){
  std::string a=argv[i]; std::string n=name;
  if(a==n && i+1<argc){ out=argv[++i]; return true; }
  if(a.rfind(n+"=",0)==0){ out=a.substr(n.size()+1); return true; }
  return false;
}
static double positiveNumber(const char* flag,const std::string& value,double minimum){
  char* end=nullptr;
  double n=std::strtod(value.c_str(),&end);
  if(*end || !std::isfinite(n) || n<=0 || n<minimum || n>std::numeric_limits<float>::max()){
    fprintf(stderr,"invalid value for %s\n",flag); exit(1);
  }
  return n;
}
static bool toggle(const char* flag,const std::string& value){
  if(value=="on") return true;
  if(value=="off") return false;
  fprintf(stderr,"%s expects on or off\n",flag); exit(1);
}
static void usage(){
  printf(
"vk-microbench - offscreen rates and fixed simulator workloads\n"
"Usage: vk-microbench [options]\n"
"  Headless Vulkan (no surface or swapchain). Success 0, error 1, unsupported preset 77.\n"
"  --profile full|smoke  full (default) or small untimed workloads for rates and P0\n"
"                        smoke uses one fixed pass, no sweep. Explicit sizes override defaults.\n"
"                        P1-P6 stay fixed. Use tools/pN.py --case NAME for one catalog case.\n"
"  --test triangle|pixel|texel|all|overlap   (default all: three rate tests)\n"
"  --test p6 --op NAME   see --list-p6, --verify for output checks\n"
"  --test p5 --op NAME   see --list-p5, --verify for output checks\n"
"  --test p4 --op NAME   see --list-p4, --verify for output checks\n"
"  --test p3 --op NAME   see --list-p3, --offsets FILE for topics 50/51\n"
"  --test p2 --op NAME   use --list-p2 for all presets, --verify for output checks\n"
"    extra P2 ops: 39-renderpass-N, 39-dynamic-N, 39-dynamic-khr-N (N=1/4/16/64)\n"
"  --test p1 --op NAME   use --list-p1 for all presets, --wave-size 4/8/16/32/64\n"
"    extra P1 ops: 14-prefix-N, 18-strideN, 19-ssbo-fan-N, 19-shared-fan-N\n"
"  --test command|stage|fma|memory   (one fixed simulator workload)\n"
"  --fixed-passes N      rate tests: one recording, no timing/calibration\n"
"  --no-sweep            run single config from flags below\n"
"  --device N            physical device index (see --list-devices)\n"
"  --list-devices\n"
"  --verify              read back supported workloads, including overlap trace/serial\n"
"                        and pixel --no-sweep --fixed-passes N --format rgba8\n"
"  --case-id NAME        stable capture ID for JSON and simulator joins\n"
"  --json FILE           also write JSON results\n"
"  --repeats N           measured repeats, median reported (default 5)\n"
"  --target-ms MS        calibration target per repeat (default 200)\n"
"Triangle: --triangles N --tri-size PX --topology list|strip --tri-rt PX\n"
"Pixel:    --width W --height H --layers N --format rgba8|bgra8|rgba16f\n"
"          --msaa 1|2|4|8 --depth on|off --blend on|off\n"
"Texel:    --samples N (per pixel) --tex-size PX --filter nearest|linear\n"
"          --aniso F (1=off)  plus pixel width/height\n"
"Command:  --op empty|draw-zero|draw-min|draw-split|dispatch-zero|dispatch-min|dispatch-split\n"
"          --commands N (default 1), --groups N for dispatch-split\n"
"Stage:    --op vs|ps|cs --iterations N (default 128)\n"
"          VS: --vertices 3..24576 (multiple of 3), PS: --width W --height H (default 256 each)\n"
"FMA:      --iterations N --chains 1|2|4|8 (total scalar FMA/thread, default 128)\n"
"Compute:  --groups N --local-size N (default 64 each) --verify for output checks\n"
"Memory:   --op chase|read|write|copy --kib N (power of two, default 64)\n"
"          --steps N for chase, --requests 1|4|16 and --local-size N for streams\n"
"Overlap:  --frames 2..8 (default 2) --iterations 1..4096 (default 128)\n"
"          --cs-order before|after (relative to graphics, default after)\n"
"          --overlap-mode trace|serial|clock (default trace, one batch)\n"
"          clock uses --repeats and requires VK_KHR_shader_clock.\n");
}

struct Ctx{
  VkInstance inst; VkPhysicalDevice phys; VkDevice dev; VkQueue queue;
  uint32_t qfam; VkPhysicalDeviceProperties props; VkPhysicalDeviceMemoryProperties memProps;
  VkCommandPool pool; VkQueryPool queries;
  uint32_t findMem(uint32_t bits, VkMemoryPropertyFlags want) const{
    for(uint32_t i=0;i<memProps.memoryTypeCount;i++)
      if((bits>>i&1) && (memProps.memoryTypes[i].propertyFlags & want)==want) return i;
    // fallback: any matching bits
    for(uint32_t i=0;i<memProps.memoryTypeCount;i++) if(bits>>i&1) return i;
    fprintf(stderr,"no memory type\n"); exit(1);
  }
};
static Ctx C;
#include "capture.h"

struct Buffer{ VkBuffer buf=VK_NULL_HANDLE; VkDeviceMemory mem=VK_NULL_HANDLE; VkDeviceSize size=0; };
static Buffer makeBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props,
                         uint32_t otherFamily=VK_QUEUE_FAMILY_IGNORED){
  Buffer b; b.size=size;
  VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  ci.size=size; ci.usage=usage; ci.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
  uint32_t families[]={C.qfam,otherFamily};
  if(otherFamily!=VK_QUEUE_FAMILY_IGNORED && otherFamily!=C.qfam){
    ci.sharingMode=VK_SHARING_MODE_CONCURRENT;
    ci.queueFamilyIndexCount=2; ci.pQueueFamilyIndices=families;
  }
  VK_CHECK(vkCreateBuffer(C.dev,&ci,nullptr,&b.buf));
  VkMemoryRequirements req; vkGetBufferMemoryRequirements(C.dev,b.buf,&req);
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  ai.allocationSize=req.size; ai.memoryTypeIndex=C.findMem(req.memoryTypeBits,props);
  VK_CHECK(vkAllocateMemory(C.dev,&ai,nullptr,&b.mem));
  VK_CHECK(vkBindBufferMemory(C.dev,b.buf,b.mem,0));
  return b;
}
static void freeBuffer(Buffer&b){ if(b.buf)vkDestroyBuffer(C.dev,b.buf,nullptr); if(b.mem)vkFreeMemory(C.dev,b.mem,nullptr); b={}; }

static VkCommandBuffer beginCmd(VkCommandPool pool=VK_NULL_HANDLE){
  VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  ai.commandPool=pool?pool:C.pool; ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount=1;
  VkCommandBuffer cb; VK_CHECK(vkAllocateCommandBuffers(C.dev,&ai,&cb));
  VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  VK_CHECK(vkBeginCommandBuffer(cb,&bi));
  return cb;
}
static void submitWait(VkCommandBuffer cb){
  VK_CHECK(vkEndCommandBuffer(cb));
  VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  si.commandBufferCount=1; si.pCommandBuffers=&cb;
  capture::submit(C.queue,si);
  VK_CHECK(vkQueueWaitIdle(C.queue));
  vkFreeCommandBuffers(C.dev,C.pool,1,&cb);
}
// Upload via staging into a device-local buffer (falls back to host-visible).
static Buffer uploadBuffer(const void*data,VkDeviceSize size,VkBufferUsageFlags usage){
  Buffer dst=makeBuffer(size,usage|VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  Buffer stg=makeBuffer(size,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  void*p; VK_CHECK(vkMapMemory(C.dev,stg.mem,0,size,0,&p)); memcpy(p,data,(size_t)size); vkUnmapMemory(C.dev,stg.mem);
  VkCommandBuffer cb=beginCmd();
  VkBufferCopy cp{0,0,size}; vkCmdCopyBuffer(cb,stg.buf,dst.buf,1,&cp);
  VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  ready.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; ready.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT;
  vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                       0,1,&ready,0,nullptr,0,nullptr);
  submitWait(cb); freeBuffer(stg);
  return dst;
}

struct Image{ VkImage img=VK_NULL_HANDLE; VkDeviceMemory mem=VK_NULL_HANDLE; VkImageView view=VK_NULL_HANDLE; };
static Image makeImage(uint32_t w,uint32_t h,VkFormat fmt,VkImageUsageFlags usage,
                       VkSampleCountFlagBits samples=VK_SAMPLE_COUNT_1_BIT,
                       VkImageAspectFlags aspect=VK_IMAGE_ASPECT_COLOR_BIT,uint32_t levels=1,
                       uint32_t layers=1){
  Image im;
  VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ci.imageType=VK_IMAGE_TYPE_2D; ci.format=fmt; ci.extent={w,h,1};
  ci.mipLevels=levels; ci.arrayLayers=layers; ci.samples=samples;
  ci.tiling=VK_IMAGE_TILING_OPTIMAL; ci.usage=usage;
  ci.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
  VK_CHECK(vkCreateImage(C.dev,&ci,nullptr,&im.img));
  VkMemoryRequirements req; vkGetImageMemoryRequirements(C.dev,im.img,&req);
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  ai.allocationSize=req.size;
  ai.memoryTypeIndex=C.findMem(req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  VK_CHECK(vkAllocateMemory(C.dev,&ai,nullptr,&im.mem));
  VK_CHECK(vkBindImageMemory(C.dev,im.img,im.mem,0));
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image=im.img; vi.viewType=layers>1?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D; vi.format=fmt;
  vi.subresourceRange={aspect,0,levels,0,layers};
  VK_CHECK(vkCreateImageView(C.dev,&vi,nullptr,&im.view));
  return im;
}
static void freeImage(Image&im){
  if(im.view)vkDestroyImageView(C.dev,im.view,nullptr);
  if(im.img)vkDestroyImage(C.dev,im.img,nullptr);
  if(im.mem)vkFreeMemory(C.dev,im.mem,nullptr);
  im={};
}

static VkShaderModule shader(const uint32_t*code,size_t words){
  VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  ci.codeSize=words*4; ci.pCode=code;
  VkShaderModule m; VK_CHECK(vkCreateShaderModule(C.dev,&ci,nullptr,&m));
  capture::recordShader(code,words);
  return m;
}
static VkFormat parseFormat(const std::string&s){
  if(s=="rgba8") return VK_FORMAT_R8G8B8A8_UNORM;
  if(s=="bgra8") return VK_FORMAT_B8G8R8A8_UNORM;
  if(s=="rgba16f") return VK_FORMAT_R16G16B16A16_SFLOAT;
  fprintf(stderr,"unknown format %s\n",s.c_str()); exit(1);
}
static VkSampleCountFlagBits sampleCount(uint32_t n){
  switch(n){case 1:return VK_SAMPLE_COUNT_1_BIT;case 2:return VK_SAMPLE_COUNT_2_BIT;
    case 4:return VK_SAMPLE_COUNT_4_BIT;case 8:return VK_SAMPLE_COUNT_8_BIT;
    default:fprintf(stderr,"msaa must be 1/2/4/8\n");exit(1);}
}

struct Result{
  std::string test, config;
  double value=0; std::string unit; double ms=0; double work=0;
  uint32_t workloadSubmit=capture::submits-1;
};
static std::vector<Result> results;

// Render target bundle: color (+resolve if MSAA) (+depth), renderpass, framebuffer.
struct AttachmentOps{
  bool load=false,discard=false,transient=false,loadDepth=false;
  bool generalColor=false,noResolve=false;
  bool explicitLayout=false,dynamic=false;
};
struct Target{
  uint32_t w,h; VkFormat fmt; VkSampleCountFlagBits samples;
  Image color[4],resolve[4],depthImg;
  VkImageLayout colorLayout;
  uint32_t count;
  Image& output(uint32_t index){return resolve[index].img?resolve[index]:color[index];}
  VkRenderPass rp=VK_NULL_HANDLE; VkFramebuffer fb=VK_NULL_HANDLE;
  Target(uint32_t w_,uint32_t h_,VkFormat f,uint32_t msaa,bool depth,
         uint32_t colors=1,bool clear=false,bool readback=false,AttachmentOps ops={},
         VkImageUsageFlags extraUsage=0):w(w_),h(h_),fmt(f),count(colors){
    samples=sampleCount(msaa);
    colorLayout=ops.generalColor?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    bool resolveColor=msaa>1 && !ops.noResolve;
    VkImageUsageFlags usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|extraUsage;
    if(readback) usage|=VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkImageUsageFlags colorUsage=resolveColor?VkImageUsageFlags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT):usage;
    if(ops.transient) colorUsage|=VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    for(uint32_t i=0;i<count;i++){
      color[i]=makeImage(w,h,fmt,colorUsage,samples);
      if(resolveColor) resolve[i]=makeImage(w,h,fmt,usage);
    }
    if(depth){
      VkImageUsageFlags depthUsage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
      if(ops.loadDepth) depthUsage|=VK_IMAGE_USAGE_TRANSFER_DST_BIT;
      depthImg=makeImage(w,h,VK_FORMAT_D32_SFLOAT,depthUsage,samples,VK_IMAGE_ASPECT_DEPTH_BIT);
    }
    if(ops.dynamic) return; // Dynamic rendering uses the image view directly.
    rp=pass(clear,ops);
    std::vector<VkImageView> views;
    for(uint32_t i=0;i<count;i++) views.push_back(color[i].view);
    if(resolveColor) for(uint32_t i=0;i<count;i++) views.push_back(resolve[i].view);
    if(depth) views.push_back(depthImg.view);
    VkFramebufferCreateInfo fbi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbi.renderPass=rp; fbi.attachmentCount=(uint32_t)views.size(); fbi.pAttachments=views.data();
    fbi.width=w; fbi.height=h; fbi.layers=1;
    VK_CHECK(vkCreateFramebuffer(C.dev,&fbi,nullptr,&fb));
  }
  // Load/store ops can vary between compatible passes on this framebuffer.
  VkRenderPass pass(bool clear,AttachmentOps ops={}){
    bool depth=depthImg.img,resolveColor=resolve[0].img;
    std::vector<VkAttachmentDescription> atts;
    VkAttachmentDescription ca{}; ca.format=fmt; ca.samples=samples;
    ca.loadOp=clear?VK_ATTACHMENT_LOAD_OP_CLEAR:VK_ATTACHMENT_LOAD_OP_DONT_CARE; ca.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
    ca.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE; ca.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
    ca.initialLayout=ops.explicitLayout?colorLayout:VK_IMAGE_LAYOUT_UNDEFINED;
    ca.finalLayout=colorLayout;
    if(ops.load){
      ca.loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;
      ca.initialLayout=colorLayout;
    }
    if(ops.discard) ca.storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
    VkAttachmentReference colorRef[4]{},resolveRef[4]{};
    VkAttachmentReference depthRef{VK_ATTACHMENT_UNUSED,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    for(uint32_t i=0;i<count;i++){
      colorRef[i]={uint32_t(atts.size()),colorLayout};
      atts.push_back(ca);
    }
    if(resolveColor) for(uint32_t i=0;i<count;i++){
      // The resolve remains readable even when the multisample image is discarded.
      VkAttachmentDescription ra=ca; ra.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
      ra.samples=VK_SAMPLE_COUNT_1_BIT; ra.loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      resolveRef[i]={uint32_t(atts.size()),colorLayout};
      atts.push_back(ra);
    }
    if(depth){
      VkFormat df=VK_FORMAT_D32_SFLOAT;
      VkAttachmentDescription da{}; da.format=df; da.samples=samples;
      da.loadOp=ops.loadDepth?VK_ATTACHMENT_LOAD_OP_LOAD:VK_ATTACHMENT_LOAD_OP_CLEAR;
      da.storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
      da.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE; da.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
      da.initialLayout=ops.loadDepth?VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:VK_IMAGE_LAYOUT_UNDEFINED;
      da.finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
      atts.push_back(da); depthRef.attachment=(uint32_t)atts.size()-1;
    }
    VkSubpassDescription sp{}; sp.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount=count; sp.pColorAttachments=colorRef;
    sp.pResolveAttachments=resolveColor?resolveRef:nullptr;
    sp.pDepthStencilAttachment=(depth?&depthRef:nullptr);
    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount=(uint32_t)atts.size(); rpi.pAttachments=atts.data();
    rpi.subpassCount=1; rpi.pSubpasses=&sp;
    VkRenderPass result;
    VK_CHECK(vkCreateRenderPass(C.dev,&rpi,nullptr,&result));
    return result;
  }
  ~Target(){
    if(fb) vkDestroyFramebuffer(C.dev,fb,nullptr);
    if(rp) vkDestroyRenderPass(C.dev,rp,nullptr);
    for(uint32_t i=0;i<count;i++){ freeImage(color[i]); freeImage(resolve[i]); }
    freeImage(depthImg);
  }
  void beginPass(VkCommandBuffer cb,VkRenderPass compatible,const VkRect2D* area=nullptr) const{
    VkClearValue clears[9]{};
    uint32_t clearCount=count*(resolve[0].img?2:1);
    if(depthImg.img) clears[clearCount++].depthStencil={1.0f,0};
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass=compatible?compatible:rp; bi.framebuffer=fb; bi.renderArea=area?*area:VkRect2D{{0,0},{w,h}};
    bi.clearValueCount=clearCount; bi.pClearValues=clears;
    vkCmdBeginRenderPass(cb,&bi,VK_SUBPASS_CONTENTS_INLINE);
  }
  void begin(VkCommandBuffer cb,VkRenderPass compatible=VK_NULL_HANDLE,const VkRect2D* area=nullptr){
    beginPass(cb,compatible,area);
    viewport(cb);
  }
  void viewport(VkCommandBuffer cb) const{
    VkViewport vp{0,0,(float)w,(float)h,0,1}; vkCmdSetViewport(cb,0,1,&vp);
    VkRect2D sc{{0,0},{w,h}}; vkCmdSetScissor(cb,0,1,&sc);
  }
};

struct PipeCfg{
  VkShaderModule vs, fs;
  VkPrimitiveTopology topo=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  bool vertexInput=false;         // vec2 attribute at location 0
  bool blend=false, depthTest=false, depthReadOnly=false, cull=false, restart=false;
  uint32_t colors=1,subpass=0;
  float sampleShading=0;
  const VkSampleMask* sampleMask=nullptr;
  bool stencil=false;
  const VkPipelineVertexInputStateCreateInfo* vertexLayout=nullptr;
  VkSampleCountFlagBits samples=VK_SAMPLE_COUNT_1_BIT;
  VkDescriptorSetLayout dsl=VK_NULL_HANDLE;
  uint32_t pushBytes=16;
  VkShaderStageFlags pushStages=VK_SHADER_STAGE_FRAGMENT_BIT;
  VkFormat dynamicColor=VK_FORMAT_UNDEFINED;
};
struct Pipeline{ VkPipeline pipe; VkPipelineLayout layout; };
static Pipeline makePipeline(VkRenderPass rp,const PipeCfg&cfg){
  VkPushConstantRange pcr{cfg.pushStages,0,cfg.pushBytes};
  VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  lci.setLayoutCount=cfg.dsl?1:0; lci.pSetLayouts=cfg.dsl?&cfg.dsl:nullptr;
  lci.pushConstantRangeCount=1; lci.pPushConstantRanges=&pcr;
  Pipeline P; VK_CHECK(vkCreatePipelineLayout(C.dev,&lci,nullptr,&P.layout));

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT; stages[0].module=cfg.vs; stages[0].pName="main";
  stages[1].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module=cfg.fs; stages[1].pName="main";

  VkVertexInputBindingDescription bind{0,8,VK_VERTEX_INPUT_RATE_VERTEX};
  VkVertexInputAttributeDescription attr{0,0,VK_FORMAT_R32G32_SFLOAT,0};
  VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  if(cfg.vertexInput){ vi.vertexBindingDescriptionCount=1; vi.pVertexBindingDescriptions=&bind;
    vi.vertexAttributeDescriptionCount=1; vi.pVertexAttributeDescriptions=&attr; }
  VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  ia.topology=cfg.topo; ia.primitiveRestartEnable=cfg.restart;
  VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  vp.viewportCount=1; vp.scissorCount=1;
  VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  rs.polygonMode=VK_POLYGON_MODE_FILL; rs.cullMode=cfg.cull?VK_CULL_MODE_BACK_BIT:VK_CULL_MODE_NONE;
  rs.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth=1.0f;
  VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  ms.rasterizationSamples=cfg.samples; ms.pSampleMask=cfg.sampleMask;
  ms.sampleShadingEnable=cfg.sampleShading>0; ms.minSampleShading=cfg.sampleShading;
  VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  ds.depthTestEnable=cfg.depthTest; ds.depthWriteEnable=cfg.depthTest && !cfg.depthReadOnly;
  ds.depthCompareOp=cfg.depthReadOnly?VK_COMPARE_OP_LESS:VK_COMPARE_OP_LESS_OR_EQUAL;
  if(cfg.stencil){
    ds.stencilTestEnable=VK_TRUE;
    ds.front.compareOp=VK_COMPARE_OP_EQUAL; ds.front.compareMask=0xff; ds.front.reference=1;
    ds.back=ds.front;
  }
  VkPipelineColorBlendAttachmentState ba{};
  ba.blendEnable=cfg.blend;
  ba.srcColorBlendFactor=VK_BLEND_FACTOR_SRC_ALPHA;
  ba.dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  ba.colorBlendOp=VK_BLEND_OP_ADD;
  ba.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE; ba.dstAlphaBlendFactor=VK_BLEND_FACTOR_ZERO;
  ba.alphaBlendOp=VK_BLEND_OP_ADD;
  ba.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|
                    VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  VkPipelineColorBlendAttachmentState attachments[4]={ba,ba,ba,ba};
  cb.attachmentCount=cfg.colors; cb.pAttachments=attachments;
  VkDynamicState dyn[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dy.dynamicStateCount=2; dy.pDynamicStates=dyn;

  VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  ci.stageCount=2; ci.pStages=stages; ci.pVertexInputState=cfg.vertexLayout?cfg.vertexLayout:&vi;
  ci.pInputAssemblyState=&ia; ci.pViewportState=&vp; ci.pRasterizationState=&rs;
  ci.pMultisampleState=&ms; ci.pDepthStencilState=&ds; ci.pColorBlendState=&cb;
  ci.pDynamicState=&dy; ci.layout=P.layout; ci.renderPass=rp; ci.subpass=cfg.subpass;
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  if(cfg.dynamicColor!=VK_FORMAT_UNDEFINED){
    rendering.colorAttachmentCount=1;
    rendering.pColorAttachmentFormats=&cfg.dynamicColor;
    ci.pNext=&rendering;
  }
  VK_CHECK(vkCreateGraphicsPipelines(C.dev,VK_NULL_HANDLE,1,&ci,nullptr,&P.pipe));
  return P;
}
static void freePipeline(Pipeline&P){
  vkDestroyPipeline(C.dev,P.pipe,nullptr); vkDestroyPipelineLayout(C.dev,P.layout,nullptr);
}

// Record `draws` repetitions via callback, time with timestamps, calibrate
// draw count to targetMs, then take median of repeats. Returns ms per draw-set
// (one callback invocation) and sets drawsUsed.
template<typename DrawFn>
static double calibrateAndMeasure(DrawFn&&drawOnce, uint32_t&drawsUsed){
  if(O.fixedPasses){
    auto cb=beginCmd();
    drawsUsed=O.fixedPasses;
    drawOnce(cb,drawsUsed);
    submitWait(cb);
    return 0;
  }
  auto run=[&](uint32_t draws)->double{
    VkCommandBuffer cb=beginCmd();
    vkCmdResetQueryPool(cb,C.queries,0,2);
    vkCmdWriteTimestamp(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,C.queries,0);
    drawOnce(cb,draws);
    vkCmdWriteTimestamp(cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,C.queries,1);
    submitWait(cb);
    uint64_t ts[2]={0,0};
    VK_CHECK(vkGetQueryPoolResults(C.dev,C.queries,0,2,sizeof(ts),ts,sizeof(uint64_t),
             VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT));
    double ns=(double)(ts[1]-ts[0])*(double)C.props.limits.timestampPeriod;
    return ns/1e6;
  };
  // warmup + calibration
  double ms=run(1);
  uint32_t draws=1;
  if(ms>0.001){
    draws=(uint32_t)std::max(1.0,std::round(O.targetMs/ms));
    draws=std::min<uint32_t>(draws,1000000);
  }
  ms=run(draws);
  if(ms>0.001 && (ms<O.targetMs*0.5 || ms>O.targetMs*2.0)){
    draws=(uint32_t)std::max(1.0,std::round(draws*O.targetMs/ms));
    draws=std::min<uint32_t>(draws,1000000);
  }
  std::vector<double> times;
  for(int i=0;i<O.repeats;i++) times.push_back(run(draws));
  std::sort(times.begin(),times.end());
  drawsUsed=draws;
  return times[times.size()/2]/draws; // ms per draw-set
}

// ---- Triangle rate -------------------------------------------------------
// Tiny right triangles on a grid over an offscreen RT, trivial shaders,
// no depth/blend. list: 3 verts/tri. strip: 1 vert/tri (degenerate-free
// serpentine strip of small triangles along rows).
static void benchTriangle(uint32_t triCount,uint32_t triSizePx,const std::string&topo){
  uint32_t rt=O.triRT;
  float s=2.0f*triSizePx/rt;                    // triangle leg in NDC
  uint32_t cols=std::max(1u,rt/std::max(1u,triSizePx));
  std::vector<float> verts;
  auto ndc=[&](uint32_t px,uint32_t py,float&x,float&y){
    x=-1.0f+2.0f*px/rt; y=-1.0f+2.0f*py/rt; };
  uint32_t vertCount=0; VkPrimitiveTopology vkTopo;
  if(topo=="list"){
    vkTopo=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    verts.reserve((size_t)triCount*6);
    for(uint32_t i=0;i<triCount;i++){
      uint32_t gx=(i%cols)*triSizePx, gy=((i/cols)%cols)*triSizePx;
      float x,y; ndc(gx,gy,x,y);
      verts.insert(verts.end(),{x,y, x+s,y, x,y+s});
    }
    vertCount=triCount*3;
  }else{
    vkTopo=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    // serpentine strip: two vertex rows per band; each step adds 1 triangle
    verts.reserve((size_t)(triCount+2)*2);
    uint32_t perRow=cols;
    for(uint32_t i=0;i<triCount+2;i++){
      uint32_t band=(i/2)/perRow, col=(i/2)%perRow;
      uint32_t gx=col*triSizePx, gy=(band*2+(i&1))*triSizePx % rt;
      float x,y; ndc(gx,gy,x,y);
      verts.insert(verts.end(),{x,y});
    }
    vertCount=triCount+2;
  }
  Buffer vb=uploadBuffer(verts.data(),verts.size()*sizeof(float),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
  Target target(rt,rt,VK_FORMAT_R8G8B8A8_UNORM,1,false);
  VkShaderModule vs=shader(kTriVert,sizeof(kTriVert)/4);
  VkShaderModule fs=shader(kConstFrag,sizeof(kConstFrag)/4);
  PipeCfg cfg; cfg.vs=vs; cfg.fs=fs; cfg.topo=vkTopo; cfg.vertexInput=true;
  Pipeline P=makePipeline(target.rp,cfg);
  float pc[4]={0.25f,0.5f,0.75f,1.0f};
  uint32_t draws=1;
  double msPer=calibrateAndMeasure([&](VkCommandBuffer cb,uint32_t n){
    target.begin(cb);
    vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,P.pipe);
    VkDeviceSize off=0; vkCmdBindVertexBuffers(cb,0,1,&vb.buf,&off);
    vkCmdPushConstants(cb,P.layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,16,pc);
    for(uint32_t i=0;i<n;i++) vkCmdDraw(cb,vertCount,1,0,0);
    vkCmdEndRenderPass(cb);
  },draws);
  double mtri=O.fixedPasses?0:(double)triCount/(msPer*1e3); // triangles per us = Mtri/s
  char buf[256];
  snprintf(buf,sizeof(buf),"topology=%s tri_size=%upx rt=%ux%u tris/draw=%u draws=%u",
           topo.c_str(),triSizePx,rt,rt,triCount,draws);
  results.push_back({"triangle",buf,mtri,"Mtri/s",msPer,(double)triCount});
  if(O.fixedPasses) printf("trace triangle %s\n",buf);
  else printf("triangle  %-64s %10.1f Mtri/s  (%.3f ms/draw)\n",buf,mtri,msPer);
  freePipeline(P); vkDestroyShaderModule(C.dev,vs,nullptr);
  vkDestroyShaderModule(C.dev,fs,nullptr); freeBuffer(vb);
}

// ---- Pixel fill rate -----------------------------------------------------
// Fullscreen triangle overdrawn `layers` times, trivial FS.
namespace p1{ static std::vector<uint8_t> readColor(Target&,uint32_t); }
static uint32_t pixelChecksum;

static void benchPixel(uint32_t w,uint32_t h,uint32_t layers,VkFormat fmt,
                       uint32_t msaa,bool depth,bool blend,const std::string&fmtName){
  // The original blend trace starts with DONT_CARE. For a reproducible
  // readback, clear the destination to zero only on the verification path.
  Target target(w,h,fmt,msaa,depth,1,O.verifyGraphics && blend,O.verifyGraphics);
  VkShaderModule vs=shader(kQuadVert,sizeof(kQuadVert)/4);
  VkShaderModule fs=shader(kConstFrag,sizeof(kConstFrag)/4);
  PipeCfg cfg; cfg.vs=vs; cfg.fs=fs; cfg.blend=blend; cfg.depthTest=depth;
  cfg.samples=sampleCount(msaa);
  Pipeline P=makePipeline(target.rp,cfg);
  float pc[4]={0.25f,0.5f,0.5f,0.5f};
  uint32_t draws=1;
  double msPer=calibrateAndMeasure([&](VkCommandBuffer cb,uint32_t n){
    target.begin(cb);
    vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,P.pipe);
    vkCmdPushConstants(cb,P.layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,16,pc);
    for(uint32_t i=0;i<n*layers;i++) vkCmdDraw(cb,3,1,0,0);
    vkCmdEndRenderPass(cb);
  },draws);
  double pixels=(double)w*h*layers*msaa;
  double gpix=O.fixedPasses?0:pixels/(msPer*1e6); // pixels per us /1000 = Gpix/s
  char buf[256];
  snprintf(buf,sizeof(buf),"%ux%u layers=%u format=%s msaa=%u depth=%s blend=%s draws=%u",
           w,h,layers,fmtName.c_str(),msaa,depth?"on":"off",blend?"on":"off",draws);
  results.push_back({"pixel",buf,gpix,"Gpix/s",msPer,pixels});
  if(O.verifyGraphics){
    auto pixels=p1::readColor(target,0);
    double weight=blend?1.0-std::pow(0.5,double(draws)*layers):1.0;
    for(size_t i=0;i<pixels.size();i++){
      unsigned channel=i%4;
      double expected=255.0*pc[channel]*(channel==3?1.0:weight);
      // Allow for per-layer UNORM rounding and blending precision.
      if(std::abs(pixels[i]-expected)>(blend?2.0:1.0)){
        fprintf(stderr,"pixel verification failed at pixel %zu channel %u: %u, expected %.2f\n",
                i/4,channel,unsigned(pixels[i]),expected);
        exit(1);
      }
    }
    pixelChecksum=capture::checksum(pixels.data(),pixels.size());
    printf("verified pixel image, checksum %08x\n",pixelChecksum);
  }
  if(O.fixedPasses) printf("trace pixel %s\n",buf);
  else printf("pixel     %-64s %10.2f Gpix/s  (%.3f ms/pass)\n",buf,gpix,msPer);
  freePipeline(P); vkDestroyShaderModule(C.dev,vs,nullptr); vkDestroyShaderModule(C.dev,fs,nullptr);
}

// ---- Texel fill rate -----------------------------------------------------
// Fullscreen triangle with fixed-step or P1 sampling patterns.
struct Sampling {
  int32_t pattern=0;
  float lod=0;
  bool trilinear=false;
  bool (*verify)(Target&,const std::vector<uint8_t>&,uint32_t)=nullptr;
};
static bool benchTexel(uint32_t w,uint32_t h,uint32_t samplesPerPx,uint32_t texSize,
                       const std::string&filter,float aniso,const Sampling* extra=nullptr){
  // texture with pseudo-random data (avoid compression / constant folding)
  uint32_t levels=extra?4:1;
  std::vector<VkBufferImageCopy> regions(levels);
  size_t bytes=0;
  for(uint32_t l=0;l<levels;l++){
    auto& region=regions[l];
    region.bufferOffset=bytes;
    region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,l,0,1};
    region.imageExtent={texSize>>l,texSize>>l,1};
    bytes+=size_t(texSize>>l)*(texSize>>l)*4;
  }
  std::vector<uint8_t> tex(bytes);
  uint32_t seed=0x12345678;
  for(auto&b:tex){ seed=seed*1664525+1013904223; b=(uint8_t)(seed>>24); }
  if(extra) for(size_t i=3;i<tex.size();i+=4) tex[i]=255;
  Image img=makeImage(texSize,texSize,VK_FORMAT_R8G8B8A8_UNORM,
                      VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_SAMPLE_COUNT_1_BIT,VK_IMAGE_ASPECT_COLOR_BIT,levels);
  Buffer stg=makeBuffer(tex.size(),VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  void*p; VK_CHECK(vkMapMemory(C.dev,stg.mem,0,tex.size(),0,&p));
  memcpy(p,tex.data(),tex.size()); vkUnmapMemory(C.dev,stg.mem);
  {
    VkCommandBuffer cb=beginCmd();
    VkImageMemoryBarrier bar{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    bar.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED; bar.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    bar.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; bar.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    bar.image=img.img; bar.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,levels,0,1};
    bar.srcAccessMask=0; bar.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0,0,nullptr,0,nullptr,1,&bar);
    vkCmdCopyBufferToImage(cb,stg.buf,img.img,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,levels,regions.data());
    bar.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    bar.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    bar.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; bar.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0,0,nullptr,0,nullptr,1,&bar);
    submitWait(cb);
  }
  freeBuffer(stg);

  VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sci.magFilter=sci.minFilter=(filter=="nearest"?VK_FILTER_NEAREST:VK_FILTER_LINEAR);
  sci.mipmapMode=extra && extra->trilinear?VK_SAMPLER_MIPMAP_MODE_LINEAR:VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sci.addressModeU=sci.addressModeV=sci.addressModeW=VK_SAMPLER_ADDRESS_MODE_REPEAT;
  sci.anisotropyEnable=aniso>1.0f; sci.maxAnisotropy=aniso;
  sci.maxLod=float(levels-1);
  VkSampler sampler; VK_CHECK(vkCreateSampler(C.dev,&sci,nullptr,&sampler));

  VkDescriptorSetLayoutBinding bind{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,
                                    VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
  VkDescriptorSetLayoutCreateInfo dlci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  dlci.bindingCount=1; dlci.pBindings=&bind;
  VkDescriptorSetLayout dsl; VK_CHECK(vkCreateDescriptorSetLayout(C.dev,&dlci,nullptr,&dsl));
  VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1};
  VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  dpci.maxSets=1; dpci.poolSizeCount=1; dpci.pPoolSizes=&ps;
  VkDescriptorPool dpool; VK_CHECK(vkCreateDescriptorPool(C.dev,&dpci,nullptr,&dpool));
  VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  dsai.descriptorPool=dpool; dsai.descriptorSetCount=1; dsai.pSetLayouts=&dsl;
  VkDescriptorSet dset; VK_CHECK(vkAllocateDescriptorSets(C.dev,&dsai,&dset));
  VkDescriptorImageInfo dii{sampler,img.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  wr.dstSet=dset; wr.descriptorCount=1;
  wr.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wr.pImageInfo=&dii;
  vkUpdateDescriptorSets(C.dev,1,&wr,0,nullptr);

  Target target(w,h,VK_FORMAT_R8G8B8A8_UNORM,1,false,1,extra!=nullptr,extra && extra->verify);
  VkShaderModule vs=shader(kQuadVert,sizeof(kQuadVert)/4);
  VkShaderModule fs=extra?shader(kSampling,sizeof(kSampling)/4):shader(kTexFrag,sizeof(kTexFrag)/4);
  PipeCfg cfg; cfg.vs=vs; cfg.fs=fs; cfg.dsl=dsl; cfg.pushBytes=extra?16:8;
  Pipeline P=makePipeline(target.rp,cfg);
  struct{int32_t samples; float step; int32_t pattern; float lod;} pc{
    (int32_t)samplesPerPx,1.0f/texSize,extra?extra->pattern:0,extra?extra->lod:0.f};
  auto draw=[&](VkCommandBuffer cb,uint32_t n){
    target.begin(cb);
    vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,P.pipe);
    vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,P.layout,0,1,&dset,0,nullptr);
    vkCmdPushConstants(cb,P.layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,cfg.pushBytes,&pc);
    for(uint32_t i=0;i<n;i++) vkCmdDraw(cb,3,1,0,0);
    vkCmdEndRenderPass(cb);
  };
  if(extra){
    auto cb=beginCmd();
    draw(cb,1);
    submitWait(cb);
  }else{
    uint32_t draws=1;
    double msPer=calibrateAndMeasure(draw,draws);
    double texels=(double)w*h*samplesPerPx;
    double gtex=O.fixedPasses?0:texels/(msPer*1e6);
    char buf[256];
    snprintf(buf,sizeof(buf),"%ux%u samples/px=%u tex=%ux%u filter=%s aniso=%.0f draws=%u",
             w,h,samplesPerPx,texSize,texSize,filter.c_str(),aniso,draws);
    results.push_back({"texel",buf,gtex,"Gtexel/s",msPer,texels});
    if(O.fixedPasses) printf("trace texel %s\n",buf);
    else printf("texel     %-64s %10.2f Gtexel/s (%.3f ms/pass)\n",buf,gtex,msPer);
  }
  freePipeline(P); vkDestroyShaderModule(C.dev,vs,nullptr); vkDestroyShaderModule(C.dev,fs,nullptr);
  vkDestroyDescriptorPool(C.dev,dpool,nullptr);
  vkDestroyDescriptorSetLayout(C.dev,dsl,nullptr);
  vkDestroySampler(C.dev,sampler,nullptr); freeImage(img);
  return !extra || !extra->verify || extra->verify(target,tex,texSize);
}

#include "overlap.h"
#include "baseline.h"
#include "p1.h"
#include "p1_graphics.h"
#include "p2.h"
#include "p2_tiles.h"
#include "p2_rendering.h"
#include "p2_schedule.h"
#include "p3.h"
#include "p3_common.h"
#include "p3_compute.h"
#include "p3_schedule.h"
#include "p3_graphics.h"
#include "p4.h"
#include "p4_schedule.h"
#include "p4_compute.h"
#include "p4_graphics.h"
#include "p5.h"
#include "p5_schedule.h"
#include "p5_compute.h"
#include "p5_graphics.h"
#include "p6.h"
#include "p6_rt.h"

// Apply defaults after parsing so an explicit size wins on either side of --profile.
static bool workloadOptions(const std::set<std::string>& flags,bool rate,bool preset){
  const bool stagePS=O.test=="stage" && baseline::opt.op=="ps";
  const bool smoke=O.profile=="smoke";
  if(preset && smoke)
    return baseline::fail("P1-P6 workloads are fixed. Select a subset with tools/pN.py --profile smoke");
  if(smoke && (O.overlapMode=="clock" || flags.count("--repeats") || flags.count("--target-ms")))
    return baseline::fail("--profile smoke does not support timing or clock options");
  if(O.test!="overlap" && (flags.count("--frames") || flags.count("--cs-order") || flags.count("--overlap-mode")))
    return baseline::fail("--frames, --cs-order and --overlap-mode require --test overlap");
  if(flags.count("--iterations") && O.test!="stage" && O.test!="fma" && O.test!="overlap")
    return baseline::fail("--iterations requires --test stage, fma or overlap");
  if((flags.count("--width") || flags.count("--height")) &&
     !stagePS && O.test!="all" && O.test!="pixel" && O.test!="texel")
    return baseline::fail("--width and --height require pixel, texel, all or stage --op ps");
  if(O.test!="all" && O.test!="triangle" && (flags.count("--triangles") || flags.count("--tri-size") ||
     flags.count("--tri-rt") || flags.count("--topology")))
    return baseline::fail("triangle settings require --test triangle or all");
  if(O.test!="all" && O.test!="pixel" && (flags.count("--layers") || flags.count("--format") ||
     flags.count("--msaa") || flags.count("--depth") || flags.count("--blend")))
    return baseline::fail("pixel settings require --test pixel or all");
  if(O.test!="all" && O.test!="texel" && (flags.count("--samples") || flags.count("--tex-size") ||
     flags.count("--filter") || flags.count("--aniso")))
    return baseline::fail("texture settings require --test texel or all");
  if(stagePS){
    if(!flags.count("--width")) O.width=smoke?32:256;
    if(!flags.count("--height")) O.height=smoke?32:256;
  }
  if(!smoke) return true;

  if(rate){
    O.sweep=false;
    if(!O.fixedPasses) O.fixedPasses=1;
    if(!flags.count("--triangles")) O.triangles=64;
    if(!flags.count("--tri-rt")) O.triRT=32;
    if(!flags.count("--width")) O.width=32;
    if(!flags.count("--height")) O.height=32;
    if(!flags.count("--layers")) O.layers=1;
    if(!flags.count("--samples")) O.samples=1;
    if(!flags.count("--tex-size")) O.texSize=32;
  }else{
    auto& opt=baseline::opt;
    if(!flags.count("--iterations")) O.iterations=O.test=="fma"?8:1;
    if(!flags.count("--vertices") && opt.op=="vs") opt.vertices=384;
    if(!flags.count("--groups")) opt.groups=opt.op=="dispatch-split"?opt.commands:1;
    if(!flags.count("--kib")) opt.kib=4;
    if(!flags.count("--steps") && opt.op=="chase") opt.steps=64;
  }
  return true;
}

int main(int argc,char**argv){
  std::set<std::string> flags;
  bool listDevices=false,waveSet=false;
  std::string presetOverride;
  for(int i=1;i<argc;i++){
    std::string v,flag=argv[i];
    flag=flag.substr(0,flag.find('='));
    flags.insert(flag);
    if(flag!="--test" && flag!="--profile" && flag!="--device" && flag!="--op" && flag!="--verify" &&
       flag!="--wave-size" && flag!="--json" && flag!="--case-id" && flag!="--offsets") presetOverride=flag;
    if(argVal(argc,argv,i,"--test",v)) O.test=v;
    else if(argVal(argc,argv,i,"--profile",v)){
      if(!O.profile.empty() || (v!="full" && v!="smoke")){
        fprintf(stderr,"specify --profile full or smoke once\n"); return 1;
      }
      O.profile=v;
    }
    else if(argVal(argc,argv,i,"--json",v)){
      if(v.empty()){ fprintf(stderr,"--json needs a filename\n"); return 1; }
      O.json=v;
    }
    else if(argVal(argc,argv,i,"--case-id",v)){
      if(v.empty() || v.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")
                        !=std::string::npos){
        fprintf(stderr,"--case-id expects letters, digits, dot, underscore or hyphen\n"); return 1;
      }
      O.caseId=v;
    }
    else if(argVal(argc,argv,i,"--device",v)) O.device=overlap::number("--device",v,0,INT32_MAX);
    else if(argVal(argc,argv,i,"--repeats",v)) O.repeats=overlap::number("--repeats",v,1,INT32_MAX);
    else if(argVal(argc,argv,i,"--target-ms",v)) O.targetMs=positiveNumber("--target-ms",v,0);
    else if(argVal(argc,argv,i,"--triangles",v)) O.triangles=overlap::number("--triangles",v,1,UINT32_MAX/3);
    else if(argVal(argc,argv,i,"--tri-size",v)) O.triSize=overlap::number("--tri-size",v,1,UINT32_MAX);
    else if(argVal(argc,argv,i,"--tri-rt",v)) O.triRT=overlap::number("--tri-rt",v,1,UINT32_MAX);
    else if(argVal(argc,argv,i,"--topology",v)) O.topology=v;
    else if(argVal(argc,argv,i,"--width",v)) O.width=overlap::number("--width",v,1,UINT32_MAX);
    else if(argVal(argc,argv,i,"--height",v)) O.height=overlap::number("--height",v,1,UINT32_MAX);
    else if(argVal(argc,argv,i,"--layers",v)) O.layers=overlap::number("--layers",v,1,UINT32_MAX);
    else if(argVal(argc,argv,i,"--format",v)) O.format=v;
    else if(argVal(argc,argv,i,"--msaa",v)) O.msaa=overlap::number("--msaa",v,1,8);
    else if(argVal(argc,argv,i,"--depth",v)) O.depth=toggle("--depth",v);
    else if(argVal(argc,argv,i,"--blend",v)) O.blend=toggle("--blend",v);
    else if(argVal(argc,argv,i,"--samples",v)) O.samples=overlap::number("--samples",v,1,INT32_MAX);
    else if(argVal(argc,argv,i,"--tex-size",v)) O.texSize=overlap::number("--tex-size",v,1,UINT32_MAX);
    else if(argVal(argc,argv,i,"--filter",v)) O.filter=v;
    else if(argVal(argc,argv,i,"--aniso",v)) O.aniso=positiveNumber("--aniso",v,1);
    else if(argVal(argc,argv,i,"--frames",v)) O.frames=overlap::number("--frames",v,2,8);
    else if(argVal(argc,argv,i,"--iterations",v)) O.iterations=overlap::number("--iterations",v,1,4096);
    else if(argVal(argc,argv,i,"--cs-order",v)) O.csOrder=v;
    else if(argVal(argc,argv,i,"--overlap-mode",v)) O.overlapMode=v;
    else if(argVal(argc,argv,i,"--fixed-passes",v)) O.fixedPasses=overlap::number("--fixed-passes",v,1,1000000);
    else if(!strcmp(argv[i],"--list-p6")){
      for(auto& c:p6::cases()) printf("%s\n",c.name.c_str());
      return 0;
    }
    else if(!strcmp(argv[i],"--list-p5")){
      for(auto& c:p5::cases()) printf("%s\n",c.name.c_str());
      return 0;
    }
    else if(!strcmp(argv[i],"--list-p4")){
      for(auto& c:p4::cases()) printf("%s\n",c.name.c_str());
      return 0;
    }
    else if(!strcmp(argv[i],"--list-p3")){
      for(auto& c:p3::cases()) printf("%s\n",c.name.c_str());
      return 0;
    }
    else if(argVal(argc,argv,i,"--offsets",v)){
      if(v.empty()){fprintf(stderr,"--offsets needs a filename\n"); return 1;}
      p3::offsetsFile=v;
    }
    else if(!strcmp(argv[i],"--list-p2")){
      for(auto& c:p2::cases()) printf("%s\n",c.name.c_str());
      return 0;
    }
    else if(!strcmp(argv[i],"--list-p1")){
      for(auto& c:p1::cases()) printf("%s\n",c.name.c_str());
      return 0;
    }
    else if(argVal(argc,argv,i,"--wave-size",v)){
      waveSet=true;
      p1::wave=overlap::number("--wave-size",v,4,64);
    }
    else if(baseline::parse(argc,argv,i)) continue;
    else if(!strcmp(argv[i],"--no-sweep")) O.sweep=false;
    else if(!strcmp(argv[i],"--list-devices")) listDevices=true;
    else if(!strcmp(argv[i],"-h")||!strcmp(argv[i],"--help")){ usage(); return 0; }
    else { fprintf(stderr,"unknown arg %s\n",argv[i]); usage(); return 1; }
  }

  bool doOverlap=O.test=="overlap";
  bool doP1=O.test=="p1";
  bool doP2=O.test=="p2";
  bool doP3=O.test=="p3";
  bool doP4=O.test=="p4";
  bool doP5=O.test=="p5";
  bool doP6=O.test=="p6";
  bool preset=doP1 || doP2 || doP3 || doP4 || doP5 || doP6;
  if(preset && O.caseId.empty()) O.caseId=baseline::opt.op;
  if(preset && !presetOverride.empty()){
    fprintf(stderr,"P1/P2/P3/P4/P5/P6 use fixed presets, remove %s\n",presetOverride.c_str()); return 1;
  }
  if(doP1 && !p1::select()) return 1;
  if(doP2 && !p2::select()) return 1;
  if(doP3 && !p3::select()) return 1;
  if(doP4 && !p4::select()) return 1;
  if(doP5 && !p5::select()) return 1;
  if(doP6 && !p6::select()) return 1;
  if(!p3::offsetsFile.empty() && p3::test.id!=50 && p3::test.id!=51){
    fprintf(stderr,"--offsets requires P3 topic 50 or 51\n"); return 1;
  }
  if(waveSet && p1::selected.id!=14 && p1::selected.id!=19){
    fprintf(stderr,"--wave-size requires P1 topic 14 or 19\n"); return 1;
  }
  if(p1::wave&(p1::wave-1)){fprintf(stderr,"--wave-size must be a power of two\n");return 1;}
  bool doBaseline=baseline::isTest() || preset;
  bool rate=O.test=="all" || O.test=="triangle" || O.test=="pixel" || O.test=="texel";
  if(!rate && !doOverlap && !doBaseline){ fprintf(stderr,"unknown --test\n"); return 1; }
  if(!workloadOptions(flags,rate,preset)) return 1;
  if(rate && ((O.topology!="list" && O.topology!="strip") ||
              (O.filter!="nearest" && O.filter!="linear"))){
    fprintf(stderr,"expected --topology list|strip and --filter nearest|linear\n"); return 1;
  }
  if(O.fixedPasses && (!rate || !O.layers || O.fixedPasses>UINT32_MAX/O.layers)){
    fprintf(stderr,"--fixed-passes requires a rate test and a valid layer count\n"); return 1;
  }
  if(!doBaseline && !baseline::opt.options.empty()){
    const bool canVerify=(doOverlap && O.overlapMode!="clock") ||
      (O.test=="pixel" && !O.sweep && O.fixedPasses && O.format=="rgba8" && O.width && O.height);
    if(!canVerify || baseline::opt.options!=std::vector<std::string>{"--verify"}){
      fprintf(stderr,"expected baseline options, or --verify on trace/serial overlap or fixed RGBA8 pixel --no-sweep\n");
      return 1;
    }
    O.verifyGraphics=true;
  }
  if(doBaseline && !preset && !baseline::validate()) return 1;
  bool sampleClock=doOverlap && O.overlapMode=="clock";
  if(doOverlap && !sampleClock && O.overlapMode!="trace" && O.overlapMode!="serial"){
    fprintf(stderr,"--overlap-mode expects trace, serial or clock\n"); return 1;
  }
  if(O.repeats<1 || (O.csOrder!="before" && O.csOrder!="after")){
    fprintf(stderr,"expected positive --repeats and --cs-order before|after\n"); return 1;
  }
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName="vk-microbench"; app.apiVersion=doP3?p3::api():p1::half()?VK_API_VERSION_1_2:VK_API_VERSION_1_0;
  if(doP2 && p2::test.renderPasses) app.apiVersion=p2::renderingApi();
  if(doP4) app.apiVersion=p4::api();
  if(doP5) app.apiVersion=p5::api();
  if(doP6) app.apiVersion=p6::api();
  VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  ici.pApplicationInfo=&app;
  const bool manifest=doBaseline || !O.json.empty();
  capture::configureInstance(ici,sampleClock,manifest);
  VK_CHECK(vkCreateInstance(&ici,nullptr,&C.inst));
  uint32_t ndev=0; VK_CHECK(vkEnumeratePhysicalDevices(C.inst,&ndev,nullptr));
  if(ndev==0){ fprintf(stderr,"no Vulkan physical device\n"); return 1; }
  std::vector<VkPhysicalDevice> devs(ndev);
  VK_CHECK(vkEnumeratePhysicalDevices(C.inst,&ndev,devs.data()));
  if(listDevices){
    for(uint32_t i=0;i<ndev;i++){
      VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(devs[i],&p);
      printf("%u: %s (type %d, api %u.%u.%u)\n",i,p.deviceName,(int)p.deviceType,
             VK_VERSION_MAJOR(p.apiVersion),VK_VERSION_MINOR(p.apiVersion),
             VK_VERSION_PATCH(p.apiVersion));
    }
    return 0;
  }
  int sel=O.device;
  if(sel<0){ // prefer discrete, then integrated, then first
    sel=0;
    for(uint32_t i=0;i<ndev;i++){
      VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(devs[i],&p);
      if(p.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU){ sel=(int)i; break; }
      if(p.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) sel=(int)i;
    }
  }
  if((uint32_t)sel>=ndev){ fprintf(stderr,"invalid --device\n"); return 1; }
  C.phys=devs[sel];
  vkGetPhysicalDeviceProperties(C.phys,&C.props);
  vkGetPhysicalDeviceMemoryProperties(C.phys,&C.memProps);
  printf("device: %s (api %u.%u.%u, timestampPeriod %.1f ns)\n",C.props.deviceName,
         VK_VERSION_MAJOR(C.props.apiVersion),VK_VERSION_MINOR(C.props.apiVersion),
         VK_VERSION_PATCH(C.props.apiVersion),(double)C.props.limits.timestampPeriod);
  const auto& limits=C.props.limits;
  auto fitsTarget=[&](uint32_t w,uint32_t h){
    return w<=limits.maxFramebufferWidth && h<=limits.maxFramebufferHeight &&
           w<=limits.maxImageDimension2D && h<=limits.maxImageDimension2D;
  };
  if(((O.test=="all" || O.test=="triangle") && !fitsTarget(O.triRT,O.triRT)) ||
     ((O.test=="all" || O.test=="texel") && O.texSize>limits.maxImageDimension2D) ||
     ((O.test=="all" || O.test=="pixel" || O.test=="texel" ||
       (O.test=="stage" && baseline::opt.op=="ps")) && !fitsTarget(O.width,O.height))){
    fprintf(stderr,"requested image dimensions exceed Vulkan device limits\n");
    vkDestroyInstance(C.inst,nullptr);
    return 1;
  }
  if(rate && !O.fixedPasses && !C.props.limits.timestampComputeAndGraphics)
    fprintf(stderr,"warning: timestamps may not be supported on graphics queue\n");

  uint32_t nq=0; vkGetPhysicalDeviceQueueFamilyProperties(C.phys,&nq,nullptr);
  std::vector<VkQueueFamilyProperties> qfs(nq);
  vkGetPhysicalDeviceQueueFamilyProperties(C.phys,&nq,qfs.data());
  C.qfam=UINT32_MAX;
  VkQueueFlags required=(baseline::compute() || (doP1 && p1::selected.id<=20))?VK_QUEUE_COMPUTE_BIT:VK_QUEUE_GRAPHICS_BIT;
  if(doP3) required=p3::queues();
  if(doP4) required=p4::queues();
  if(doP5) required=p5::queues();
  if(doP6) required=p6::queues();
  if(doOverlap || (doP2 && p2::test.id<=36 && p2::test.id!=35 &&
                   p2::test.queue!=p2::Queue::compute)) required|=VK_QUEUE_COMPUTE_BIT;
  for(uint32_t i=0;i<nq;i++) if((qfs[i].queueFlags&required)==required){ C.qfam=i; break; }
  if(C.qfam==UINT32_MAX){
    fprintf(stderr,"no compatible queue for %s\n",O.test.c_str()); return 1;
  }
  float priorities[]={1.0f,1.0f};
  VkDeviceQueueCreateInfo queues[2]{};
  queues[0].sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  queues[0].queueFamilyIndex=C.qfam; queues[0].queueCount=1; queues[0].pQueuePriorities=priorities;
  VkPhysicalDeviceFeatures feats{};
  if(O.aniso>1.0f){
    VkPhysicalDeviceFeatures avail; vkGetPhysicalDeviceFeatures(C.phys,&avail);
    if(avail.samplerAnisotropy) feats.samplerAnisotropy=VK_TRUE;
    else fprintf(stderr,"warning: samplerAnisotropy not supported, ignoring --aniso\n");
  }
  VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
  dci.queueCreateInfoCount=1; dci.pQueueCreateInfos=queues; dci.pEnabledFeatures=&feats;
  if(doP2 && !p2::configure(qfs,queues,dci)){
    fprintf(stderr,"SKIP: queue topology unavailable for %s\n",p2::test.name.c_str());
    vkDestroyInstance(C.inst,nullptr);
    return 77;
  }
  VkPhysicalDeviceShaderClockFeaturesKHR clockFeatures{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_CLOCK_FEATURES_KHR};
  const char* clockExt=VK_KHR_SHADER_CLOCK_EXTENSION_NAME;
  if(sampleClock){
    if(!overlap::enableFeatures(clockFeatures,feats)){
      vkDestroyInstance(C.inst,nullptr);
      return 1;
    }
    dci.enabledExtensionCount=1; dci.ppEnabledExtensionNames=&clockExt;
    dci.pNext=&clockFeatures;
  }
  VkPhysicalDeviceShaderFloat16Int8Features fp16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES};
  if(p1::half()){
    VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    supported.pNext=&fp16;
    if(C.props.apiVersion>=VK_API_VERSION_1_2) vkGetPhysicalDeviceFeatures2(C.phys,&supported);
    if(!fp16.shaderFloat16){
      fprintf(stderr,"SKIP: 11-fp16 needs Vulkan 1.2 and shaderFloat16\n");
      vkDestroyInstance(C.inst,nullptr);
      return 77;
    }
    fp16.shaderInt8=VK_FALSE;
    dci.pNext=&fp16;
  }
  const char* reason=nullptr;
  if(doP2 && p2::test.renderPasses) reason=p2::configureRendering(app.apiVersion,dci);
  if(doP3) reason=p3::configure(dci,feats);
  if(doP4) reason=p4::configure(feats);
  if(doP5) reason=p5::configure();
  if(doP6) reason=p6::configure(dci,feats);
  if(reason){
    fprintf(stderr,"SKIP: %s needs device support (%s)\n",baseline::opt.op.c_str(),reason);
    vkDestroyInstance(C.inst,nullptr);
    return 77;
  }
  VK_CHECK(vkCreateDevice(C.phys,&dci,nullptr,&C.dev));
  if(manifest) capture::recordDevice(app.apiVersion,dci);
  vkGetDeviceQueue(C.dev,C.qfam,0,&C.queue);
  VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pci.queueFamilyIndex=C.qfam; pci.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  VK_CHECK(vkCreateCommandPool(C.dev,&pci,nullptr,&C.pool));
  if(doOverlap || doBaseline){
    bool ok;
    if(doOverlap) ok=overlap::run();
    else if(doP1) ok=p1::run();
    else if(doP2) ok=p2::run();
    else if(doP3) ok=p3::run();
    else if(doP4) ok=p4::run();
    else if(doP5) ok=p5::run();
    else if(doP6) ok=p6::run();
    else ok=baseline::run();
    vkDestroyCommandPool(C.dev,C.pool,nullptr);
    vkDestroyDevice(C.dev,nullptr);
    vkDestroyInstance(C.inst,nullptr);
    return ok?0:1;
  }
  VkQueryPoolCreateInfo qpci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  qpci.queryType=VK_QUERY_TYPE_TIMESTAMP; qpci.queryCount=2;
  if(!O.fixedPasses) VK_CHECK(vkCreateQueryPool(C.dev,&qpci,nullptr,&C.queries));

  bool doTri=O.test=="all"||O.test=="triangle";
  bool doPix=O.test=="all"||O.test=="pixel";
  bool doTex=O.test=="all"||O.test=="texel";
  if(O.sweep){
    if(doTri) for(auto topo:{"list","strip"})
      for(uint32_t sz:{1u,2u,4u,8u,16u}) benchTriangle(O.triangles,sz,topo);
    if(doPix){
      benchPixel(O.width,O.height,O.layers,VK_FORMAT_R8G8B8A8_UNORM,1,false,false,"rgba8");
      benchPixel(O.width,O.height,O.layers,VK_FORMAT_R16G16B16A16_SFLOAT,1,false,false,"rgba16f");
      benchPixel(O.width,O.height,O.layers,VK_FORMAT_R8G8B8A8_UNORM,4,false,false,"rgba8");
      benchPixel(O.width,O.height,O.layers,VK_FORMAT_R8G8B8A8_UNORM,1,true,false,"rgba8");
      benchPixel(O.width,O.height,O.layers,VK_FORMAT_R8G8B8A8_UNORM,1,false,true,"rgba8");
    }
    if(doTex){
      benchTexel(O.width,O.height,O.samples,O.texSize,"nearest",1.0f);
      benchTexel(O.width,O.height,O.samples,O.texSize,"linear",1.0f);
      benchTexel(O.width,O.height,O.samples,256,"linear",1.0f);
      benchTexel(O.width,O.height,O.samples,4096,"linear",1.0f);
    }
  }else{
    if(doTri) benchTriangle(O.triangles,O.triSize,O.topology);
    if(doPix) benchPixel(O.width,O.height,O.layers,parseFormat(O.format),O.msaa,O.depth,O.blend,O.format);
    if(doTex) benchTexel(O.width,O.height,O.samples,O.texSize,O.filter,O.aniso);
  }

  if(!O.json.empty()){
    std::ofstream f(O.json);
    f<<"{";
    capture::write(f);
    if(O.fixedPasses){
      f<<",\n  \"test\": "<<capture::quote(O.test)<<", \"mode\": \"trace\", \"fixed_passes\": "<<O.fixedPasses;
      if(O.verifyGraphics) f<<", \"image_checksum\": "<<pixelChecksum;
      f<<", \"verified\": "<<(O.verifyGraphics?"true":"null");
      if(results.size()==1)
        f<<", \"workload_submit\": "<<results.front().workloadSubmit<<", \"workload_submits\": 1";
    }
    f<<",\n";
    f<<"  \"results\": [\n";
    for(size_t i=0;i<results.size();i++){
      auto&r=results[i];
      f<<"    {\"test\": "<<capture::quote(r.test)<<", \"config\": "<<capture::quote(r.config);
      if(O.fixedPasses)
        f<<", \"workload_submit\": "<<r.workloadSubmit<<", \"draw_calls\": "<<O.fixedPasses*(r.test=="pixel"?O.layers:1);
      else
        f<<", \"value\": "<<r.value<<", \"unit\": \""<<r.unit<<"\", \"ms_per_pass\": "<<r.ms;
      f<<", \"work_per_pass\": "<<uint64_t(r.work)<<"}"<<(i+1<results.size()?",":"")<<"\n";
    }
    f<<"  ]\n}\n";
    f.close();
    if(!f){ fprintf(stderr,"failed to write %s\n",O.json.c_str()); return 1; }
    printf("wrote %s\n",O.json.c_str());
  }
  if(C.queries) vkDestroyQueryPool(C.dev,C.queries,nullptr);
  vkDestroyCommandPool(C.dev,C.pool,nullptr);
  vkDestroyDevice(C.dev,nullptr);
  vkDestroyInstance(C.inst,nullptr);
  return 0;
}
