#version 440
#extension GL_GOOGLE_include_directive : require
#include "scene_lighting.glsl"

// B5-B: texture-displacement SHADED preview, fragment stage. Port of upstream
// resources/shaders/140/texture_displacement_shaded.fs, term for term where
// it matters:
//   - the analytic relief shading (central-difference height gradient over
//     the layer's projection, uv->mm scale via tiling_scale + tex_aspect,
//     rotation carried back into the projection axes),
//   - the parallax occlusion march on the reconstructed-uv path (24 steps,
//     interpolated hit, skipped under half a texel of sweep),
//   - the Mikkelsen surface-gradient path for the precomputed-uv projections
//     (LSCM / ModelUV / ViewProjected arrive with per-corner UVs),
//   - the two-light gouraud constants (LIGHT_TOP/FRONT, INTENSITY_AMBIENT).
// Deltas, both deliberate:
//   - the geometry is the TRUE displaced preview (build_texture_displacement
//     output, TextureDisplacementService) rather than upstream's fast
//     shader-displaced base surface, so the parallax amp is applied to the
//     *shading only* (the march still runs, keeping the relief's parallax,
//     but the march starts from the already-displaced shell top via
//     depthScale -- the shell is [0, depth_mm] around the displaced surface,
//     half of what upstream sweeps, and the pattern still slides correctly
//     under camera orbit).
//   - the printable-palette colour machinery (64-entry Lab palette +
//     colour texture) is ported: palette_count > 0 quantizes the source
//     colour into the active filament palette; count == 0 keeps the neutral
//     volume albedo exactly as upstream.

#define INTENSITY_CORRECTION 0.6
#define PARALLAX_STEPS 24
#define H_AT(uv) textureLod(heightTex, uv, heightLod).r

const vec3 LIGHT_TOP_DIR = vec3(-0.4574957, 0.4574957, 0.7624929);
#define LIGHT_TOP_DIFFUSE    (0.8 * INTENSITY_CORRECTION)
#define LIGHT_TOP_SPECULAR   (0.125 * INTENSITY_CORRECTION)
#define LIGHT_TOP_SHININESS  20.0
const vec3 LIGHT_FRONT_DIR = vec3(0.6985074, 0.1397015, 0.6985074);
#define LIGHT_FRONT_DIFFUSE  (0.3 * INTENSITY_CORRECTION)
#define INTENSITY_AMBIENT    0.3
const vec3 ZERO = vec3(0.0, 0.0, 0.0);
// GLVolume::NEUTRAL_COLOR, the albedo upstream previews with when no colour
// palette is active.
const vec3 NEUTRAL_ALBEDO = vec3(0.6, 0.6, 0.6);

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;
  vec4 gizmoCenter;
  mat4 view;
};

// std140 PreviewBlock -- laid out by PrepareSceneData::
// TexturePreviewUniformBlock (see the extraction for the field mapping).
layout(std140, binding = 1) uniform PreviewBlock
{
  vec4 texAnchorData;    // xyz anchor (GL world) + hasPatchFrame (w)
  vec4 patchCenterData;  // xyz (GL frame) + projectionMode (w; -1 = vertex uv)
  vec4 patchAxisData;    // xyz (GL frame) + useVertexUv (w)
  vec4 heightParams;     // depth_mm, tiling_scale, rotation_rad, tex_aspect
  vec4 shadingParams;    // invert, midlevel, uvCheckMode(unused here), checkerFreq(unused)
  vec4 miscData;         // heightTexW, heightTexH, pad, pad
};

layout(binding = 2) uniform sampler2D heightTex;

// Colour mapping: upstream texture_displacement_shaded.fs's palette_count > 0
// path. binding 3 = 64 vec4 palette entries + count; binding 4 = RGB source.
layout(std140, binding = 3) uniform PaletteBlock
{
  vec4 palette[64];
  float palette_count;
  float pad0, pad1, pad2;
};

layout(binding = 4) uniform sampler2D colorTex;

