// The fitted picture on a GPU device: each of the two draws of `player/fit_gpu.h`
// draws into an offscreen target, the target is read back, and the bytes are held
// to `fitPicture`, the same arithmetic on the CPU (`player/fit.h`). A pixel that
// lies inside one texel is that texel's bytes; a pixel mixed from two or four is
// within one step a channel, which is what a device's own rounding may differ by.
//
// The source is as the player's is: a texture larger than the picture, the picture
// in its top-left part and the rest a color the picture has none of, so a texel
// read past the picture shows. A machine with no GPU device skips every case,
// visibly.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "SDL3/SDL.h"
#include "gtest/gtest.h"
#include "player/fit.h"
#include "player/fit_gpu.h"
#include "player/sdl_gpu_device.h"
#include "snaggletooth/gpu/gpu_ppu.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::player {
namespace {

constexpr PixelAspect kSquare{};
constexpr PixelAspect kNtscTv = pixelAspect(PixelShape::Television, Region::Ntsc);

// One drawing: a picture of `pictureWidth` by `pictureRows` texels fitted to an
// output of `outputWidth` by `outputHeight` pixels under a band of `top` rows.
struct Scene {
  const char* name;
  unsigned pictureWidth;
  unsigned pictureRows;
  unsigned outputWidth;
  unsigned outputHeight;
  unsigned top;
  PixelAspect aspect;
};

// A checker of one-texel lines over coarser squares, in red and green alone: its
// blue is 0 everywhere, and the color around the picture in the source is blue.
std::vector<std::uint8_t> checker(unsigned width, unsigned rows) {
  std::vector<std::uint8_t> picture(static_cast<std::size_t>(width) * rows * 4u);
  for (unsigned y = 0u; y < rows; ++y) {
    for (unsigned x = 0u; x < width; ++x) {
      std::uint8_t* const texel = &picture[(static_cast<std::size_t>(y) * width + x) * 4u];
      texel[0] = ((x ^ y) & 1u) != 0u ? std::uint8_t{255u} : std::uint8_t{0u};
      texel[1] = (((x / 8u) + (y / 8u)) & 1u) != 0u ? std::uint8_t{200u} : std::uint8_t{60u};
      texel[2] = 0u;
      texel[3] = 255u;
    }
  }
  return picture;
}

// The picture in the top-left part of a texture of the device's size, as bytes,
// with opaque blue everywhere else.
std::vector<std::uint8_t> inTexture(const std::vector<std::uint8_t>& picture, unsigned width, unsigned rows) {
  std::vector<std::uint8_t> texture(static_cast<std::size_t>(gpu::kTextureWidth) * gpu::kTextureHeight * 4u);
  for (std::size_t i = 0u; i < texture.size(); i += 4u) {
    texture[i] = 0u;
    texture[i + 1u] = 0u;
    texture[i + 2u] = 255u;
    texture[i + 3u] = 255u;
  }
  for (unsigned y = 0u; y < rows; ++y) {
    std::memcpy(&texture[static_cast<std::size_t>(y) * gpu::kTextureWidth * 4u],
                &picture[static_cast<std::size_t>(y) * width * 4u], static_cast<std::size_t>(width) * 4u);
  }
  return texture;
}

// What a drawing is against the CPU's: the pixels that lie inside one texel and
// how many of them are not the CPU's bytes, the pixels mixed from more than one
// and the most any channel of one is off, and the most blue anywhere.
struct Held {
  std::size_t whole = 0;
  std::size_t wholeWrong = 0;
  std::size_t mixed = 0;
  unsigned mixedMostOff = 0;
  unsigned mostBlue = 0;
};

// Whether each output column, or row, of `count` from `first` lies inside one
// texel: the second texel's weight is 0, as `fitPicture` works it.
std::vector<bool> wholeTexels(unsigned first, unsigned count, float origin, float texelsPerPixel,
                              float pixelsPerTexel) {
  std::vector<bool> whole(count);
  for (unsigned i = 0u; i < count; ++i) {
    const float t = (static_cast<float>(first + i) + 0.5f - origin) * texelsPerPixel;
    const float place = fittedTexel(t, pixelsPerTexel) - 0.5f;
    whole[i] = place == wholeBelow(place);
  }
  return whole;
}

Held hold(const std::vector<std::uint8_t>& drawn, const std::vector<std::uint8_t>& picture, const Scene& scene) {
  Held held;
  const std::vector<std::uint8_t> expected = fitPicture(picture, scene.pictureWidth, scene.pictureRows,
                                                        scene.outputWidth, scene.outputHeight, scene.top, scene.aspect);
  const FitRect rect =
      fitRect(scene.outputWidth, scene.outputHeight, scene.top, pictureLines(scene.pictureRows), scene.aspect);
  const FitUniform uniform = fitUniform(rect, scene.pictureWidth, scene.pictureRows);
  const std::vector<bool> columns =
      wholeTexels(rect.x, rect.width, uniform.origin[0], uniform.texelsPerPixel[0], uniform.pixelsPerTexel[0]);
  const std::vector<bool> rows =
      wholeTexels(rect.y, rect.height, uniform.origin[1], uniform.texelsPerPixel[1], uniform.pixelsPerTexel[1]);
  for (unsigned y = 0u; y < scene.outputHeight; ++y) {
    for (unsigned x = 0u; x < scene.outputWidth; ++x) {
      const std::size_t at = (static_cast<std::size_t>(y) * scene.outputWidth + x) * 4u;
      const bool inside = x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
      // Outside the rectangle every pixel is black, which is whole too.
      const bool whole = !inside || (columns[x - rect.x] && rows[y - rect.y]);
      unsigned off = 0u;
      for (unsigned channel = 0u; channel < 4u; ++channel) {
        const int difference = static_cast<int>(drawn[at + channel]) - static_cast<int>(expected[at + channel]);
        off = std::max(off, static_cast<unsigned>(std::abs(difference)));
      }
      if (whole) {
        ++held.whole;
        if (off != 0u) ++held.wholeWrong;
      } else {
        ++held.mixed;
        held.mixedMostOff = std::max(held.mixedMostOff, off);
      }
      held.mostBlue = std::max(held.mostBlue, static_cast<unsigned>(drawn[at + 2u]));
    }
  }
  return held;
}

// How many pixels of `drawn` are not texel (x / across, y / down) of `picture`.
std::size_t notTheNearestCopy(const std::vector<std::uint8_t>& drawn, const std::vector<std::uint8_t>& picture,
                              unsigned width, unsigned outputWidth, unsigned outputHeight, unsigned across,
                              unsigned down) {
  std::size_t wrong = 0u;
  for (unsigned y = 0u; y < outputHeight; ++y) {
    for (unsigned x = 0u; x < outputWidth; ++x) {
      const std::size_t to = (static_cast<std::size_t>(y) * outputWidth + x) * 4u;
      const std::size_t from = (static_cast<std::size_t>(y / down) * width + x / across) * 4u;
      if (std::memcmp(&drawn[to], &picture[from], 4u) != 0) ++wrong;
    }
  }
  return wrong;
}

// A device opened without a window, once a case, and the two draws into targets
// read back; a machine with no device skips every case.
class GpuFit : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    if (!SDL_Init(SDL_INIT_VIDEO)) GTEST_SKIP() << "SDL does not start here: " << SDL_GetError();
  }
  void SetUp() override {
    std::string error;
    if (!device_.open(error)) GTEST_SKIP() << "no GPU device here: " << error;
  }

  // The scene drawn by `FitPipeline` from a 32-bit float texture of the device's
  // size into an 8-bit target, and the target's bytes. Empty with `error_` set
  // where a step of it is refused.
  std::vector<std::uint8_t> onDevice(const Scene& scene, const std::vector<std::uint8_t>& picture) {
    SDL_GPUDevice* const device = device_.device();
    const std::vector<std::uint8_t> bytes = inTexture(picture, scene.pictureWidth, scene.pictureRows);
    std::vector<float> floats(bytes.size());
    for (std::size_t i = 0u; i < bytes.size(); ++i) floats[i] = static_cast<float>(bytes[i]) / 255.0f;

    SDL_GPUTextureCreateInfo sourceInfo{};
    sourceInfo.type = SDL_GPU_TEXTURETYPE_2D;
    sourceInfo.format = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
    sourceInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    sourceInfo.width = gpu::kTextureWidth;
    sourceInfo.height = gpu::kTextureHeight;
    sourceInfo.layer_count_or_depth = 1u;
    sourceInfo.num_levels = 1u;
    sourceInfo.sample_count = SDL_GPU_SAMPLECOUNT_1;
    SDL_GPUTexture* const source = SDL_CreateGPUTexture(device, &sourceInfo);
    SDL_GPUTextureCreateInfo targetInfo = sourceInfo;
    targetInfo.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    targetInfo.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    targetInfo.width = scene.outputWidth;
    targetInfo.height = scene.outputHeight;
    SDL_GPUTexture* const target = SDL_CreateGPUTexture(device, &targetInfo);
    const Uint32 uploadBytes = static_cast<Uint32>(floats.size() * sizeof(float));
    const Uint32 downloadBytes = scene.outputWidth * scene.outputHeight * 4u;
    SDL_GPUTransferBufferCreateInfo uploadInfo{};
    uploadInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    uploadInfo.size = uploadBytes;
    SDL_GPUTransferBuffer* const upload = SDL_CreateGPUTransferBuffer(device, &uploadInfo);
    SDL_GPUTransferBufferCreateInfo downloadInfo{};
    downloadInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    downloadInfo.size = downloadBytes;
    SDL_GPUTransferBuffer* const download = SDL_CreateGPUTransferBuffer(device, &downloadInfo);

    std::vector<std::uint8_t> drawn;
    if (source == nullptr || target == nullptr || upload == nullptr || download == nullptr) {
      error_ = SDL_GetError();
    } else {
      void* const mapped = SDL_MapGPUTransferBuffer(device, upload, false);
      std::memcpy(mapped, floats.data(), uploadBytes);
      SDL_UnmapGPUTransferBuffer(device, upload);
      SDL_GPUCommandBuffer* const command = SDL_AcquireGPUCommandBuffer(device);
      SDL_GPUCopyPass* const copyIn = SDL_BeginGPUCopyPass(command);
      SDL_GPUTextureTransferInfo from{};
      from.transfer_buffer = upload;
      from.pixels_per_row = gpu::kTextureWidth;
      from.rows_per_layer = gpu::kTextureHeight;
      SDL_GPUTextureRegion whole{};
      whole.texture = source;
      whole.w = gpu::kTextureWidth;
      whole.h = gpu::kTextureHeight;
      whole.d = 1u;
      SDL_UploadToGPUTexture(copyIn, &from, &whole, false);
      SDL_EndGPUCopyPass(copyIn);
      FitPipeline fit(device);
      const bool fitted = fit.draw(command, target, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, scene.outputWidth,
                                   scene.outputHeight, source, scene.pictureWidth, scene.pictureRows, scene.top,
                                   scene.aspect);
      if (!fitted) error_ = fit.error();
      SDL_GPUCopyPass* const copyOut = SDL_BeginGPUCopyPass(command);
      SDL_GPUTextureRegion all{};
      all.texture = target;
      all.w = scene.outputWidth;
      all.h = scene.outputHeight;
      all.d = 1u;
      SDL_GPUTextureTransferInfo into{};
      into.transfer_buffer = download;
      into.pixels_per_row = scene.outputWidth;
      into.rows_per_layer = scene.outputHeight;
      SDL_DownloadFromGPUTexture(copyOut, &all, &into);
      SDL_EndGPUCopyPass(copyOut);
      SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
      if (fence != nullptr) {
        SDL_WaitForGPUFences(device, true, &fence, 1u);
        SDL_ReleaseGPUFence(device, fence);
      }
      if (fitted) {
        const void* const read = SDL_MapGPUTransferBuffer(device, download, false);
        if (read != nullptr) {
          drawn.resize(downloadBytes);
          std::memcpy(drawn.data(), read, downloadBytes);
          SDL_UnmapGPUTransferBuffer(device, download);
        } else {
          error_ = SDL_GetError();
        }
      }
    }
    if (download != nullptr) SDL_ReleaseGPUTransferBuffer(device, download);
    if (upload != nullptr) SDL_ReleaseGPUTransferBuffer(device, upload);
    if (target != nullptr) SDL_ReleaseGPUTexture(device, target);
    if (source != nullptr) SDL_ReleaseGPUTexture(device, source);
    return drawn;
  }

  // The scene drawn by `FitState` through an offscreen `gpu` renderer over the
  // same device, from an 8-bit texture of the device's size into a render target,
  // and the target's bytes. Empty with `error_` set where a step of it is refused.
  std::vector<std::uint8_t> onRenderer(const Scene& scene, const std::vector<std::uint8_t>& picture) {
    std::vector<std::uint8_t> drawn;
    SDL_Renderer* const renderer = SDL_CreateGPURenderer(device_.device(), nullptr);
    if (renderer == nullptr) {
      error_ = SDL_GetError();
      return drawn;
    }
    {
      const std::unique_ptr<FitState> fit = FitState::make(renderer, error_);
      SDL_Texture* const source =
          SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
                            static_cast<int>(gpu::kTextureWidth), static_cast<int>(gpu::kTextureHeight));
      SDL_Texture* const target =
          SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                            static_cast<int>(scene.outputWidth), static_cast<int>(scene.outputHeight));
      if (fit && (source == nullptr || target == nullptr)) error_ = SDL_GetError();
      if (fit && source != nullptr && target != nullptr) {
        const std::vector<std::uint8_t> bytes = inTexture(picture, scene.pictureWidth, scene.pictureRows);
        SDL_UpdateTexture(source, nullptr, bytes.data(), static_cast<int>(gpu::kTextureWidth * 4u));
        SDL_SetTextureScaleMode(source, SDL_SCALEMODE_NEAREST);
        SDL_SetTextureBlendMode(source, SDL_BLENDMODE_NONE);
        SDL_SetRenderTarget(renderer, target);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, SDL_ALPHA_OPAQUE);
        SDL_RenderClear(renderer);
        fit->draw(source, scene.pictureWidth, scene.pictureRows, scene.outputWidth, scene.outputHeight, scene.top,
                  scene.aspect);
        SDL_Surface* const read = SDL_RenderReadPixels(renderer, nullptr);
        SDL_Surface* const rgba = read != nullptr ? SDL_ConvertSurface(read, SDL_PIXELFORMAT_RGBA32) : nullptr;
        if (rgba != nullptr && rgba->w == static_cast<int>(scene.outputWidth) &&
            rgba->h == static_cast<int>(scene.outputHeight)) {
          drawn.resize(static_cast<std::size_t>(scene.outputWidth) * scene.outputHeight * 4u);
          for (unsigned y = 0u; y < scene.outputHeight; ++y) {
            std::memcpy(&drawn[static_cast<std::size_t>(y) * scene.outputWidth * 4u],
                        static_cast<const std::uint8_t*>(rgba->pixels) + static_cast<std::size_t>(y) * rgba->pitch,
                        static_cast<std::size_t>(scene.outputWidth) * 4u);
          }
        } else {
          error_ = SDL_GetError();
        }
        if (rgba != nullptr) SDL_DestroySurface(rgba);
        if (read != nullptr) SDL_DestroySurface(read);
        SDL_SetRenderTarget(renderer, nullptr);
      }
      if (target != nullptr) SDL_DestroyTexture(target);
      if (source != nullptr) SDL_DestroyTexture(source);
    }
    SDL_DestroyRenderer(renderer);
    return drawn;
  }

  SdlGpuDevice device_;
  std::string error_;
};

