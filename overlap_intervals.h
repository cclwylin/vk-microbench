// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace overlap {

// Half-open device clock intervals [begin, end).
struct Interval { std::uint64_t begin, end; };
using Intervals = std::vector<Interval>;

// Center a batch shorter than half a 32-bit clock period on any one
// sample. Other stages may start earlier than the reference sample.
inline std::uint32_t rebase32(std::uint32_t tick,std::uint32_t reference){
  return tick-reference+0x80000000u;
}

// Count simultaneous invocations of the same stage only once. Keep real gaps.
inline Intervals merge(Intervals samples){
  std::sort(samples.begin(),samples.end(),
            [](Interval a,Interval b){ return a.begin<b.begin; });
  std::size_t n=0;
  for(auto s:samples){
    if(s.end<=s.begin) continue;
    if(n && s.begin<=samples[n-1].end)
      samples[n-1].end=std::max(samples[n-1].end,s.end);
    else
      samples[n++]=s;
  }
  samples.resize(n);
  return samples;
}

inline std::uint64_t duration(const Intervals& merged){
  std::uint64_t ticks=0;
  for(auto s:merged) ticks+=s.end-s.begin;
  return ticks;
}

// Both inputs must already be merged and sorted.
inline std::uint64_t intersection(const Intervals& a,const Intervals& b){
  std::uint64_t ticks=0;
  std::size_t i=0,j=0;
  while(i<a.size() && j<b.size()){
    auto begin=std::max(a[i].begin,b[j].begin);
    auto end=std::min(a[i].end,b[j].end);
    if(end>begin) ticks+=end-begin;
    if(a[i].end<b[j].end) ++i;
    else ++j;
  }
  return ticks;
}

} // namespace overlap
