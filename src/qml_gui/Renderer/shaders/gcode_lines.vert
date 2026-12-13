#version 440

// GPU-filtered non-extrusion preview line vertex shader (batch 3A).
// Binding 0 (PerVertex): 2-vertex template, one float t in {0, 1}
//   (PreviewToolpathGeometry::previewLineTemplateT).
// Binding 1 (PerInstance): 64-byte GpuPreviewLineInstance (Travel / Wipe),
//   built once per preview load by PreviewToolpathGeometry::
//   buildGpuPreviewInstances -- layer / move / kind visibility is resolved
//   HERE against the PreviewBlock UBO, so dragging the layer or move slider
//   only refreshes the 1KB UBO: zero CPU rebuild, zero buffer re-upload.

layout(location = 0) in float aT;

layout(location = 1) in vec4 iA;  // p0.xyz in scene space, kind
layout(location = 2) in vec4 iB;  // p1.xyz in scene space, extruderId
layout(location = 3) in vec4 iC;  // baseColor.rgb, role
layout(location = 4) in vec4 iD;  // layer, move, unused, unused

layout(std140, binding = 0) uniform CameraBlock
{
  mat4 mvp;         // offset 0
  vec4 gizmoCenter; // offset 64
  mat4 view;        // offset 80
};

layout(std140, binding = 1) uniform PreviewBlock
{
  vec4 rangeParams;        // .x = layerLow, .y = layerHigh, .z = moveEnd, .w = viewMode
  vec4 valueParams;        // .x = minValue, .y = maxValue, .z = topLayerOnly, .w = dimPreviousLayers
  vec4 miscParams;         // .x = currentTopLayer, .y = fullColor, .z = isScrubbed, .w = kindVisibilityMask
  vec4 roleColors[20];     // .rgb = role color, .a = visible (1.0 / 0.0)
  vec4 rangeColors[10];    // .rgb = 10-stop gradient LUT
  vec4 extruderColors[16]; // .rgb = configured extruder color, .a = visible (1.0 / 0.0)
};

layout(location = 0) out vec4 vColor;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  float layer = iD.x;
  float moveIdx = iD.y;
  int kindRaw = int(floor(iA.w + 0.5));
  int kindBit = (kindRaw >= 0 && kindRaw < 32) ? kindRaw : 0;
  int extRaw = int(floor(iB.w + 0.5));
  int extIdx = (extRaw >= 0 && extRaw < 16) ? extRaw : clamp(extRaw - 8 * (extRaw / 8), 0, 7);
  int mode = int(floor(rangeParams.w + 0.5));
  uint kindMask = uint(miscParams.w + 0.5);

  // Layer range / move cursor / kind toggle (PreviewBlock kind mask) --
  // the same predicates rebuildVisiblePreviewLines used to re-run on the
  // CPU for every slider tick.
  bool hidden = (layer < rangeParams.x - 0.5)
      || (layer > rangeParams.y + 0.5)
      || (moveIdx >= rangeParams.z - 0.5)
      || (kindBit < 32 && (kindMask & (1u << uint(kindBit))) == 0u)
      || (mode == 1 && extruderColors[extIdx].a < 0.5);
  if (hidden) {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vColor = vec4(0.0);
    return;
  }

  vec3 position = mix(iA.xyz, iB.xyz, aT);

  // Top-layer gray / dim treatment, mirroring the extrusion shader.
  bool topLayerGray = (miscParams.z > 0.5) && (abs(layer - miscParams.x) > 0.5);
  bool dimmed = (miscParams.y < 0.5) && (valueParams.w > 0.5)
      && topLayerGray && (layer < miscParams.x - 0.5);
  vec3 grayNeutral = vec3(64.0 / 255.0);

  vec3 rgb = iC.rgb;
  if (mode == 1 || mode == 16) {
    rgb = (topLayerGray && !dimmed) ? grayNeutral : extruderColors[extIdx].rgb;
  }
  if (topLayerGray && !dimmed
      && (mode == 0 || mode == 1 || mode == 16)) {
    rgb = grayNeutral;
  }
  if (dimmed)
    rgb *= 0.4;

  gl_Position = mvp * vec4(position, 1.0);
  vColor = vec4(rgb, 1.0);
}
