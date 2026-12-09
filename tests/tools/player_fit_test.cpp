// The picture fitted to a window: the pixel's aspect, the picture's lines, the fit
// rectangle, a preset's size, the filter and what a window the person may size is
// held to (`player/fit.h`). Pure arithmetic, no device. The filter's claim is that
// an output pixel shows the texels under it, each weighed by the area of the pixel
// it covers; `coverage` below computes that average from the pixel's footprint in
// whole numbers, and `fitPicture` is held to it.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "player/display.h"
#include "player/fit.h"
#include "snaggletooth/snes/snes.h"

namespace snaggletooth::player {
namespace {

constexpr PixelAspect kSquare{};
constexpr PixelAspect kNtscTv = pixelAspect(PixelShape::Television, Region::Ntsc);
constexpr PixelAspect kPalTv = pixelAspect(PixelShape::Television, Region::Pal);

// A picture of `width` by `rows` texels whose every byte but the alpha comes from
// a fixed sequence, so neighbors differ everywhere and two runs make the same one.
std::vector<std::uint8_t> noise(unsigned width, unsigned rows) {
  std::vector<std::uint8_t> picture(static_cast<std::size_t>(width) * rows * 4u);
  std::uint32_t state = 0x1234ABCDu;
  for (std::size_t i = 0u; i < picture.size(); ++i) {
    state = state * 1664525u + 1013904223u;
    picture[i] = (i % 4u) == 3u ? std::uint8_t{255u} : static_cast<std::uint8_t>(state >> 24);
  }
  return picture;
}

// A picture of one color.
std::vector<std::uint8_t> solid(unsigned width, unsigned rows, std::uint8_t red, std::uint8_t green,
                                std::uint8_t blue) {
  std::vector<std::uint8_t> picture(static_cast<std::size_t>(width) * rows * 4u);
  for (std::size_t i = 0u; i < picture.size(); i += 4u) {
    picture[i] = red;
    picture[i + 1u] = green;
    picture[i + 2u] = blue;
    picture[i + 3u] = 255u;
  }
  return picture;
}

// `picture` with every texel written `across` times along its row and every row
// written `down` times: the same picture at more texels.
std::vector<std::uint8_t> repeated(const std::vector<std::uint8_t>& picture, unsigned width, unsigned rows,
                                   unsigned across, unsigned down) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * across * rows * down * 4u);
  for (unsigned y = 0u; y < rows * down; ++y) {
    for (unsigned x = 0u; x < width * across; ++x) {
      const std::size_t from = (static_cast<std::size_t>(y / down) * width + x / across) * 4u;
      const std::size_t to = (static_cast<std::size_t>(y) * width * across + x) * 4u;
      for (unsigned channel = 0u; channel < 4u; ++channel) out[to + channel] = picture[from + channel];
    }
  }
  return out;
}

// How much of output pixel `pixel` texel `texel` covers on one axis, where `size`
// texels fill `span` output pixels: the overlap of the pixel's footprint
// [pixel * size, (pixel + 1) * size) with the texel's [texel * span, (texel + 1) * span),
// in units where the whole pixel is `size`.
std::uint64_t overlap(std::uint64_t pixel, std::uint64_t texel, std::uint64_t size, std::uint64_t span) {
  const std::uint64_t from = std::max(pixel * size, texel * span);
  const std::uint64_t to = std::min((pixel + 1u) * size, (texel + 1u) * span);
  return to > from ? to - from : 0u;
}

