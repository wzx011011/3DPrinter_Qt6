#version 440

// O1 (TINT) batch 3A: lit translucent ghost-shell fragment stage for the
// legacy (non-chunked) preview ghost path. Upstream render_shells draws the
// shells lit (gouraud_light shader, emission 0.1) with alpha blending and
// depth write off (GCodeViewer.cpp:3411-3435); the flat model_tint.frag
// stays reserved for the pick thumbnail, which reads exact flat palette
// colors back from the render target and must never pick up lighting.
// Face normals derive in screen space from the world position derivatives
// (the legacy model VB carries no normal stream), matching
// model_instanced.frag.

layout(location = 0) in vec4 vColor;    // unused here
layout(location = 1) in vec3 vWorldPos;
layout(location = 2) in vec4 vTint;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;         // offset 0
  vec4 gizmoCenter; // offset 64
  mat4 view;        // offset 80
  float printVolumeType;
  float extruderHeight0;    // offset 148
  float extruderHeight1;    // offset 152
  float extruderHeightFlag; // offset 156
  vec4 printVolumeXyData;   // offset 160
  vec2 printVolumeZData;    // offset 176
  float emissionFactor;     // offset 184: shells render with 0.1 upstream
  float mixTarget;          // offset 188
};

layout(location = 0) out vec4 fragColor;

const vec3 KEY_DIR = normalize(vec3(-0.42, 0.62, 0.66));
const vec3 KEY_COLOR = vec3(1.00, 0.99, 0.97) * 0.84;
const vec3 FILL_DIR = normalize(vec3(0.72, 0.18, 0.58));
const vec3 FILL_COLOR = vec3(0.86, 0.92, 1.00) * 0.28;

void main()
{
  vec3 flatWorldN = cross(dFdx(vWorldPos), dFdy(vWorldPos));
  float nLen = length(flatWorldN);
  vec3 worldN = (nLen > 0.00001) ? (flatWorldN / nLen) : vec3(0.0, 1.0, 0.0);
  vec3 eyePos = (view * vec4(vWorldPos, 1.0)).xyz;
  vec3 V = normalize(-eyePos);
  vec3 N = normalize(mat3(view) * worldN);
  if (dot(N, V) < 0.0) {
    N = -N;
    worldN = -worldN;
  }

  vec3 color = vTint.rgb;
  float hemi = clamp(worldN.y * 0.5 + 0.5, 0.0, 1.0);
  vec3 ambientColor = mix(vec3(0.16, 0.16, 0.19), vec3(0.40, 0.42, 0.46), hemi);
  vec3 shaded = color * ambientColor;

  float rawKey = dot(N, KEY_DIR);
  float keyDiff = max(rawKey, 0.0) * 0.90 + max(rawKey * 0.5 + 0.5, 0.0) * 0.10;
  shaded += (color * keyDiff) * KEY_COLOR;

  float fillDiff = max(dot(N, FILL_DIR), 0.0);
  shaded += (color * fillDiff) * FILL_COLOR;

  // Upstream render_shells pins emission_factor to 0.1 for the shells.
  shaded += color * 0.1;

  fragColor = vec4(shaded, vTint.a);
}
