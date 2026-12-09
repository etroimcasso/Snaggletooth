// The picture fitted to a rectangle of a render target: each output pixel shows
// the texels it covers, each weighed by the area of the pixel it covers. A pixel
// inside one texel shows that texel, and a pixel across a boundary shows the two
// texels mixed by their shares of it, on each axis. Where a texel spans a whole
// number of pixels the drawing is the nearest-neighbor copy; under one pixel a
// texel it is a plain bilinear fetch.
//
// `fitted` takes a pixel's position in the target, `SV_Position.xy`, and answers
// its color. It reads four texels with `Load` and mixes them itself, so it needs
// no filtering of the texture's format, and it holds every index inside the
// picture, which may be the top-left part of a larger texture. `fitPicture` in
// `tools/player/fit.h` is the same arithmetic on the CPU.
//
// Bound as SDL's fragment convention has it: the picture's texture and its sampler
// at t0 and s0 of space 2, and the uniform block at b0 of space 3. The block is
// `FitUniform` in `tools/player/fit.h`:
//   uOrigin          the rectangle's top-left corner, in the target's pixels
//   uTexelsPerPixel  the texels one output pixel spans, on each axis
//   uPixelsPerTexel  the output pixels one texel spans
//   uPictureSize     the picture's size in texels

cbuffer Fit : register(b0, space3) {
  float2 uOrigin;
  float2 uTexelsPerPixel;
  float2 uPixelsPerTexel;
  float2 uPictureSize;
};

Texture2D<float4> SourceTexture : register(t0, space2);
SamplerState SourceSampler : register(s0, space2);

float4 fitted(float2 position) {
  // The pixel's center in texels.
  float2 t = (position - uOrigin) * uTexelsPerPixel;
  // How far from a texel's center a pixel's center may lie with the whole pixel
  // still inside the texel.
  float2 span = max(uPixelsPerTexel, 1.0);
  float2 region = 0.5 - 0.5 / span;
  float2 whole = floor(t);
  float2 fromCenter = (t - whole) - 0.5;
  // Inside the region the fetch is the texel's center; past it the fetch moves
  // toward the neighbor by the share of the pixel the neighbor covers.
  float2 within = (fromCenter - clamp(fromCenter, -region, region)) * span + 0.5;
  float2 place = whole + within - 0.5;
  float2 base = floor(place);
  float2 weight = place - base;
  int2 last = int2(uPictureSize) - 1;
  int2 low = clamp(int2(base), int2(0, 0), last);
  int2 high = clamp(int2(base) + 1, int2(0, 0), last);
  float4 topLeft = SourceTexture.Load(int3(low.x, low.y, 0));
  float4 topRight = SourceTexture.Load(int3(high.x, low.y, 0));
  float4 bottomLeft = SourceTexture.Load(int3(low.x, high.y, 0));
  float4 bottomRight = SourceTexture.Load(int3(high.x, high.y, 0));
  return lerp(lerp(topLeft, topRight, weight.x), lerp(bottomLeft, bottomRight, weight.x), weight.y);
}