// One channel of one output pixel as the average of the texels under it, each
// weighed by the area of the pixel it covers, for a picture drawn over the whole
// of an output of `outputWidth` by `outputHeight` pixels.
double coverage(const std::vector<std::uint8_t>& picture, unsigned width, unsigned rows, unsigned outputWidth,
                unsigned outputHeight, unsigned x, unsigned y, unsigned channel) {
  const std::uint64_t firstColumn = static_cast<std::uint64_t>(x) * width / outputWidth;
  const std::uint64_t lastColumn = (static_cast<std::uint64_t>(x + 1u) * width - 1u) / outputWidth;
  const std::uint64_t firstRow = static_cast<std::uint64_t>(y) * rows / outputHeight;
  const std::uint64_t lastRow = (static_cast<std::uint64_t>(y + 1u) * rows - 1u) / outputHeight;
  std::uint64_t sum = 0u;
  for (std::uint64_t row = firstRow; row <= lastRow; ++row) {
    for (std::uint64_t column = firstColumn; column <= lastColumn; ++column) {
      const std::uint64_t area = overlap(x, column, width, outputWidth) * overlap(y, row, rows, outputHeight);
      sum += area * picture[(row * width + column) * 4u + channel];
    }
  }
  return static_cast<double>(sum) / (static_cast<double>(width) * static_cast<double>(rows));
}

// The most any byte of `drawn`, a fitted drawing that fills its whole output, is
// off the coverage average of its pixel.
double mostOffCoverage(const std::vector<std::uint8_t>& drawn, const std::vector<std::uint8_t>& picture,
                       unsigned width, unsigned rows, unsigned outputWidth, unsigned outputHeight) {
  double most = 0.0;
  for (unsigned y = 0u; y < outputHeight; ++y) {
    for (unsigned x = 0u; x < outputWidth; ++x) {
      for (unsigned channel = 0u; channel < 4u; ++channel) {
        const double exact = coverage(picture, width, rows, outputWidth, outputHeight, x, y, channel);
        const double byte = drawn[(static_cast<std::size_t>(y) * outputWidth + x) * 4u + channel];
        most = std::max(most, std::abs(byte - exact));
      }
    }
  }
  return most;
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
      bool same = true;
      for (unsigned channel = 0u; channel < 4u; ++channel) same = same && drawn[to + channel] == picture[from + channel];
      if (!same) ++wrong;
    }
  }
  return wrong;
}

std::string text(WindowSize size) { return std::to_string(size.width) + "x" + std::to_string(size.height); }

std::string text(const std::optional<WindowSize>& size) { return size ? text(*size) : std::string("nothing"); }

std::string text(FitRect rect) {
  return std::to_string(rect.width) + "x" + std::to_string(rect.height) + " at " + std::to_string(rect.x) + "," +
         std::to_string(rect.y);
}

}  // namespace

// ---- the pixel's shape ---------------------------------------------------------------

TEST(PlayerFit, ThePixelAspectIsWorkedFromEachRegionsClock) {
  EXPECT_EQ(pixelAspect(PixelShape::Square, Region::Ntsc), (PixelAspect{.width = 1u, .height = 1u}));
  EXPECT_EQ(pixelAspect(PixelShape::Square, Region::Pal), (PixelAspect{.width = 1u, .height = 1u}));
  EXPECT_EQ(kNtscTv, (PixelAspect{.width = 8u, .height = 7u}));
  EXPECT_EQ(kPalTv, (PixelAspect{.width = 2950000u, .height = 2128137u}));
  // The same two worked the long way: the standard's square-pixel rate over a
  // quarter of the console's master clock, as two whole numbers multiplied across.
  const ConsoleClock ntsc = consoleClock(Region::Ntsc);
  EXPECT_EQ(kNtscTv.width * 22u * ntsc.hertzNumerator, kNtscTv.height * 135000000u * ntsc.hertzDenominator * 4u);
  const ConsoleClock pal = consoleClock(Region::Pal);
  EXPECT_EQ(kPalTv.width * pal.hertzNumerator, kPalTv.height * 7375000u * pal.hertzDenominator * 4u);
  // A 50 Hz console's pixel is wider than a 60 Hz one's.
  EXPECT_GT(kPalTv.width * kNtscTv.height, kNtscTv.width * kPalTv.height);
}

