#pragma once

// The picture fitted to a window of any size.
//
// The console's picture is 256 pixels across and 224 or 239 lines, whatever a
// frame's texel count: a hi-res frame carries 512 texels across that width and an
// interlaced one twice the rows in that height. What is here answers the shape a
// pixel is shown at, the rectangle of a window the picture takes, the window a
// whole multiple of the picture fills, what each pixel of the window shows, and
// what a window the person may size is held to. It opens nothing and names no
// windowing library, so every function is checkable wherever the suite runs.
//
// A window that draws a frame of `width` by `rows` texels into an output of
// `outputWidth` by `outputHeight` pixels, under a band of `top` rows:
//
//   const player::PixelAspect aspect = player::pixelAspect(player::PixelShape::Television, region);
//   const player::FitRect rect =
//       player::fitRect(outputWidth, outputHeight, top, player::pictureLines(rows), aspect);
//   const player::FitUniform uniform = player::fitUniform(rect, width, rows);  // for the shader
//
// `fit_gpu.h` draws that through a GPU device. `fitPicture` computes the same
// drawing on the CPU with the arithmetic the shader does, which is what the
// device's output is held to.
//
// The filter is the area each texel covers. An output pixel that lies inside one
// texel shows that texel; a pixel across a boundary between two shows the two mixed
// by the share of the pixel each covers. At a whole number of pixels a texel every
// pixel lies inside one texel, and the drawing is the nearest-neighbor copy.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "player/display.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::player {

// The shape a pixel of the picture is shown at: as wide as it is tall, or the
// width a television gave it.
enum class PixelShape : std::uint8_t { Square, Television };

// A pixel's width over its height, in lowest terms.
struct PixelAspect {
  std::uint64_t width = 1;
  std::uint64_t height = 1;
  friend constexpr bool operator==(const PixelAspect&, const PixelAspect&) = default;
};

// The pixel's aspect under `shape` on a console of `region`. `Square` is 1:1.
// `Television` is the rate a television standard samples square pixels at, for a
// picture that is not interlaced, over the console's dot clock, which is a quarter
// of its master clock: 135,000,000 / 22 Hz for the 60 Hz standard, which gives
// 8:7, and 7,375,000 Hz for the 50 Hz one, which gives 2950000:2128137, about
// 1.386.
[[nodiscard]] constexpr PixelAspect pixelAspect(PixelShape shape, Region region) noexcept {
  if (shape == PixelShape::Square) return PixelAspect{};
  const bool pal = region == Region::Pal;
  const std::uint64_t squareNumerator = pal ? 7375000u : 135000000u;
  const std::uint64_t squareDenominator = pal ? 1u : 22u;
  const ConsoleClock clock = consoleClock(region);
  std::uint64_t width = squareNumerator * clock.hertzDenominator * 4u;
  std::uint64_t height = squareDenominator * clock.hertzNumerator;
  reduce(width, height);
  return PixelAspect{.width = width, .height = height};
}

static_assert(pixelAspect(PixelShape::Television, Region::Ntsc) == PixelAspect{.width = 8u, .height = 7u});
static_assert(pixelAspect(PixelShape::Television, Region::Pal) ==
              PixelAspect{.width = 2950000u, .height = 2128137u});

// The picture's width in pixels, whatever a frame's texel count.
inline constexpr unsigned kPictureWidth = 256u;

// The picture's lines for a frame of `rows` rows: the rows themselves, or half of
// them where the frame is an interlaced picture's two fields, which is every frame
// taller than 239 rows.
[[nodiscard]] constexpr unsigned pictureLines(unsigned rows) noexcept {
  return rows > 239u ? rows / 2u : rows;
}

// A rectangle of an output, in its pixels, from its top-left corner. One with no
// width or no height is empty, and nothing is drawn in it.
struct FitRect {
  unsigned x = 0;
  unsigned y = 0;
  unsigned width = 0;
  unsigned height = 0;
  friend constexpr bool operator==(const FitRect&, const FitRect&) = default;
};

