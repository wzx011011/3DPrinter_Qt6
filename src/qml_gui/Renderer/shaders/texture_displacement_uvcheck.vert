#version 440

// B5-B: UV-check overlay vertex stage (checker / distortion heatmap drawn
// over the painted patch). Port of upstream
// resources/shaders/140/texture_displacement_uvcheck.vs to the QRhi contract:
// the mesh arrives in rendered GL world space (PrepareSceneData carried the
// volume chain), and the P3N3T2 packing becomes explicit locations:
//   location 1 (uv)      - precomputed texture uv, valid when the extraction
//                          marked the layer as vertex-uv mapped
//   location 2 (weight)  - 1 for painted triangles (the extraction emits only
//                          painted triangles in UVCheck mode)

layout(location = 0) in vec3 position;
layout(location = 1) in vec2 vertexUv;
layout(location = 2) in float weight;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;
  vec4 gizmoCenter;
  mat4 view;
};

layout(location = 0) centroid out vec3 vWorldPos;
layout(location = 1) centroid out vec3 vEyePos;
layout(location = 2) centroid out float vWeight;
layout(location = 3) centroid out vec2 vVertexUv;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  gl_Position = mvp * vec4(position, 1.0);
  vWorldPos = position;
  vEyePos = (view * vec4(position, 1.0)).xyz;
  vWeight = weight;
  vVertexUv = vertexUv;
}