// The sizes both draws are held at: a whole multiple, a fraction, the 8:7 shape, a
// hi-res picture at a pixel and a half a texel across, three quarters of a pixel a
// texel in a window taller than the picture, and a window larger than the picture
// with a band above it.
const Scene kScenes[] = {
    {.name = "3x", .pictureWidth = 256u, .pictureRows = 224u, .outputWidth = 768u, .outputHeight = 672u, .top = 0u,
     .aspect = kSquare},
    {.name = "2.5x", .pictureWidth = 256u, .pictureRows = 224u, .outputWidth = 640u, .outputHeight = 560u, .top = 0u,
     .aspect = kSquare},
    {.name = "8:7 at 3x", .pictureWidth = 256u, .pictureRows = 224u, .outputWidth = 878u, .outputHeight = 672u,
     .top = 0u, .aspect = kNtscTv},
    {.name = "hi-res at 1.5 a texel", .pictureWidth = 512u, .pictureRows = 224u, .outputWidth = 768u,
     .outputHeight = 672u, .top = 0u, .aspect = kSquare},
    {.name = "0.75 a texel", .pictureWidth = 256u, .pictureRows = 224u, .outputWidth = 192u, .outputHeight = 200u,
     .top = 0u, .aspect = kSquare},
    {.name = "a band", .pictureWidth = 256u, .pictureRows = 239u, .outputWidth = 900u, .outputHeight = 700u,
     .top = 36u, .aspect = kNtscTv},
};

}  // namespace

