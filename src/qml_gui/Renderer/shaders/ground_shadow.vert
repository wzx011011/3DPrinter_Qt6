#version 440

// Ground shadow receiver quad vertex shader. Matches CameraBlock + 6-float layout.

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 uvTexel;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;
  vec4 gizmoCenter;
  mat4 view;
};

layout(location = 0) out vec3 vUvTexel;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  gl_Position = mvp * vec4(position, 1.0);
  vUvTexel = uvTexel;
}
