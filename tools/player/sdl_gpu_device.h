#pragma once

// The GPU PPU's device over SDL's GPU API: what the player hands SnesConfig::gpuPpu.
// It opens a device in whichever of SDL's backends the platform has, makes the
// three passes' compute pipelines from the shader bytes the machine selects, maps
// its upload buffer for the machine to pack a frame into, and on draw() records the
// frame's upload and the three passes over its scratch buffer into its texture,
// under the field placement it was given, on one command buffer, and submits it.
// The texture persists between frames. A window claimed for the device is where
// present() blits the texture; readBack() copies the texture's rows out as RGBA
// bytes, each channel rounded from the texture's float, for a recording or a
// comparison with the machine's own frame. setOverlay() gives present() a drawing
// to make over the picture, the player's panel, and setPicture() a step that draws
// the picture in place of the blit, a host's fitted picture. It is also the run's
// DevicePicture (`device_picture.h`): lastRows(), readBack(), redraw() and
// lastDrawNanos().
//
// Two threads may share a device: the one the machine is stepped on, and the
// one that made the window. The machine's calls (formats(), makePipeline(),
// frameBytes(), draw()) arrive on the thread that builds it and then on the
// thread that steps it; the DevicePicture calls, waitForDrawn() and lastFrame()
// are made on the thread that steps it. open(), claim(), setWaitForRefresh(),
// releaseWindow(), present(), setOverlay(), setPicture(), device() and
// swapchainFormat() are made on the thread that made the window. The names and
// the counts are read while no frame is being drawn. Where the machine is stepped
// on the window's thread, every call is that thread's.
// A lock makes draw(), redraw(), readBack() and waitForDrawn() each whole
// against a present. present() waits for the swapchain's texture before it
// takes the lock, so a draw never waits for the display, and holds it from
// reading the picture's shape through its submit, so it blits a whole frame.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "SDL3/SDL_gpu.h"
#include "SDL3/SDL_video.h"
#include "player/device_picture.h"
#include "snaggletooth/gpu/gpu_ppu.h"

namespace snaggletooth::player {

// What a present hands a picture step (`SdlGpuDevice::setPicture`): the present's
// command buffer, the window's swapchain texture with its format and size in
// pixels, the device's texture, whose top-left `width` by `rows` texels are the
// last frame drawn, and the rows at the top of the swapchain left to the overlay.
struct PresentPicture {
  SDL_GPUCommandBuffer* command;
  SDL_GPUTexture* swapchain;
  SDL_GPUTextureFormat format;
  unsigned swapchainWidth;
  unsigned swapchainHeight;
  SDL_GPUTexture* texture;
  unsigned width;
  unsigned rows;
  unsigned top;
};

class SdlGpuDevice final : public gpu::Device, public DevicePicture {
 public:
  SdlGpuDevice() = default;
  ~SdlGpuDevice() override;
  SdlGpuDevice(const SdlGpuDevice&) = delete;
  SdlGpuDevice& operator=(const SdlGpuDevice&) = delete;

  // Opens the device and makes the texture: false with SDL's reason when no device
  // opens. Nothing is claimed yet; a run with no window never calls claim().
  [[nodiscard]] bool open(std::string& error);
  // Claims a window for the present, with the swapchain waiting for a refresh where
  // `waitForRefresh`, and otherwise handed back at once where the window allows it,
  // or through a mailbox, or at the refresh after all. presentMode() names which.
  [[nodiscard]] bool claim(SDL_Window* window, bool waitForRefresh, std::string& error);
  // The claimed window's present chosen again as claim() chooses it, once the
  // device has finished what was submitted: false, with SDL's reason in
  // SDL_GetError(), where the swapchain refuses it or no window is claimed.
  bool setWaitForRefresh(bool waitForRefresh);
  // The claimed window given back, before whoever owns it destroys it.
  void releaseWindow();

  // gpu::Device, as the machine calls it.
  [[nodiscard]] gpu::ShaderFormat formats() const override;
  bool makePipeline(gpu::Pass pass, const gpu::ShaderBytecode& code, gpu::ShaderFormat format,
                    std::string& error) override;
  [[nodiscard]] std::span<std::uint8_t> frameBytes(std::size_t bytes) override;
  void draw(const gpu::Frame& frame) override;

  // Where an interlaced run's fields land in the texture (gpu::rowMapFor); Weave
  // unless set. A change of the picture's shape — width, rows, interlaced or not —
  // clears the texture before the next frame is drawn.
  void setPlacement(gpu::FieldPlacement placement) noexcept { placement_ = placement; }
  // The frame last uploaded dispatched again under another row map, which a
  // verifying run does to present the woven picture after reading the plain one.
  void redraw(gpu::RowMap rows) override;
  // The frame last drawn and the rows it was placed under.
  [[nodiscard]] const gpu::Frame& lastFrame() const noexcept { return frame_; }
  [[nodiscard]] gpu::RowMap lastRows() const noexcept override { return rows_; }

