#version 440
#extension GL_GOOGLE_include_directive : require

// Hardware-instanced G-code extrusion bead vertex shader (batch 3A).
// Binding 0 (PerVertex): 18-vertex / 96-index rounded-stadium tube template
//   (core PreviewToolpathGeometry::stadiumTemplateVertices/Indices).
//   aLocalPos    = (t in {0,1}, side in [-1,1], up in [0,1]; cap centers up=0.5)
//   aLocalNormal = (nSide, nUp, capSign); body verts have capSign == 0.
// Binding 1 (PerInstance): compact 96-byte segment record covering all 18
//   EViewTypes, built by PreviewToolpathGeometry::buildGpuPreviewInstances.
//
// Z grounding (upstream libvgcode ViewerImpl.cpp extract_pos_and_or_hwa):
// a move's z is the TOP of the extruded layer, so the bead spans
// [z - height, z] -- up == 1 sits at the move z and up == 0 one height
// below it. The first layer (z = height) rests on the build plate.

layout(location = 0) in vec3 aLocalPos;
layout(location = 1) in vec3 aLocalNormal;

layout(location = 2) in vec4 iP0Width;   // p0.xyz in scene space, width
layout(location = 3) in vec4 iP1Height;  // p1.xyz in scene space, height
layout(location = 4) in vec4 iMeta;      // layer, move, role, extruderId
layout(location = 5) in vec4 iScalars0;  // feedrate, fan_speed, temperature, layer_time
layout(location = 6) in vec4 iScalars1;  // acceleration, volumetric_rate, jerk, pressure_advance
layout(location = 7) in vec4 iScalars2;  // actual_speed, actual_flow, colorPrint, layerTimeStealth

#include "gcode_common.vert"

layout(location = 0) out vec4 vColor;
layout(location = 1) flat out vec4 vBead; // horizontal normal (xz), width and height in pixels at clip w=1
layout(location = 2) centroid out vec3 vWorldPos;
layout(location = 3) centroid out vec3 vWorldNormal;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  float layer = iMeta.x;
  float moveIdx = iMeta.y;
  int roleIdx = clamp(int(iMeta.z + 0.5), 0, 19);
  int extRaw = int(iMeta.w);
  int mode = int(rangeParams.w);

  bool hidden = (layer < rangeParams.x - 0.5)
      || (layer > rangeParams.y + 0.5)
      || (moveIdx >= rangeParams.z - 0.5)
      || (roleColors[roleIdx].a < 0.5)
      || (mode == 1 && previewTool(extRaw).a < 0.5);
  if (hidden) {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vColor = vec4(0.0);
    vBead = vec4(0.0);
    vWorldPos = vec3(0.0);
    vWorldNormal = vec3(0.0, 1.0, 0.0);
    return;
  }

  vec3 p0 = iP0Width.xyz;
  vec3 p1 = iP1Height.xyz;
  float width = iP0Width.w;
  float height = iP1Height.w;

  vec3 dir = p1 - p0;
  float xzLen = length(dir.xz);
  vec3 perp = (xzLen > 0.00001) ? vec3(dir.z / xzLen, 0.0, -dir.x / xzLen)
                                : vec3(1.0, 0.0, 0.0);
  float dirLen = length(dir);
  vec3 fwd = (dirLen > 0.00001) ? dir / dirLen : vec3(1.0, 0.0, 0.0);

  // Stadium cross-section: side in [-1,1] scaled by half width, up in [0,1]
  // grounded to [z - height, z] (up == 1 at the move z = layer top).
  vec3 position = mix(p0, p1, aLocalPos.x)
      + perp * (aLocalPos.y * 0.5 * width)
      + vec3(0.0, (aLocalPos.z - 1.0) * height, 0.0);

  vec3 worldN;
  if (abs(aLocalNormal.z) > 0.5) {
    // Start/end cap: normal points back along / along the segment.
    worldN = fwd * aLocalNormal.z;
  } else {
    // Cross-section normal, inverse-transposed through the (halfWidth,
    // height) bead scale so flat faces stay exact and the rounded flanks
    // shade like a squashed cylinder (upstream shades radially from the
    // segment axis, Shaders.hpp segment vertex stage).
    vec2 sn = aLocalNormal.xy / vec2(max(width, 0.01), max(height, 0.005));
    float snLen = length(sn);
    sn = (snLen > 0.00001) ? sn / snLen : vec2(0.0, 1.0);
    worldN = perp * sn.x + vec3(0.0, sn.y, 0.0);
  }

  // Evaluate color for all 18 EViewTypes matching PreviewGeometryBuilder::packSegments.
  bool topLayerGray = (miscParams.z > 0.5) && (abs(layer - miscParams.x) > 0.5);
  bool dimmed = (miscParams.y < 0.5) && (valueParams.w > 0.5)
      && topLayerGray && (layer < miscParams.x - 0.5);

  vec3 rgb = roleColors[roleIdx].rgb;
  if (topLayerGray && !dimmed && scrubNeutral(mode)) {
    rgb = grayNeutral;
  } else if (mode == 1 || mode == 10 || mode == 16) {
    rgb = mode == 16 ? previewTool(extRaw).rgb : colorPrint(iScalars2.z);
  } else if (mode == 17) {
    float rVal = clamp(float(extRaw) * 32.0, 0.0, 255.0) / 255.0;
    float gVal = clamp(float(roleIdx) * 12.0, 0.0, 255.0) / 255.0;
    rgb = vec3(rVal, gVal, rVal);
  } else if (mode != 0) {
    float sVal = 0.0;
    // Quiet/silent mode switches the layer-time dataset
    // (ViewerImpl set_time_mode): iScalars2.w carries the silent per-layer
    // seconds filled by buildGpuPreviewInstances.
    float layerTime = (extraParams.x > 0.5 && iScalars2.w > 0.0) ? iScalars2.w : iScalars0.w;
    if (mode == 2)       sVal = iScalars0.x;
    else if (mode == 3)  sVal = height;
    else if (mode == 4)  sVal = width;
    else if (mode == 5)  sVal = iScalars1.y;
    else if (mode == 6)  sVal = layerTime;
    else if (mode == 7)  sVal = (layerTime > 0.0) ? log(layerTime) : 0.0;
    else if (mode == 8)  sVal = max(0.0, iScalars0.y);
    else if (mode == 9)  sVal = iScalars0.z;
    else if (mode == 11) sVal = iScalars2.x;
    else if (mode == 12) sVal = iScalars1.x;
    else if (mode == 13) sVal = iScalars1.z;
    else if (mode == 14) sVal = iScalars2.y;
    else if (mode == 15) sVal = iScalars1.w;
    rgb = evalRangeGradient(sVal, valueParams.x, valueParams.y);
  }
  if (dimmed)
    rgb *= 0.4;

  gl_Position = mvp * vec4(position, 1.0);
  vColor = vec4(rgb, 1.0);
  vWorldPos = position;

  vWorldNormal = worldN;

  // Project a millimetre along camera up. Taking the dot product with
  // view's up row removes the off-axis projection offset and the absolute
  // value handles QRhi's clip-Y correction. Perspective division follows
  // per fragment, including on long segments that recede into the plate.
  vec3 clipY = vec3(mvp[0].y, mvp[1].y, mvp[2].y);
  vec3 eyeUp = vec3(view[0].y, view[1].y, view[2].y);
  float scale = 0.5 * extraParams.y * abs(dot(clipY, eyeUp));
  vBead = vec4(perp.xz, vec2(width, height) * scale);
}
