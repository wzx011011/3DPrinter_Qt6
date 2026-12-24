#version 440

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 world0;
layout(location = 2) in vec4 world1;
layout(location = 3) in vec4 world2;
layout(location = 4) in vec4 world3;
layout(location = 5) in vec4 color;

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;
  vec4 gizmoCenter;
  mat4 view;
};

layout(location = 0) out vec4 vColor;
layout(location = 1) centroid out vec3 vWorldPos;

out gl_PerVertex { vec4 gl_Position; };

void main()
{
  vec4 world = mat4(world0, world1, world2, world3) * vec4(position, 1.0);
  gl_Position = mvp * world;
  vWorldPos = world.xyz;
  vColor = color;
}