vec3 srgbToLab(vec3 c)
{
  vec3 lo = c / 12.92;
  vec3 hi = pow((c + 0.055) / 1.055, vec3(2.4));
  vec3 lin = mix(lo, hi, step(vec3(0.04045), c));
  vec3 xyz = mat3(0.4124564, 0.3575761, 0.1804375,
                  0.2126729, 0.7151522, 0.0721750,
                  0.0193339, 0.1191920, 0.9503041) * lin;
  xyz /= vec3(0.95047, 1.0, 1.08883);
  vec3 f = mix(xyz * (24389.0 / 27.0) / 116.0 + 16.0 / 116.0,
               pow(max(xyz, vec3(1e-8)), vec3(1.0 / 3.0)),
               step(vec3(216.0 / 24389.0), xyz));
  return vec3(116.0 * f.y - 16.0, 500.0 * (f.x - f.y), 200.0 * (f.y - f.z));
}

int nearestPaletteEntry(vec3 rgb)
{
  vec3 labSample = srgbToLab(rgb);
  int best = 0;
  float bestDist = 1e20;
  int count = int(palette_count);
  for (int i = 0; i < count; ++i) {
    vec3 d = labSample - srgbToLab(palette[i].rgb);
    float dist = dot(d, d);
    if (dist < bestDist) { bestDist = dist; best = i; }
  }
  return best;
}

layout(location = 0) centroid in vec3 vWorldPos;
layout(location = 1) centroid in vec3 vEyePos;
layout(location = 2) centroid in float vWeight;
layout(location = 3) centroid in vec2 vVertexUv;

layout(location = 0) out vec4 fragColor;

// The cylinder's own frame, right handed, exactly as the bake builds it
// (libslic3r project_cylindrical / upstream cylinder_frame).
void cylinderFrame(out vec3 up, out vec3 right, out vec3 fwd)
{
  up = (length(patchAxisData.xyz) > 1e-8) ? normalize(patchAxisData.xyz) : vec3(0.0, 0.0, 1.0);
  vec3 arbitrary = (abs(up.z) < 0.9) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
  right = normalize(cross(up, arbitrary));
  fwd = normalize(cross(up, right));
}

float boxFaceSign(float n) { return n >= 0.0 ? 1.0 : -1.0; }

// Term for term the bake's project_planar / project_cylindrical /
// project_spherical, in the GL world frame (a rigid transform of the bake
// frame, so the projections transform through unchanged).
vec2 projectionRaw(vec3 p, vec3 n)
{
  if (int(patchCenterData.w) == 1) { // Cylindrical
    vec3 up, right, fwd;
    cylinderFrame(up, right, fwd);
    vec3 rel = p - patchCenterData.xyz;
    float x = dot(rel, right);
    float y = dot(rel, fwd);
    return vec2(atan(y, x) * sqrt(x * x + y * y), -dot(rel, up));
  }
  if (int(patchCenterData.w) == 2) { // Spherical
    vec3 rel = p - patchCenterData.xyz;
    float radius = length(rel);
    if (radius < 1e-8)
      return vec2(0.0);
    vec3 dir = rel / radius;
    return vec2(atan(dir.y, dir.x), -asin(clamp(dir.z, -1.0, 1.0))) * radius;
  }
  // Triplanar: drop the dominant normal axis; v negated so the image's first
  // row sits on top, u flipped on the far side so shared edges don't mirror.
  vec3 an = abs(n);
  if (an.x >= an.y && an.x >= an.z)
    return vec2(boxFaceSign(n.x) * p.y, -p.z);
  if (an.y >= an.x && an.y >= an.z)
    return vec2(-boxFaceSign(n.y) * p.x, -p.z);
  return vec2(boxFaceSign(n.z) * p.x, -p.y);
}