TEST(PlayerFit, APicturesLinesAreItsRowsOrHalfOfThem) {
  EXPECT_EQ(pictureLines(224u), 224u);
  EXPECT_EQ(pictureLines(239u), 239u);
  EXPECT_EQ(pictureLines(448u), 224u) << "an interlaced picture's two fields";
  EXPECT_EQ(pictureLines(478u), 239u);
  EXPECT_EQ(pictureLines(240u), 120u) << "every frame taller than 239 rows is two fields";
  EXPECT_EQ(kPictureWidth, 256u);
}

// ---- the rectangle -------------------------------------------------------------------

TEST(PlayerFit, ThePictureFillsAPresetWindowExactly) {
  const PixelAspect aspects[] = {kSquare, kNtscTv, kPalTv};
  const unsigned heights[] = {224u, 239u};
  for (const PixelAspect aspect : aspects) {
    for (const unsigned lines : heights) {
      for (unsigned scale = 1u; scale <= 6u; ++scale) {
        // The window is sized in points, and its pixels are one, two or three to a point.
        for (unsigned density = 1u; density <= 3u; ++density) {
          const WindowSize window = presetSize(scale, lines, aspect);
          const unsigned width = window.width * density;
          const unsigned height = window.height * density;
          const FitRect rect = fitRect(width, height, 0u, lines, aspect);
          EXPECT_EQ(rect, (FitRect{.x = 0u, .y = 0u, .width = width, .height = height}))
              << scale << "x of " << lines << " lines at " << aspect.width << ":" << aspect.height << ", " << density
              << " pixels a point: " << text(rect) << " in " << width << "x" << height;
        }
      }
    }
  }
}

TEST(PlayerFit, TheHeightBindsInAWideWindowAndTheWidthInATallOne) {
  // Wider than the picture's shape: top to bottom, centered across.
  EXPECT_EQ(fitRect(1000u, 448u, 0u, 224u, kSquare), (FitRect{.x = 244u, .y = 0u, .width = 512u, .height = 448u}));
  // Taller: side to side, centered down.
  EXPECT_EQ(fitRect(512u, 1000u, 0u, 224u, kSquare), (FitRect{.x = 0u, .y = 276u, .width = 512u, .height = 448u}));
  // At 8:7 the bound side is the same and the other is rounded to the nearest pixel:
  // 448 * 2048 / 1568 is 585.14, and 586 * 1568 / 2048 is 448.66.
  EXPECT_EQ(fitRect(1000u, 448u, 0u, 224u, kNtscTv), (FitRect{.x = 207u, .y = 0u, .width = 585u, .height = 448u}));
  EXPECT_EQ(fitRect(586u, 1000u, 0u, 224u, kNtscTv), (FitRect{.x = 0u, .y = 275u, .width = 586u, .height = 449u}));
  // A side that rounds to the output's own fills it: 513 * 224 / 256 is 448.88.
  EXPECT_EQ(fitRect(513u, 449u, 0u, 224u, kSquare), (FitRect{.x = 0u, .y = 0u, .width = 513u, .height = 449u}));
  // A side one pixel short of the output's takes the output's: 448 * 2048 / 1568 is
  // 585.14 in 586 across, and 3510 * 1568 / 2048 is 2687.34 in 2688 down, which is
  // the 6x preset at 8:7 on a display of two pixels a point.
  EXPECT_EQ(fitRect(586u, 448u, 0u, 224u, kNtscTv), (FitRect{.x = 0u, .y = 0u, .width = 586u, .height = 448u}));
  EXPECT_EQ(fitRect(3510u, 2688u, 0u, 224u, kNtscTv), (FitRect{.x = 0u, .y = 0u, .width = 3510u, .height = 2688u}));
  // Two pixels short is the picture's own shape, with a pixel of black each side.
  EXPECT_EQ(fitRect(587u, 448u, 0u, 224u, kNtscTv), (FitRect{.x = 1u, .y = 0u, .width = 585u, .height = 448u}));
  // An odd pixel left over goes to the right, and to the bottom.
  EXPECT_EQ(fitRect(515u, 448u, 0u, 224u, kSquare), (FitRect{.x = 1u, .y = 0u, .width = 512u, .height = 448u}));
  EXPECT_EQ(fitRect(512u, 451u, 0u, 224u, kSquare), (FitRect{.x = 0u, .y = 1u, .width = 512u, .height = 448u}));
}

