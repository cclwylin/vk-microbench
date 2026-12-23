// Shared ray generation for P6. The CPU reference in p6_rt.h mirrors this
// integer hash and these formulas to compute analytic expected hit counts.
struct P6Params {
  uint raysX;
  uint raysY;
  uint mode;      // 0 coherent, 1 jittered origin, 2 random dir, 3 bounce dir
  uint flags;     // VkRayFlags bits (terminate-on-first-hit = 4)
  uint density;   // alpha accept percent, 100 = accept every candidate
  float tmax;
  float originZ;
  float spread;   // origin grid half-extent is 0.9; dir spread for modes 2/3
};

uint p6Hash(uint x) {
  x ^= x >> 16; x *= 0x7feb352du;
  x ^= x >> 15; x *= 0x846ca68bu;
  x ^= x >> 16;
  return x;
}
float p6Unit(uint x) { return float(p6Hash(x) >> 8) * (1.0 / 16777216.0); }

void p6Ray(uint index, P6Params p, out vec3 origin, out vec3 dir) {
  uint ix = index % p.raysX;
  uint iy = index / p.raysX;
  vec2 cell = vec2((float(ix) + 0.5) / float(p.raysX),
                   (float(iy) + 0.5) / float(p.raysY));
  if (p.mode == 1u) {
    vec2 jitter = vec2(p6Unit(index * 2u + 11u), p6Unit(index * 2u + 12u)) - 0.5;
    cell += jitter / vec2(float(p.raysX), float(p.raysY));
  }
  origin = vec3((cell * 2.0 - 1.0) * 0.9, p.originZ);
  if (p.mode == 2u) {
    vec2 u = vec2(p6Unit(index * 2u + 21u), p6Unit(index * 2u + 22u)) - 0.5;
    dir = normalize(vec3(u * p.spread, -1.0));
  } else if (p.mode == 3u) {
    vec2 u = vec2(p6Unit(index * 2u + 31u), p6Unit(index * 2u + 32u)) - 0.5;
    dir = normalize(vec3(u * p.spread, 1.0));
  } else {
    dir = vec3(0.0, 0.0, -1.0);
  }
}

// Alpha test shared by ray-query candidate handling and the any-hit shader:
// a primitive is accepted when its hash falls below the density percent.
bool p6Accept(uint primitiveId, uint density) {
  return density >= 100u || (p6Hash(primitiveId ^ 0x9e3779b9u) % 100u) < density;
}