// Where a picture of `lines` lines goes in an output of `outputWidth` by
// `outputHeight` pixels whose top `top` rows are left to a band: the largest
// rectangle of the picture's shape, `kPictureWidth * aspect.width` wide to
// `lines * aspect.height` tall, that fits under the band, centered there, in whole
// pixels. An output wider than the shape is filled top to bottom, and one taller
// is filled side to side; the other side is rounded to the nearest pixel and is
// never under one. A side that rounds to one pixel short of the output's takes the
// output's, so a window sized in whole points to the picture's shape is filled at
// any number of pixels a point. The empty rectangle where the output has no room
// under the band or the picture has no lines.
[[nodiscard]] constexpr FitRect fitRect(unsigned outputWidth, unsigned outputHeight, unsigned top, unsigned lines,
                                        PixelAspect aspect) noexcept {
  const std::uint64_t room = outputWidth;
  const std::uint64_t under = top < outputHeight ? outputHeight - top : 0u;
  const std::uint64_t across = kPictureWidth * aspect.width;
  const std::uint64_t down = lines * aspect.height;
  if (room == 0u || under == 0u || across == 0u || down == 0u) return FitRect{};
  std::uint64_t width = room;
  std::uint64_t height = under;
  if (room * down >= under * across) {
    width = std::min(room, (under * across + down / 2u) / down);
    if (width + 1u == room) width = room;
  } else {
    height = std::min(under, (room * down + across / 2u) / across);
    if (height + 1u == under) height = under;
  }
  width = std::max<std::uint64_t>(width, 1u);
  height = std::max<std::uint64_t>(height, 1u);
  return FitRect{.x = static_cast<unsigned>((room - width) / 2u),
                 .y = static_cast<unsigned>(top + (under - height) / 2u),
                 .width = static_cast<unsigned>(width),
                 .height = static_cast<unsigned>(height)};
}

// The window a picture of `lines` lines fills at `scale` times its own size: the
// lines times the scale tall, and 256 times the scale times the pixel's aspect
// wide, to the nearest whole. With square pixels it is
// `windowSize(256, lines, scale)`.
[[nodiscard]] constexpr WindowSize presetSize(unsigned scale, unsigned lines, PixelAspect aspect) noexcept {
  const std::uint64_t width =
      aspect.height == 0u ? 0u : (kPictureWidth * scale * aspect.width + aspect.height / 2u) / aspect.height;
  return WindowSize{.width = static_cast<unsigned>(width), .height = lines * scale};
}

// The largest whole number not above `value`, for a value a `long long` holds.
[[nodiscard]] constexpr float wholeBelow(float value) noexcept {
  const float whole = static_cast<float>(static_cast<long long>(value));
  return whole > value ? whole - 1.0f : whole;
}

// One axis of the filter. `t` is an output pixel's center in texels and
// `pixelsPerTexel` the output pixels one texel spans. The answer is where a
// bilinear fetch of the picture is made, in texels: a texel's center for a pixel
// inside that texel, and for a pixel across a boundary the place between the two
// centers where the two bilinear weights are the shares of the pixel the two texels
// cover. Under one pixel a texel the span is held at one, and the answer is `t`.
[[nodiscard]] constexpr float fittedTexel(float t, float pixelsPerTexel) noexcept {
  const float span = pixelsPerTexel > 1.0f ? pixelsPerTexel : 1.0f;
  const float region = 0.5f - 0.5f / span;
  const float whole = wholeBelow(t);
  const float fromCenter = (t - whole) - 0.5f;
  const float held = fromCenter < -region ? -region : (fromCenter > region ? region : fromCenter);
  return whole + ((fromCenter - held) * span + 0.5f);
}

// What the fitted draw's fragment stage is handed, in the layout its uniform block
// declares: the rectangle's top-left corner in the output's pixels, the texels one
// output pixel spans on each axis, the output pixels one texel spans, and the
// picture's size in texels.
struct FitUniform {
  float origin[2];
  float texelsPerPixel[2];
  float pixelsPerTexel[2];
  float pictureSize[2];
};
static_assert(sizeof(FitUniform) == 32u);

// The uniform for a picture of `pictureWidth` by `pictureRows` texels drawn in
// `rect`, which is not empty.
[[nodiscard]] constexpr FitUniform fitUniform(FitRect rect, unsigned pictureWidth, unsigned pictureRows) noexcept {
  const float width = static_cast<float>(pictureWidth);
  const float rows = static_cast<float>(pictureRows);
  const float across = static_cast<float>(rect.width);
  const float down = static_cast<float>(rect.height);
  return FitUniform{.origin = {static_cast<float>(rect.x), static_cast<float>(rect.y)},
                    .texelsPerPixel = {width / across, rows / down},
                    .pixelsPerTexel = {across / width, down / rows},
                    .pictureSize = {width, rows}};
}