TEST(PlayerFit, TheBandIsLeftAboveThePicture) {
  EXPECT_EQ(fitRect(768u, 712u, 40u, 224u, kSquare), (FitRect{.x = 0u, .y = 40u, .width = 768u, .height = 672u}));
  // Room left over under the band is shared above and below the picture.
  EXPECT_EQ(fitRect(768u, 800u, 40u, 224u, kSquare), (FitRect{.x = 0u, .y = 84u, .width = 768u, .height = 672u}));
  // And the band narrows what a wide window gives the picture.
  EXPECT_EQ(fitRect(1024u, 488u, 40u, 224u, kSquare), (FitRect{.x = 256u, .y = 40u, .width = 512u, .height = 448u}));
}

TEST(PlayerFit, AnOutputWithNoRoomDrawsNothing) {
  EXPECT_EQ(fitRect(0u, 448u, 0u, 224u, kSquare), FitRect{});
  EXPECT_EQ(fitRect(512u, 0u, 0u, 224u, kSquare), FitRect{});
  EXPECT_EQ(fitRect(512u, 40u, 40u, 224u, kSquare), FitRect{}) << "the band takes every row";
  EXPECT_EQ(fitRect(512u, 40u, 60u, 224u, kSquare), FitRect{}) << "the band is taller than the output";
  EXPECT_EQ(fitRect(512u, 448u, 0u, 0u, kSquare), FitRect{}) << "a picture of no lines";
  // An output with any room at all draws at least a pixel each way.
  EXPECT_EQ(fitRect(1u, 1000u, 0u, 100u, kSquare), (FitRect{.x = 0u, .y = 499u, .width = 1u, .height = 1u}));
  EXPECT_EQ(fitRect(1000u, 1u, 0u, 239u, kSquare), (FitRect{.x = 499u, .y = 0u, .width = 1u, .height = 1u}));
}

TEST(PlayerFit, APresetsSizeIsThePictureTimesTheMultiple) {
  for (unsigned scale = 1u; scale <= 6u; ++scale) {
    EXPECT_EQ(presetSize(scale, 224u, kSquare), windowSize(256u, 224u, scale)) << scale;
    EXPECT_EQ(presetSize(scale, 239u, kSquare), windowSize(256u, 239u, scale)) << scale;
  }
  // 256 * 8 / 7 is 292.57 a multiple.
  EXPECT_EQ(presetSize(1u, 224u, kNtscTv), (WindowSize{.width = 293u, .height = 224u}));
  EXPECT_EQ(presetSize(2u, 239u, kNtscTv), (WindowSize{.width = 585u, .height = 478u}));
  EXPECT_EQ(presetSize(3u, 224u, kNtscTv), (WindowSize{.width = 878u, .height = 672u}));
  // 256 * 2950000 / 2128137 is 354.86 a multiple.
  EXPECT_EQ(presetSize(1u, 239u, kPalTv), (WindowSize{.width = 355u, .height = 239u}));
  EXPECT_EQ(presetSize(4u, 239u, kPalTv), (WindowSize{.width = 1419u, .height = 956u}));
}

// ---- the filter ----------------------------------------------------------------------

TEST(PlayerFit, AWholeMultipleFetchesTexelCenters) {
  for (unsigned multiple = 1u; multiple <= 6u; ++multiple) {
    const float pixelsPerTexel = static_cast<float>(multiple);
    const float texelsPerPixel = 1.0f / pixelsPerTexel;
    float mostOff = 0.0f;
    for (unsigned pixel = 0u; pixel < multiple * 16u; ++pixel) {
      const float t = (static_cast<float>(pixel) + 0.5f) * texelsPerPixel;
      const float center = static_cast<float>(pixel / multiple) + 0.5f;
      mostOff = std::max(mostOff, std::abs(fittedTexel(t, pixelsPerTexel) - center));
    }
    EXPECT_LE(mostOff, 0.0001f) << multiple << " pixels a texel";
  }
}