  // The texture's top-left `width` by `rows` texels blitted to the whole of the
  // claimed window, nearest-neighbor, then the overlay over it where one is set. A
  // window with no swapchain texture to give, minimized say, is a present skipped
  // and answered true. `top` leaves that many of the swapchain's rows at the top
  // cleared to black for the overlay, and the picture is blitted under them. A
  // `width` or `rows` of 0 presents no picture: the window cleared to black, the
  // overlay over it. Once a frame has been drawn, any other `width` and `rows`
  // name the picture and the part blitted is the last frame drawn's own shape,
  // which is theirs unless a frame of another shape was drawn since the caller
  // read it. With a picture step set (setPicture()) the step draws the picture in
  // place of the blit.
  [[nodiscard]] bool present(unsigned width, unsigned rows, unsigned top = 0u);
  // A drawing over the picture at each present: `prepare` is called with the
  // present's command buffer after the blit, outside any pass, and `draw` inside
  // one render pass on the window's swapchain texture that keeps what the blit put
  // there. Either may be empty; with both empty a present records the blit alone.
  //
  //   gpu.setOverlay([&](SDL_GPUCommandBuffer* command) { panel.prepare(command); },
  //                  [&](SDL_GPUCommandBuffer* command, SDL_GPURenderPass* pass) { panel.draw(command, pass); });
  //   static_cast<void>(gpu.present(width, rows));  // the picture, the panel over it
  //   gpu.setOverlay({}, {});                        // before the panel is gone
  void setOverlay(std::function<void(SDL_GPUCommandBuffer*)> prepare,
                  std::function<void(SDL_GPUCommandBuffer*, SDL_GPURenderPass*)> draw);
  // A step that draws the picture at each present, in place of the blit: `draw` is
  // called with the present's command buffer, outside any pass, under the lock a
  // frame's draw takes, and writes the whole swapchain texture, the band's rows
  // among them; the overlay's pass then keeps what it wrote. Where it answers false
  // the present blits as it does with no step. A present with no picture, a `width`
  // or `rows` of 0, never calls it. Set and cleared on the thread that made the
  // window, and cleared before what it draws with is gone:
  //
  //   player::FitPipeline fit(gpu.device());
  //   gpu.setPicture([&](const player::PresentPicture& p) {
  //     return fit.draw(p.command, p.swapchain, p.format, p.swapchainWidth, p.swapchainHeight, p.texture, p.width,
  //                     p.rows, p.top, aspect);
  //   });
  //   static_cast<void>(gpu.present(width, rows));  // the picture fitted to the window
  //   gpu.setPicture({});                           // before `fit` is destroyed
  void setPicture(std::function<bool(const PresentPicture&)> draw);
  // The device, for a library that draws through it; null before open().
  [[nodiscard]] SDL_GPUDevice* device() const noexcept { return device_; }
  // The claimed window's swapchain texture format, which a pipeline drawing into
  // the overlay's pass is made for; `SDL_GPU_TEXTUREFORMAT_INVALID` with no window
  // claimed.
  [[nodiscard]] SDL_GPUTextureFormat swapchainFormat() const noexcept;
  // The texture's top-left `width` by `rows` texels as RGBA bytes, row by row,
  // waited for.
  [[nodiscard]] bool readBack(unsigned width, unsigned rows, std::vector<std::uint8_t>& rgba) override;
  // Waits for the device to finish everything submitted so far and answers the
  // nanoseconds from the last draw()'s entry to that point: the frame's whole cost
  // on the GPU, measured by a run that proves the picture rather than shows it.
  [[nodiscard]] std::uint64_t waitForDrawn();

  // With `on`, every frame's upload and each of its three passes is submitted on a
  // command buffer of its own and waited for on a fence, and the nanoseconds each
  // took, from its command buffer's acquire to the fence, are kept for the frame:
  // the mode apportions a frame's device time between its parts. Each part carries
  // a fence round trip of its own, so the parts summed, and waitForDrawn() under
  // the mode, are not what a frame costs; waitForDrawn() with the mode off is.
  void setTimesPasses(bool on) noexcept { timesPasses_ = on; }
  // The last frame's upload and passes under the timed mode, in nanoseconds; 0
  // with the mode off.
  [[nodiscard]] std::uint64_t uploadNanos() const noexcept { return uploadNanos_; }
  [[nodiscard]] std::uint64_t passNanos(gpu::Pass pass) const noexcept {
    return passNanos_[static_cast<unsigned>(pass)];
  }

