// SPDX-License-Identifier: MIT
#pragma once

namespace p1 {

// Copy only on --verify, after the workload. For MSAA inspect the resolve.
static std::vector<uint8_t> readColor(Target& t,uint32_t attachment){
  size_t bytes=size_t(t.w)*t.h*(t.fmt==VK_FORMAT_R16G16B16A16_SFLOAT?8:4);
  auto host=makeBuffer(bytes,VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  auto cb=beginCmd();
  VkImageMemoryBarrier image{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  image.oldLayout=t.colorLayout;
  image.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  image.image=t.output(attachment).img;
  image.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
  image.srcQueueFamilyIndex=image.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  image.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  image.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
  VkPipelineStageFlags src=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  if(t.colorLayout==VK_IMAGE_LAYOUT_GENERAL){
    src|=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    image.srcAccessMask|=VK_ACCESS_SHADER_READ_BIT;
  }
  vkCmdPipelineBarrier(cb,src,VK_PIPELINE_STAGE_TRANSFER_BIT,
                       0,0,nullptr,0,nullptr,1,&image);
  VkBufferImageCopy copy{};
  copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
  copy.imageExtent={t.w,t.h,1};
  vkCmdCopyImageToBuffer(cb,image.image,image.newLayout,host.buf,1,&copy);
  VkMemoryBarrier done{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  done.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; done.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
  vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                       0,1,&done,0,nullptr,0,nullptr);
  submitWait(cb);
  void* mapped;
  VK_CHECK(vkMapMemory(C.dev,host.mem,0,bytes,0,&mapped));
  std::vector<uint8_t> pixels(bytes);
  memcpy(pixels.data(),mapped,bytes);
  vkUnmapMemory(C.dev,host.mem);
  freeBuffer(host);
  return pixels;
}

static void release(Pipeline& pipeline,const PipeCfg& cfg){
  freePipeline(pipeline);
  vkDestroyShaderModule(C.dev,cfg.vs,nullptr);
  vkDestroyShaderModule(C.dev,cfg.fs,nullptr);
}

struct Point{float x,y;};
struct Mesh{
  std::vector<Point> pos;
  std::vector<uint32_t> index;
  uint32_t triangles=0;
  bool strip=false;

  // Four vertices per cell. Preserve the same two triangles in all three
  // encodings and terminate strips explicitly at every cell boundary.
  void grid(uint32_t size,bool list,bool useStrip,uint32_t distance){
    strip=useStrip;
    triangles=512;
    for(uint32_t i=0;i<256;i++){
      float x=(i%16)*16,y=(i/16)*16;
      pos.insert(pos.end(),{{x,y},{x,y+size},{x+size,y},{x+size,y+size}});
    }
    if(strip){
      for(uint32_t v=0;v<1024;v+=4) index.insert(index.end(),{v,v+1,v+2,v+3,UINT32_MAX});
    }else{
      for(uint32_t block=0;block<256;block+=distance){
        for(uint32_t i=block;i<block+distance;i++) index.insert(index.end(),{4*i,4*i+1,4*i+2});
        for(uint32_t i=block;i<block+distance;i++) index.insert(index.end(),{4*i+2,4*i+1,4*i+3});
      }
    }
    if(list){
      std::vector<Point> expanded;
      for(auto v:index) expanded.push_back(pos[v]);
      pos.swap(expanded);
      index.clear();
    }
  }

  void shapes(const Case& test){
    if(test.id==23){
      triangles=16;
      for(int i=0;i<16;i++){
        float x=test.a==2?-16.f:test.a==3?-4.f:4.f;
        float y=16.f*i+1.f;
        float leg=test.a==5?0.25f:8.f;
        Point p{x,y},q{x,y+leg},r{x+leg,y};
        if(test.a==1) std::swap(q,r);
        if(test.a==4) r=q;
        pos.insert(pos.end(),{p,q,r});
      }
    }else{
      triangles=64;
      for(int i=0;i<64;i++){
        float x=(i%8)*test.c+test.b*0.25f;
        float y=(i/8)*test.c+test.b*0.25f;
        pos.insert(pos.end(),{{x,y},{x,y+4.f/test.a},{x+4.f*test.a,y}});
      }
    }
  }
};

static bool geometry(Manifest& m){
  const auto [id,name,a,b,c]=selected;
  uint32_t attrs=id==22?a:1, stride=id==22?b:8;
  bool soa=id==22 && c==2;
  Mesh mesh;
  if(id==21) mesh.grid(a,b==0,b==1,1);
  else if(id==22) mesh.grid(8,false,false,c>2?c-2:1);
  else mesh.shapes(selected);

  const uint32_t vertices=uint32_t(mesh.pos.size()),bindings=soa?attrs:1;
  size_t plane=vertices*stride;
  std::vector<uint8_t> bytes(plane*bindings);
  VkVertexInputBindingDescription bind[4]{};
  VkVertexInputAttributeDescription attr[4]{};
  VkDeviceSize offsets[4]{};
  for(uint32_t i=0;i<bindings;i++){
    bind[i]={i,stride,VK_VERTEX_INPUT_RATE_VERTEX};
    offsets[i]=i*plane;
  }
  for(uint32_t j=0;j<attrs;j++){
    attr[j]={j,soa?j:0,VK_FORMAT_R32G32_SFLOAT,soa?0u:j*8};
    for(uint32_t i=0;i<vertices;i++){
      Point v=j?Point{0.125f,0.0625f}:Point{mesh.pos[i].x/128-1,mesh.pos[i].y/128-1};
      memcpy(bytes.data()+offsets[attr[j].binding]+i*stride+attr[j].offset,&v,sizeof(v));
    }
  }
  auto vb=uploadBuffer(bytes.data(),bytes.size(),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
  Buffer ib;
  if(!mesh.index.empty()) ib=uploadBuffer(mesh.index.data(),mesh.index.size()*4,VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
  Target target(256,256,VK_FORMAT_R8G8B8A8_UNORM,1,false,1,true,baseline::opt.verify);
  PipeCfg cfg;
  cfg.vs=attrs==1?module(kFetch1):attrs==2?module(kFetch2):module(kFetch4);
  cfg.fs=module(kPassFrag);
  cfg.cull=id==23;
  cfg.restart=mesh.strip;
  if(mesh.strip) cfg.topo=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
  VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  vi.vertexBindingDescriptionCount=bindings; vi.pVertexBindingDescriptions=bind;
  vi.vertexAttributeDescriptionCount=attrs; vi.pVertexAttributeDescriptions=attr;
  cfg.vertexLayout=&vi;
  Pipeline pipe=makePipeline(target.rp,cfg);
  auto cb=beginCmd();
  target.begin(cb);
  vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pipe.pipe);
  VkBuffer buffers[]={vb.buf,vb.buf,vb.buf,vb.buf};
  vkCmdBindVertexBuffers(cb,0,bindings,buffers,offsets);
  if(ib.buf){
    vkCmdBindIndexBuffer(cb,ib.buf,0,VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cb,uint32_t(mesh.index.size()),1,0,0,0);
  }else vkCmdDraw(cb,vertices,1,0,0);
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  m.field("workload_submit",ib.buf?2:1); m.field("triangles",mesh.triangles);
  m.field("stored_vertices",vertices); m.field("indices",mesh.index.size());
  m.field("attributes",attrs); m.field("stride_bytes",stride); m.field("bindings",bindings);
  release(pipe,cfg); freeBuffer(vb); freeBuffer(ib);
  if(!baseline::opt.verify) return true;
  auto pixels=readColor(target,0);
  uint32_t covered=0;
  for(size_t i=0;i<pixels.size();i+=4) if(pixels[i+3]){
    if(std::abs(int(pixels[i])-int(32*attrs))>1) return false;
    covered++;
  }
  m.field("covered_pixels",covered);
  if(id==21) return covered==256*a*a;
  if(id==22) return covered==256*8*8;
  if(id==23) return (a==0 || a==3)?covered>0:covered==0;
  return covered>0;
}

// The test uses only nonnegative normal FP16 values and zero.
static float red(const uint8_t* pixel,bool fp16){
  if(!fp16) return pixel[0]/255.f;
  uint16_t bits;
  memcpy(&bits,pixel,sizeof(bits));
  if(!bits) return 0;
  return std::ldexp(float(1024+(bits&1023)),int(bits>>10)-25);
}

static bool layers(Manifest& m){
  const auto [id,name,a,b,c]=selected;
  bool z=id==25, fp16=!z && (c&1), blend=!z && (c&2);
  uint32_t count=z?1:a, samples=z?1:b;
  VkFormat format=fp16?VK_FORMAT_R16G16B16A16_SFLOAT:VK_FORMAT_R8G8B8A8_UNORM;
  VkImageFormatProperties props{};
  if(count>C.props.limits.maxColorAttachments ||
     vkGetPhysicalDeviceImageFormatProperties(C.phys,format,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,
      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,0,&props)!=VK_SUCCESS || !(props.sampleCounts&sampleCount(samples)))
    return baseline::fail("unsupported color attachment configuration");
  Target target(256,256,format,samples,z,count,true,baseline::opt.verify);
  PipeCfg cfg;
  cfg.vs=module(kLayers);
  if(z && c==1) cfg.fs=module(kKill);
  else if(z && c==2) cfg.fs=module(kDepth);
  else cfg.fs=count==4?module(kLayer4):count==2?module(kLayer2):module(kLayer1);
  cfg.colors=count; cfg.samples=sampleCount(samples);
  cfg.blend=blend; cfg.depthTest=z;
  cfg.pushStages=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT;
  cfg.pushBytes=20;
  Pipeline pipe=makePipeline(target.rp,cfg);
  auto cb=beginCmd();
  target.begin(cb);
  vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pipe.pipe);
  for(uint32_t i=0;i<(z?2u:4u);i++){
    bool front=z && i==(a?0u:1u);
    VkRect2D scissor{{0,0},{front?256*b/100:256,256}};
    vkCmdSetScissor(cb,0,1,&scissor);
    float pc[]={z && !front?0.f:1.f,0.25f,0.5f,0.5f,front?0.25f:0.75f};
    vkCmdPushConstants(cb,pipe.layout,cfg.pushStages,0,sizeof(pc),pc);
    vkCmdDraw(cb,3,1,0,0);
  }
  vkCmdEndRenderPass(cb);
  submitWait(cb);
  release(pipe,cfg);
  m.field("workload_submit",0); m.field("draws",z?2:4); m.field("mrt",count); m.field("msaa",samples);
  if(z) m.field("occluder_pct",b);
  if(!baseline::opt.verify) return true;
  for(uint32_t n=0;n<count;n++){
    auto pixels=readColor(target,n);
    for(uint32_t i=0;i<256*256;i++){
      uint32_t x=i%256,y=i/256;
      bool hit=x<256*b/100 && (c!=1 || ((x^y)&1));
      float expected=z?float(hit):(1.f-0.25f*n)*(blend?0.9375f:1.f);
      if(std::abs(red(&pixels[i*(fp16?8:4)],fp16)-expected)>0.01f) return false;
      if(z && pixels[4*i+3]!=128 && pixels[4*i+3]!=127) return false;
    }
  }
  return true;
}

// Reference the exact uploaded mip chain at a lattice of pixel centers.
// RGBA8 filtering may round differently in fixed-function hardware.
static bool verifyTexture(Target& t,const std::vector<uint8_t>& tex,uint32_t side){
  const auto [id,name,a,b,c]=selected;
  const bool nearest=id==28 || (id==27 && !b);
  const uint32_t lod=id==29?b:0;
  auto pixels=readColor(t,0);
  for(size_t i=3;i<pixels.size();i+=4) if(pixels[i]!=255) return false;
  auto sample=[&](float u,float v,uint32_t level,int ch){
    uint32_t n=side, base=0;
    for(uint32_t i=0;i<level;i++){ base+=n*n; n/=2; }
    auto get=[&](int x,int y)->float{
      return tex[4*(base+(x&(n-1))+(y&(n-1))*n)+ch];
    };
    if(nearest) return get(int(u*n),int(v*n));
    float x=u*n-0.5f,y=v*n-0.5f;
    int l=int(std::floor(x)),r=int(std::floor(y));
    float dx=x-l,dy=y-r;
    return (1-dy)*((1-dx)*get(l,r)+dx*get(l+1,r))+
               dy*((1-dx)*get(l,r+1)+dx*get(l+1,r+1));
  };
  for(uint32_t y=0;y<t.h;y+=13) for(uint32_t x=0;x<t.w;x+=11){
    float u=(x+0.5f)/t.w,v=(y+0.5f)/t.h;
    if(nearest){u+=0.25f/side; v+=0.25f/side;}
    uint32_t seed=x+t.w*y+1;
    float sum[3]{};
    for(int i=0;i<16;i++){
      float rgb[3];
      for(int k=0;k<3;k++){
        rgb[k]=sample(u,v,lod,k);
        if(id==29 && c) rgb[k]=(rgb[k]+sample(u,v,lod+1,k))*0.5f;
        sum[k]+=rgb[k];
      }
      if(id==28 && a){
        u=(4*rgb[0]+0.5f)/side; v=(4*rgb[1]+0.5f)/side;
      }else if(id==29 && a==2) v+=1.f/side;
      else if(id==29 && a==3){
        seed=seed*1664525u+1013904223u;
        u=(seed&65535u)/65536.f; v=(seed>>16)/65536.f;
      }else u+=1.f/side;
    }
    for(int k=0;k<3;k++) if(std::abs(sum[k]/16-pixels[(y*t.w+x)*4+k])>3.f)
      return false;
  }
  return true;
}

static bool sampling(Manifest& m){
  auto [id,name,a,b,c]=selected;
  Sampling extra;
  bool nearest=id==28 || (id==27 && !b);
  extra.pattern=id==28 && a?1:nearest?4:id==29?int(a):0;
  extra.lod=id==29?float(b)+0.5f*c:0.f;
  extra.trilinear=id==29 && c;
  if(baseline::opt.verify) extra.verify=verifyTexture;
  uint32_t size=id==27?a:1024;
  m.field("workload_submit",1); m.field("texture_side",size);
  m.field("samples_per_pixel",16); m.field("lod_x2",uint32_t(2*extra.lod));
  return benchTexel(256,256,16,size,nearest?"nearest":"linear",1,&extra);
}

static bool graphics(Manifest& m){
  m.field("width",256); m.field("height",256);
  bool ok=selected.id<=24?geometry(m):selected.id<=26?layers(m):sampling(m);
  if(!ok) fprintf(stderr,"graphics check failed for %s\n",selected.name.c_str());
  return ok;
}
} // namespace p1
