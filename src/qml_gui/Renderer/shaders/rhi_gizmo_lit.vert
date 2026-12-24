#version 440

// Batch 4B: lit gizmo vertex shader. Same displacement as rhi_gizmo.vert
// (world_pos = aPos * gizmoScale + gizmoCenter) but for the SOLID triangle
// grabber bodies, which gain:
//   - a per-vertex handle id (binding 1, Float4 parallel stream baked by
//     uploadGizmoBuffer) so hover/drag recolor resolves per grabber without
//     rebuilding the static buffer (upstream Grabber hover_id semantics,
//     GLGizmoBase.cpp),
//   - the world position for the fragment stage's flat-face normal.
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 2) in vec4 handleId;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;         // offset 0
  vec4 gizmoCenter; // offset 64 (center.xyz, scale.w)
  mat4 view;        // offset 80
  float printVolumeType;    // offset 144 (unused here)
  float extruderHeight0;    // offset 148
  float extruderHeight1;    // offset 152
  float extruderHeightFlag; // offset 156
  vec4 printVolumeXyData;   // offset 160
  vec2 printVolumeZData;    // offset 176
  float emissionFactor;     // offset 184
  float mixTarget;          // offset 188
  vec4 clippingPlane;       // offset 192
  vec4 overhangParams;      // offset 208
  vec4 gizmoFx;             // offset 224: x = hovered handle id,
                            //              y = dragged handle id
};

layout(location = 0) out vec4 vColor;
layout(location = 1) centroid out vec3 vWorldPos;
layout(location = 2) out vec4 vHandleId;
layout(location = 3) out vec4 vGizmoFx;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  vec3 worldPos = position * gizmoCenter.w + gizmoCenter.xyz;
  gl_Position = mvp * vec4(worldPos, 1.0);
  vColor = color;
  vWorldPos = worldPos;
  vHandleId = handleId;
  vGizmoFx = gizmoFx;
}