TEST_F(GpuFit, TheDeviceDrawsWhatTheMirrorComputes) {
  for (const Scene& scene : kScenes) {
    const std::vector<std::uint8_t> picture = checker(scene.pictureWidth, scene.pictureRows);
    const std::vector<std::uint8_t> drawn = onDevice(scene, picture);
    ASSERT_EQ(drawn.size(), static_cast<std::size_t>(scene.outputWidth) * scene.outputHeight * 4u)
        << scene.name << ": " << error_;
    const Held held = hold(drawn, picture, scene);
    std::printf("the device, %s: %zu pixels inside one texel, %zu not the texel's bytes; %zu mixed, the most off %u\n",
                scene.name, held.whole, held.wholeWrong, held.mixed, held.mixedMostOff);
    EXPECT_GT(held.whole, 0u) << scene.name;
    EXPECT_EQ(held.wholeWrong, 0u) << scene.name;
    EXPECT_LE(held.mixedMostOff, 1u) << scene.name;
  }
}

TEST_F(GpuFit, TheRendererDrawsWhatTheMirrorComputes) {
  for (const Scene& scene : kScenes) {
    const std::vector<std::uint8_t> picture = checker(scene.pictureWidth, scene.pictureRows);
    const std::vector<std::uint8_t> drawn = onRenderer(scene, picture);
    ASSERT_EQ(drawn.size(), static_cast<std::size_t>(scene.outputWidth) * scene.outputHeight * 4u)
        << scene.name << ": " << error_;
    const Held held = hold(drawn, picture, scene);
    std::printf("the renderer, %s: %zu pixels inside one texel, %zu not the texel's bytes; %zu mixed, the most off %u\n",
                scene.name, held.whole, held.wholeWrong, held.mixed, held.mixedMostOff);
    EXPECT_GT(held.whole, 0u) << scene.name;
    EXPECT_EQ(held.wholeWrong, 0u) << scene.name;
    EXPECT_LE(held.mixedMostOff, 1u) << scene.name;
  }
}

