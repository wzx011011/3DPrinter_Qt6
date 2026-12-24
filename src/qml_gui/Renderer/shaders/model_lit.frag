#version 440
#extension GL_GOOGLE_include_directive : require
#include "scene_lighting.glsl"

// Studio Satin PBR fragment shader for 3D bed_model frame, bedAxes, and
// preview lit toolpaths. Orients interpolated normals toward the viewer
// (fixing winding-flip artifacts without washing out shadows) and evaluates
// hemisphere ambient + GGX key/fill specular + Fresnel rim while keeping the
// print-volume boundary test and hotbed mixTarget=1 outer-rim lift intact.

layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vIntensity;
layout(location = 2) centroid in vec3 vWorldPos;
layout(location = 3) centroid in vec3 vEyeNormal;
layout(location = 4) centroid in vec3 vEyePos;
layout(location = 5) centroid in vec3 vWorldNormal;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;                 // offset 0
  vec4 gizmoCenter;         // offset 64
  mat4 view;                // offset 80
  float printVolumeType;
  float extruderHeight0;    // offset 148: per-extruder tint heights (flag>=1 active)
  float extruderHeight1;    // offset 152
  float extruderHeightFlag; // offset 156: 2.0 = tint active, 0.0 = single-extruder    // offset 144: 0 = rectangle, 1 = circle, <0 = ungated
  vec4 printVolumeXyData;   // offset 160: rect (minX, minZ, maxX, maxZ) / circle (cx, cz, radius, 0)
  vec2 printVolumeZData;    // offset 176: (zMin, zMax) on the Qt Y (height) axis
  float emissionFactor;     // offset 184
  float mixTarget;          // offset 188: 0.0 = outside -> ZERO, 1.0 = outside -> WHITE
  vec4 clippingPlane;       // offset 192: xyz=world normal, w=-offset (discard dot>0)
  vec4 overhangParams;      // offset 208: x=-cos(rad(angle)), y=active(>=0.5)
};

layout(location = 0) out vec4 fragColor;

const vec3 ZERO = vec3(0.0, 0.0, 0.0);
const vec3 WHITE = vec3(1.0, 1.0, 1.0);
const float PI = 3.14159265;

const vec3 KEY_DIR = normalize(vec3(-0.42, 0.62, 0.66));
const vec3 KEY_COLOR = vec3(1.00, 0.99, 0.97) * 0.84;
const vec3 FILL_DIR = normalize(vec3(0.72, 0.18, 0.58));
const vec3 FILL_COLOR = vec3(0.86, 0.92, 1.00) * 0.28;

const float ROUGHNESS_KEY = 0.38;
const float ROUGHNESS_FILL = 0.56;
const vec3 F0_SATIN = vec3(0.055, 0.055, 0.060);

float distributionGGX(float NdotH, float roughness, float variance)
{
  float a = roughness * roughness;
  float a2 = a * a + variance;
  float denom = NdotH * NdotH * (a2 - 1.0) + 1.0;
  return a2 / max(PI * denom * denom, 0.0001);
}

float geometrySmith(float NdotV, float NdotL, float roughness)
{
  float r = roughness + 1.0;
  float k = (r * r) * 0.125;
  float gv = NdotV / max(NdotV * (1.0 - k) + k, 0.0001);
  float gl = NdotL / max(NdotL * (1.0 - k) + k, 0.0001);
  return gv * gl;
}

vec3 fresnelSchlick(float cosTheta, vec3 F0)
{
  float f = pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
  return F0 + (1.0 - F0) * f;
}

vec3 evalCookTorranceSpec(vec3 N, vec3 V, vec3 L, float roughness, float variance)
{
  float NdotL = max(dot(N, L), 0.0);
  float NdotV = max(dot(N, V), 0.001);
  if (NdotL <= 0.0)
    return ZERO;
  vec3 H = normalize(V + L);
  float NdotH = max(dot(N, H), 0.0);
  float VdotH = max(dot(V, H), 0.0);
  float D = distributionGGX(NdotH, roughness, variance);
  float G = geometrySmith(NdotV, NdotL, roughness);
  vec3 F = fresnelSchlick(VdotH, F0_SATIN);
  return (D * G * F) / max(4.0 * NdotV * NdotL, 0.001) * NdotL;
}

