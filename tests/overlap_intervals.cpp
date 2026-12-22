// SPDX-License-Identifier: MIT
#include "../overlap_intervals.h"
#include <cstdio>

#define CHECK(expr) do{ if(!(expr)){ std::fprintf(stderr,"Failed: %s\n",#expr); return 1; } }while(0)

int main(){
  using namespace overlap;
  CHECK(merge({}).empty());
  CHECK(merge({{0,0},{5,4}}).empty());
  auto a=merge({{20,24},{3,8},{2,4},{5,6},{8,10},{10,10},{3,8}});
  CHECK(a.size()==2);
  CHECK(a[0].begin==2 && a[0].end==10);
  CHECK(a[1].begin==20 && a[1].end==24);
  CHECK(duration(a)==12);
  CHECK(intersection(a,{})==0);
  CHECK(intersection(a,a)==duration(a));
  CHECK(intersection(a,{{10,20}})==0);

  auto b=merge({{0,3},{5,7},{9,22},{23,24}});
  CHECK(intersection(a,b)==7);
  CHECK(intersection(b,a)==7);
  CHECK(intersection({{0,UINT64_MAX}},a)==duration(a));
  // A shader started before rollover. A second one starts after rollover.
  for(uint32_t ref:{0xfffffffau,4u}){
    Intervals first={{rebase32(0xfffffffau,ref),rebase32(8,ref)}};
    Intervals second={{rebase32(4,ref),rebase32(10,ref)}};
    CHECK(duration(first)==14);
    CHECK(intersection(first,second)==4);
    CHECK(rebase32(0xffffffffu,ref)<rebase32(0,ref));
  }
}