TEST_F(GpuFit, AWholeMultipleIsTheNearestCopyOnTheDevice) {
  // The picture against the read-back directly, with no CPU drawing between.
  const std::vector<std::uint8_t> picture = checker(256u, 224u);
  for (unsigned scale = 1u; scale <= 4u; ++scale) {
    const Scene scene{.name = "a whole multiple", .pictureWidth = 256u, .pictureRows = 224u,
                      .outputWidth = 256u * scale, .outputHeight = 224u * scale, .top = 0u, .aspect = kSquare};
    const std::vector<std::uint8_t> device = onDevice(scene, picture);
    ASSERT_EQ(device.size(), static_cast<std::size_t>(scene.outputWidth) * scene.outputHeight * 4u)
        << scale << "x: " << error_;
    EXPECT_EQ(notTheNearestCopy(device, picture, 256u, scene.outputWidth, scene.outputHeight, scale, scale), 0u)
        << scale << "x on the device";
    const std::vector<std::uint8_t> renderer = onRenderer(scene, picture);
    ASSERT_EQ(renderer.size(), device.size()) << scale << "x: " << error_;
    EXPECT_EQ(notTheNearestCopy(renderer, picture, 256u, scene.outputWidth, scene.outputHeight, scale, scale), 0u)
        << scale << "x through the renderer";
  }
  // A hi-res interlaced frame at 4x has two pixels a texel each way.
  const std::vector<std::uint8_t> tall = checker(512u, 448u);
  const Scene fine{.name = "hi-res interlaced", .pictureWidth = 512u, .pictureRows = 448u, .outputWidth = 1024u,
                   .outputHeight = 896u, .top = 0u, .aspect = kSquare};
  const std::vector<std::uint8_t> fineOnDevice = onDevice(fine, tall);
  ASSERT_EQ(fineOnDevice.size(), static_cast<std::size_t>(1024u) * 896u * 4u) << error_;
  EXPECT_EQ(notTheNearestCopy(fineOnDevice, tall, 512u, 1024u, 896u, 2u, 2u), 0u);
  const std::vector<std::uint8_t> fineOnRenderer = onRenderer(fine, tall);
  ASSERT_EQ(fineOnRenderer.size(), fineOnDevice.size()) << error_;
  EXPECT_EQ(notTheNearestCopy(fineOnRenderer, tall, 512u, 1024u, 896u, 2u, 2u), 0u);
}

