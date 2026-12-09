#pragma once

// The fitted picture drawn on a GPU: the fit rectangle of `fit.h` filled through
// the area-weighted fragment stage (`shaders/blit_fractional.hlsl`), with opaque
// black around it. There are two draws, one for each way the player presents.
//
// `FitPipeline` draws over SDL's GPU API, into any color target of a device: the
// GPU PPU's present hands it the swapchain's texture and the picture's texture
// (`SdlGpuDevice::setPicture`).
//
//   player::FitPipeline fit(device);
//   if (!fit.draw(command, swapchain, format, width, height, picture, 256u, 224u, 0u, aspect)) {
//     std::cerr << fit.error() << "\n";
//   }
//
// `FitState` draws through SDL's `gpu` renderer, the renderer made by
// `SDL_CreateGPURenderer`, as one textured draw under a render state. The caller
// clears the renderer first and presents after:
//
//   std::string error;
//   const std::unique_ptr<player::FitState> fit = player::FitState::make(renderer, error);
//   SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
//   SDL_RenderClear(renderer);
//   fit->draw(texture, 256u, 224u, outputWidth, outputHeight, 0u, aspect);
//   SDL_RenderPresent(renderer);
//
// Both read the picture as the top-left `pictureWidth` by `pictureRows` texels of
// the texture they are handed, and neither reads a texel past it. Each is made and
// called on the thread that draws through the device or the renderer, and is
// destroyed before it.

#include <memory>
#include <string>
#include <vector>

#include "SDL3/SDL_gpu.h"
#include "SDL3/SDL_render.h"
#include "player/fit.h"

namespace snaggletooth::player {

class FitPipeline {
 public:
  // Over `device`, which outlives this. Nothing is made until the first draw.
  explicit FitPipeline(SDL_GPUDevice* device) : device_(device) {}
  // The shaders, the sampler and every pipeline made are released.
  ~FitPipeline();
  FitPipeline(const FitPipeline&) = delete;
  FitPipeline& operator=(const FitPipeline&) = delete;

  // One render pass on `target`, a color target of `targetFormat` and
  // `targetWidth` by `targetHeight` pixels, recorded on `command`: the target
  // cleared to opaque black, and the top-left `pictureWidth` by `pictureRows`
  // texels of `source` drawn in the fit rectangle under a band of `top` rows at
  // `aspect`. Where the rectangle is empty the pass clears and draws nothing. The
  // two shaders and the sampler are made at the first draw and a pipeline at the
  // first draw into each target format, and all are kept. False, with nothing
  // recorded and SDL's reason in `error`, where one of them is not made.
  [[nodiscard]] bool draw(SDL_GPUCommandBuffer* command, SDL_GPUTexture* target, SDL_GPUTextureFormat targetFormat,
                          unsigned targetWidth, unsigned targetHeight, SDL_GPUTexture* source, unsigned pictureWidth,
                          unsigned pictureRows, unsigned top, PixelAspect aspect);
  // Why the last draw answered false; empty where none has.
  [[nodiscard]] const std::string& error() const noexcept { return error_; }

 private:
  struct Made {
    SDL_GPUTextureFormat format;
    SDL_GPUGraphicsPipeline* pipeline;
  };

  // The pipeline that draws into a target of `format`, made where there is none
  // yet; null with `error_` set where a shader, the sampler or the pipeline is
  // refused.
  [[nodiscard]] SDL_GPUGraphicsPipeline* pipelineFor(SDL_GPUTextureFormat format);

  SDL_GPUDevice* device_;
  SDL_GPUShader* vertex_ = nullptr;
  SDL_GPUShader* fragment_ = nullptr;
  SDL_GPUSampler* sampler_ = nullptr;
  std::vector<Made> pipelines_;  // one a target format drawn into
  std::string error_;
};

class FitState {
 public:
  // The render state over `renderer`, which outlives it. Nothing, with `error`
  // set, where `renderer` is not SDL's `gpu` renderer (`SDL_GetGPURendererDevice`
  // answers null), the build holds no shader in a format its device takes, or the
  // fragment shader or the state is refused.
  [[nodiscard]] static std::unique_ptr<FitState> make(SDL_Renderer* renderer, std::string& error);
  // The state is destroyed and the fragment shader released.
  ~FitState();
  FitState(const FitState&) = delete;
  FitState& operator=(const FitState&) = delete;

  // The top-left `pictureWidth` by `pictureRows` texels of `texture` drawn in the
  // fit rectangle of an output of `outputWidth` by `outputHeight` pixels, the
  // renderer's current target, under a band of `top` rows at `aspect`: the state
  // set for that one draw and cleared after it, so what the caller draws next is
  // the renderer's own. Nothing is drawn where the rectangle is empty. The caller
  // clears the output to black before and presents after.
  void draw(SDL_Texture* texture, unsigned pictureWidth, unsigned pictureRows, unsigned outputWidth,
            unsigned outputHeight, unsigned top, PixelAspect aspect);

 private:
  FitState(SDL_Renderer* renderer, SDL_GPUDevice* device, SDL_GPUShader* fragment, SDL_GPURenderState* state)
      : renderer_(renderer), device_(device), fragment_(fragment), state_(state) {}

  SDL_Renderer* renderer_;
  SDL_GPUDevice* device_;
  SDL_GPUShader* fragment_;
  SDL_GPURenderState* state_;
};

}  // namespace snaggletooth::player
