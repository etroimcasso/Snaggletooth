// FitPipeline and FitState: the fitted picture drawn through a GPU device.

#include "player/fit_gpu.h"

#include <optional>
#include <utility>

#include "snaggletooth/gpu/shader_format.h"
#include "snaggletooth/gpu/shaders/blit.vert.h"
#include "snaggletooth/gpu/shaders/blit_fractional.frag.h"
#include "snaggletooth/gpu/shaders/blit_fractional_renderer.frag.h"

namespace snaggletooth::player {

namespace {

[[nodiscard]] gpu::ShaderFormat formatsOf(SDL_GPUDevice* device) noexcept {
  const SDL_GPUShaderFormat sdl = SDL_GetGPUShaderFormats(device);
  gpu::ShaderFormat out = gpu::ShaderFormat::None;
  if ((sdl & SDL_GPU_SHADERFORMAT_SPIRV) != 0u) out = out | gpu::ShaderFormat::Spirv;
  if ((sdl & SDL_GPU_SHADERFORMAT_DXIL) != 0u) out = out | gpu::ShaderFormat::Dxil;
  if ((sdl & SDL_GPU_SHADERFORMAT_METALLIB) != 0u) out = out | gpu::ShaderFormat::Metallib;
  return out;
}

[[nodiscard]] SDL_GPUShaderFormat toSdl(gpu::ShaderFormat format) noexcept {
  switch (format) {
    case gpu::ShaderFormat::Spirv: return SDL_GPU_SHADERFORMAT_SPIRV;
    case gpu::ShaderFormat::Dxil: return SDL_GPU_SHADERFORMAT_DXIL;
    case gpu::ShaderFormat::Metallib: return SDL_GPU_SHADERFORMAT_METALLIB;
    default: return SDL_GPU_SHADERFORMAT_INVALID;
  }
}

// One stage's shader made on `device` from the bytes of whichever format the
// device takes; null with `error` set where the build holds none it takes or the
// device refuses them. A fragment stage declares one sampler and one uniform
// buffer, and a vertex stage neither.
[[nodiscard]] SDL_GPUShader* makeShader(SDL_GPUDevice* device, const gpu::ShaderVariants& variants,
                                        SDL_GPUShaderStage stage, std::string& error) {
  const std::optional<std::pair<gpu::ShaderBytecode, gpu::ShaderFormat>> picked =
      gpu::selectShader(formatsOf(device), variants);
  if (!picked) {
    error = "the build holds the fitted picture's shader in no format the GPU device takes";
    return nullptr;
  }
  const bool fragment = stage == SDL_GPU_SHADERSTAGE_FRAGMENT;
  SDL_GPUShaderCreateInfo info{};
  info.code_size = picked->first.size;
  info.code = picked->first.data;
  info.entrypoint = picked->first.entrypoint;
  info.format = toSdl(picked->second);
  info.stage = stage;
  info.num_samplers = fragment ? 1u : 0u;
  info.num_uniform_buffers = fragment ? 1u : 0u;
  SDL_GPUShader* const shader = SDL_CreateGPUShader(device, &info);
  if (shader == nullptr) error = SDL_GetError();
  return shader;
}

}  // namespace

FitPipeline::~FitPipeline() {
  for (const Made& made : pipelines_) SDL_ReleaseGPUGraphicsPipeline(device_, made.pipeline);
  if (sampler_ != nullptr) SDL_ReleaseGPUSampler(device_, sampler_);
  if (fragment_ != nullptr) SDL_ReleaseGPUShader(device_, fragment_);
  if (vertex_ != nullptr) SDL_ReleaseGPUShader(device_, vertex_);
}

SDL_GPUGraphicsPipeline* FitPipeline::pipelineFor(SDL_GPUTextureFormat format) {
  for (const Made& made : pipelines_) {
    if (made.format == format) return made.pipeline;
  }
  if (vertex_ == nullptr) vertex_ = makeShader(device_, shaders::blit_vert, SDL_GPU_SHADERSTAGE_VERTEX, error_);
  if (vertex_ == nullptr) return nullptr;
  if (fragment_ == nullptr) {
    fragment_ = makeShader(device_, shaders::blit_fractional_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, error_);
  }
  if (fragment_ == nullptr) return nullptr;
  if (sampler_ == nullptr) {
    // The fragment stage reads texels by index; the sampler is the one its binding
    // is declared with.
    SDL_GPUSamplerCreateInfo nearest{};
    nearest.min_filter = SDL_GPU_FILTER_NEAREST;
    nearest.mag_filter = SDL_GPU_FILTER_NEAREST;
    nearest.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    nearest.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    nearest.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    nearest.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_ = SDL_CreateGPUSampler(device_, &nearest);
    if (sampler_ == nullptr) {
      error_ = SDL_GetError();
      return nullptr;
    }
  }
  // One triangle from the vertex index, no vertex buffer, no blending: the pass
  // writes each pixel of the rectangle once.
  SDL_GPUColorTargetDescription target{};
  target.format = format;
  SDL_GPUGraphicsPipelineCreateInfo info{};
  info.vertex_shader = vertex_;
  info.fragment_shader = fragment_;
  info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
  info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
  info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
  info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
  info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
  info.target_info.color_target_descriptions = &target;
  info.target_info.num_color_targets = 1u;
  SDL_GPUGraphicsPipeline* const pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
  if (pipeline == nullptr) {
    error_ = SDL_GetError();
    return nullptr;
  }
  pipelines_.push_back(Made{.format = format, .pipeline = pipeline});
  return pipeline;
}

bool FitPipeline::draw(SDL_GPUCommandBuffer* command, SDL_GPUTexture* target, SDL_GPUTextureFormat targetFormat,
                       unsigned targetWidth, unsigned targetHeight, SDL_GPUTexture* source, unsigned pictureWidth,
                       unsigned pictureRows, unsigned top, PixelAspect aspect) {
  SDL_GPUGraphicsPipeline* const pipeline = pipelineFor(targetFormat);
  if (pipeline == nullptr) return false;
  const FitRect rect = pictureWidth == 0u || pictureRows == 0u
                           ? FitRect{}
                           : fitRect(targetWidth, targetHeight, top, pictureLines(pictureRows), aspect);
  SDL_GPUColorTargetInfo color{};
  color.texture = target;
  color.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
  color.load_op = SDL_GPU_LOADOP_CLEAR;
  color.store_op = SDL_GPU_STOREOP_STORE;
  SDL_GPURenderPass* const pass = SDL_BeginGPURenderPass(command, &color, 1u, nullptr);
  if (rect.width != 0u && rect.height != 0u) {
    SDL_GPUViewport viewport{};
    viewport.x = static_cast<float>(rect.x);
    viewport.y = static_cast<float>(rect.y);
    viewport.w = static_cast<float>(rect.width);
    viewport.h = static_cast<float>(rect.height);
    viewport.min_depth = 0.0f;
    viewport.max_depth = 1.0f;
    SDL_SetGPUViewport(pass, &viewport);
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
    SDL_GPUTextureSamplerBinding binding{};
    binding.texture = source;
    binding.sampler = sampler_;
    SDL_BindGPUFragmentSamplers(pass, 0u, &binding, 1u);
    const FitUniform uniform = fitUniform(rect, pictureWidth, pictureRows);
    SDL_PushGPUFragmentUniformData(command, 0u, &uniform, static_cast<Uint32>(sizeof uniform));
    SDL_DrawGPUPrimitives(pass, 3u, 1u, 0u, 0u);
  }
  SDL_EndGPURenderPass(pass);
  return true;
}

std::unique_ptr<FitState> FitState::make(SDL_Renderer* renderer, std::string& error) {
  SDL_GPUDevice* const device = SDL_GetGPURendererDevice(renderer);
  if (device == nullptr) {
    error = "the renderer draws through no GPU device";
    return nullptr;
  }
  SDL_GPUShader* const fragment =
      makeShader(device, shaders::blit_fractional_renderer_frag, SDL_GPU_SHADERSTAGE_FRAGMENT, error);
  if (fragment == nullptr) return nullptr;
  SDL_GPURenderStateCreateInfo info{};
  info.fragment_shader = fragment;
  SDL_GPURenderState* const state = SDL_CreateGPURenderState(renderer, &info);
  if (state == nullptr) {
    error = SDL_GetError();
    SDL_ReleaseGPUShader(device, fragment);
    return nullptr;
  }
  return std::unique_ptr<FitState>(new FitState(renderer, device, fragment, state));
}

FitState::~FitState() {
  SDL_SetGPURenderState(renderer_, nullptr);
  SDL_DestroyGPURenderState(state_);
  SDL_ReleaseGPUShader(device_, fragment_);
}

void FitState::draw(SDL_Texture* texture, unsigned pictureWidth, unsigned pictureRows, unsigned outputWidth,
                    unsigned outputHeight, unsigned top, PixelAspect aspect) {
  if (pictureWidth == 0u || pictureRows == 0u) return;
  const FitRect rect = fitRect(outputWidth, outputHeight, top, pictureLines(pictureRows), aspect);
  if (rect.width == 0u || rect.height == 0u) return;
  const FitUniform uniform = fitUniform(rect, pictureWidth, pictureRows);
  SDL_SetGPURenderStateFragmentUniforms(state_, 0u, &uniform, static_cast<Uint32>(sizeof uniform));
  SDL_SetGPURenderState(renderer_, state_);
  const SDL_FRect from{0.0f, 0.0f, static_cast<float>(pictureWidth), static_cast<float>(pictureRows)};
  const SDL_FRect to{static_cast<float>(rect.x), static_cast<float>(rect.y), static_cast<float>(rect.width),
                     static_cast<float>(rect.height)};
  SDL_RenderTexture(renderer_, texture, &from, &to);
  SDL_SetGPURenderState(renderer_, nullptr);
}

}  // namespace snaggletooth::player
