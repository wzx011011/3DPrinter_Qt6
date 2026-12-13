#version 440

// Batch 4B: lit gizmo fragment shader for the SOLID grabber bodies (move
// cones, rotate rings, scale +-axis boxes + uniform corners). Upstream
// renders grabbers through gouraud_light (GLGizmoScale3D::on_render :364,
// GLGizmoMove3D, GLGizmoRotate grabber) -- a directional-lit body that reads
// cleanly as a 3D object. QRhi has no normal stream on the gizmo soup, so
// the face normal comes from screen-space derivatives of the world position
// (same mechanism the model P3 pipeline uses), oriented toward the viewer.
//
// Hover/drag recolor: upstream recolors the hovered grabber with
// AXES_HOVER_COLOR (axis color x ~1.2-1.4, GLGizmoBase.cpp:57-61) and the
// dragged one with DEFAULT_DRAG_COLOR (white); uniform corners hover to
// GRABBER_UNIFORM_HOVER_COL. Both ride the shared CameraBlock's gizmoFx
// vec4 against the per-vertex handle id -- a UBO swap per frame, never a
// buffer rebuild.
layout(location = 0) in vec4 vColor;
layout(location = 1) in vec3 vWorldPos;
layout(location = 2) in vec4 vHandleId;
layout(location = 3) in vec4 vGizmoFx;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;
  vec4 gizmoCenter;
  mat4 view;
};

layout(location = 0) out vec4 fragColor;

const vec3 KEY_DIR = normalize(vec3(-0.42, 0.62, 0.66)); // model shader key light
const vec3 FILL_DIR = normalize(vec3(0.72, 0.18, 0.58));

void main()
{
  // Flat face normal from derivatives transformed into eye space so both the
  // two-sided viewer flip and the camera-relative KEY_DIR/FILL_DIR studio
  // lighting stay consistent with model_instanced.frag / model_tint_lit.frag.
  vec3 worldN = cross(dFdx(vWorldPos), dFdy(vWorldPos));
  float len = length(worldN);
  worldN = (len > 0.00001) ? (worldN / len) : vec3(0.0, 1.0, 0.0);
  vec3 eyePos = (view * vec4(vWorldPos, 1.0)).xyz;
  vec3 V = normalize(-eyePos);
  vec3 N = normalize(mat3(view) * worldN);
  if (dot(N, V) < 0.0)
    N = -N;

  float keyDiff = max(dot(N, KEY_DIR), 0.0);
  float fillDiff = max(dot(N, FILL_DIR), 0.0);
  // Upstream gouraud_light body shading: strong ambient floor + directional
  // lift so 3D arrows/cubes keep their silhouette at every orbit angle.
  vec3 lit = vColor.rgb * (0.68 + 0.32 * keyDiff + 0.14 * fillDiff);

  const float handleId = vHandleId.x;
  if (vGizmoFx.y > 0.5 && abs(handleId - vGizmoFx.y) < 0.5) {
    // Dragged grabber: DEFAULT_DRAG_COLOR white.
    lit = mix(lit, vec3(1.0, 1.0, 1.0), 0.75);
  } else if (vGizmoFx.x > 0.5 && abs(handleId - vGizmoFx.x) < 0.5) {
    // Hovered grabber: brightened toward the upstream hover tone (warm
    // yellow lift, the yellow/brightened hover the transform gizmos use).
    lit = mix(lit, vec3(1.0, 0.92, 0.30), 0.6);
  }

  fragColor = vec4(lit, vColor.a);
}