TEST_F(GpuFit, NothingPastThePictureIsDrawn) {
  // The picture has no blue and the texture around it is blue: any blue in a
  // drawing is a texel read past the picture's edge.
  for (const Scene& scene : kScenes) {
    const std::vector<std::uint8_t> picture = checker(scene.pictureWidth, scene.pictureRows);
    const std::vector<std::uint8_t> device = onDevice(scene, picture);
    ASSERT_EQ(device.size(), static_cast<std::size_t>(scene.outputWidth) * scene.outputHeight * 4u)
        << scene.name << ": " << error_;
    EXPECT_EQ(hold(device, picture, scene).mostBlue, 0u) << scene.name << " on the device";
    const std::vector<std::uint8_t> renderer = onRenderer(scene, picture);
    ASSERT_EQ(renderer.size(), device.size()) << scene.name << ": " << error_;
    EXPECT_EQ(hold(renderer, picture, scene).mostBlue, 0u) << scene.name << " through the renderer";
  }
  // The source as it is where it is read: blue past the picture, so the check above
  // has something to find.
  const std::vector<std::uint8_t> texture = inTexture(checker(256u, 224u), 256u, 224u);
  EXPECT_EQ(texture[(static_cast<std::size_t>(0u) * gpu::kTextureWidth + 256u) * 4u + 2u], 255u);
  EXPECT_EQ(texture[(static_cast<std::size_t>(224u) * gpu::kTextureWidth + 0u) * 4u + 2u], 255u);
  EXPECT_EQ(texture[(static_cast<std::size_t>(223u) * gpu::kTextureWidth + 255u) * 4u + 2u], 0u);
}

}  // namespace snaggletooth::player
