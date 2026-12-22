#ifdef SAMPLE_CLOCK
// Device-scope clock shared by the graphics and compute stages.
#extension GL_EXT_shader_realtime_clock : require
layout(std430,set=0,binding=LOG_BINDING) buffer Trace {
  uint count;
  uvec4 windows[]; // byte 16, then (start low, start high, end low, end high)
} trace;
#endif
layout(push_constant) uniform PC { uint iterations; } pc;

vec4 timedWork(uint id, vec4 x){
#ifdef SAMPLE_CLOCK
  uvec2 start = clockRealtime2x32EXT();
  // Tie the dependent arithmetic to the first clock read.
  x += float(start.x & 255u) / 256.0;
#endif
  for(uint i=0u; i<pc.iterations; ++i)
    x = fract(x.wxyz * vec4(1.37,1.19,1.53,1.27) + x * 0.61);
#ifdef SAMPLE_CLOCK
  uvec2 finish = clockRealtime2x32EXT();

  // Reserve a unique slot after timing. A vertex can be invoked more than once.
  if((id & 31u)==0u){
    uint slot = atomicAdd(trace.count, 1u);
    if(slot < 8192u) trace.windows[slot] = uvec4(start, finish);
  }
#endif
  return x;
}
