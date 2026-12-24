#version 440

layout(location = 0) in vec3 position;
// Batch 4B: crease-aware smooth vertex normal from the interleaved
// {pos.xyz, normal.xyz} chunk stream (binding 0, 24-byte stride). A zero
// normal makes the fragment stage fall back to the derivative face normals.
layout(location = 7) in vec3 iNormal;

// Per-instance 96-byte ModelGpuInstance (4 column vectors of QMatrix4x4 +
// RGBA color + params vec4)
layout(location = 1) in vec4 iWorldCol0;
layout(location = 2) in vec4 iWorldCol1;
layout(location = 3) in vec4 iWorldCol2;
layout(location = 4) in vec4 iWorldCol3;
layout(location = 5) in vec4 iColor;
layout(location = 6) in vec4 iParams;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;         // offset 0
  vec4 gizmoCenter; // offset 64
  mat4 view;        // offset 80
};

layout(location = 0) out vec4 vColor;
layout(location = 1) centroid out vec3 vWorldPos;
layout(location = 2) centroid out vec3 vWorldNormal;
layout(location = 3) out vec4 vParams;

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
  vParams = iParams;
  // Normal matrix = transpose(inverse(upper-3x3)): non-uniform instance
  // scales shade accurately (a stretched sphere still shades like a sphere).
  // glslang folds this per shader stage; the cost is per-vertex ALU only.
  const mat3 normalMat = transpose(inverse(mat3(worldMat)));
  vWorldNormal = normalMat * iNormal;
}