TEST(PlayerFit, BelowOnePixelATexelTheFetchIsThePixelsOwnPlace) {
  const float spans[] = {1.0f, 0.75f, 0.5f, 0.1f};
  for (const float pixelsPerTexel : spans) {
    float mostOff = 0.0f;
    for (unsigned pixel = 0u; pixel < 64u; ++pixel) {
      const float t = (static_cast<float>(pixel) + 0.5f) / pixelsPerTexel;
      mostOff = std::max(mostOff, std::abs(fittedTexel(t, pixelsPerTexel) - t));
    }
    EXPECT_LE(mostOff, 0.0001f) << pixelsPerTexel << " pixels a texel";
  }
  // Half way between two centers is half of each, at any span of one or under.
  EXPECT_EQ(fittedTexel(3.0f, 1.0f), 3.0f);
  EXPECT_EQ(fittedTexel(3.25f, 0.5f), 3.25f);
}

TEST(PlayerFit, AnEdgePixelWeighsItsTwoTexelsByTheAreaItCovers) {
  // One axis first, where the shares read off. At two and a half pixels a texel a
  // pixel is 0.4 texels wide; the one centered 1.12 texels in runs from 0.92 to
  // 1.32, a fifth of it in texel 0 and four fifths in texel 1, so the fetch is four
  // fifths of the way from texel 0's center, 0.5, to texel 1's, 1.5.
  EXPECT_LE(std::abs(fittedTexel(1.12f, 2.5f) - 1.3f), 0.0001f);
  // A pixel centered on the boundary is half of each, at any span.
  EXPECT_LE(std::abs(fittedTexel(1.0f, 2.5f) - 1.0f), 0.0001f);
  EXPECT_LE(std::abs(fittedTexel(1.0f, 1.5f) - 1.0f), 0.0001f);
  // And one wholly inside texel 1 fetches its center.
  EXPECT_LE(std::abs(fittedTexel(1.4f, 2.5f) - 1.5f), 0.0001f);

  // Then the whole drawing against the area average, each byte the rounding of it.
  struct Size {
    unsigned width;
    unsigned height;
    PixelAspect aspect;
    const char* name;
  };
  const Size sizes[] = {{.width = 384u, .height = 336u, .aspect = kSquare, .name = "1.5 pixels a texel"},
                        {.width = 640u, .height = 560u, .aspect = kSquare, .name = "2.5 pixels a texel"},
                        {.width = 878u, .height = 672u, .aspect = kNtscTv, .name = "8:7 of 3 pixels a texel"},
                        {.width = 960u, .height = 840u, .aspect = kSquare, .name = "3.75 pixels a texel"}};
  const std::vector<std::uint8_t> picture = noise(256u, 224u);
  for (const Size& size : sizes) {
    ASSERT_EQ(fitRect(size.width, size.height, 0u, 224u, size.aspect),
              (FitRect{.x = 0u, .y = 0u, .width = size.width, .height = size.height}))
        << size.name;
    const std::vector<std::uint8_t> drawn = fitPicture(picture, 256u, 224u, size.width, size.height, 0u, size.aspect);
    ASSERT_EQ(drawn.size(), static_cast<std::size_t>(size.width) * size.height * 4u) << size.name;
    // Half a step is the rounding; the rest is what a 32-bit position loses.
    const double mostOff = mostOffCoverage(drawn, picture, 256u, 224u, size.width, size.height);
    std::printf("%s: the most a byte is off the area average, %.4f\n", size.name, mostOff);
    EXPECT_LE(mostOff, 0.52) << size.name;
  }
}

