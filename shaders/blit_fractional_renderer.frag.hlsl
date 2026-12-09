// The fitted picture's fragment stage for SDL's GPU renderer, set as a render
// state's fragment shader and drawn under the renderer's own textured vertex
// stage, whose outputs are a color, a texture coordinate and the position, in that
// order. Each pixel's color is `fitted` of its position (`blit_fractional.hlsl`):
// the renderer binds the drawn texture and its sampler at t0 and s0 of space 2 and
// pushes the state's uniform block at b0 of space 3.

#include "blit_fractional.hlsl"

float4 main(float4 color : COLOR0, float2 uv : TEXCOORD0, float4 position : SV_Position) : SV_Target0 {
  return fitted(position.xy);
}
