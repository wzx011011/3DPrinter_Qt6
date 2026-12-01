#version 440

// Offscreen directional top-down height-map shadow caster for Prepare/Assemble
// models. Captures closest caster height above the bed in R (occupancy) and G
// (normalized height) so ground_shadow.frag can synthesize contact-hardening
// soft shadows.

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;

layout(std140, binding = 0) uniform ShadowCamBlock
{
  mat4 shadowProj;
  vec4 lightShear; // .xy = shear per mm of elevation along +X/+Z
};

layout(std140, binding = 1) uniform BatchBlock
{
  mat4 batchMatrix;
};

layout(location = 0) out float vHeight;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  vec3 worldPos = (batchMatrix * vec4(position, 1.0)).xyz;
  float h = max(worldPos.y, 0.0);
  // Keep unused vertex attribute referenced safely across all QRhi backends.
  float keepColor = color.a * 0.0;
  gl_Position = shadowProj * vec4(worldPos.x + lightShear.x * h,
                                  worldPos.z + lightShear.y * h,
                                  -h + keepColor,
                                  1.0);
  vHeight = h;
}
