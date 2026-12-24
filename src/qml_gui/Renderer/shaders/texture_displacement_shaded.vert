#version 440

// B5-B: texture-displacement SHADED preview, vertex stage. Port of upstream
// resources/shaders/140/texture_displacement_shaded.vs to the QRhi pipeline
// contract:
//   - CameraBlock (binding 0) is the shared viewport UBO (the prefix matches
//     model_lit's declaration; only mvp + view are consumed).
//   - Vertices arrive ALREADY in rendered GL world space (PrepareSceneData
//     carried the volume chain), so there is no volume_world_matrix uniform.
//   - Vertex layout: location 0 = world position (3f), 1 = texture uv (2f),
//     2 = paint weight (1f). The upstream P3N3T2 packing put the weight in
//     normal.x and the precomputed uv in tex_coord; the flat expansion lives
//     in PrepareSceneData::extractTexturePreviewVertices now.

layout(location = 0) in vec3 position;
layout(location = 1) in vec2 vertexUv;
layout(location = 2) in float weight;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;         // offset 0
  vec4 gizmoCenter; // offset 64 (unused here)
  mat4 view;        // offset 80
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
