// Shared vertex-stage definitions for the three instanced G-code pipelines.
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
  vec4 extraParams;        // .x = stealthTime, .y = physical target height in pixels
  vec4 lineColors[2];      // travel, wipe
  vec4 toolColors[255];    // GCodeProcessor T0..T254, alpha is visibility
};

const vec3 grayNeutral = vec3(64.0 / 255.0);

vec4 previewTool(int id)
{
  return (id >= 0 && id < toolColors.length()) ? toolColors[id] : vec4(grayNeutral, 1.0);
}

vec3 unpackRgb24(int code)
{
  return vec3((code >> 16) & 255, (code >> 8) & 255, code & 255) / 255.0;
}

// The source tool, not the selected band, controls visibility. The packed
// change color is an exact integer: adding 0.5 would round large odd codes.
vec3 colorPrint(float code)
{
  if (code < 0.0)
    return unpackRgb24(int(-code) - 1);
  return previewTool(int(code)).rgb;
}

bool scrubNeutral(int mode)
{
  return mode == 0 || mode == 1 || mode == 10 || mode == 11 || mode == 13
      || mode == 14 || mode == 15 || mode == 16;
}

bool kindVisible(int kind)
{
  // Travel..ToolChange are kinds 1..6, encoded in mask bits 0..5.
  return (uint(miscParams.w) & (1u << uint(kind - 1))) != 0u;
}

vec3 evalRangeGradient(float value, float minV, float maxV)
{
  if (maxV <= minV)
    return mix(rangeColors[4].rgb, rangeColors[5].rgb, 0.5);
  float stepSize = (maxV - minV) / 9.0;
  float globalT = max(0.0, value - minV) / stepSize;
  int lowIdx = clamp(int(globalT), 0, 9);
  int highIdx = clamp(lowIdx + 1, 0, 9);
  return mix(rangeColors[lowIdx].rgb, rangeColors[highIdx].rgb, globalT - float(lowIdx));
}
