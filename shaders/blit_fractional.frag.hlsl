// The fitted picture's fragment stage for a pipeline of the player's own, drawn
// under `blit.vert.hlsl` with the pass's viewport set to the fit rectangle. Each
// pixel's color is `fitted` of its position (`blit_fractional.hlsl`), with the
// bindings that file names: the picture at t0 and s0 of space 2, the uniform block
// at b0 of space 3.

#include "blit_fractional.hlsl"

float4 main(float2 uv : TEXCOORD0, float4 position : SV_Position) : SV_Target0 {
  return fitted(position.xy);
}