TEST(PlayerFit, AWholeMultipleIsTheNearestCopy) {
  const std::vector<std::uint8_t> picture = noise(256u, 224u);
  for (unsigned scale = 1u; scale <= 6u; ++scale) {
    const WindowSize window = presetSize(scale, 224u, kSquare);
    const std::vector<std::uint8_t> drawn = fitPicture(picture, 256u, 224u, window.width, window.height, 0u, kSquare);
    EXPECT_EQ(notTheNearestCopy(drawn, picture, 256u, window.width, window.height, scale, scale), 0u) << scale << "x";
  }
  // A hi-res interlaced frame at 4x has two pixels a texel each way.
  const std::vector<std::uint8_t> tall = noise(512u, 448u);
  const std::vector<std::uint8_t> drawn = fitPicture(tall, 512u, 448u, 1024u, 896u, 0u, kSquare);
  EXPECT_EQ(notTheNearestCopy(drawn, tall, 512u, 1024u, 896u, 2u, 2u), 0u);
}

TEST(PlayerFit, TexelsPastThePictureNeverReachIt) {
  // A picture of one color is that color at every pixel of the rectangle and black
  // at every pixel outside it, at any size: an index past the edge is held at the
  // edge, and nothing outside the picture is read.
  struct Output {
    unsigned width;
    unsigned height;
    unsigned top;
    PixelAspect aspect;
  };
  const Output outputs[] = {{.width = 192u, .height = 168u, .top = 0u, .aspect = kSquare},
                            {.width = 640u, .height = 560u, .top = 0u, .aspect = kSquare},
                            {.width = 700u, .height = 500u, .top = 24u, .aspect = kNtscTv},
                            {.width = 300u, .height = 900u, .top = 0u, .aspect = kPalTv}};
  const std::vector<std::uint8_t> picture = solid(256u, 224u, 10u, 200u, 90u);
  for (const Output& output : outputs) {
    const FitRect rect = fitRect(output.width, output.height, output.top, 224u, output.aspect);
    const std::vector<std::uint8_t> drawn =
        fitPicture(picture, 256u, 224u, output.width, output.height, output.top, output.aspect);
    std::size_t wrongInside = 0u;
    std::size_t wrongOutside = 0u;
    for (unsigned y = 0u; y < output.height; ++y) {
      for (unsigned x = 0u; x < output.width; ++x) {
        const std::uint8_t* const pixel = &drawn[(static_cast<std::size_t>(y) * output.width + x) * 4u];
        const bool inside = x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
        if (inside) {
          if (pixel[0] != 10u || pixel[1] != 200u || pixel[2] != 90u || pixel[3] != 255u) ++wrongInside;
        } else if (pixel[0] != 0u || pixel[1] != 0u || pixel[2] != 0u || pixel[3] != 255u) {
          ++wrongOutside;
        }
      }
    }
    EXPECT_EQ(wrongInside, 0u) << text(rect) << " in " << output.width << "x" << output.height;
    EXPECT_EQ(wrongOutside, 0u) << text(rect) << " in " << output.width << "x" << output.height;
    EXPECT_GT(rect.width * rect.height, 0u);
  }
  // A picture handed fewer bytes than its shape draws nothing.
  const std::vector<std::uint8_t> shortOne(100u, 255u);
  const std::vector<std::uint8_t> black = fitPicture(shortOne, 256u, 224u, 8u, 8u, 0u, kSquare);
  EXPECT_EQ(black, solid(8u, 8u, 0u, 0u, 0u));
}

