#version 440

// Studio Satin PBR fragment shader paired with gcode_instanced.vert.
// Shares exact CameraBlock layout and print-volume boundary evaluation with model_lit.frag.

layout(location = 0) in vec4 vColor;
layout(location = 1) flat in vec4 vBead;
// Keep MSAA interpolation inside covered triangles. Tiny bead flanks
// often cover a sample without covering the pixel centre.
layout(location = 2) centroid in vec3 vWorldPos;
layout(location = 3) centroid in vec3 vWorldNormal;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;                 // offset 0
  vec4 gizmoCenter;         // offset 64
  mat4 view;                // offset 80
  float printVolumeType;
  float extruderHeight0;    // offset 148: per-extruder tint heights (flag>=1 active)
  float extruderHeight1;    // offset 152
  float extruderHeightFlag; // offset 156: 2.0 = tint active, 0.0 = single-extruder    // offset 144
  vec4 printVolumeXyData;   // offset 160
  vec2 printVolumeZData;    // offset 176
  float emissionFactor;     // offset 184
  float mixTarget;          // offset 188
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

float distributionGGX(float NdotH, float roughness)
{
  float a = roughness * roughness;
  float a2 = a * a;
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

vec3 evalCookTorranceSpec(vec3 N, vec3 V, vec3 L, float roughness)
{
  float NdotL = max(dot(N, L), 0.0);
  float NdotV = max(dot(N, V), 0.001);
  if (NdotL <= 0.0)
    return ZERO;
  vec3 H = normalize(V + L);
  float NdotH = max(dot(N, H), 0.0);
  float VdotH = max(dot(V, H), 0.0);
  float D = distributionGGX(NdotH, roughness);
  float G = geometrySmith(NdotV, NdotL, roughness);
  vec3 F = fresnelSchlick(VdotH, F0_SATIN);
  return (D * G * F) / max(4.0 * NdotV * NdotL, 0.001) * NdotL;
}

void main()
{
  vec4 color = vColor;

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

  // A pixel may cover several layers. MSAA resolves their coverage but
  // shades each triangle only once, aliasing the alternating top/flank
  // normals into rings. Filter the lighting before sampling that profile.
  vec3 clipW = vec3(mvp[0].w, mvp[1].w, mvp[2].w);
  vec3 V = dot(clipW, clipW) > 0.0 ? normalize(-(view * vec4(vWorldPos, 1.0)).xyz) : vec3(0.0, 0.0, 1.0);
  vec3 ray = V * mat3(view);
  vec3 side = vec3(vBead.x, 0.0, vBead.y);
  vec2 facing = vec2(ray.y, dot(ray, side));
  // Project the elliptical section across the path. Seen from above its
  // pitch is the bead width, from the side it is the layer height.
  vec2 diameter = vBead.zw * gl_FragCoord.w;
  float crossSq = dot(facing, facing);
  float pitch = crossSq > 1e-6 ? length(diameter * facing) * inversesqrt(crossSq)
                               : min(diameter.x, diameter.y);
  // Below Nyquist use one broad diffuse response for the entire section.
  // Restore full PBR once each rounded shoulder (~22% of width) spans a pixel.
  // On a steep curved wall viewed from above only the outer shoulder
  // may be visible. Its grazing facets can still be subpixel even when
  // the full width is resolved. Account for that foreshortening as well.
  float detail = smoothstep(2.0, 5.0, pitch * abs(dot(vWorldNormal, ray)));
  vec3 filtered = ZERO;
  if (detail < 1.0) {
    // Project the view onto the section plane. Leaving this vector
    // unnormalised fades directional contrast smoothly at end-on joins.
    vec3 meanN = mat3(view) * (side * facing.y + vec3(0.0, facing.x, 0.0));
    float diffuse = 0.50 + 0.60 * max(dot(meanN, KEY_DIR), 0.0)
                         + 0.18 * max(dot(meanN, FILL_DIR), 0.0);
    filtered = color.rgb * (diffuse + emissionFactor);
    if (detail == 0.0) {
      fragColor = vec4(filtered, color.a);
      return;
    }
  }

  float wnLen = length(vWorldNormal);
  vec3 worldN = (wnLen > 0.00001) ? (vWorldNormal / wnLen) : vec3(0.0, 1.0, 0.0);
  // Transform the interpolated normal once per resolved fragment. The
  // rigid view matrix preserves its length. No duplicate eye-space varyings.
  vec3 N = mat3(view) * worldN;
  if (dot(N, V) < 0.0) {
    N = -N;
    worldN = -worldN;
  }

  float hemi = clamp(worldN.y * 0.5 + 0.5, 0.0, 1.0);
  vec3 ambientColor = mix(vec3(0.16, 0.16, 0.19), vec3(0.40, 0.42, 0.46), hemi);
  vec3 shaded = color.rgb * ambientColor;

  float rawKey = dot(N, KEY_DIR);
  float keyDiff = max(rawKey, 0.0) * 0.90 + max(rawKey * 0.5 + 0.5, 0.0) * 0.10;
  vec3 keySpec = evalCookTorranceSpec(N, V, KEY_DIR, ROUGHNESS_KEY);
  shaded += (color.rgb * keyDiff + keySpec * 1.10) * KEY_COLOR;

  float fillDiff = max(dot(N, FILL_DIR), 0.0);
  vec3 fillSpec = evalCookTorranceSpec(N, V, FILL_DIR, ROUGHNESS_FILL);
  shaded += (color.rgb * fillDiff + fillSpec * 0.50) * FILL_COLOR;

  float NdotV = max(dot(N, V), 0.0);
  float rim = pow(1.0 - NdotV, 3.0) * smoothstep(-0.2, 0.7, worldN.y) * 0.14;
  shaded += vec3(0.90, 0.95, 1.00) * rim;

  shaded += color.rgb * emissionFactor;

  vec3 shoulder = shaded / (vec3(1.0) + max(shaded - vec3(0.88), ZERO) * 0.50);
  fragColor = vec4(mix(filtered, shoulder, detail), color.a);
}