void projectionAxes(vec3 p, vec3 n, out vec3 t, out vec3 b, out vec2 unitsPerMm)
{
  unitsPerMm = vec2(1.0, 1.0);
  if (int(patchCenterData.w) == 1) {
    vec3 up, right, fwd;
    cylinderFrame(up, right, fwd);
    vec3 rel = p - patchCenterData.xyz;
    vec2 xy = vec2(dot(rel, right), dot(rel, fwd));
    float r = length(xy);
    t = (r > 1e-6) ? (fwd * xy.x - right * xy.y) / r : right;
    b = -up;
    return;
  }
  if (int(patchCenterData.w) == 2) {
    vec3 rel = p - patchCenterData.xyz;
    float r = length(rel);
    vec3 dir = (r > 1e-8) ? rel / r : vec3(0.0, 0.0, 1.0);
    float c = length(dir.xy);
    t = (c > 1e-6) ? vec3(-dir.y, dir.x, 0.0) / c : vec3(1.0, 0.0, 0.0);
    b = -cross(dir, t);
    unitsPerMm = vec2(1.0 / max(c, 1e-3), 1.0);
    return;
  }
  vec3 an = abs(n);
  if (an.x >= an.y && an.x >= an.z) {
    t = vec3(0.0, boxFaceSign(n.x), 0.0);
    b = vec3(0.0, 0.0, -1.0);
  } else if (an.y >= an.x && an.y >= an.z) {
    t = vec3(-boxFaceSign(n.y), 0.0, 0.0);
    b = vec3(0.0, 0.0, -1.0);
  } else {
    t = vec3(boxFaceSign(n.z), 0.0, 0.0);
    b = vec3(0.0, -1.0, 0.0);
  }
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

void main()
{
  vec3 eyeView = eyeViewDirection(mvp, vEyePos);
  // The camera view is rigid, so its transpose rotates the ray back to world space.
  vec3 viewDir = eyeView * mat3(view);
  vec3 triangleNormal = visibleSurfaceNormal(vWorldPos, viewDir);
  vec3 texPos = vWorldPos - texAnchorData.xyz;

  vec2 uv = vec2(0.0);
  const float depthMm = heightParams.x;
  const float invert = shadingParams.x;
  const float midlevel = shadingParams.y;
  vec2 heightTexel = (miscData.x > 0.0 && miscData.y > 0.0)
                         ? vec2(1.0 / miscData.x, 1.0 / miscData.y)
                         : vec2(0.0);

  if (patchAxisData.w > 0.5) {
    // Precomputed-uv path (LSCM / ModelUV / ViewProjected): Mikkelsen's
    // surface-gradient normal mapping off the sampled height's screen-space
    // derivatives -- scale-exact with no uv->mm assumption.
    uv = vVertexUv;
    float h = texture(heightTex, uv).r;
    float k = (invert > 0.5 ? -1.0 : 1.0) * depthMm * clamp(vWeight, 0.0, 1.0);
    vec3 sigmaS = dFdx(vWorldPos);
    vec3 sigmaT = dFdy(vWorldPos);
    vec3 r1 = cross(sigmaT, triangleNormal);
    vec3 r2 = cross(triangleNormal, sigmaS);
    float det = dot(sigmaS, r1);
    float dHdx = k * dFdx(h);
    float dHdy = k * dFdy(h);
    if (abs(det) > 1e-12)
      triangleNormal = normalize(triangleNormal - (dHdx * r1 + dHdy * r2) / det);
  } else if (vWeight > 0.0 && heightTexel.x > 0.0) {
    // Reconstructed-uv path: parallax march, then analytic gradient.
    vec3 t, b;
    vec2 unitsPerMm;
    projectionAxes(texPos, triangleNormal, t, b, unitsPerMm);
    float amp = (invert > 0.5 ? -1.0 : 1.0) * depthMm * clamp(vWeight, 0.0, 1.0);
    float vDotN = dot(viewDir, triangleNormal);
    vec2 baseUv = projectUv(texPos, triangleNormal);

    // Freeze the footprint before the non-uniform march. At grazing
    // angles sampling level zero here aliases even if the final normal is filtered.
    vec2 dx = dFdx(baseUv) * miscData.xy;
    vec2 dy = dFdy(baseUv) * miscData.xy;
    float heightLod = 0.5 * log2(max(1.0, max(dot(dx, dx), dot(dy, dy))));

    // The displaced preview already carries the bake's relief, so the march
    // only sweeps the shading shell around it (see the header delta note).
    float hEndA = amp * (0.0 - midlevel);
    float hEndB = amp * (1.0 - midlevel);
    float hHi = max(hEndA, hEndB);
    float hLo = min(hEndA, hEndB);
    float sweep = length(viewDir - triangleNormal * vDotN) * (hHi - hLo) / max(vDotN, 1e-4);
    uv = baseUv;
    if (vDotN > 0.05 && sweep > 0.5 * heightParams.y * heightTexel.x) {
      float s = hHi / vDotN;
      float ds = (hHi - hLo) / (vDotN * float(PARALLAX_STEPS));
      vec2 prevUv = projectUv(texPos + viewDir * s, triangleNormal);
      float prevGap = hHi - amp * (H_AT(prevUv) - midlevel);
      for (int i = 0; i < PARALLAX_STEPS; ++i) {
        s -= ds;
        vec2 curUv = projectUv(texPos + viewDir * s, triangleNormal);
        float gap = s * vDotN - amp * (H_AT(curUv) - midlevel);
        if (gap <= 0.0) {
          uv = mix(prevUv, curUv, clamp(prevGap / max(prevGap - gap, 1e-6), 0.0, 1.0));
          break;
        }
        prevUv = curUv;
        prevGap = gap;
      }
    }
    float hL = H_AT(uv - vec2(heightTexel.x, 0.0));
    float hR = H_AT(uv + vec2(heightTexel.x, 0.0));
    float hD = H_AT(uv - vec2(0.0, heightTexel.y));
    float hU = H_AT(uv + vec2(0.0, heightTexel.y));
    vec2 dhDuv = vec2((hR - hL) / (2.0 * heightTexel.x), (hU - hD) / (2.0 * heightTexel.y));
    float invTiling = (heightParams.y > 1e-6) ? (1.0 / heightParams.y) : 1.0;
    float amplitude = (invert > 0.5 ? -1.0 : 1.0) * depthMm * invTiling * clamp(vWeight, 0.0, 1.0);
    float cs = cos(heightParams.z);
    float sn = sin(heightParams.z);
    vec2 g = vec2(dhDuv.x, dhDuv.y * heightParams.w);
    vec2 slope = amplitude * vec2(g.x * cs + g.y * sn, -g.x * sn + g.y * cs) * unitsPerMm;
    vec3 gradient = slope.x * t + slope.y * b;
    gradient -= triangleNormal * dot(triangleNormal, gradient);
    triangleNormal = normalize(triangleNormal - gradient);
  }

  vec3 eyeNormal = normalize(mat3(view) * triangleNormal);
  float NdotL = max(dot(eyeNormal, LIGHT_TOP_DIR), 0.0);
  vec2 intensity = vec2(0.0);
  intensity.x = INTENSITY_AMBIENT + NdotL * LIGHT_TOP_DIFFUSE;
  intensity.y = LIGHT_TOP_SPECULAR * pow(max(dot(eyeView, reflect(-LIGHT_TOP_DIR, eyeNormal)), 0.0), LIGHT_TOP_SHININESS);
  NdotL = max(dot(eyeNormal, LIGHT_FRONT_DIR), 0.0);
  intensity.x += NdotL * LIGHT_FRONT_DIFFUSE;

  // Upstream palette_count > 0: quantize the source image colour into the
  // active filament palette so the preview shows what the bake will print.
  vec3 albedo = NEUTRAL_ALBEDO;
  if (palette_count > 0.0 && vWeight > 0.0) {
    vec3 src = texture(colorTex, uv).rgb;
    if (dot(src, src) > 1e-6)
      albedo = palette[nearestPaletteEntry(src)].rgb;
  }
  fragColor = vec4(vec3(intensity.y) + albedo * intensity.x, 1.0);
}
