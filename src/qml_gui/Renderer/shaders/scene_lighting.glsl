// Projection correction and presentation flips preserve clip W. Orthographic
// rays are parallel even when the eye-space point is far off the optical axis.
vec3 eyeViewDirection(mat4 camera, vec3 eyePosition)
{
  vec3 clipW = vec3(camera[0].w, camera[1].w, camera[2].w);
  if (dot(clipW, clipW) > 0.0 && dot(eyePosition, eyePosition) > 1e-20)
    return normalize(-eyePosition);
  return vec3(0.0, 0.0, 1.0);
}

// dFdy changes sign with framebuffer orientation. Use the visible hemisphere
// for two-sided relief and a finite normal for collapsed derivative quads.
vec3 visibleSurfaceNormal(vec3 position, vec3 worldView)
{
  vec3 n = cross(dFdx(position), dFdy(position));
  float n2 = dot(n, n);
  if (n2 <= 1e-24)
    return worldView;
  return n * ((dot(n, worldView) < 0.0 ? -1.0 : 1.0) * inversesqrt(n2));
}

// A box pixel integrates a linear normal ramp with variance slope²/12.
// The isotropic slope kernel has alpha² = 2 sigma². Bound broadening
// at grazing angles and leave constant normals exactly unchanged.
float pixelNormalVariance(vec3 n)
{
  vec3 dx = dFdx(n);
  vec3 dy = dFdy(n);
  return min((dot(dx, dx) + dot(dy, dy)) / 6.0, 0.25);
}