// The fitted drawing computed on the CPU: `outputWidth * outputHeight * 4` bytes,
// RGBA, top row first, of the picture in `rgba` (`pictureWidth * pictureRows * 4`
// bytes, the same order) fitted under a band of `top` rows at `aspect`. Outside
// the fit rectangle every pixel is opaque black. Inside it each pixel's center is
// taken into texels, each axis through `fittedTexel`, and the four texels around
// the answer are mixed, across and then down, each channel as its byte over 255 in
// `float` and written back rounded half up. A texel index past the picture's edge
// is held at the edge. These are the fragment stage's operations in its order, so
// a device's drawing is compared with this one.
[[nodiscard]] inline std::vector<std::uint8_t> fitPicture(std::span<const std::uint8_t> rgba, unsigned pictureWidth,
                                                          unsigned pictureRows, unsigned outputWidth,
                                                          unsigned outputHeight, unsigned top, PixelAspect aspect) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(outputWidth) * outputHeight * 4u, 0u);
  for (std::size_t i = 3u; i < out.size(); i += 4u) out[i] = 255u;
  const FitRect rect = fitRect(outputWidth, outputHeight, top, pictureLines(pictureRows), aspect);
  if (rect.width == 0u || rect.height == 0u || pictureWidth == 0u || pictureRows == 0u ||
      rgba.size() < static_cast<std::size_t>(pictureWidth) * pictureRows * 4u) {
    return out;
  }
  const FitUniform uniform = fitUniform(rect, pictureWidth, pictureRows);
  // One axis of a pixel: the two texels it reads and the second one's weight.
  struct Tap {
    unsigned low;
    unsigned high;
    float weight;
  };
  const auto tapsOf = [](unsigned first, unsigned count, float origin, float texelsPerPixel, float pixelsPerTexel,
                         unsigned size) {
    std::vector<Tap> taps(count);
    const long long last = static_cast<long long>(size) - 1;
    for (unsigned i = 0u; i < count; ++i) {
      const float center = static_cast<float>(first + i) + 0.5f;
      const float t = (center - origin) * texelsPerPixel;
      const float place = fittedTexel(t, pixelsPerTexel) - 0.5f;
      const float base = wholeBelow(place);
      const long long index = static_cast<long long>(base);
      taps[i] = Tap{.low = static_cast<unsigned>(std::clamp(index, 0ll, last)),
                    .high = static_cast<unsigned>(std::clamp(index + 1, 0ll, last)),
                    .weight = place - base};
    }
    return taps;
  };
  const std::vector<Tap> columns = tapsOf(rect.x, rect.width, uniform.origin[0], uniform.texelsPerPixel[0],
                                          uniform.pixelsPerTexel[0], pictureWidth);
  const std::vector<Tap> rows = tapsOf(rect.y, rect.height, uniform.origin[1], uniform.texelsPerPixel[1],
                                       uniform.pixelsPerTexel[1], pictureRows);
  const auto texel = [&](unsigned x, unsigned y, unsigned channel) {
    return static_cast<float>(rgba[(static_cast<std::size_t>(y) * pictureWidth + x) * 4u + channel]) / 255.0f;
  };
  for (unsigned y = 0u; y < rect.height; ++y) {
    const Tap& row = rows[y];
    for (unsigned x = 0u; x < rect.width; ++x) {
      const Tap& column = columns[x];
      std::uint8_t* const pixel = &out[(static_cast<std::size_t>(rect.y + y) * outputWidth + rect.x + x) * 4u];
      for (unsigned channel = 0u; channel < 4u; ++channel) {
        const float topLeft = texel(column.low, row.low, channel);
        const float topRight = texel(column.high, row.low, channel);
        const float bottomLeft = texel(column.low, row.high, channel);
        const float bottomRight = texel(column.high, row.high, channel);
        const float above = topLeft + (topRight - topLeft) * column.weight;
        const float below = bottomLeft + (bottomRight - bottomLeft) * column.weight;
        const float mixed = above + (below - above) * row.weight;
        const float scaled = mixed * 255.0f + 0.5f;
        pixel[channel] = static_cast<std::uint8_t>(scaled <= 0.0f ? 0.0f : (scaled >= 255.0f ? 255.0f : scaled));
      }
    }
  }
  return out;
}