void main()
{
  vec4 color = vColor;

  // Print-volume boundary test (gouraud.fs:250-263 / hotbed.fs:34-43).
  vec3 pv_check_min = ZERO;
  vec3 pv_check_max = ZERO;
  if (printVolumeType > -0.5 && printVolumeType < 0.5) {
    pv_check_min = vWorldPos.xyz - vec3(printVolumeXyData.x, printVolumeZData.x, printVolumeXyData.y);
    pv_check_max = vWorldPos.xyz - vec3(printVolumeXyData.z, printVolumeZData.y, printVolumeXyData.w);
  } else if (printVolumeType > 0.5) {
    float delta_radius = printVolumeXyData.z - distance(vWorldPos.xz, printVolumeXyData.xy);
    pv_check_min = vec3(delta_radius, vWorldPos.y - printVolumeZData.x, 0.0);
    pv_check_max = vec3(0.0, vWorldPos.y - printVolumeZData.y, 0.0);
  }
  const vec3 pvMixTarget = (mixTarget > 0.5) ? WHITE : ZERO;
  color.rgb = (any(lessThan(pv_check_min, ZERO)) || any(greaterThan(pv_check_max, ZERO)))
      ? mix(color.rgb, pvMixTarget, 0.3333)
      : color.rgb;

  // Per-extruder printable-height tint (pin gouraud.fs:285-290, Qt axes:
  // height is .y, bed depth is .z). Darkens the band only the taller
  // extruder reaches; flag 0 keeps single-extruder rendering identical.
  if (extruderHeightFlag >= 1.0 && printVolumeType > -0.5 && printVolumeType < 0.5) {
    vec3 eph_min = vWorldPos.xyz - vec3(printVolumeXyData.x, extruderHeight0, printVolumeXyData.y);
    vec3 eph_max = vWorldPos.xyz - vec3(printVolumeXyData.z, extruderHeight1, printVolumeXyData.w);
    bool in_band = all(greaterThan(eph_min, vec3(0.0))) && all(lessThan(eph_max, vec3(0.0)));
    color.rgb = in_band ? mix(color.rgb, ZERO, 0.7) : color.rgb;
  }

  vec3 V = eyeViewDirection(mvp, vEyePos);
  float enLen = length(vEyeNormal);
  vec3 N = (enLen > 0.00001) ? (vEyeNormal / enLen) : vec3(0.0, 0.0, 1.0);
  float wnLen = length(vWorldNormal);
  vec3 worldN = (wnLen > 0.00001) ? (vWorldNormal / wnLen) : vec3(0.0, 1.0, 0.0);
  // Derivatives must precede clipping and the two-sided sign change.
  float variance = pixelNormalVariance(N);
  if (dot(clippingPlane.xyz, clippingPlane.xyz) > 0.25
      && dot(vec4(vWorldPos, 1.0), clippingPlane) > 0.0) {
    discard;
  }

  if (dot(N, V) < 0.0) {
    N = -N;
    worldN = -worldN;
  }

  // Upstream gouraud.fs:254-265 slope/overhang highlight (Qt scene Y-up).
  if (overhangParams.y > 0.5) {
    if (vWorldPos.y < 0.1 && vWorldPos.y > -0.1) {
      color.rgb = vec3(0.73, 1.0, 1.0);
    } else if (worldN.y < overhangParams.x - 0.0001) {
      color.rgb = color.rgb * 0.5 + vec3(0.78, 0.0, 0.0) * 0.5;
    }
  }

  float hemi = clamp(worldN.y * 0.5 + 0.5, 0.0, 1.0);
  vec3 ambientColor = mix(vec3(0.16, 0.16, 0.19), vec3(0.40, 0.42, 0.46), hemi);
  vec3 shaded = color.rgb * ambientColor;

  float rawKey = dot(N, KEY_DIR);
  float keyDiff = max(rawKey, 0.0) * 0.90 + max(rawKey * 0.5 + 0.5, 0.0) * 0.10;
  vec3 keySpec = evalCookTorranceSpec(N, V, KEY_DIR, ROUGHNESS_KEY, variance);
  shaded += (color.rgb * keyDiff + keySpec * 1.10) * KEY_COLOR;

  float fillDiff = max(dot(N, FILL_DIR), 0.0);
  vec3 fillSpec = evalCookTorranceSpec(N, V, FILL_DIR, ROUGHNESS_FILL, variance);
  shaded += (color.rgb * fillDiff + fillSpec * 0.50) * FILL_COLOR;

  float NdotV = max(dot(N, V), 0.0);
  float rim = pow(1.0 - NdotV, 3.0) * smoothstep(-0.2, 0.7, worldN.y) * 0.14;
  shaded += vec3(0.90, 0.95, 1.00) * rim;

  shaded += color.rgb * emissionFactor;

  vec3 shoulder = shaded / (vec3(1.0) + max(shaded - vec3(0.88), ZERO) * 0.50);
  fragColor = vec4(shoulder, color.a);
}
