#version 440

layout(location = 0) in vec3 position;

// Per-instance 80-byte ModelGpuInstance (4 column vectors of QMatrix4x4 + RGBA color)
layout(location = 1) in vec4 iWorldCol0;
layout(location = 2) in vec4 iWorldCol1;
layout(location = 3) in vec4 iWorldCol2;
layout(location = 4) in vec4 iWorldCol3;
layout(location = 5) in vec4 iColor;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;         // offset 0
  vec4 gizmoCenter; // offset 64
  mat4 view;        // offset 80
};

layout(location = 0) out vec4 vColor;
layout(location = 1) out vec3 vWorldPos;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  const mat4 worldMat = mat4(iWorldCol0, iWorldCol1, iWorldCol2, iWorldCol3);
  const vec3 worldPos = (worldMat * vec4(position, 1.0)).xyz;
  gl_Position = mvp * vec4(worldPos, 1.0);
  vColor = iColor;
  vWorldPos = worldPos;
}
