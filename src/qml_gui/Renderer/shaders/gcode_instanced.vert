#version 440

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
layout(location = 7) in vec4 iScalars2;  // actual_speed, actual_flow, colorPrintBandId, layerTimeStealth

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
  vec4 extraParams;        // .x = stealthTime, .y = colorPrintBandBase, .z = colorPrintBandCount, .w = hasBands
  vec4 colorPrintBands[24];// ColorPrint band colors after the extruder colors (gray last)
};

layout(location = 0) out vec4 vColor;
layout(location = 1) out vec2 vIntensity;
layout(location = 2) out vec3 vWorldPos;
layout(location = 3) out vec3 vEyeNormal;
layout(location = 4) out vec3 vEyePos;
layout(location = 5) out vec3 vWorldNormal;

const vec3 LIGHT_TOP_DIR = vec3(-0.4574957, 0.4574957, 0.7624929);
const vec3 LIGHT_FRONT_DIR = vec3(0.6985074, 0.1397015, 0.6985074);
const float INTENSITY_AMBIENT = 0.3;
const float LIGHT_TOP_DIFFUSE = 0.48;
const float LIGHT_TOP_SPECULAR = 0.075;
const float LIGHT_TOP_SHININESS = 20.0;
const float LIGHT_FRONT_DIFFUSE = 0.18;

out gl_PerVertex
{
  vec4 gl_Position;
};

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

void main()
{
  float layer = iMeta.x;
  float moveIdx = iMeta.y;
  int roleIdx = clamp(int(iMeta.z + 0.5), 0, 19);
  int extRaw = int(floor(iMeta.w + 0.5));
  int extIdx = (extRaw >= 0 && extRaw < 16) ? extRaw : clamp(extRaw - 8 * (extRaw / 8), 0, 7);
  int mode = int(floor(rangeParams.w + 0.5));

  bool hidden = (layer < rangeParams.x - 0.5)
      || (layer > rangeParams.y + 0.5)
      || (moveIdx >= rangeParams.z - 0.5)
      || (roleColors[roleIdx].a < 0.5)
      || (mode == 1 && extruderColors[extIdx].a < 0.5);
  if (hidden) {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vColor = vec4(0.0);
    vIntensity = vec2(0.0);
    vWorldPos = vec3(0.0);
    vEyeNormal = vec3(0.0, 0.0, 1.0);
    vEyePos = vec3(0.0, 0.0, -1.0);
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
  vec3 grayNeutral = vec3(64.0 / 255.0);

  vec3 rgb = roleColors[roleIdx].rgb;
  // ColorPrint (upstream EViewType::ColorPrint, get_vertex_color): a
  // resolved band id >= 0 picks the band palette (extruder colors first,
  // ColorChange colors after, gray DUMMY last). The instance band id is
  // computed CPU-side in buildGpuPreviewInstances, including the
  // pause/custom-option gray rule.
  float bandIdRaw = iScalars2.z;
  // Summary shares the ColorPrint coloring exactly (ViewerImpl.cpp:1811).
  bool useColorPrintBands = (mode == 1 || mode == 10) && (extraParams.w > 0.5) && (bandIdRaw >= 0.0);
  if (mode == 0) {
    rgb = (topLayerGray && !dimmed) ? grayNeutral : roleColors[roleIdx].rgb;
  } else if (useColorPrintBands) {
    int bandId = int(bandIdRaw + 0.5);
    int bandBase = int(extraParams.y + 0.5);
    int bandCount = int(extraParams.z + 0.5);
    vec3 bandColor;
    if (bandId < bandBase) {
      int extBand = clamp(bandId, 0, 15);
      bandColor = extruderColors[extBand].rgb;
    } else {
      // Tick bands index colorPrintBands; bandCount-1 is the gray DUMMY
      // slot (reserved at the end of the 24-entry table).
      int slot = bandId - bandBase;
      slot = clamp(slot, 0, 23);
      bandColor = colorPrintBands[slot].rgb;
    }
    rgb = (topLayerGray && !dimmed) ? grayNeutral : bandColor;
  } else if (mode == 1 || mode == 10 || mode == 16) {
    // No band data (or Tool): the clean fallback is the extruder palette
    // (upstream color_id = min(tool_colors - 1, extruder_id)).
    rgb = (topLayerGray && !dimmed) ? grayNeutral : extruderColors[extIdx].rgb;
  } else if (mode == 17) {
    float rVal = clamp(float(extRaw) * 32.0, 0.0, 255.0) / 255.0;
    float gVal = clamp(float(roleIdx) * 12.0, 0.0, 255.0) / 255.0;
    rgb = vec3(rVal, gVal, rVal);
  } else {
    float sVal = 0.0;
    bool useScrubNeutral = false;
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
    else if (mode == 11) { sVal = iScalars2.x; useScrubNeutral = true; }
    else if (mode == 12) sVal = iScalars1.x;
    else if (mode == 13) { sVal = iScalars1.z; useScrubNeutral = true; }
    else if (mode == 14) { sVal = iScalars2.y; useScrubNeutral = true; }
    else if (mode == 15) { sVal = iScalars1.w; useScrubNeutral = true; }
    rgb = evalRangeGradient(sVal, valueParams.x, valueParams.y);
    if (useScrubNeutral && topLayerGray && !dimmed)
      rgb = grayNeutral;
  }
  if (dimmed)
    rgb *= 0.4;

  gl_Position = mvp * vec4(position, 1.0);
  vColor = vec4(rgb, 1.0);
  vWorldPos = position;

  vec3 eyeNormal = normalize(mat3(view) * worldN);
  vec4 eyePos = view * vec4(position, 1.0);
  vEyeNormal = eyeNormal;
  vEyePos = eyePos.xyz;
  vWorldNormal = worldN;

  float NdotL = max(dot(eyeNormal, LIGHT_TOP_DIR), dot(-eyeNormal, LIGHT_TOP_DIR));
  vIntensity.x = INTENSITY_AMBIENT + NdotL * LIGHT_TOP_DIFFUSE;
  vIntensity.y = LIGHT_TOP_SPECULAR
      * pow(max(dot(-normalize(eyePos.xyz), reflect(-LIGHT_TOP_DIR, eyeNormal)), 0.0),
            LIGHT_TOP_SHININESS);

  NdotL = max(dot(eyeNormal, LIGHT_FRONT_DIR), dot(-eyeNormal, LIGHT_FRONT_DIR));
  vIntensity.x += NdotL * LIGHT_FRONT_DIFFUSE;
}
