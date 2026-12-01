#version 440

// Stores caster mask (R=1) and normalized height (G = h / 64mm).
// Smaller h wins depth test, preserving the bottommost contact footprint.

layout(location = 0) in float vHeight;
layout(location = 0) out vec4 fragColor;

void main()
{
  fragColor = vec4(1.0, clamp(vHeight / 64.0, 0.0, 1.0), 0.0, 1.0);
}
