#version 440

// Studio PBR Plastic fragment shader (indexed volume-local model path).
// Reconstructs geometric face normal via screen-space derivatives, orients it
// outward toward the camera (invariant to Metal/D3D11/GL dFdy sign & STL
// winding without washing out shadowed faces), and shades with 3-point studio
// GGX microfacet PBR + hemisphere sky/ground ambient + subtle bed-contact AO +
// Fresnel rim light. Preserves exact CameraBlock UBO layout, print-volume
// boundary test, and emissionFactor hover/selection glow.

layout(location = 0) in vec4 vColor;
layout(location = 1) in vec3 vWorldPos;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;                 // offset 0
  vec4 gizmoCenter;         // offset 64
  mat4 view;                // offset 80
  float printVolumeType;
  float extruderHeight0;    // offset 148: per-extruder tint heights (flag>=1 active)
  float extruderHeight1;    // offset 152
  float extruderHeightFlag; // offset 156: 2.0 = tint active, 0.0 = single-extruder    // offset 144: 0 = rectangle, 1 = circle, <0 = ungated
  vec4 printVolumeXyData;   // offset 160
  vec2 printVolumeZData;    // offset 176
  float emissionFactor;     // offset 184
  float mixTarget;          // offset 188
  vec4 clippingPlane;       // offset 192: xyz=world normal, w=-offset (discard dot>0)
  vec4 overhangParams;      // offset 208: x=-cos(rad(angle)), y=active(>=0.5)
};

layout(location = 0) out vec4 fragColor;

const vec3 ZERO = vec3(0.0, 0.0, 0.0);
const vec3 WHITE = vec3(1.0, 1.0, 1.0);
const float PI = 3.14159265;

// Studio 3-point eye-space lights (track camera cleanly during orbit).
const vec3 KEY_DIR = normalize(vec3(-0.42, 0.62, 0.66));
const vec3 KEY_COLOR = vec3(1.00, 0.99, 0.97) * 0.86;
const vec3 FILL_DIR = normalize(vec3(0.72, 0.18, 0.58));
const vec3 FILL_COLOR = vec3(0.86, 0.92, 1.00) * 0.28;

// Satin 3D-printed dielectric plastic (PLA/PETG).
const float ROUGHNESS_KEY = 0.36;
const float ROUGHNESS_FILL = 0.55;
const vec3 F0_PLASTIC = vec3(0.045, 0.045, 0.045);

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
  vec3 F = fresnelSchlick(VdotH, F0_PLASTIC);
  return (D * G * F) / max(4.0 * NdotV * NdotL, 0.001) * NdotL;
}

void main()
{
  if (dot(clippingPlane.xyz, clippingPlane.xyz) > 0.25
      && dot(vec4(vWorldPos, 1.0), clippingPlane) > 0.0) {
    discard;
  }

  vec4 color = vColor;

  // Print-volume boundary test (applied to raw base albedo before shading).
  vec3 pv_check_min = ZERO;
  vec3 pv_check_max = ZERO;
  if (printVolumeType > -0.5 && printVolumeType < 0.5) {
    pv_check_min = vWorldPos - vec3(printVolumeXyData.x, printVolumeZData.x, printVolumeXyData.y);
    pv_check_max = vWorldPos - vec3(printVolumeXyData.z, printVolumeZData.y, printVolumeXyData.w);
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

  // Geometric normal oriented outward toward the camera.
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

  // Upstream gouraud.fs:254-265 slope/overhang highlight (Qt scene Y-up).
  if (overhangParams.y > 0.5) {
    if (vWorldPos.y < 0.1 && vWorldPos.y > -0.1) {
      color.rgb = vec3(0.73, 1.0, 1.0);
    } else if (worldN.y < overhangParams.x - 0.0001) {
      color.rgb = color.rgb * 0.5 + vec3(0.78, 0.0, 0.0) * 0.5;
    }
  }

  // Hemisphere sky/ground ambient + subtle bed-contact crease AO.
  float hemi = clamp(worldN.y * 0.5 + 0.5, 0.0, 1.0);
  vec3 ambientColor = mix(vec3(0.13, 0.13, 0.15), vec3(0.38, 0.40, 0.44), hemi);
  float contactAo = mix(0.84, 1.0, smoothstep(0.0, 4.5, max(vWorldPos.y, 0.0)));
  vec3 shaded = color.rgb * ambientColor * contactAo;

  // Key light: soft wrap diffuse + GGX satin specular.
  float rawKey = dot(N, KEY_DIR);
  float keyDiff = max(rawKey, 0.0) * 0.90 + max(rawKey * 0.5 + 0.5, 0.0) * 0.10;
  vec3 keySpec = evalCookTorranceSpec(N, V, KEY_DIR, ROUGHNESS_KEY);
  shaded += (color.rgb * keyDiff + keySpec * 1.15) * KEY_COLOR;

  // Cool right-side fill light: lifts shaded facets cleanly without flattening contrast.
  float fillDiff = max(dot(N, FILL_DIR), 0.0);
  vec3 fillSpec = evalCookTorranceSpec(N, V, FILL_DIR, ROUGHNESS_FILL);
  shaded += (color.rgb * fillDiff + fillSpec * 0.55) * FILL_COLOR;

  // Crisp studio Fresnel rim highlight on upward/silhouette edges.
  float NdotV = max(dot(N, V), 0.0);
  float rim = pow(1.0 - NdotV, 3.0) * smoothstep(-0.2, 0.7, worldN.y) * 0.18;
  shaded += vec3(0.92, 0.96, 1.00) * rim;

  // Hover / selection emission boost.
  shaded += color.rgb * emissionFactor;

  // Gentle highlight shoulder so speculars on bright filaments stay silky instead of hard clipping.
  vec3 shoulder = shaded / (vec3(1.0) + max(shaded - vec3(0.85), ZERO) * 0.55);
  fragColor = vec4(shoulder, color.a);
}
