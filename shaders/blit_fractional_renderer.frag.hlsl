// The fitted picture's fragment stage for SDL's GPU renderer, set as a render
// state's fragment shader and drawn under the renderer's own textured vertex
// stage, whose outputs are a color, a texture coordinate and the position, in that
// order. Each pixel's color is `fitted` of its position (`blit_fractional.hlsl`):
// the renderer binds the drawn texture and its sampler at t0 and s0 of space 2 and
// pushes the state's uniform block at b0 of space 3.
//
// The inputs carry the names SDL's compiled vertex stage gives its outputs,
// `TEXCOORD0` for the color and `TEXCOORD1` for the coordinate: Direct3D 12 joins
// the two stages by name and refuses the pipeline where a name differs, while
// Vulkan and Metal join them by order.

#include "blit_fractional.hlsl"

float4 main(float4 color : TEXCOORD0, float2 uv : TEXCOORD1, float4 position : SV_Position) : SV_Target0 {
  return fitted(position.xy);
}
