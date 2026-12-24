#version 440
#extension GL_GOOGLE_include_directive : require

// GPU-instanced preview option-marker vertex shader (batch 3A).
// Binding 0 (PerVertex): 8-vertex / 36-index double-cone "diamond" template
//   (PreviewToolpathGeometry::markerTemplateVertices/Indices -- upstream
//   OptionTemplate::init, ViewerImpl.cpp:887, rendered at resolution 16
//   upstream and at resolution 6 here).
// Binding 1 (PerInstance): 48-byte GpuPreviewMarkerInstance (Retract /
//   Unretract / Seam / ToolChange), built once per preview load.
//
// Marker transform mirrors the upstream Options_Vertex_Shader: the diamond
// scales by (width, height) * scaling_factor around the layer mid-height
// center ("position - (0,0,0.5*height)"), and layer / move / kind /
// extruder visibility resolves HERE against the PreviewBlock UBO so slider
// drags never rebuild anything on the CPU.

layout(location = 0) in vec3 aLocalPos;
layout(location = 1) in vec3 aLocalNormal;

layout(location = 2) in vec4 iA;  // center.xyz in scene space, sizeW
layout(location = 3) in vec4 iB;  // baseColor.rgb, layer
layout(location = 4) in vec4 iC;  // move, kind, extruderId, sizeH

#include "gcode_common.vert"

layout(location = 0) out vec4 vColor;
layout(location = 1) flat out float vDiameter;
layout(location = 2) centroid out vec3 vEyeNormal;
layout(location = 3) centroid out vec3 vEyePos;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  float layer = iB.w;
  float moveIdx = iC.x;
  int kind = int(iC.y);
  int toolId = int(iC.z);
  int mode = int(rangeParams.w);

  bool hidden = (layer < rangeParams.x - 0.5)
      || (layer > rangeParams.y + 0.5)
      || (moveIdx >= rangeParams.z - 0.5)
      || !kindVisible(kind)
      || (mode == 1 && kind != 6 && previewTool(toolId).a < 0.5);
  if (hidden) {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vColor = vec4(0.0);
    vDiameter = 0.0;
    vEyeNormal = vec3(0.0, 0.0, 1.0);
    vEyePos = vec3(0.0, 0.0, -1.0);
    return;
  }

  // Non-uniform diamond scale: horizontal extents by width, vertical by
  // height (upstream scale_matrix = diag(width, width, height) in g-code
  // axes; Qt scene axes: height is +Y, depth is -g-code-y).
  float sizeW = max(iA.w, 0.01);
  float sizeH = max(iC.w, 0.01);
  vec3 position = iA.xyz + vec3(aLocalPos.x * sizeW, aLocalPos.y * sizeH,
                                aLocalPos.z * sizeW);
  vec3 worldN = normalize(vec3(aLocalNormal.x / sizeW, aLocalNormal.y / sizeH,
                               aLocalNormal.z / sizeW));

  // Top-layer gray / dim treatment, mirroring the extrusion shader.
  bool topLayerGray = (miscParams.z > 0.5) && (abs(layer - miscParams.x) > 0.5);
  bool dimmed = (miscParams.y < 0.5) && (valueParams.w > 0.5)
      && topLayerGray && (layer < miscParams.x - 0.5);

  // Option diamonds keep their kind color in all views.
  vec3 rgb = iB.rgb;
  if (topLayerGray && !dimmed && scrubNeutral(mode))
    rgb = grayNeutral;
  if (dimmed)
    rgb *= 0.4;

  gl_Position = mvp * vec4(position, 1.0);
  vColor = vec4(rgb, 1.0);
  // The projected diameter determines whether individual facets can be resolved.
  vec3 clipY = vec3(mvp[0].y, mvp[1].y, mvp[2].y);
  vec3 eyeUp = vec3(view[0].y, view[1].y, view[2].y);
  vDiameter = min(sizeW, sizeH) * 0.5 * extraParams.y * abs(dot(clipY, eyeUp));
  vec3 eyeNormal = normalize(mat3(view) * worldN);
  vec4 eyePos = view * vec4(position, 1.0);
  vEyeNormal = eyeNormal;
  // Preserve perspective interpolation before normalization in the fragment.
  vec3 clipW = vec3(mvp[0].w, mvp[1].w, mvp[2].w);
  vEyePos = dot(clipW, clipW) > 0.0 ? eyePos.xyz : vec3(0.0, 0.0, -1.0);
}
