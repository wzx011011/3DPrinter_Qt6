#version 440

// GPU-filtered non-extrusion preview line fragment shader (batch 3A).
// Unlit flat fill matching the legacy preview line pipeline (travel / wipe
// lines draw in the base line color already resolved per-instance by the
// vertex stage).

layout(location = 0) in vec4 vColor;

layout(location = 0) out vec4 fragColor;

void main()
{
  fragColor = vColor;
}
