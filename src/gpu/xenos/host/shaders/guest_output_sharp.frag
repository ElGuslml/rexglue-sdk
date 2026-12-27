#version 450
#extension GL_EXT_samplerless_texture_functions : require
// Enlarges the guest output with contrast adaptive sharpening, in place of the bilinear filter: AMD FidelityFX CAS's
// scaling filter (MIT license, Copyright (c) 2020 Advanced Micro Devices, Inc.), written out for one pass.
// Not part of the build: vulkan_spirv/guest_output_sharp_ps.h is made from it with
//   glslangValidator -V --target-env vulkan1.0 guest_output_sharp.frag -o sharp.spv && spirv-opt -O sharp.spv -o ...
layout(push_constant) uniform Constants {
  layout(offset = 16) ivec2 output_offset;
  layout(offset = 24) vec2 output_size_inv;
  layout(offset = 32) float sharpness;  // 0 to 1
} constants;
layout(set = 0, binding = 0) uniform texture2D source;
layout(location = 0) out vec4 color_out;

ivec2 size_minus_1;

// Squared: close enough to linear light for the filter's weights.
vec3 Load(ivec2 at) {
  vec3 color = clamp(texelFetch(source, clamp(at, ivec2(0), size_minus_1), 0).rgb, 0.0, 1.0);
  return color * color;
}

// How much the pixel may be sharpened without leaving its neighbours' range, by the green channel.
float Weight(float low, float high, float peak) {
  return sqrt(clamp(min(low, 1.0 - high) / max(high, 1.0 / 32768.0), 0.0, 1.0)) * peak;
}

void main() {
  ivec2 size = textureSize(source, 0);
  size_minus_1 = size - 1;
  vec2 at = (vec2(ivec2(gl_FragCoord.xy) - constants.output_offset) + 0.5) * constants.output_size_inv * vec2(size) - 0.5;
  ivec2 base = ivec2(floor(at));
  vec2 p = at - vec2(base);
  //     b c
  //   e f g h
  //   i j k l
  //     n o
  vec3 b = Load(base + ivec2(0, -1));
  vec3 c = Load(base + ivec2(1, -1));
  vec3 e = Load(base + ivec2(-1, 0));
  vec3 f = Load(base);
  vec3 g = Load(base + ivec2(1, 0));
  vec3 h = Load(base + ivec2(2, 0));
  vec3 i = Load(base + ivec2(-1, 1));
  vec3 j = Load(base + ivec2(0, 1));
  vec3 k = Load(base + ivec2(1, 1));
  vec3 l = Load(base + ivec2(2, 1));
  vec3 n = Load(base + ivec2(0, 2));
  vec3 o = Load(base + ivec2(1, 2));
  float low_f = min(min(min(b.g, e.g), min(f.g, g.g)), j.g);
  float high_f = max(max(max(b.g, e.g), max(f.g, g.g)), j.g);
  float low_g = min(min(min(c.g, f.g), min(g.g, h.g)), k.g);
  float high_g = max(max(max(c.g, f.g), max(g.g, h.g)), k.g);
  float low_j = min(min(min(f.g, i.g), min(j.g, k.g)), n.g);
  float high_j = max(max(max(f.g, i.g), max(j.g, k.g)), n.g);
  float low_k = min(min(min(g.g, j.g), min(k.g, l.g)), o.g);
  float high_k = max(max(max(g.g, j.g), max(k.g, l.g)), o.g);
  float peak = -1.0 / mix(8.0, 5.0, clamp(constants.sharpness, 0.0, 1.0));
  float weight_f = Weight(low_f, high_f, peak);
  float weight_g = Weight(low_g, high_g, peak);
  float weight_j = Weight(low_j, high_j, peak);
  float weight_k = Weight(low_k, high_k, peak);
  // The bilinear shares of the four nearest pixels, less for those on an edge: diagonals stay smooth.
  float s = (1.0 - p.x) * (1.0 - p.y) / (1.0 / 32.0 + (high_f - low_f));
  float t = p.x * (1.0 - p.y) / (1.0 / 32.0 + (high_g - low_g));
  float u = (1.0 - p.x) * p.y / (1.0 / 32.0 + (high_j - low_j));
  float v = p.x * p.y / (1.0 / 32.0 + (high_k - low_k));
  float share_be = weight_f * s;
  float share_ch = weight_g * t;
  float share_in = weight_j * u;
  float share_lo = weight_k * v;
  float share_f = weight_g * t + weight_j * u + s;
  float share_g = weight_f * s + weight_k * v + t;
  float share_j = weight_f * s + weight_k * v + u;
  float share_k = weight_g * t + weight_j * u + v;
  vec3 sum = (b + e) * share_be + (c + h) * share_ch + (i + n) * share_in + (l + o) * share_lo + f * share_f +
             g * share_g + j * share_j + k * share_k;
  float shares = 2.0 * (share_be + share_ch + share_in + share_lo) + share_f + share_g + share_j + share_k;
  color_out = vec4(sqrt(clamp(sum / shares, 0.0, 1.0)), 1.0);
}
