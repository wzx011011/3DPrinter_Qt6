#version 440
#extension GL_GOOGLE_include_directive : require
#include "scene_lighting.glsl"

// B5-B: UV-check overlay fragment stage. Port of upstream
// resources/shaders/140/texture_displacement_uvcheck.fs, term for term:
//   mode 0 - Checker: a procedural checkerboard sampled at the layer's uv
//            (reconstructed in-shader for the triplanar family, per-corner
//            for the vertex-uv mappings). Even squares that stay square mean
//            a low-distortion unwrap; smear/shear reveals the stretch. The
//            same uv the bake samples.
//   mode 1 - Distortion heatmap: the per-triangle uv-area/surface-area ratio
//            remapped so 0.5 = ideal, blue -> green -> red (the extraction
//            carries it in the weight channel for UVCheck mode).
// Both lit with the shaded preview's cheap two-light diffuse so the surface
// still reads as 3D.

#define INTENSITY_CORRECTION 0.6
const vec3 LIGHT_TOP_DIR = vec3(-0.4574957, 0.4574957, 0.7624929);
#define LIGHT_TOP_DIFFUSE    (0.8 * INTENSITY_CORRECTION)
const vec3 LIGHT_FRONT_DIR = vec3(0.6985074, 0.1397015, 0.6985074);
#define LIGHT_FRONT_DIFFUSE  (0.3 * INTENSITY_CORRECTION)
#define INTENSITY_AMBIENT    0.3
const vec3 ZERO = vec3(0.0, 0.0, 0.0);

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;
  vec4 gizmoCenter;
  mat4 view;
};

// Same PreviewBlock layout as texture_displacement_shaded.frag (the pass
// binds one UBO for both pipelines; uvCheckMode rides shadingParams.z,
// checkerFreq shadingParams.w).
layout(std140, binding = 1) uniform PreviewBlock
{
  vec4 texAnchorData;    // xyz anchor (GL world) + hasPatchFrame (w)
  vec4 patchCenterData;  // xyz (GL frame) + projectionMode (w; -1 = vertex uv)
  vec4 patchAxisData;    // xyz (GL frame) + useVertexUv (w)
  vec4 heightParams;     // depth_mm, tiling_scale, rotation_rad, tex_aspect
  vec4 shadingParams;    // invert, midlevel, uvCheckMode, checkerFreq
  vec4 miscData;         // heightTexW, heightTexH, pad, pad
};

layout(location = 0) centroid in vec3 vWorldPos;
layout(location = 1) centroid in vec3 vEyePos;
layout(location = 2) centroid in float vWeight;
layout(location = 3) centroid in vec2 vVertexUv;

layout(location = 0) out vec4 fragColor;

void cylinderFrame(out vec3 up, out vec3 right, out vec3 fwd)
{
  up = (length(patchAxisData.xyz) > 1e-8) ? normalize(patchAxisData.xyz) : vec3(0.0, 0.0, 1.0);
  vec3 arbitrary = (abs(up.z) < 0.9) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
  right = normalize(cross(up, arbitrary));
  fwd = normalize(cross(up, right));
}

float boxFaceSign(float n) { return n >= 0.0 ? 1.0 : -1.0; }

vec2 projectionRaw(vec3 p, vec3 n)
{
  if (int(patchCenterData.w) == 1) {
    vec3 up, right, fwd;
    cylinderFrame(up, right, fwd);
    vec3 rel = p - patchCenterData.xyz;
    float x = dot(rel, right);
    float y = dot(rel, fwd);
    return vec2(atan(y, x) * sqrt(x * x + y * y), -dot(rel, up));
  }
  if (int(patchCenterData.w) == 2) {
    vec3 rel = p - patchCenterData.xyz;
    float radius = length(rel);
    if (radius < 1e-8)
      return vec2(0.0);
    vec3 dir = rel / radius;
    return vec2(atan(dir.y, dir.x), -asin(clamp(dir.z, -1.0, 1.0))) * radius;
  }
  vec3 an = abs(n);
  if (an.x >= an.y && an.x >= an.z)
    return vec2(boxFaceSign(n.x) * p.y, -p.z);
  if (an.y >= an.x && an.y >= an.z)
    return vec2(-boxFaceSign(n.y) * p.x, -p.z);
  return vec2(boxFaceSign(n.z) * p.x, -p.y);
}

vec2 projectUv(vec3 p, vec3 n)
{
  vec2 planar = projectionRaw(p, n);
  planar *= (heightParams.y > 1e-6) ? (1.0 / heightParams.y) : 1.0;
  float cs = cos(heightParams.z);
  float sn = sin(heightParams.z);
  vec2 r = vec2(planar.x * cs - planar.y * sn, planar.x * sn + planar.y * cs);
  r.y *= heightParams.w; // after the rotation, so it stays a rotation
  return r;
}

// Blue -> cyan -> green -> yellow -> red over t in [0,1].
vec3 heatmap(float t)
{
  t = clamp(t, 0.0, 1.0);
  return clamp(vec3(1.5 - abs(4.0 * t - 3.0),
                    1.5 - abs(4.0 * t - 2.0),
                    1.5 - abs(4.0 * t - 1.0)), 0.0, 1.0);
}

void main()
{
  vec3 eyeView = eyeViewDirection(mvp, vEyePos);
  // The camera view is rigid, so its transpose rotates the ray back to world space.
  vec3 viewDir = eyeView * mat3(view);
  vec3 triangleNormal = visibleSurfaceNormal(vWorldPos, viewDir);
  vec3 texPos = vWorldPos - texAnchorData.xyz;

  vec3 base;
  if (int(shadingParams.z) == 1) {
    // Distortion heatmap: the per-triangle uv-area/surface-area ratio, pre
    // remapped so 0.5 = ideal (the extraction folds the remap into the
    // weight channel for UVCheck mode).
    base = heatmap(vWeight);
  } else {
    vec2 uv = (patchAxisData.w > 0.5) ? vVertexUv : projectUv(texPos, triangleNormal);
    // Integrate the alternating square wave across each pixel footprint.
    // Its antiderivative is a period-two triangle wave, including negative UVs.
    vec2 c = uv * shadingParams.w;
    vec2 width = max(fwidth(c), vec2(1e-4));
    vec2 lo = abs(mod(c - 0.5 * width, 2.0) - 1.0);
    vec2 hi = abs(mod(c + 0.5 * width, 2.0) - 1.0);
    vec2 wave = clamp((lo - hi) / width, -1.0, 1.0);
    float check = 0.5 - 0.5 * wave.x * wave.y;
    // Two distinct greys + a faint tint on one set so orientation reads.
    base = mix(vec3(0.22, 0.23, 0.26), vec3(0.82, 0.83, 0.86), check);
  }

  vec3 eyeNormal = normalize(mat3(view) * triangleNormal);
  float intensity = INTENSITY_AMBIENT + max(dot(eyeNormal, LIGHT_TOP_DIR), 0.0) * LIGHT_TOP_DIFFUSE
                                        + max(dot(eyeNormal, LIGHT_FRONT_DIR), 0.0) * LIGHT_FRONT_DIFFUSE;
  fragColor = vec4(base * intensity, 1.0);
}
