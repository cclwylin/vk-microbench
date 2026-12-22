layout(push_constant) uniform Params {
  uint vs, ps, cs, frame, base, bias;
} pc;

// Integer recurrence keeps the dependency chain and byte-exact CPU reference.
uint chain(uint x, uint count){
  for(uint i=0u;i<count;i++) x=(x^(x>>13))*1664525u+1013904223u;
  return x;
}
