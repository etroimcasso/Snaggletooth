// One triangle that covers the whole render target, for a fragment stage that
// draws from each pixel's own position. It takes no vertex buffer: three vertices
// are drawn and each is placed from its index, at texture coordinates (0, 0),
// (2, 0) and (0, 2), with (0, 0) at the target's top-left corner. The part of the
// triangle past the target is clipped, and a viewport set on the pass holds the
// drawing to a rectangle of the target.
//
// The fitted picture's pipeline draws `blit_fractional.frag.hlsl` under it.

struct Output {
  float2 uv : TEXCOORD0;
  float4 position : SV_Position;
};

Output main(uint index : SV_VertexID) {
  Output output;
  output.uv = float2((index << 1) & 2, index & 2);
  output.position = float4(output.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
  return output;
}