TEST(PlayerFit, AHiResFrameAndAnInterlacedOneFillTheSameRectangle) {
  // The rectangle is the picture's lines' whatever the frame's rows.
  const FitRect normal = fitRect(1000u, 700u, 0u, pictureLines(224u), kNtscTv);
  EXPECT_EQ(fitRect(1000u, 700u, 0u, pictureLines(448u), kNtscTv), normal);
  // 700 * 2048 / 1568 is 914.29.
  EXPECT_EQ(normal, (FitRect{.x = 43u, .y = 0u, .width = 914u, .height = 700u}));
  const FitRect tall = fitRect(1000u, 700u, 0u, pictureLines(239u), kNtscTv);
  EXPECT_EQ(fitRect(1000u, 700u, 0u, pictureLines(478u), kNtscTv), tall);
  EXPECT_LT(tall.width, normal.width) << "a 239-line picture is narrower in the same height";

  // A hi-res frame's texels are half as wide and an interlaced frame's half as tall.
  const FitUniform plain = fitUniform(normal, 256u, 224u);
  const FitUniform fine = fitUniform(normal, 512u, 448u);
  EXPECT_EQ(fine.origin[0], plain.origin[0]);
  EXPECT_EQ(fine.origin[1], plain.origin[1]);
  EXPECT_EQ(fine.texelsPerPixel[0], plain.texelsPerPixel[0] * 2.0f);
  EXPECT_EQ(fine.texelsPerPixel[1], plain.texelsPerPixel[1] * 2.0f);
  EXPECT_EQ(fine.pixelsPerTexel[0] * 2.0f, plain.pixelsPerTexel[0]);
  EXPECT_EQ(fine.pixelsPerTexel[1] * 2.0f, plain.pixelsPerTexel[1]);
  EXPECT_EQ(plain.pictureSize[0], 256.0f);
  EXPECT_EQ(plain.pictureSize[1], 224.0f);
  EXPECT_EQ(fine.pictureSize[0], 512.0f);
  EXPECT_EQ(fine.pictureSize[1], 448.0f);
  EXPECT_EQ(plain.origin[0], 43.0f);
  EXPECT_EQ(plain.origin[1], 0.0f);
  EXPECT_EQ(plain.texelsPerPixel[0], 256.0f / 914.0f);
  EXPECT_EQ(plain.pixelsPerTexel[1], 700.0f / 224.0f);

  // The same picture at twice the texels each way is the same drawing at a whole
  // multiple: every pixel lies inside texels of one color.
  const std::vector<std::uint8_t> picture = noise(256u, 224u);
  const std::vector<std::uint8_t> drawn = fitPicture(picture, 256u, 224u, 768u, 672u, 0u, kSquare);
  EXPECT_EQ(fitPicture(repeated(picture, 256u, 224u, 2u, 1u), 512u, 224u, 768u, 672u, 0u, kSquare), drawn);
  EXPECT_EQ(fitPicture(repeated(picture, 256u, 224u, 1u, 2u), 256u, 448u, 768u, 672u, 0u, kSquare), drawn);
  EXPECT_EQ(fitPicture(repeated(picture, 256u, 224u, 2u, 2u), 512u, 448u, 768u, 672u, 0u, kSquare), drawn);
}

// ---- the window ----------------------------------------------------------------------

