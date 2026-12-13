#version 440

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
layout(location = 1) out vec3 vWorldNormal;
layout(location = 2) out vec3 vEyeNormal;
layout(location = 3) out vec3 vEyePos;

out gl_PerVertex
{
  vec4 gl_Position;
};

void main()
{
  float layer = iB.w;
  float moveIdx = iC.x;
  int kindRaw = int(floor(iC.y + 0.5));
  int kindBit = (kindRaw >= 0 && kindRaw < 32) ? kindRaw : 0;
  int extRaw = int(floor(iC.z + 0.5));
  int extIdx = (extRaw >= 0 && extRaw < 16) ? extRaw : clamp(extRaw - 8 * (extRaw / 8), 0, 7);
  int mode = int(floor(rangeParams.w + 0.5));
  uint kindMask = uint(miscParams.w + 0.5);

  bool hidden = (layer < rangeParams.x - 0.5)
      || (layer > rangeParams.y + 0.5)
      || (moveIdx >= rangeParams.z - 0.5)
      || (kindBit < 32 && (kindMask & (1u << uint(kindBit))) == 0u)
      || (mode == 1 && extruderColors[extIdx].a < 0.5);
  if (hidden) {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vColor = vec4(0.0);
    vWorldNormal = vec3(0.0, 1.0, 0.0);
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
  vec3 grayNeutral = vec3(64.0 / 255.0);

  vec3 rgb = iB.rgb;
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
  vWorldNormal = worldN;
  vec3 eyeNormal = normalize(mat3(view) * worldN);
  vec4 eyePos = view * vec4(position, 1.0);
  vEyeNormal = eyeNormal;
  vEyePos = eyePos.xyz;
}