// What a window the person may size is held to. A window follows the picture
// while a preset stands: it is the picture times a whole multiple, and takes a new
// size when the picture's lines, the pixel's shape or the band changes. Once the
// person gives the window a size of their own the preset is gone, the window keeps
// that size, and the picture is fitted inside it. Full screen holds neither: the
// window is the screen's, and what stood before it stands after it.
//
// It holds no window. The owner reports what the window system says and sets the
// sizes this answers, each in the window's own coordinates with the band's height
// included:
//
//   player::WindowFollow follow;
//   setWindowSize(follow.choose(3u, 224u, aspect, band));           // Window Size 3x
//   if (const auto size = follow.shaped(239u, aspect, band)) setWindowSize(*size);  // a taller frame
//   follow.resized(reported);                                       // every resize the system reports
//   follow.entered();                                               // full screen begun
//   if (const auto size = follow.left(lines, aspect, band)) setWindowSize(*size);   // and ended
//
// A size the window system gives in place of the one asked for is read as the
// person's, and the picture is fitted to what the window is.
struct WindowFollow {
  // The multiple the window is held to, or nothing once the person sized it.
  std::optional<unsigned> preset;
  // The size last set or last taken from the person.
  WindowSize asked{};
  bool fullScreen = false;
  // The size the window had as full screen began. The window comes back at it as
  // full screen ends, and that one report is the window's own return, never the
  // person's size.
  std::optional<WindowSize> returning;

  // The preset `scale` chosen, 0 read as 1: the size to set. In full screen the
  // size is kept for `left` to answer and the caller sets nothing.
  constexpr WindowSize choose(unsigned scale, unsigned lines, PixelAspect aspect, unsigned band) noexcept {
    preset = std::max(scale, 1u);
    asked = sized(*preset, lines, aspect, band);
    if (!fullScreen) returning.reset();
    return asked;
  }

  // The picture's lines, the pixel's shape or the band as they are now: the size
  // to set where a preset stands, the window is not in full screen and the size
  // differs from the one last set; nothing otherwise.
  [[nodiscard]] constexpr std::optional<WindowSize> shaped(unsigned lines, PixelAspect aspect,
                                                            unsigned band) noexcept {
    if (!preset || fullScreen) return std::nullopt;
    const WindowSize want = sized(*preset, lines, aspect, band);
    if (want == asked) return std::nullopt;
    asked = want;
    return want;
  }

  // A size the window system reports. In full screen it is the screen's and is
  // left alone. Outside it, the size last set and the window's return from full
  // screen change nothing; any other is the person's, and the preset is gone.
  constexpr void resized(WindowSize now) noexcept {
    if (fullScreen) return;
    const std::optional<WindowSize> back = std::exchange(returning, std::nullopt);
    if (now == asked) return;
    if (back && now == *back) return;
    preset.reset();
    asked = now;
  }

  // Full screen begun.
  constexpr void entered() noexcept {
    fullScreen = true;
    returning = asked;
  }

  // Full screen ended: the size to set where a preset stands and its size is not
  // the one the window comes back at, since the picture's lines or the preset may
  // have changed inside full screen; nothing otherwise.
  [[nodiscard]] constexpr std::optional<WindowSize> left(unsigned lines, PixelAspect aspect, unsigned band) noexcept {
    fullScreen = false;
    if (!preset) {
      returning.reset();
      return std::nullopt;
    }
    asked = sized(*preset, lines, aspect, band);
    if (returning && *returning == asked) {
      returning.reset();
      return std::nullopt;
    }
    return asked;
  }

 private:
  [[nodiscard]] static constexpr WindowSize sized(unsigned scale, unsigned lines, PixelAspect aspect,
                                                  unsigned band) noexcept {
    const WindowSize size = presetSize(scale, lines, aspect);
    return WindowSize{.width = size.width, .height = size.height + band};
  }
};

}  // namespace snaggletooth::player
