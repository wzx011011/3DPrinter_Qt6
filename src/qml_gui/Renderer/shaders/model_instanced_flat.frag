#version 440

layout(location = 0) in vec4 vColor;
layout(location = 1) centroid in vec3 vWorldPos;

layout(location = 0) out vec4 fragColor;

void main()
{
  fragColor = vec4(vColor.rgb + vec3(vWorldPos.x * 0.0), vColor.a);
}
