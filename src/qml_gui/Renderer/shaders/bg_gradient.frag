#version 440

// Studio viewport gradient backdrop with subtle center illumination and soft
// outer vignette for both Light and Dark themes (plus outside-bed warning mode).

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform BgBlock
{
  vec4 topColor;     // .rgb gradient top
  vec4 bottomColor;  // .rgb gradient bottom
  vec4 centerGlow;   // .rgb glow color, .a glow strength
  vec4 params;       // .x = vignetteStrength, .yzw unused
};

void main()
{
  vec2 centered = vUv - vec2(0.5, 0.54);
  centered.x *= 1.15;
  float r2 = dot(centered, centered);

  vec3 base = mix(bottomColor.rgb, topColor.rgb, clamp(vUv.y, 0.0, 1.0));
  float glow = exp(-r2 * 3.2) * centerGlow.a;
  vec3 col = mix(base, centerGlow.rgb, glow);

  float vignette = smoothstep(0.32, 0.98, r2) * params.x;
  col *= (1.0 - vignette);

  fragColor = vec4(col, 1.0);
}
