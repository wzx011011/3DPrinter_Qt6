#version 440
#extension GL_GOOGLE_include_directive : require

// GPU-filtered non-extrusion preview line vertex shader (batch 3A).
// Binding 0 (PerVertex): 2-vertex template, one float t in {0, 1}
//   (PreviewToolpathGeometry::previewLineTemplateT).
// Binding 1 (PerInstance): 64-byte GpuPreviewLineInstance (Travel / Wipe),
//   built once per preview load by PreviewToolpathGeometry::
//   buildGpuPreviewInstances -- layer / move / kind visibility is resolved
//   HERE against the PreviewBlock UBO, so dragging the layer or move slider
//   only refreshes the UBO: zero CPU rebuild, zero buffer re-upload.

layout(location = 0) in float aT;

layout(location = 1) in vec4 iA;  // p0.xyz in scene space, kind
layout(location = 2) in vec4 iB;  // p1.xyz in scene space, extruderId
layout(location = 3) in vec4 iC;  // feedrate, actual speed, acceleration, jerk
layout(location = 4) in vec4 iD;  // layer, move, colorPrint, role

#include "gcode_common.vert"

layout(location = 0) out vec4 vColor;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  float layer = iD.x;
  float moveIdx = iD.y;
  int kind = int(iA.w);
  int toolId = int(iB.w);
  int mode = int(rangeParams.w);

  bool hidden = (layer < rangeParams.x - 0.5)
      || (layer > rangeParams.y + 0.5)
      || (moveIdx >= rangeParams.z - 0.5)
      || !kindVisible(kind)
      || (mode == 1 && previewTool(toolId).a < 0.5);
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

  // ViewerImpl::get_vertex_color: wipe uses its option color except
  // in speed, actual speed, acceleration and jerk. Travel follows bands.
  vec3 rgb = lineColors[kind == 1 ? 0 : 1].rgb;
  if (mode == 2 || mode == 11 || mode == 12 || mode == 13) {
    float value = mode == 2 ? iC.x : (mode == 11 ? iC.y : (mode == 12 ? iC.z : iC.w));
    rgb = evalRangeGradient(value, valueParams.x, valueParams.y);
  } else if (kind == 1 && (mode == 1 || mode == 10 || mode == 16)) {
    rgb = mode == 16 ? previewTool(toolId).rgb : colorPrint(iD.z);
  } else if (kind == 1 && mode == 17) {
    float id = clamp(float(toolId) * 32.0, 0.0, 255.0) / 255.0;
    rgb = vec3(id, clamp(iD.w * 12.0, 0.0, 255.0) / 255.0, id);
  }
  if (topLayerGray && !dimmed && scrubNeutral(mode))
    rgb = grayNeutral;
  if (dimmed)
    rgb *= 0.4;

  gl_Position = mvp * vec4(position, 1.0);
  vColor = vec4(rgb, 1.0);
}
