// metaltri's shaders: a triangle whose corners and colour come from the shader itself or from
// buffers, and a compute kernel from one buffer into another.
#include <metal_stdlib>
using namespace metal;

struct Vertex {
  float4 position [[position]];
};

struct Uniforms {
  float4 colour;
};

// The lower left half of clip space.
constant float2 kCorners[3] = {float2(-1, -1), float2(1, -1), float2(-1, 1)};

vertex Vertex tri_vertex_own(uint id [[vertex_id]]) {
  Vertex out;
  out.position = float4(kCorners[id], 0.0, 1.0);
  return out;
}

vertex Vertex tri_vertex_buffer(uint id [[vertex_id]], const device float2* positions [[buffer(0)]]) {
  Vertex out;
  out.position = float4(positions[id], 0.0, 1.0);
  return out;
}

fragment float4 tri_fragment_own(Vertex in [[stage_in]]) {
  return float4(1.0, 0.5, 0.25, 1.0);
}

fragment float4 tri_fragment_buffer(Vertex in [[stage_in]], constant Uniforms& uniforms [[buffer(0)]]) {
  return uniforms.colour;
}

kernel void triple_plus_one(const device uint* in [[buffer(0)]], device uint* out [[buffer(1)]],
                            uint id [[thread_position_in_grid]]) {
  out[id] = in[id] * 3 + 1;
}