  // What the run reports: the format the pipeline was made in, the present mode,
  // how many times the buffers grew, and the nanoseconds draw() spent from its
  // entry to its submit's return, summed, least and most, over the frames drawn.
  [[nodiscard]] const char* formatName() const noexcept;
  [[nodiscard]] const char* presentModeName() const noexcept;
  [[nodiscard]] const char* driverName() const noexcept;
  [[nodiscard]] unsigned growths() const noexcept { return growths_; }
  [[nodiscard]] std::uint64_t drawCount() const noexcept { return drawCount_; }
  [[nodiscard]] std::uint64_t drawNanos() const noexcept { return drawNanos_; }
  [[nodiscard]] std::uint64_t drawNanosLeast() const noexcept { return drawCount_ == 0u ? 0u : drawNanosLeast_; }
  [[nodiscard]] std::uint64_t drawNanosMost() const noexcept { return drawNanosMost_; }
  [[nodiscard]] std::uint64_t lastDrawNanos() const noexcept override { return lastDrawNanos_; }

 private:
  // The claimed window's present mode: the refresh where `waitForRefresh`,
  // otherwise immediate where the window allows it, else a mailbox, else the
  // refresh after all; set on the swapchain.
  bool presentWith(bool waitForRefresh);
  // The texture cleared to black; the three passes over the frame uploaded recorded
  // on `command` in order under `rows`; and under the timed mode, the three passes
  // each submitted on a command buffer of its own and timed.
  void clear();
  void dispatch(SDL_GPUCommandBuffer* command, gpu::RowMap rows);
  void dispatchTimed(gpu::RowMap rows);
  // One pass recorded on `command`, in a compute pass of its own.
  void recordPass(SDL_GPUCommandBuffer* command, gpu::Pass pass, gpu::RowMap rows);
  // Once the three pipelines are made: the buffers grown to a frame's usual length,
  // the texture cleared, and the three passes dispatched over a frame header of
  // zeros, which draws nothing, all waited for. A device's first use of each costs
  // milliseconds; paid here, inside the machine's constructor, the first frame
  // costs what any frame does.
  void warm();
  // `command` submitted and waited for on a fence: the nanoseconds from `began`.
  std::uint64_t submitAndWait(SDL_GPUCommandBuffer* command, std::uint64_t began);

  // Over what a frame and a present share: the texture, the shape, the overlay, the
  // picture step, the swapchain's mode.
  std::mutex mutex_;
  SDL_GPUDevice* device_ = nullptr;
  SDL_GPUComputePipeline* pipelines_[3] = {nullptr, nullptr, nullptr};  // one a pass, in Pass's order
  SDL_GPUBuffer* scratch_ = nullptr;
  SDL_GPUTexture* texture_ = nullptr;
  SDL_GPUTransferBuffer* upload_ = nullptr;
  SDL_GPUBuffer* buffer_ = nullptr;
  std::size_t bufferBytes_ = 0;    // the upload and storage buffers' length
  void* mapped_ = nullptr;         // the upload buffer while frameBytes() has it mapped
  SDL_GPUTransferBuffer* download_ = nullptr;
  std::size_t downloadBytes_ = 0;
  SDL_Window* window_ = nullptr;
  SDL_GPUPresentMode presentMode_ = SDL_GPU_PRESENTMODE_VSYNC;
  gpu::ShaderFormat format_ = gpu::ShaderFormat::None;
  gpu::FieldPlacement placement_ = gpu::FieldPlacement::Weave;
  gpu::Frame frame_{};
  gpu::RowMap rows_{};
  bool drawn_ = false;        // a frame has been drawn since the shape was last noted
  unsigned shapeWidth_ = 0;   // the shape the texture was last cleared for
  unsigned shapeRows_ = 0;
  unsigned growths_ = 0;
  std::uint64_t drawCount_ = 0;
  std::uint64_t drawNanos_ = 0;
  std::uint64_t drawNanosLeast_ = 0;
  std::uint64_t drawNanosMost_ = 0;
  std::uint64_t lastDrawNanos_ = 0;
  std::uint64_t lastDrawBegan_ = 0;
  bool timesPasses_ = false;
  std::uint64_t uploadNanos_ = 0;
  std::uint64_t passNanos_[3] = {0, 0, 0};  // one a pass, in Pass's order
  std::function<void(SDL_GPUCommandBuffer*)> overlayPrepare_;
  std::function<void(SDL_GPUCommandBuffer*, SDL_GPURenderPass*)> overlayDraw_;
  std::function<bool(const PresentPicture&)> picture_;  // the host's picture step, or empty for the blit
};

}  // namespace snaggletooth::player
