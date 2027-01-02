#if !defined(__SWITCH__)  // (the Switch has its own: switch/deko/wgpu_encode.cpp)
#include "crt_filter.hpp"

#include "../internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace aurora {
extern std::mutex g_queueSubmitMutex;
}

namespace aurora::webgpu {
namespace {
Module Log("aurora::crt");

struct alignas(16) Params {
  float dst[4];    // the picture in the presented image: left, top, width, height
  float crt[4];    // scanline period in pixels, depth, grille, brightness
  float vig[4];    // corner level, exponent, radius
  float grade[4];  // saturation, contrast
};
static_assert(sizeof(Params) == 64);

// JSRF NX's values, by step 0..4 (see the Switch pass for where they come from).
constexpr float kCrt[5][3] = {
    {0.00f, 0.00f, 1.00f}, {0.15f, 0.01f, 1.08f}, {0.28f, 0.02f, 1.17f}, {0.40f, 0.03f, 1.25f}, {0.55f, 0.04f, 1.25f},
};
constexpr float kGrade[5][2] = {{1.00f, 1.00f}, {1.05f, 1.02f}, {1.10f, 1.04f}, {1.18f, 1.07f}, {1.28f, 1.10f}};
constexpr float kVignette[5] = {1.00f, 0.82f, 0.64f, 0.42f, 0.18f};

constexpr char kShader[] = R"""(
struct Post {
    dst: vec4<f32>,
    crt: vec4<f32>,
    vig: vec4<f32>,
    grade: vec4<f32>,
};
@group(0) @binding(0) var picture_sampler: sampler;
@group(0) @binding(1) var picture: texture_2d<f32>;
@group(1) @binding(0) var<uniform> post: Post;

struct VertexOutput {
    @builtin(position) pos: vec4<f32>,
    @location(0) uv: vec2<f32>,
};

@vertex
fn vs_main(@builtin(vertex_index) i: u32) -> VertexOutput {
    var out: VertexOutput;
    let x = f32((i << 1u) & 2u);
    let y = f32(i & 2u);
    out.pos = vec4<f32>(x * 2.0 - 1.0, 1.0 - y * 2.0, 0.0, 1.0);
    out.uv = vec2<f32>(x, y);
    return out;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    var c = textureSample(picture, picture_sampler, in.uv).rgb;
    let lp = in.pos.xy - post.dst.xy;
    let scan = 1.0 - post.crt.y * step(1.0 - 1.0 / post.crt.x, fract(lp.y / post.crt.x));
    var grille = vec3<f32>(1.0 - post.crt.z);
    let column = lp.x - 3.0 * floor(lp.x / 3.0);
    if (column < 1.0) {
        grille.r = 1.0 + 2.0 * post.crt.z;
    } else if (column < 2.0) {
        grille.g = 1.0 + 2.0 * post.crt.z;
    } else {
        grille.b = 1.0 + 2.0 * post.crt.z;
    }
    c = c * (scan * grille * post.crt.w);
    let lum = dot(c, vec3<f32>(0.299, 0.587, 0.114));
    c = mix(vec3<f32>(lum), c, post.grade.x);
    c = (c - 0.5) * post.grade.y + 0.5;
    let q = (lp - 0.5 * post.dst.zw) / (post.dst.zw * post.vig.z);
    let r = clamp(length(q), 0.0, 1.0);
    c = c * (1.0 - (1.0 - post.vig.x) * pow(r, post.vig.y));
    return vec4<f32>(c, 1.0);
}
)""";

wgpu::RenderPipeline s_pipeline;
wgpu::Buffer s_uniforms;
wgpu::BindGroup s_bindGroup;
Params s_written{};

void create() {
  wgpu::ShaderSourceWGSL source{};
  source.code = kShader;
  const wgpu::ShaderModuleDescriptor moduleDescriptor{.nextInChain = &source, .label = "CRT Module"};
  const auto module = g_device.CreateShaderModule(&moduleDescriptor);

  const wgpu::BindGroupLayoutEntry entry{
      .binding = 0,
      .visibility = wgpu::ShaderStage::Fragment,
      .buffer = wgpu::BufferBindingLayout{.type = wgpu::BufferBindingType::Uniform, .minBindingSize = sizeof(Params)},
  };
  const wgpu::BindGroupLayoutDescriptor groupLayoutDescriptor{.entryCount = 1, .entries = &entry};
  const auto groupLayout = g_device.CreateBindGroupLayout(&groupLayoutDescriptor);
  const std::array layouts{g_CopyBindGroupLayout, groupLayout};
  const wgpu::PipelineLayoutDescriptor layoutDescriptor{
      .bindGroupLayoutCount = layouts.size(),
      .bindGroupLayouts = layouts.data(),
  };
  const wgpu::ColorTargetState target{
      .format = g_graphicsConfig.surfaceConfiguration.format,
      .writeMask = wgpu::ColorWriteMask::All,
  };
  const wgpu::FragmentState fragment{.module = module, .entryPoint = "fs_main", .targetCount = 1, .targets = &target};
  const wgpu::RenderPipelineDescriptor pipelineDescriptor{
      .label = "CRT pipeline",
      .layout = g_device.CreatePipelineLayout(&layoutDescriptor),
      .vertex = wgpu::VertexState{.module = module, .entryPoint = "vs_main"},
      .primitive = wgpu::PrimitiveState{.topology = wgpu::PrimitiveTopology::TriangleList},
      .multisample = wgpu::MultisampleState{.count = 1, .mask = UINT32_MAX},
      .fragment = &fragment,
  };
  s_pipeline = g_device.CreateRenderPipeline(&pipelineDescriptor);

  const wgpu::BufferDescriptor bufferDescriptor{
      .label = "CRT uniforms",
      .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
      .size = sizeof(Params),
  };
  s_uniforms = g_device.CreateBuffer(&bufferDescriptor);
  const wgpu::BindGroupEntry groupEntry{.binding = 0, .buffer = s_uniforms, .size = sizeof(Params)};
  const wgpu::BindGroupDescriptor groupDescriptor{.layout = groupLayout, .entryCount = 1, .entries = &groupEntry};
  s_bindGroup = g_device.CreateBindGroup(&groupDescriptor);
  Log.info("CRT filter ready");
}
} // namespace

bool prepare_crt_filter(int crt, int vignette, const Viewport& viewport, uint32_t surfaceHeight) {
  if ((crt <= 0 && vignette <= 0) || viewport.width < 1.f || viewport.height < 1.f) {
    return false;
  }
  if (!s_pipeline) {
    create();
  }
  crt = std::clamp(crt, 0, 4);
  vignette = std::clamp(vignette, 0, 4);
  // The raster belongs to the screen: two pixels a line at 720 lines, three at 1080, four at 1440.
  // Rounded to whole pixels, or the lines would beat on a screen of a height between those.
  const float period = std::max(2.f, std::round(2.f * static_cast<float>(surfaceHeight) / 720.f));
  const Params params{
      .dst = {viewport.left, viewport.top, viewport.width, viewport.height},
      .crt = {period, kCrt[crt][0], kCrt[crt][1], kCrt[crt][2]},
      .vig = {kVignette[vignette], 2.6f, 0.90f, 0.f},
      .grade = {kGrade[crt][0], kGrade[crt][1], 0.f, 0.f},
  };
  if (std::memcmp(&params, &s_written, sizeof(params)) != 0) {
    std::lock_guard submitLock(g_queueSubmitMutex);
    g_queue.WriteBuffer(s_uniforms, 0, &params, sizeof(params));
    s_written = params;
  }
  return true;
}

void bind_crt_filter(const wgpu::RenderPassEncoder& pass) {
  pass.SetPipeline(s_pipeline);
  pass.SetBindGroup(1, s_bindGroup, 0, nullptr);
}

void shutdown_crt_filter() noexcept {
  s_pipeline = {};
  s_uniforms = {};
  s_bindGroup = {};
  s_written = {};
}

} // namespace aurora::webgpu
#endif
