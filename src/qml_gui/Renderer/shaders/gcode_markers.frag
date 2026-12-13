#version 440

// GPU-instanced preview option-marker fragment shader (batch 3A).
// Gouraud-family lighting lifted from the upstream Options_Vertex_Shader
// lighting() (libvgcode Shaders.hpp): ambient 0.3, top/front diffuse, top
// specular (shininess 20) and emission 0.25 -- the lit look the upstream
// retract / unretract / seam / tool-change diamonds carry.

layout(location = 0) in vec4 vColor;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in vec3 vEyeNormal;
layout(location = 3) in vec3 vEyePos;

layout(location = 0) out vec4 fragColor;

const vec3 LIGHT_TOP_DIR = vec3(-0.4574957, 0.4574957, 0.7624929);
const vec3 LIGHT_FRONT_DIR = vec3(0.6985074, 0.1397015, 0.6985074);
const float INTENSITY_AMBIENT = 0.3;
const float LIGHT_TOP_DIFFUSE = 0.6 * 0.8;
const float LIGHT_TOP_SPECULAR = 0.6 * 0.125;
const float LIGHT_TOP_SHININESS = 20.0;
const float LIGHT_FRONT_DIFFUSE = 0.6 * 0.3;
const float INTENSITY_EMISSION = 0.25;

void main()
{
  vec3 eyeN = vEyeNormal;
  float nLen = length(eyeN);
  eyeN = (nLen > 0.00001) ? eyeN / nLen : vec3(0.0, 0.0, 1.0);
  vec3 viewDir = normalize(-vEyePos);
  if (dot(eyeN, viewDir) < 0.0)
    eyeN = -eyeN;

  float topDiffuse = LIGHT_TOP_DIFFUSE * max(dot(eyeN, LIGHT_TOP_DIR), 0.0);
  float frontDiffuse = LIGHT_FRONT_DIFFUSE * max(dot(eyeN, LIGHT_FRONT_DIR), 0.0);
  float topSpecular = LIGHT_TOP_SPECULAR
      * pow(max(dot(viewDir, reflect(-LIGHT_TOP_DIR, eyeN)), 0.0), LIGHT_TOP_SHININESS);

  float intensity = INTENSITY_AMBIENT + topDiffuse + frontDiffuse + topSpecular
      + INTENSITY_EMISSION;
  fragColor = vec4(vColor.rgb * intensity, 1.0);
}