TEST(PlayerFit, AWindowFollowsItsPresetUntilThePersonSizesIt) {
  WindowFollow follow;
  EXPECT_FALSE(follow.preset.has_value());

  // A preset chosen is a size to set, and the window's own report of it changes nothing.
  EXPECT_EQ(follow.choose(3u, 224u, kSquare, 0u), (WindowSize{.width = 768u, .height = 672u}));
  EXPECT_EQ(follow.preset, std::optional<unsigned>(3u));
  follow.resized(WindowSize{.width = 768u, .height = 672u});
  EXPECT_EQ(follow.preset, std::optional<unsigned>(3u));
  EXPECT_EQ(text(follow.shaped(224u, kSquare, 0u)), "nothing") << "the size already set";

  // The picture's lines, the pixel's shape and the band each move a window at a preset.
  EXPECT_EQ(text(follow.shaped(239u, kSquare, 0u)), "768x717");
  EXPECT_EQ(text(follow.shaped(239u, kNtscTv, 0u)), "878x717");
  EXPECT_EQ(text(follow.shaped(239u, kNtscTv, 30u)), "878x747");
  EXPECT_EQ(text(follow.shaped(239u, kNtscTv, 30u)), "nothing");
  EXPECT_EQ(follow.asked, (WindowSize{.width = 878u, .height = 747u}));
  follow.resized(WindowSize{.width = 878u, .height = 747u});
  EXPECT_EQ(follow.preset, std::optional<unsigned>(3u));

  // Any other size is the person's: the preset is gone and nothing moves the window.
  follow.resized(WindowSize{.width = 1000u, .height = 600u});
  EXPECT_FALSE(follow.preset.has_value());
  EXPECT_EQ(follow.asked, (WindowSize{.width = 1000u, .height = 600u}));
  EXPECT_EQ(text(follow.shaped(224u, kSquare, 0u)), "nothing");

  // Choosing a preset again holds the window to it, and 0 reads as 1.
  EXPECT_EQ(follow.choose(0u, 224u, kSquare, 0u), (WindowSize{.width = 256u, .height = 224u}));
  EXPECT_EQ(follow.preset, std::optional<unsigned>(1u));
  EXPECT_EQ(follow.choose(2u, 224u, kSquare, 0u), (WindowSize{.width = 512u, .height = 448u}));

  // In full screen the screen's size is not the person's, and nothing is set.
  follow.entered();
  EXPECT_TRUE(follow.fullScreen);
  follow.resized(WindowSize{.width = 1920u, .height = 1080u});
  EXPECT_EQ(follow.preset, std::optional<unsigned>(2u));
  EXPECT_EQ(follow.asked, (WindowSize{.width = 512u, .height = 448u}));
  EXPECT_EQ(text(follow.shaped(239u, kSquare, 0u)), "nothing");

  // Left with the picture as it was: the window comes back at its size and stays.
  EXPECT_EQ(text(follow.left(224u, kSquare, 0u)), "nothing");
  EXPECT_FALSE(follow.fullScreen);
  follow.resized(WindowSize{.width = 512u, .height = 448u});
  EXPECT_EQ(follow.preset, std::optional<unsigned>(2u));

  // Left with the lines changed inside it: the new size is set, the window's own
  // return at the size it had before is not the person's, and the size set stands.
  follow.entered();
  EXPECT_EQ(text(follow.left(239u, kSquare, 0u)), "512x478");
  follow.resized(WindowSize{.width = 512u, .height = 448u});
  EXPECT_EQ(follow.preset, std::optional<unsigned>(2u)) << "the return from full screen";
  follow.resized(WindowSize{.width = 512u, .height = 478u});
  EXPECT_EQ(follow.preset, std::optional<unsigned>(2u));
  // Only the one report is the return: the same size again is the person's.
  follow.resized(WindowSize{.width = 512u, .height = 448u});
  EXPECT_FALSE(follow.preset.has_value());

  // A preset chosen inside full screen is the size to set as full screen ends.
  static_cast<void>(follow.choose(2u, 224u, kSquare, 0u));
  follow.entered();
  EXPECT_EQ(follow.choose(4u, 224u, kSquare, 0u), (WindowSize{.width = 1024u, .height = 896u}));
  EXPECT_EQ(text(follow.left(224u, kSquare, 0u)), "1024x896");
  follow.resized(WindowSize{.width = 512u, .height = 448u});
  follow.resized(WindowSize{.width = 1024u, .height = 896u});
  EXPECT_EQ(follow.preset, std::optional<unsigned>(4u));

  // A size of the person's comes back as it was, with nothing set.
  follow.resized(WindowSize{.width = 900u, .height = 500u});
  follow.entered();
  follow.resized(WindowSize{.width = 1920u, .height = 1080u});
  EXPECT_EQ(text(follow.left(239u, kNtscTv, 0u)), "nothing");
  follow.resized(WindowSize{.width = 900u, .height = 500u});
  EXPECT_FALSE(follow.preset.has_value());
  EXPECT_EQ(follow.asked, (WindowSize{.width = 900u, .height = 500u}));
}

}  // namespace snaggletooth::player
