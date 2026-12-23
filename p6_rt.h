// SPDX-License-Identifier: MIT
#pragma once
#include "p6_spv.h"

// P6 ray tracing workloads. Every case casts a fixed 256x256 ray grid in one
// dispatch (or one traceRays) against a deterministic scene, so the capture
// window contains exactly the traversal work named by the topic. Setup
// submits (uploads, and AS builds except in topic 94) are counted in
// workload_submit and stay outside the window. --verify readback compares
// the hit count with an analytic CPU reference; see expectedHits().
namespace p6 {
namespace rt {

constexpr uint32_t RAYS_X=256, RAYS_Y=256, RAYS=RAYS_X*RAYS_Y;
constexpr uint32_t FLAG_TERMINATE=4; // gl_RayFlagsTerminateOnFirstHitEXT

struct Fn{
  PFN_vkGetBufferDeviceAddress getBufferAddress;
  PFN_vkCreateAccelerationStructureKHR createAS;
  PFN_vkDestroyAccelerationStructureKHR destroyAS;
  PFN_vkGetAccelerationStructureBuildSizesKHR buildSizes;
  PFN_vkGetAccelerationStructureDeviceAddressKHR asAddress;
  PFN_vkCmdBuildAccelerationStructuresKHR cmdBuild;
  PFN_vkCreateRayTracingPipelinesKHR createPipelines;
  PFN_vkGetRayTracingShaderGroupHandlesKHR groupHandles;
  PFN_vkCmdTraceRaysKHR cmdTraceRays;
};
static Fn fn;
static void loadFn(){
  auto get=[&](const char* name){ return vkGetDeviceProcAddr(C.dev,name); };
  fn.getBufferAddress=(PFN_vkGetBufferDeviceAddress)get("vkGetBufferDeviceAddress");
  fn.createAS=(PFN_vkCreateAccelerationStructureKHR)get("vkCreateAccelerationStructureKHR");
  fn.destroyAS=(PFN_vkDestroyAccelerationStructureKHR)get("vkDestroyAccelerationStructureKHR");
  fn.buildSizes=(PFN_vkGetAccelerationStructureBuildSizesKHR)
      get("vkGetAccelerationStructureBuildSizesKHR");
  fn.asAddress=(PFN_vkGetAccelerationStructureDeviceAddressKHR)
      get("vkGetAccelerationStructureDeviceAddressKHR");
  fn.cmdBuild=(PFN_vkCmdBuildAccelerationStructuresKHR)
      get("vkCmdBuildAccelerationStructuresKHR");
  fn.createPipelines=(PFN_vkCreateRayTracingPipelinesKHR)
      get("vkCreateRayTracingPipelinesKHR");
  fn.groupHandles=(PFN_vkGetRayTracingShaderGroupHandlesKHR)
      get("vkGetRayTracingShaderGroupHandlesKHR");
  fn.cmdTraceRays=(PFN_vkCmdTraceRaysKHR)get("vkCmdTraceRaysKHR");
}

// Buffers whose address is taken need DEVICE_ADDRESS allocation flags.
static Buffer makeBufferDA(VkDeviceSize size,VkBufferUsageFlags usage){
  Buffer b; b.size=size;
  VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  ci.size=size; ci.usage=usage|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  ci.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
  VK_CHECK(vkCreateBuffer(C.dev,&ci,nullptr,&b.buf));
  VkMemoryRequirements req; vkGetBufferMemoryRequirements(C.dev,b.buf,&req);
  VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
  flags.flags=VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  ai.pNext=&flags; ai.allocationSize=req.size;
  ai.memoryTypeIndex=C.findMem(req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  VK_CHECK(vkAllocateMemory(C.dev,&ai,nullptr,&b.mem));
  VK_CHECK(vkBindBufferMemory(C.dev,b.buf,b.mem,0));
  return b;
}
static VkDeviceAddress address(const Buffer& b){
  VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
  info.buffer=b.buf;
  return fn.getBufferAddress(C.dev,&info);
}
static uint32_t alignUp(uint32_t value,uint32_t alignment){
  return (value+alignment-1)/alignment*alignment;
}

// ---- deterministic scenes -------------------------------------------------
struct Scene{
  std::vector<float> verts;      // xyz triples
  std::vector<uint32_t> idx;
  bool opaque=true;
  uint32_t prims() const { return (uint32_t)idx.size()/3; }
};

// Triangulated square plane at z, half-extent `half`, n x n quads.
static Scene gridPlane(uint32_t n,float z,float half=1.0f,float cx=0,float cy=0){
  Scene s;
  for(uint32_t j=0;j<=n;j++) for(uint32_t i=0;i<=n;i++){
    s.verts.push_back(cx-half+2*half*i/n);
    s.verts.push_back(cy-half+2*half*j/n);
    s.verts.push_back(z);
  }
  for(uint32_t j=0;j<n;j++) for(uint32_t i=0;i<n;i++){
    uint32_t a=j*(n+1)+i,b=a+1,c=a+n+1,d=c+1;
    s.idx.insert(s.idx.end(),{a,b,c,b,d,c});
  }
  return s;
}
static void appendScene(Scene& dst,const Scene& src){
  uint32_t base=(uint32_t)dst.verts.size()/3;
  dst.verts.insert(dst.verts.end(),src.verts.begin(),src.verts.end());
  for(auto i:src.idx) dst.idx.push_back(base+i);
}
static Scene clustered(){ // 16 patches of 512 tris, 25% plane coverage
  Scene s;
  for(int j=0;j<4;j++) for(int i=0;i<4;i++)
    appendScene(s,gridPlane(16,0,0.125f,-0.75f+0.5f*i,-0.75f+0.5f*j));
  return s;
}
static Scene longThin(){ // 4096 full-width strips, 8192 tris
  Scene s;
  const uint32_t n=4096;
  for(uint32_t j=0;j<=n;j++){
    float y=-1.0f+2.0f*j/n;
    s.verts.insert(s.verts.end(),{-1,y,0, 1,y,0});
  }
  for(uint32_t j=0;j<n;j++){
    uint32_t a=2*j;
    s.idx.insert(s.idx.end(),{a,a+1,a+2,a+1,a+3,a+2});
  }
  return s;
}
static Scene overlap(){ // 8192 copies of one large triangle in z layers
  Scene s;
  for(uint32_t i=0;i<8192;i++){
    float z=-0.0001f*(float)i;
    uint32_t base=3*i;
    s.verts.insert(s.verts.end(),{-2,-2,z, 2,-2,z, 0,2,z});
    s.idx.insert(s.idx.end(),{base,base+1,base+2});
  }
  return s;
}

// ---- CPU reference (mirrors shaders/p6_ray.glsl) --------------------------
static uint32_t hash32(uint32_t x){
  x^=x>>16; x*=0x7feb352du; x^=x>>15; x*=0x846ca68bu; x^=x>>16;
  return x;
}
static double unit(uint32_t x){ return double(hash32(x)>>8)/16777216.0; }
struct Params{
  uint32_t raysX=RAYS_X,raysY=RAYS_Y,mode=0,flags=0,density=100;
  float tmax=100.0f,originZ=2.0f,spread=2.0f;
};
static void rayFor(uint32_t index,const Params& p,double origin[3],double dir[3]){
  uint32_t ix=index%p.raysX, iy=index/p.raysX;
  double cx=(ix+0.5)/p.raysX, cy=(iy+0.5)/p.raysY;
  if(p.mode==1){
    cx+=(unit(index*2+11)-0.5)/p.raysX;
    cy+=(unit(index*2+12)-0.5)/p.raysY;
  }
  origin[0]=(cx*2-1)*0.9; origin[1]=(cy*2-1)*0.9; origin[2]=p.originZ;
  dir[0]=dir[1]=0; dir[2]=-1;
  if(p.mode==2 || p.mode==3){
    uint32_t base=p.mode==2?21:31;
    dir[0]=(unit(index*2+base)-0.5)*p.spread;
    dir[1]=(unit(index*2+base+1)-0.5)*p.spread;
    dir[2]=p.mode==2?-1:1;
    double len=std::sqrt(dir[0]*dir[0]+dir[1]*dir[1]+dir[2]*dir[2]);
    dir[0]/=len; dir[1]/=len; dir[2]/=len;
  }
}
static bool acceptPrim(uint32_t prim,uint32_t density){
  return density>=100 || hash32(prim^0x9e3779b9u)%100<density;
}
// Analytic hit test against the topic's scene shape. All scenes are planar
// (or layered copies of one triangle), so a ray-plane intersection plus a
// footprint test is exact up to float rounding at footprint edges.
static bool expectedHit(uint32_t index,const Params& p){
  double o[3],d[3];
  rayFor(index,p,o,d);
  double planeZ=test.id==90?1.0:0.0;
  if(std::abs(d[2])<1e-12) return false;
  double t=(planeZ-o[2])/d[2];
  if(t<=0.001 || t>=p.tmax) return false;
  double x=o[0]+d[0]*t, y=o[1]+d[1]*t;
  switch(test.id){
    case 91: {
      double half=test.b?0.45:1.0;
      return std::abs(x)<=half && std::abs(y)<=half;
    }
    case 92: case 95: {
      if(std::abs(x)>1 || std::abs(y)>1) return false;
      if(p.density>=100) return true;
      uint32_t n=64;
      uint32_t i=std::min(n-1,(uint32_t)((x+1)/2*n));
      uint32_t j=std::min(n-1,(uint32_t)((y+1)/2*n));
      double u=(x+1)/2*n-i, v=(y+1)/2*n-j;
      uint32_t prim=2*(j*n+i)+(u+v<1?0:1);
      return acceptPrim(prim,p.density);
    }
    case 96:
      if(test.a==1){ // clustered patches
        for(int j=0;j<4;j++) for(int i=0;i<4;i++)
          if(std::abs(x-(-0.75+0.5*i))<=0.125 && std::abs(y-(-0.75+0.5*j))<=0.125)
            return true;
        return false;
      }
      if(test.a==3){ // big triangle (-2,-2) (2,-2) (0,2)
        return y>=-2 && y<=2 && std::abs(x)<=2-0.5*(y+2);
      }
      return std::abs(x)<=1 && std::abs(y)<=1;
    default:
      return std::abs(x)<=1 && std::abs(y)<=1;
  }
}
static uint32_t expectedHits(const Params& p){
  uint32_t hits=0;
  for(uint32_t i=0;i<RAYS;i++) hits+=expectedHit(i,p);
  return hits;
}
// Float edge effects can flip a few rays in these cases; the rest are exact.
static uint32_t hitTolerance(const Params& p){
  if(test.id==90 && p.mode>=2) return 64;
  if(p.density<100) return 16;
  if(test.id==96 && test.a==3) return 4;
  return 0;
}

// ---- acceleration structures ----------------------------------------------
struct Accel{
  Buffer buf;
  VkAccelerationStructureKHR handle=VK_NULL_HANDLE;
  VkDeviceAddress addr=0;
  VkAccelerationStructureBuildSizesInfoKHR sizes{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
};
static VkAccelerationStructureGeometryKHR trianglesGeometry(
    const Scene& scene,VkDeviceAddress verts,VkDeviceAddress idx){
  VkAccelerationStructureGeometryKHR geo{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  geo.geometryType=VK_GEOMETRY_TYPE_TRIANGLES_KHR;
  geo.flags=scene.opaque?VK_GEOMETRY_OPAQUE_BIT_KHR:0;
  auto& tri=geo.geometry.triangles;
  tri.sType=VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
  tri.vertexFormat=VK_FORMAT_R32G32B32_SFLOAT;
  tri.vertexData.deviceAddress=verts;
  tri.vertexStride=12;
  tri.maxVertex=(uint32_t)scene.verts.size()/3-1;
  tri.indexType=VK_INDEX_TYPE_UINT32;
  tri.indexData.deviceAddress=idx;
  return geo;
}
static VkAccelerationStructureGeometryKHR instancesGeometry(VkDeviceAddress inst){
  VkAccelerationStructureGeometryKHR geo{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  geo.geometryType=VK_GEOMETRY_TYPE_INSTANCES_KHR;
  geo.flags=VK_GEOMETRY_OPAQUE_BIT_KHR;
  auto& data=geo.geometry.instances;
  data.sType=VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
  data.arrayOfPointers=VK_FALSE;
  data.data.deviceAddress=inst;
  return geo;
}
static Accel createAccel(VkAccelerationStructureTypeKHR type,
                         const VkAccelerationStructureGeometryKHR& geo,
                         uint32_t prims,VkBuildAccelerationStructureFlagsKHR flags){
  VkAccelerationStructureBuildGeometryInfoKHR info{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
  info.type=type; info.flags=flags; info.mode=VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  info.geometryCount=1; info.pGeometries=&geo;
  Accel accel;
  fn.buildSizes(C.dev,VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,&info,&prims,
                &accel.sizes);
  accel.buf=makeBufferDA(accel.sizes.accelerationStructureSize,
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
  VkAccelerationStructureCreateInfoKHR ci{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
  ci.buffer=accel.buf.buf; ci.size=accel.sizes.accelerationStructureSize; ci.type=type;
  VK_CHECK(fn.createAS(C.dev,&ci,nullptr,&accel.handle));
  VkAccelerationStructureDeviceAddressInfoKHR ai{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
  ai.accelerationStructure=accel.handle;
  accel.addr=fn.asAddress(C.dev,&ai);
  return accel;
}
static void freeAccel(Accel& accel){
  if(accel.handle) fn.destroyAS(C.dev,accel.handle,nullptr);
  freeBuffer(accel.buf);
  accel={};
}
static void cmdBuild(VkCommandBuffer cb,Accel& dst,const Accel* src,
                     VkAccelerationStructureTypeKHR type,
                     const VkAccelerationStructureGeometryKHR& geo,uint32_t prims,
                     VkBuildAccelerationStructureFlagsKHR flags,
                     VkDeviceAddress scratch){
  VkAccelerationStructureBuildGeometryInfoKHR info{
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
  info.type=type; info.flags=flags;
  info.mode=src?VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR
               :VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  info.srcAccelerationStructure=src?src->handle:VK_NULL_HANDLE;
  info.dstAccelerationStructure=dst.handle;
  info.geometryCount=1; info.pGeometries=&geo;
  info.scratchData.deviceAddress=scratch;
  VkAccelerationStructureBuildRangeInfoKHR range{};
  range.primitiveCount=prims;
  const VkAccelerationStructureBuildRangeInfoKHR* ranges=&range;
  fn.cmdBuild(cb,1,&info,&ranges);
}
static void barrier(VkCommandBuffer cb,VkPipelineStageFlags srcStage,
                    VkAccessFlags srcAccess,VkPipelineStageFlags dstStage,
                    VkAccessFlags dstAccess){
  VkMemoryBarrier bar{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  bar.srcAccessMask=srcAccess; bar.dstAccessMask=dstAccess;
  vkCmdPipelineBarrier(cb,srcStage,dstStage,0,1,&bar,0,nullptr,0,nullptr);
}
constexpr VkPipelineStageFlags STAGE_AS=VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
constexpr VkPipelineStageFlags STAGE_RT=VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
constexpr VkAccessFlags ACCESS_AS_READ=VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
constexpr VkAccessFlags ACCESS_AS_WRITE=VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;

static VkAccelerationStructureInstanceKHR instance(VkDeviceAddress blas,
    float scale,float tx,float ty){
  VkAccelerationStructureInstanceKHR inst{};
  inst.transform.matrix[0][0]=scale; inst.transform.matrix[0][3]=tx;
  inst.transform.matrix[1][1]=scale; inst.transform.matrix[1][3]=ty;
  inst.transform.matrix[2][2]=1.0f;
  inst.mask=0xff;
  inst.flags=VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
  inst.accelerationStructureReference=blas;
  return inst;
}

// Scene and ray parameters for the selected case.
struct Setup{
  Scene scene;
  Params params;
  uint32_t instances=1;
  VkBuildAccelerationStructureFlagsKHR blasFlags=
      VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
};
static Setup setupCase(){
  Setup s;
  switch(test.id){
    case 89: s.scene=gridPlane(test.a,0); break;
    case 90:
      s.scene=gridPlane(64,1.0f);
      s.params.mode=test.a;
      s.params.originZ=test.a==3?0.0f:2.0f;
      break;
    case 91:
      s.scene=gridPlane(64,0,test.b?0.45f:1.0f);
      s.params.flags=test.a?FLAG_TERMINATE:0;
      break;
    case 92:
      s.scene=gridPlane(64,0);
      s.scene.opaque=test.a>=100;
      s.params.density=test.a;
      break;
    case 93: {
      s.instances=test.a;
      uint32_t tiles=(uint32_t)std::sqrt((double)test.a);
      s.scene=gridPlane(64/tiles,0);
      break;
    }
    case 94:
      s.scene=gridPlane(64,0);
      if(test.a==0)
        s.blasFlags=VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
      if(test.a>=2)
        s.blasFlags|=VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
      break;
    case 95:
      s.scene=gridPlane(64,0);
      s.scene.opaque=test.a<2;
      s.params.density=test.a<2?100:50;
      break;
    case 96:
      s.scene=test.a==0?gridPlane(64,0):test.a==1?clustered()
              :test.a==2?longThin():overlap();
      break;
  }
  return s;
}

static bool runRt(Manifest& m){
  loadFn();
  Setup setup=setupCase();
  const Scene& scene=setup.scene;
  const Params& params=setup.params;
  const bool usePipeline=pipeline();
  const bool rebuild=test.id==94 && test.a==1;
  const bool buildInWindow=test.id==94 && test.a<=1;
  const bool animated=test.id==94 && test.a==3;
  const uint32_t traceCount=animated?8:1;

  VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
  VkPhysicalDeviceRayTracingPipelinePropertiesKHR rtProps{
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR};
  VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
  props2.pNext=&asProps; asProps.pNext=&rtProps;
  vkGetPhysicalDeviceProperties2(C.phys,&props2);

  const VkBufferUsageFlags inputUsage=
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR|
      VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  Buffer verts=makeBufferDA(scene.verts.size()*4,inputUsage|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  Buffer idx=makeBufferDA(scene.idx.size()*4,inputUsage);
  auto blasGeo=trianglesGeometry(scene,address(verts),address(idx));
  Accel blas=createAccel(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,blasGeo,
                         scene.prims(),setup.blasFlags);
  Accel blas2;
  if(rebuild) blas2=createAccel(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
      blasGeo,scene.prims(),VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR);

  auto makeInstances=[&](VkDeviceAddress blasAddr){
    std::vector<VkAccelerationStructureInstanceKHR> list;
    uint32_t tiles=(uint32_t)std::sqrt((double)setup.instances);
    for(uint32_t j=0;j<tiles;j++) for(uint32_t i=0;i<tiles;i++){
      float scale=1.0f/tiles;
      float tx=-1.0f+(2*i+1)*scale, ty=-1.0f+(2*j+1)*scale;
      list.push_back(instance(blasAddr,tiles==1?1.0f:scale,tiles==1?0:tx,tiles==1?0:ty));
    }
    return list;
  };
  auto instances=makeInstances(blas.addr);
  Buffer instBuf=makeBufferDA(instances.size()*sizeof(instances[0]),inputUsage);
  auto tlasGeo=instancesGeometry(address(instBuf));
  Accel tlas=createAccel(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,tlasGeo,
      setup.instances,VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR);
  std::vector<VkAccelerationStructureInstanceKHR> instances2;
  Buffer instBuf2; Accel tlas2;
  VkAccelerationStructureGeometryKHR tlasGeo2{};
  if(rebuild){
    instances2=makeInstances(blas2.addr);
    instBuf2=makeBufferDA(instances2.size()*sizeof(instances2[0]),inputUsage);
    tlasGeo2=instancesGeometry(address(instBuf2));
    tlas2=createAccel(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,tlasGeo2,
        setup.instances,VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR);
  }
  Accel& traceTlas=rebuild?tlas2:tlas;

  VkDeviceSize scratchSize=std::max({blas.sizes.buildScratchSize,
      blas.sizes.updateScratchSize,tlas.sizes.buildScratchSize,
      blas2.sizes.buildScratchSize,tlas2.sizes.buildScratchSize});
  Buffer scratch=makeBufferDA(scratchSize+asProps.minAccelerationStructureScratchOffsetAlignment,
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  VkDeviceAddress scratchAddr;
  {
    VkDeviceAddress base=address(scratch);
    uint32_t align=asProps.minAccelerationStructureScratchOffsetAlignment;
    scratchAddr=(base+align-1)/align*align;
  }
  Buffer output=makeBuffer(RAYS*16,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
      VK_BUFFER_USAGE_TRANSFER_SRC_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

  // Descriptors: TLAS + per-ray output; a second set for the vertex animator.
  VkDescriptorSetLayoutBinding bindings[2]{};
  VkShaderStageFlags traceStages=usePipeline?VK_SHADER_STAGE_RAYGEN_BIT_KHR
                                             :VK_SHADER_STAGE_COMPUTE_BIT;
  bindings[0]={0,VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,1,traceStages,nullptr};
  bindings[1]={1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,traceStages,nullptr};
  VkDescriptorSetLayout layout;
  VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  li.bindingCount=2; li.pBindings=bindings;
  VK_CHECK(vkCreateDescriptorSetLayout(C.dev,&li,nullptr,&layout));
  VkDescriptorSetLayoutBinding animBinding{
      0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
  VkDescriptorSetLayout animLayout;
  li.bindingCount=1; li.pBindings=&animBinding;
  VK_CHECK(vkCreateDescriptorSetLayout(C.dev,&li,nullptr,&animLayout));
  VkDescriptorPoolSize poolSizes[]={
      {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,1},
      {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,2}};
  VkDescriptorPool pool;
  VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pi.maxSets=2; pi.poolSizeCount=2; pi.pPoolSizes=poolSizes;
  VK_CHECK(vkCreateDescriptorPool(C.dev,&pi,nullptr,&pool));
  VkDescriptorSetLayout layouts[]={layout,animLayout};
  VkDescriptorSet sets[2];
  VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  dai.descriptorPool=pool; dai.descriptorSetCount=2; dai.pSetLayouts=layouts;
  VK_CHECK(vkAllocateDescriptorSets(C.dev,&dai,sets));
  VkWriteDescriptorSetAccelerationStructureKHR asWrite{
      VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
  asWrite.accelerationStructureCount=1;
  asWrite.pAccelerationStructures=&traceTlas.handle;
  VkDescriptorBufferInfo outInfo{output.buf,0,output.size};
  VkDescriptorBufferInfo vertInfo{verts.buf,0,verts.size};
  VkWriteDescriptorSet writes[3]{};
  writes[0].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; writes[0].pNext=&asWrite;
  writes[0].dstSet=sets[0]; writes[0].dstBinding=0; writes[0].descriptorCount=1;
  writes[0].descriptorType=VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
  writes[1].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[1].dstSet=sets[0]; writes[1].dstBinding=1; writes[1].descriptorCount=1;
  writes[1].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[1].pBufferInfo=&outInfo;
  writes[2].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[2].dstSet=sets[1]; writes[2].dstBinding=0; writes[2].descriptorCount=1;
  writes[2].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; writes[2].pBufferInfo=&vertInfo;
  vkUpdateDescriptorSets(C.dev,3,writes,0,nullptr);

  // Pipelines.
  VkPushConstantRange pushRange{
      usePipeline?VkShaderStageFlags(VK_SHADER_STAGE_RAYGEN_BIT_KHR|
                                     VK_SHADER_STAGE_ANY_HIT_BIT_KHR)
                 :VkShaderStageFlags(VK_SHADER_STAGE_COMPUTE_BIT),
      0,sizeof(Params)};
  VkPipelineLayout pipeLayout;
  VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  pli.setLayoutCount=1; pli.pSetLayouts=&layout;
  pli.pushConstantRangeCount=1; pli.pPushConstantRanges=&pushRange;
  VK_CHECK(vkCreatePipelineLayout(C.dev,&pli,nullptr,&pipeLayout));
  VkPushConstantRange animPush{VK_SHADER_STAGE_COMPUTE_BIT,0,8};
  VkPipelineLayout animPipeLayout;
  pli.setLayoutCount=1; pli.pSetLayouts=&animLayout;
  pli.pushConstantRangeCount=1; pli.pPushConstantRanges=&animPush;
  VK_CHECK(vkCreatePipelineLayout(C.dev,&pli,nullptr,&animPipeLayout));

  VkShaderModule modules[5]={};
  VkPipeline pipelineHandle=VK_NULL_HANDLE;
  Buffer sbt;
  std::vector<uint8_t> sbtData;
  VkDeviceSize sbtOffset=0;
  VkStridedDeviceAddressRegionKHR sbtRegions[4]{};
  if(usePipeline){
    const bool anyHit=test.a==2;
    modules[0]=module(kP6Raygen); modules[1]=module(kP6Miss);
    modules[2]=module(kP6Closest);
    if(anyHit) modules[3]=module(kP6AnyHit);
    VkPipelineShaderStageCreateInfo stages[4]{};
    VkShaderStageFlagBits stageBits[]={VK_SHADER_STAGE_RAYGEN_BIT_KHR,
        VK_SHADER_STAGE_MISS_BIT_KHR,VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        VK_SHADER_STAGE_ANY_HIT_BIT_KHR};
    uint32_t stageCount=anyHit?4:3;
    for(uint32_t i=0;i<stageCount;i++){
      stages[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      stages[i].stage=stageBits[i]; stages[i].module=modules[i]; stages[i].pName="main";
    }
    VkRayTracingShaderGroupCreateInfoKHR groups[3]{};
    for(auto& group:groups){
      group.sType=VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
      group.generalShader=VK_SHADER_UNUSED_KHR;
      group.closestHitShader=VK_SHADER_UNUSED_KHR;
      group.anyHitShader=VK_SHADER_UNUSED_KHR;
      group.intersectionShader=VK_SHADER_UNUSED_KHR;
    }
    groups[0].type=VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR; groups[0].generalShader=0;
    groups[1].type=VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR; groups[1].generalShader=1;
    groups[2].type=VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
    groups[2].closestHitShader=2;
    if(anyHit) groups[2].anyHitShader=3;
    VkRayTracingPipelineCreateInfoKHR ci{
        VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR};
    ci.stageCount=stageCount; ci.pStages=stages;
    ci.groupCount=3; ci.pGroups=groups;
    ci.maxPipelineRayRecursionDepth=1; ci.layout=pipeLayout;
    VK_CHECK(fn.createPipelines(C.dev,VK_NULL_HANDLE,VK_NULL_HANDLE,1,&ci,nullptr,
                                &pipelineHandle));
    uint32_t handleSize=rtProps.shaderGroupHandleSize;
    uint32_t stride=alignUp(handleSize,rtProps.shaderGroupBaseAlignment);
    sbt=makeBufferDA(stride*3+rtProps.shaderGroupBaseAlignment,
        VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR|VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkDeviceAddress sbtBase=address(sbt);
    uint32_t sbtAlign=rtProps.shaderGroupBaseAlignment;
    VkDeviceAddress sbtAddr=(sbtBase+sbtAlign-1)/sbtAlign*sbtAlign;
    for(uint32_t i=0;i<3;i++)
      sbtRegions[i]={sbtAddr+i*stride,stride,stride};
    std::vector<uint8_t> handles(handleSize*3);
    VK_CHECK(fn.groupHandles(C.dev,pipelineHandle,0,3,handles.size(),handles.data()));
    sbtData.assign(stride*3,0);
    for(uint32_t i=0;i<3;i++)
      memcpy(sbtData.data()+i*stride,handles.data()+i*handleSize,handleSize);
    sbtOffset=sbtAddr-sbtBase;
  }else{
    modules[0]=module(kP6RayQuery);
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.layout=pipeLayout;
    ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module=modules[0];
    ci.stage.pName="main";
    VK_CHECK(vkCreateComputePipelines(C.dev,VK_NULL_HANDLE,1,&ci,nullptr,&pipelineHandle));
  }
  VkPipeline animPipeline=VK_NULL_HANDLE;
  if(test.id==94 && test.a>=2){
    modules[4]=module(kP6Anim);
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.layout=animPipeLayout;
    ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module=modules[4];
    ci.stage.pName="main";
    VK_CHECK(vkCreateComputePipelines(C.dev,VK_NULL_HANDLE,1,&ci,nullptr,&animPipeline));
  }

  uint32_t setupSubmits=0;
  { // One batched upload submit for every input buffer.
    struct Upload{ Buffer* dst; const void* data; VkDeviceSize size; VkDeviceSize dstOffset; };
    std::vector<Upload> uploads={
        {&verts,scene.verts.data(),scene.verts.size()*4,0},
        {&idx,scene.idx.data(),scene.idx.size()*4,0},
        {&instBuf,instances.data(),instances.size()*sizeof(instances[0]),0}};
    if(rebuild) uploads.push_back(
        {&instBuf2,instances2.data(),instances2.size()*sizeof(instances2[0]),0});
    if(usePipeline) uploads.push_back({&sbt,sbtData.data(),sbtData.size(),sbtOffset});
    VkDeviceSize total=0;
    for(auto& up:uploads){ up.dstOffset=up.dst==&sbt?sbtOffset:0; total+=alignUp((uint32_t)up.size,16); }
    Buffer staging=makeBuffer(total,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* ptr; VK_CHECK(vkMapMemory(C.dev,staging.mem,0,total,0,&ptr));
    auto cb=beginCmd();
    VkDeviceSize offset=0;
    for(auto& up:uploads){
      memcpy((uint8_t*)ptr+offset,up.data,(size_t)up.size);
      VkBufferCopy copy{offset,up.dstOffset,up.size};
      vkCmdCopyBuffer(cb,staging.buf,up.dst->buf,1,&copy);
      offset+=alignUp((uint32_t)up.size,16);
    }
    vkUnmapMemory(C.dev,staging.mem);
    barrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,
            STAGE_AS|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|STAGE_RT,
            ACCESS_AS_READ|VK_ACCESS_SHADER_READ_BIT);
    submitWait(cb); setupSubmits++;
    freeBuffer(staging);
  }

  auto cmdTrace=[&](VkCommandBuffer cb){
    if(usePipeline){
      vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,pipelineHandle);
      vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,pipeLayout,
                              0,1,sets,0,nullptr);
      vkCmdPushConstants(cb,pipeLayout,pushRange.stageFlags,0,sizeof(params),&params);
      fn.cmdTraceRays(cb,&sbtRegions[0],&sbtRegions[1],&sbtRegions[2],&sbtRegions[3],
                      RAYS,1,1);
    }else{
      vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,pipelineHandle);
      vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,pipeLayout,
                              0,1,sets,0,nullptr);
      vkCmdPushConstants(cb,pipeLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(params),&params);
      vkCmdDispatch(cb,RAYS/64,1,1);
    }
  };
  auto cmdAnim=[&](VkCommandBuffer cb,float dz){
    struct{ uint32_t count; float dz; } push{(uint32_t)scene.verts.size()/3,dz};
    vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,animPipeline);
    vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,animPipeLayout,
                            0,1,&sets[1],0,nullptr);
    vkCmdPushConstants(cb,animPipeLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,8,&push);
    vkCmdDispatch(cb,(push.count+63)/64,1,1);
  };
  auto cmdBuildPair=[&](VkCommandBuffer cb,Accel& b,Accel& t,
                        const VkAccelerationStructureGeometryKHR& tg){
    cmdBuild(cb,b,nullptr,VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
             blasGeo,scene.prims(),setup.blasFlags,scratchAddr);
    barrier(cb,STAGE_AS,ACCESS_AS_WRITE,STAGE_AS,ACCESS_AS_READ);
    cmdBuild(cb,t,nullptr,VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
             tg,setup.instances,
             VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR,scratchAddr);
    barrier(cb,STAGE_AS,ACCESS_AS_WRITE,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|STAGE_RT,ACCESS_AS_READ);
  };

  uint32_t buildsInWindow=0,updatesInWindow=0;
  if(!buildInWindow){ // Setup build outside the capture window.
    auto cb=beginCmd();
    cmdBuildPair(cb,blas,tlas,tlasGeo);
    if(test.id==94 && test.a==2){ // Move the plane; the update is the workload.
      barrier(cb,STAGE_AS,ACCESS_AS_READ,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
              VK_ACCESS_SHADER_WRITE_BIT);
      cmdAnim(cb,0.5f);
      barrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,
              STAGE_AS,ACCESS_AS_READ);
    }
    submitWait(cb); setupSubmits++;
  }

  { // The capture window: one submit.
    auto cb=beginCmd();
    if(test.id==94 && test.a==0){
      cmdBuildPair(cb,blas,tlas,tlasGeo);
      buildsInWindow=2;
      cmdTrace(cb);
    }else if(rebuild){
      cmdBuildPair(cb,blas2,tlas2,tlasGeo2);
      buildsInWindow=2;
      cmdTrace(cb);
    }else if(test.id==94 && test.a==2){
      cmdBuild(cb,blas,&blas,VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
               blasGeo,scene.prims(),setup.blasFlags,scratchAddr);
      updatesInWindow=1;
      barrier(cb,STAGE_AS,ACCESS_AS_WRITE,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
              ACCESS_AS_READ);
      cmdTrace(cb);
    }else if(animated){
      for(uint32_t k=0;k<traceCount;k++){
        cmdAnim(cb,k%2?-0.05f:0.05f);
        barrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,
                STAGE_AS,ACCESS_AS_READ);
        cmdBuild(cb,blas,&blas,VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
                 blasGeo,scene.prims(),setup.blasFlags,scratchAddr);
        barrier(cb,STAGE_AS,ACCESS_AS_WRITE,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                ACCESS_AS_READ);
        cmdTrace(cb);
        if(k+1<traceCount)
          barrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                  ACCESS_AS_READ|VK_ACCESS_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT);
      }
      updatesInWindow=traceCount;
    }else{
      cmdTrace(cb);
    }
    submitWait(cb);
  }

  bool ok=true;
  if(baseline::opt.verify){
    Buffer host=makeBuffer(output.size,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    auto cb=beginCmd();
    barrier(cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|STAGE_RT,VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferCopy copy{0,0,output.size};
    vkCmdCopyBuffer(cb,output.buf,host.buf,1,&copy);
    barrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT);
    submitWait(cb);
    const uint32_t* data;
    VK_CHECK(vkMapMemory(C.dev,host.mem,0,host.size,0,(void**)&data));
    uint32_t hits=0;
    for(uint32_t i=0;i<RAYS;i++){
      uint32_t hit=data[i*4],prim=data[i*4+1],inst=data[i*4+2];
      if(hit>1 || (hit && (prim>=scene.prims() || inst>=setup.instances))) ok=false;
      hits+=hit==1;
    }
    uint32_t expected=expectedHits(params);
    uint32_t diff=hits>expected?hits-expected:expected-hits;
    if(diff>hitTolerance(params)){
      fprintf(stderr,"hit count %u differs from analytic %u (tolerance %u)\n",
              hits,expected,hitTolerance(params));
      ok=false;
    }
    vkUnmapMemory(C.dev,host.mem);
    freeBuffer(host);
  }

  m.field("workload_submit",setupSubmits);
  m.field("workload_submits",1);
  m.field("rays",RAYS); m.field("rays_x",RAYS_X); m.field("rays_y",RAYS_Y);
  m.field("triangles",uint64_t(scene.prims())*setup.instances);
  m.field("blas_triangles",scene.prims());
  m.field("instances",setup.instances);
  m.field("vertices",scene.verts.size()/3);
  m.field("opaque",scene.opaque?1:0);
  m.field("density",params.density);
  m.field("coherence_mode",params.mode);
  m.field("terminate_first_hit",params.flags&FLAG_TERMINATE?1:0);
  m.field("pipeline",usePipeline?1:0);
  m.field("dispatches",usePipeline?0:traceCount);
  m.field("trace_rays",usePipeline?1:0);
  m.field("builds_in_window",buildsInWindow);
  m.field("updates_in_window",updatesInWindow);
  m.field("expected_hits",expectedHits(params));
  m.field("hit_tolerance",hitTolerance(params));

  vkDestroyPipeline(C.dev,pipelineHandle,nullptr);
  if(animPipeline) vkDestroyPipeline(C.dev,animPipeline,nullptr);
  for(auto module:modules) if(module) vkDestroyShaderModule(C.dev,module,nullptr);
  vkDestroyPipelineLayout(C.dev,pipeLayout,nullptr);
  vkDestroyPipelineLayout(C.dev,animPipeLayout,nullptr);
  vkDestroyDescriptorPool(C.dev,pool,nullptr);
  vkDestroyDescriptorSetLayout(C.dev,layout,nullptr);
  vkDestroyDescriptorSetLayout(C.dev,animLayout,nullptr);
  freeAccel(tlas); freeAccel(blas);
  if(rebuild){ freeAccel(tlas2); freeAccel(blas2); freeBuffer(instBuf2); }
  freeBuffer(instBuf); freeBuffer(idx); freeBuffer(verts);
  freeBuffer(scratch); freeBuffer(output);
  if(usePipeline) freeBuffer(sbt);
  return ok;
}
} // namespace rt
static bool runRt(Manifest& m){ return rt::runRt(m); }
} // namespace p6
