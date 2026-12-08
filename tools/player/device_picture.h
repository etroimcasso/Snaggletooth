#pragma once

// The picture a GPU device holds, as a run's own side reads it: the rows the
// last frame was placed under, the texture's pixels for a recording or a
// comparison, the last frame drawn again under another placement, and what the
// last draw cost. `SdlGpuDevice` is one; a run with no device has none.
//
//   const gpu::RowMap rows = device.lastRows();
//   const unsigned shown = gpu::rowsUnder(rows, timeline.height);
//   std::vector<std::uint8_t> rgba;
//   if (device.readBack(timeline.width, shown, rgba)) record(rgba);
//
// Every call is made on the thread the machine is stepped on, after the device
// has drawn the frame the call is about.

#include <cstdint>
#include <vector>

#include "snaggletooth/gpu/gpu_ppu.h"

namespace snaggletooth::player {

class DevicePicture {
 public:
  virtual ~DevicePicture() = default;

  // The rows the frame last drawn was placed under.
  [[nodiscard]] virtual gpu::RowMap lastRows() const noexcept = 0;
  // The texture's top-left `width` by `rows` texels as RGBA bytes, row by row,
  // waited for; false where the device could not hand them over.
  [[nodiscard]] virtual bool readBack(unsigned width, unsigned rows, std::vector<std::uint8_t>& rgba) = 0;
  // The frame last uploaded drawn again under `rows`.
  virtual void redraw(gpu::RowMap rows) = 0;
  // The nanoseconds the last draw spent from its entry to its submit's return.
  [[nodiscard]] virtual std::uint64_t lastDrawNanos() const noexcept = 0;
};

}  // namespace snaggletooth::player
