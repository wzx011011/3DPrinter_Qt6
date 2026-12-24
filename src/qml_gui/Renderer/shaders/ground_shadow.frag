#version 440

// Contact-hardening 13-tap soft shadow receiver shader.
// Tight, rich contact ambient occlusion where models touch the bed (height ~ 0),
// transitioning smoothly to a soft diffused penumbra for elevated geometry.

layout(location = 0) in vec3 vUvTexel;
layout(location = 0) out vec4 fragColor;

layout(binding = 1) uniform sampler2D shadowMap;

void main()
{
  vec2 vUv = vUvTexel.xy;
  // Smooth border fade near shadow frustum edges so no quad seam ever appears.
  float edgeX = smoothstep(0.0, 0.04, vUv.x) * (1.0 - smoothstep(0.96, 1.0, vUv.x));
  float edgeY = smoothstep(0.0, 0.04, vUv.y) * (1.0 - smoothstep(0.96, 1.0, vUv.y));
  float borderMask = edgeX * edgeY;
  if (borderMask <= 0.001) {
    fragColor = vec4(0.0, 0.0, 0.0, 0.0);
    return;
  }

  vec2 texel = vec2(vUvTexel.z);

  // Estimate nearest caster elevation in a compact neighborhood for contact hardening.
  vec4 c0 = texture(shadowMap, vUv);
  float minH = (c0.r > 0.35) ? c0.g : 1.0;

  vec2 probeOffsets[4];
  probeOffsets[0] = vec2(-2.0, -2.0);
  probeOffsets[1] = vec2( 2.0, -2.0);
  probeOffsets[2] = vec2( 2.0,  2.0);
  probeOffsets[3] = vec2(-2.0,  2.0);
  for (int i = 0; i < 4; ++i) {
    vec4 s = texture(shadowMap, clamp(vUv + probeOffsets[i] * texel, texel, 1.0 - texel));
    if (s.r > 0.35)
      minH = min(minH, s.g);
  }

  // Contact zone (minH ~ 0): tight ~1.6 texel radius, stronger darkness.
  // Elevated overhangs (minH -> 1): soft ~5.5 texel penumbra, subtler density.
  float contactFactor = 1.0 - smoothstep(0.0, 0.28, minH);
  float radiusPx = mix(5.5, 1.6, contactFactor);

  vec2 taps[12];
  taps[0]  = vec2( 0.326, -0.406);
  taps[1]  = vec2(-0.840, -0.074);
  taps[2]  = vec2(-0.696,  0.457);
  taps[3]  = vec2(-0.203,  0.621);
  taps[4]  = vec2( 0.962, -0.195);
  taps[5]  = vec2( 0.473, -0.480);
  taps[6]  = vec2( 0.519,  0.767);
  taps[7]  = vec2( 0.185, -0.893);
  taps[8]  = vec2( 0.896,  0.412);
  taps[9]  = vec2(-0.322, -0.933);
  taps[10] = vec2(-0.792, -0.598);
  taps[11] = vec2( 0.045,  0.985);

  float occSum = c0.r;
  for (int i = 0; i < 12; ++i) {
    vec2 suv = clamp(vUv + taps[i] * texel * radiusPx, texel, 1.0 - texel);
    occSum += texture(shadowMap, suv).r;
  }
  float occ = occSum / 13.0;

  // Crisp contact crease plus soft ambient falloff.
  float baseAlpha = mix(0.20, 0.44, contactFactor);
  float alpha = clamp(occ * baseAlpha * borderMask, 0.0, 0.48);

  fragColor = vec4(0.04, 0.045, 0.06, alpha);
}
