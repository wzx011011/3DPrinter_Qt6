#version 440

// Fullscreen clip-space studio background gradient quad/triangle.
// Screen top maps to pos.y = -1.0 (matching OverlayPass::toWorld convention on
// QQuickRhiItem(mirrorVertically=true)), so vUv.y = 1.0 is top of screen and
// vUv.y = 0.0 is bottom of screen.

layout(location = 0) in vec2 pos;
layout(location = 0) out vec2 vUv;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  gl_Position = vec4(pos, 0.0, 1.0);
  vUv = vec2(pos.x * 0.5 + 0.5, 0.5 - pos.y * 0.5);
}
