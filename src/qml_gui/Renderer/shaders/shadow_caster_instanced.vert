#version 440

layout(location = 0) in vec3 position;

layout(location = 1) in vec4 iWorldCol0;
layout(location = 2) in vec4 iWorldCol1;
layout(location = 3) in vec4 iWorldCol2;
layout(location = 4) in vec4 iWorldCol3;
layout(location = 5) in vec4 iColor;

layout(std140, binding = 0) uniform ShadowCamBlock
{
  mat4 shadowProj;
  vec4 lightShear; // .xy = shear per mm of elevation along +X/+Z
};

layout(location = 0) out float vHeight;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  const mat4 worldMat = mat4(iWorldCol0, iWorldCol1, iWorldCol2, iWorldCol3);
  const vec3 worldPos = (worldMat * vec4(position, 1.0)).xyz;
  const float h = max(worldPos.y, 0.0);
  const float keepColor = iColor.a * 0.0;
  gl_Position = shadowProj * vec4(worldPos.x + lightShear.x * h,
                                  worldPos.z + lightShear.y * h,
                                  -h + keepColor,
                                  1.0);
  vHeight = h;
}
