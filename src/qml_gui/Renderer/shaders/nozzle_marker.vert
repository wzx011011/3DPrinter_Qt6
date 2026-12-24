#version 440

// Batch 4A: sequential-view toolhead nozzle. Same input layout and varying
// set as model_lit.vert (pairs with model_lit.frag unchanged), but the
// geometry is ONE static mesh at the origin — the per-frame toolhead
// position arrives through the NozzleBlock offset uniform, so playback /
// scrubbing updates a 16-byte UBO write instead of a vertex rebuild +
// static-buffer upload.

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 2) in vec3 normal;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;         // offset 0
  vec4 gizmoCenter; // offset 64 (.xyz center, .w scale) -- unused here
  mat4 view;        // offset 80
};

// Per-frame toolhead offset: .xyz = scene-space nozzle position (the tip
// touch point), .w unused.
layout(std140, binding = 1) uniform NozzleBlock
{
  vec4 nozzleOffset;
};

layout(location = 0) out vec4 vColor;
layout(location = 1) out vec2 vIntensity;
layout(location = 2) centroid out vec3 vWorldPos;
layout(location = 3) centroid out vec3 vEyeNormal;
layout(location = 4) centroid out vec3 vEyePos;
layout(location = 5) centroid out vec3 vWorldNormal;

const vec3 LIGHT_TOP_DIR = vec3(-0.4574957, 0.4574957, 0.7624929); // eye space, gouraud_light.vs:6
const vec3 LIGHT_FRONT_DIR = vec3(0.6985074, 0.1397015, 0.6985074); // eye space, gouraud_light.vs:12
const float INTENSITY_AMBIENT = 0.3;    // gouraud_light.vs:15
const float LIGHT_TOP_DIFFUSE = 0.48;   // 0.8 * INTENSITY_CORRECTION, gouraud_light.vs:7
const float LIGHT_TOP_SPECULAR = 0.075; // 0.125 * INTENSITY_CORRECTION, gouraud_light.vs:8
const float LIGHT_TOP_SHININESS = 20.0; // gouraud_light.vs:9
const float LIGHT_FRONT_DIFFUSE = 0.18; // 0.3 * INTENSITY_CORRECTION, gouraud_light.vs:13

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  const vec3 worldPos = position + nozzleOffset.xyz;
  gl_Position = mvp * vec4(worldPos, 1.0);
  vColor = color;
  vWorldPos = worldPos;

  const vec3 eyeNormal = normalize(mat3(view) * normal);
  const vec4 eyePos = view * vec4(worldPos, 1.0);
  vEyeNormal = eyeNormal;
  vEyePos = eyePos.xyz;
  vWorldNormal = normal;

  float NdotL = max(dot(eyeNormal, LIGHT_TOP_DIR), dot(-eyeNormal, LIGHT_TOP_DIR));
  vIntensity.x = INTENSITY_AMBIENT + NdotL * LIGHT_TOP_DIFFUSE;
  vec3 clipW = vec3(mvp[0].w, mvp[1].w, mvp[2].w);
  vec3 toEye = dot(clipW, clipW) > 0.0 ? normalize(-eyePos.xyz) : vec3(0.0, 0.0, 1.0);
  vIntensity.y = LIGHT_TOP_SPECULAR
      * pow(max(dot(toEye, reflect(-LIGHT_TOP_DIR, eyeNormal)), 0.0),
            LIGHT_TOP_SHININESS);

  NdotL = max(dot(eyeNormal, LIGHT_FRONT_DIR), dot(-eyeNormal, LIGHT_FRONT_DIR));
  vIntensity.x += NdotL * LIGHT_FRONT_DIFFUSE;
}
