// SPDX-License-Identifier: MIT
#pragma once
namespace p3 {
// Buffer-relative byte offsets. The first 64 KiB hold the index table.
// Without a simulator map these are address patterns, not physical claims.
static bool addresses(Manifest& m,Words& input,Words& reference,uint32_t steps){
  const bool cache=test.id==50;
  Words offsets(cache?test.a:1024);
  bool custom=!offsetsFile.empty();
  if(custom){
    std::ifstream file(offsetsFile);
    for(auto& offset:offsets){
      uint64_t n;
      if(!(file>>n) || n<65536 || n>=64*1024*1024 || n%64)
        return baseline::fail("offsets must be decimal bytes, 64 B aligned in [64 KiB,64 MiB)");
      offset=uint32_t(n);
    }
    file>>std::ws;
    if(!file.eof()) return baseline::fail("unexpected extra offsets");
    Words sorted=offsets;
    std::sort(sorted.begin(),sorted.end());
    if(std::adjacent_find(sorted.begin(),sorted.end())!=sorted.end())
      return baseline::fail("offsets must be distinct");
  }else for(uint32_t i=0;i<offsets.size();i++){
    if(cache) offsets[i]=65536+i*4096+(test.b?i*64:0);
    else{
      // [row][3 bank bits][13 column bits]
      uint32_t row=i/128,bank=0,line=i%128;
      if(test.a==1){row=2*(i/256)+i%2; line=(i/2)%128;}
      if(test.a==2){row=0; bank=i%8; line=i/8;}
      offsets[i]=65536+row*65536+bank*8192+line*64;
    }
  }
  uint32_t words=*std::max_element(offsets.begin(),offsets.end())/4+16;
  input.resize(words);
  m.field("custom_offsets",custom); m.field("line_bytes",64);
  m.fields<<",\n  \"offsets_bytes\": [";
  for(size_t i=0;i<offsets.size();i++){
    m.fields<<(i?",":"")<<offsets[i];
    uint32_t word=offsets[i]/4;
    input[i]=word;
    input[word]=cache?offsets[(i+1)%offsets.size()]/4:Batch::source(word);
    if(!cache) reference[i]=input[word];
  }
  m.fields<<"]";
  if(cache) reference[0]=offsets[steps%offsets.size()]/4;
  return true;
}

static void randomChains(Words& input,Words& reference,uint32_t steps){
  const uint32_t chains=test.b,lines=test.a*1024/64;
  // One node per line and a separate, aligned header for the heads.
  Words nodes(lines);
  for(uint32_t i=0;i<lines;i++) nodes[i]=16*(i+1);
  uint32_t state=12345;
  for(uint32_t i=lines;i>1;i--){
    state=1664525u*state+1013904223u;
    std::swap(nodes[i-1],nodes[uint32_t((uint64_t(state)*i)>>32)]);
  }
  input.resize(16+lines*16);
  for(uint32_t i=0;i<lines;i++) input[nodes[i]]=nodes[(i+chains)%lines];
  for(uint32_t i=0;i<chains;i++){
    input[i]=nodes[i];
    reference[i]=nodes[(i+steps*chains)%lines];
  }
}

static bool compute(Manifest& m){
  const auto [id,name,a,b,c]=test;
  uint32_t groups=64,local=64,steps=0;
  Words input,ref(4096);
  VkShaderModule shader{};
  uint32_t arg=a;
  switch(id){
    case 43:
      groups=256; ref.resize(groups*local);
      for(uint32_t i=0;i<ref.size();i++){
        uint32_t g=i/64;
        bool heavy=a==1?g<32:a==2?g>=224:g%8==0;
        ref[i]=Batch::chain(i,a==0?64:heavy?288:32);
      }
      m.field("total_updates",256*64*64);
      shader=module(kTail);
      break;
    case 45:
      m.field("unroll",a); m.field("updates_per_lane",256);
      for(uint32_t i=0;i<ref.size();i++) ref[i]=Batch::chain(i,256);
      shader=a==1?module(kUnroll1):a==4?module(kUnroll4):a==16?module(kUnroll16):module(kUnroll64);
      break;
    case 46:
      local=128; groups=32; steps=31; arg=a?a:width/2;
      m.field("subgroup_size",width); m.field("xor_mask",arg); m.field("rounds",steps);
      // An odd number of exchanges leaves the partner's updated value.
      for(uint32_t i=0;i<ref.size();i++) ref[i]=Batch::chain(i^arg,steps);
      shader=module(kExchange);
      break;
    case 48:
      m.field("distinct_indices",a); m.field("loads_per_lane",16);
      input.resize(4096*16);
      for(uint32_t i=0;i<input.size();i++){
        input[i]=Batch::source(i); ref[i%4096]+=input[i];
      }
      shader=module(kIndexed);
      break;
    case 49:
      local=groups=1; steps=32760/b; ref.resize(b);
      randomChains(input,ref,steps);
      m.field("chains",b); m.field("working_set_kib",a); m.field("seed",12345);
      m.field("dependent_loads",steps*b);
      shader=b==1?module(kChains1):b==2?module(kChains2):b==4?module(kChains4):module(kChains8);
      break;
    case 50: case 51:
      if(id==50){local=groups=1; steps=32759; ref.resize(1); m.field("dependent_loads",steps);}
      else{groups=16; ref.resize(1024);}
      if(!addresses(m,input,ref,steps)) return false;
      shader=id==50?module(kChains1):module(kRows);
      break;
    case 52:
      m.field("burst",a); m.field("read_bytes",1048576); m.field("payload_write_bytes",1048576);
      input.resize(262144); ref.resize(262144+4096);
      for(uint32_t i=0;i<input.size();i++){
        input[i]=Batch::source(i);
        ref[i]=i*1664525u+1013904223u;
        ref[262144+i%4096]+=input[i];
      }
      shader=module(kBurst);
      break;
    default: return false;
  }
  Resources resources;
  uint32_t descriptors=id==48?16:1;
  Sets sets({{0,storage,1,cs},{1,storage,descriptors,cs}});
  Buffer out=resources.output(ref.size());
  sets.buffer(0,out);
  if(!input.empty()) sets.buffer(1,resources.upload(input),0,descriptors);
  auto pipeline=resources.kernel(shader,sets.layout,id==46);
  auto cb=beginCmd();
  bind(cb,pipeline,sets.sets[0],true);
  uint32_t pc[]={arg,b,steps};
  vkCmdPushConstants(cb,pipeline.layout,cs,0,sizeof(pc),pc);
  vkCmdDispatch(cb,groups,1,1);
  submitWait(cb);
  m.field("workload_submit",resources.uploads);
  m.field("groups_x",groups); m.field("local_size",local); m.field("invocations",groups*local);
  m.field("input_bytes",input.size()*4); m.field("output_words",ref.size());
  return !baseline::opt.verify || verify(out,ref);
}
} // namespace p3
