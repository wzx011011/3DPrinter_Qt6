// ===========================================================================
// B5-A: TextureDisplacementService implementation. See the header for the
// architecture contract and the upstream source mapping.
// ===========================================================================
#include "core/services/TextureDisplacementService.h"

#include <libslic3r/Model.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/TriangleSelector.hpp>

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImage>
#include <QPointer>
#include <QPromise>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <exception>

#include "core/services/UndoCommands.h"
#include "core/services/UndoRedoManager.h"

namespace OWzx {

namespace {

// The header-side slot bound tracks the engine constant exactly (the 8 named
// texture_displacement_facets_N fields, upstream Model.hpp:928-936).
static_assert(int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS) == 8,
              "texture displacement layer count changed upstream");

/// Layer-stack undo (upstream wraps every add/remove/reorder in a
/// Plater::TakeSnapshot, GLGizmoTextureDisplacement.cpp:4273/5176/5230). The
/// captured state holds the layers by value -- image_data is a shared_ptr
/// handle, so the copy is cheap and the PNG blob is never duplicated -- plus
/// the whole-stack options, the 8 slot masks and the session enablement
/// flags. undo/redo push the whole state back through the service under a
/// volume-id staleness guard (a bake replaced the volume -> new id -> the
/// stale stack is not written over it).
class TextureLayerStackCommand final : public QUndoCommand
{
public:
  using State = TextureDisplacementService::VolumeTextureState;

  TextureLayerStackCommand(TextureDisplacementService *service, int objectIndex,
                           State before, State after, const QString &text)
      : QUndoCommand(text), m_service(service), m_objectIndex(objectIndex),
        m_before(std::move(before)), m_after(std::move(after))
  {}

  void undo() override { apply(m_before); }
  void redo() override
  {
    // QUndoStack::push() invokes redo() once while the mutation is already
    // applied (Qt skip-first pattern, same as PaintCommand).
    if (!m_firstRedoDone) { m_firstRedoDone = true; return; }
    apply(m_after);
  }

private:
  void apply(const State &state)
  {
    if (!m_service || m_objectIndex < 0)
      return;
    // applyTextureStackState restores under the volume-id guard and re-syncs
    // the paint caches through the injected hook (slot -1 = all texture
    // slots -- masks moved between slots on reorder/remove/undo).
    if (m_service->applyTextureStackState(m_objectIndex, state))
      emit m_service->layerStackChanged(m_objectIndex, state.volumeIndex);
  }
  TextureDisplacementService *m_service = nullptr;
  int m_objectIndex = -1;
  State m_before;
  State m_after;
  bool m_firstRedoDone = false;
};

// sRGB -> CIE L*a*b* (D65). Mirrors upstream ColorSpaceConvert::srgb_to_lab
// used by GLGizmoTextureDisplacement::make_palette_quantizer; a compact
// in-place port keeps the palette machinery inside the service with no new
// dependency on the wx-only GUI colour helpers.
Slic3r::Vec3f srgbToLab(const Slic3r::Vec3f &rgb)
{
  auto linearize = [](float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
  };
  const float r = linearize(std::clamp(rgb.x(), 0.f, 1.f));
  const float g = linearize(std::clamp(rgb.y(), 0.f, 1.f));
  const float b = linearize(std::clamp(rgb.z(), 0.f, 1.f));
  float x = (0.4124564f * r + 0.3575761f * g + 0.1804375f * b) / 0.95047f;
  float y = (0.2126729f * r + 0.7151522f * g + 0.0721750f * b);
  float z = (0.0193339f * r + 0.1191920f * g + 0.9503041f * b) / 1.08883f;
  auto f = [](float t) {
    const float eps = 216.0f / 24389.0f;
    const float kappa = 24389.0f / 27.0f;
    return t > eps ? std::cbrt(t) : (kappa * t + 16.0f) / 116.0f;
  };
  const float fx = f(x), fy = f(y), fz = f(z);
  return Slic3r::Vec3f(116.0f * fy - 16.0f, 500.0f * (fx - fy),
                       200.0f * (fy - fz));
}

float labDistanceSquared(const Slic3r::Vec3f &a, const Slic3r::Vec3f &b)
{
  const Slic3r::Vec3f d = a - b;
  return d.x() * d.x() + d.y() * d.y() + d.z() * d.z();
}

} // namespace

TextureDisplacementService::TextureDisplacementService(ProjectService *project,
                                                       QObject *parent)
    : QObject(parent), m_project(project)
{
  m_lastStatus = tr("就绪");
}

TextureDisplacementService::~TextureDisplacementService()
{
  cancelActiveJob();
}

Slic3r::TextureColorSettings
TextureDisplacementService::buildColorSettings(const Slic3r::ModelVolume &mv) const
{
  Slic3r::TextureColorSettings out;
  // Upstream any_layer_colors(): no enabled colour layer -> no palette at all,
  // so the engine's color==nullptr path stays byte-identical to the old bake.
  const bool anyLayerColors =
      std::any_of(mv.texture_displacement_layers.begin(),
                  mv.texture_displacement_layers.end(),
                  [](const Slic3r::TextureDisplacementLayer &l) {
                    return l.color_enabled && !l.empty()
                           && Slic3r::height_texture_has_color(l);
                  });
  if (!anyLayerColors)
    return out;

  if (m_colorSettingsProvider) {
    out = m_colorSettingsProvider(mv);
    return out;
  }

  // Palette entries are the loaded filaments (upstream make_palette with no
  // mixes): entry i == filament i, so out_triangle (index+1) maps straight to
  // EnforcerBlockerType(filament + 1).
  const QStringList colors = m_project ? m_project->plateFilamentColours() : QStringList{};
  for (int slot = 0; slot < colors.size(); ++slot) {
    const QColor qc(colors.at(slot));
    if (!qc.isValid())
      continue;
    Slic3r::PrintableColor entry;
    entry.rgb = Slic3r::Vec3f(float(qc.redF()), float(qc.greenF()), float(qc.blueF()));
    entry.a = slot;
    entry.b = slot;
    out.palette.push_back(entry);
    out.palette_pure.push_back(entry);
  }
  if (out.palette.empty())
    return Slic3r::TextureColorSettings{};
  return out;
}

void TextureDisplacementService::buildColorQuantizers(
    const Slic3r::TextureColorSettings &settings, VolumeBakeInput &input) const
{
  // Lab quantizer with a pure-filament preference (upstream PREFER_PURE_DE):
  // nearest palette entry by perceptual distance wins.
  auto makeQuantizer = [](const std::vector<Slic3r::PrintableColor> &palette) {
    std::vector<Slic3r::Vec3f> lab;
    lab.reserve(palette.size());
    for (const Slic3r::PrintableColor &entry : palette)
      lab.push_back(srgbToLab(entry.rgb));
    return Slic3r::ColorQuantizeFn(
        [lab](const Slic3r::Vec3f &rgb) {
          const Slic3r::Vec3f sample = srgbToLab(rgb);
          int best = -1;
          float bestDist = std::numeric_limits<float>::max();
          for (size_t i = 0; i < lab.size(); ++i) {
            const float dist = labDistanceSquared(sample, lab[i]);
            if (dist < bestDist) { bestDist = dist; best = int(i); }
          }
          return best;
        });
  };
  input.colorQuantize = makeQuantizer(settings.palette);
  input.colorQuantizePure = makeQuantizer(settings.palette_pure);
}

// ── lookups ────────────────────────────────────────────────────────────────

Slic3r::ModelObject *TextureDisplacementService::objectAt(int objectIndex) const
{
  if (!m_project || objectIndex < 0)
    return nullptr;
  Slic3r::Model *model = m_project->rawModel();
  if (!model || size_t(objectIndex) >= model->objects.size())
    return nullptr;
  return model->objects[size_t(objectIndex)];
}

Slic3r::ModelVolume *TextureDisplacementService::volumeAt(int objectIndex,
                                                          int volumeIndex) const
{
  Slic3r::ModelObject *mo = objectAt(objectIndex);
  if (!mo || volumeIndex < 0 || size_t(volumeIndex) >= mo->volumes.size())
    return nullptr;
  return mo->volumes[size_t(volumeIndex)];
}

std::vector<int> TextureDisplacementService::sortedLayerIndices(
    const Slic3r::ModelVolume &mv) const
{
  std::vector<int> order;
  order.reserve(mv.texture_displacement_layers.size());
  for (int i = 0; i < int(mv.texture_displacement_layers.size()); ++i)
    order.push_back(i);
  // Slot order == blend order == the panel order upstream draws layers in
  // (sorted by slot; vector order is only insertion order, Model.hpp:960).
  std::stable_sort(order.begin(), order.end(),
                   [&mv](int a, int b) {
                     return mv.texture_displacement_layers[size_t(a)].slot <
                            mv.texture_displacement_layers[size_t(b)].slot;
                   });
  return order;
}

int TextureDisplacementService::firstFreeSlot(const Slic3r::ModelVolume &mv) const
{
  // Upstream add_texture_layer (GLGizmoTextureDisplacement.cpp:4262-4272):
  // lowest unused slot wins; -1 when all 8 are taken.
  std::array<bool, size_t(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS)> used{};
  for (const Slic3r::TextureDisplacementLayer &l : mv.texture_displacement_layers)
    if (l.slot >= 0 && size_t(l.slot) < used.size())
      used[size_t(l.slot)] = true;
  for (size_t i = 0; i < used.size(); ++i)
    if (!used[i])
      return int(i);
  return -1;
}

// ── session enablement ─────────────────────────────────────────────────────

bool TextureDisplacementService::layerEnabledFlag(int objectIndex, quint64 volumeId,
                                                  int slot) const
{
  const auto it = m_layerEnabled.find({objectIndex, volumeId});
  return it == m_layerEnabled.end() ? true : it->second[size_t(slot)];
}

void TextureDisplacementService::setLayerEnabledFlag(int objectIndex, quint64 volumeId,
                                                     int slot, bool enabled)
{
  m_layerEnabled[{objectIndex, volumeId}][size_t(slot)] = enabled;
}

bool TextureDisplacementService::setTextureLayerEnabled(int objectIndex, int volumeIndex,
                                                        int layerIndex, bool enabled)
{
  const Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv || layerIndex < 0 ||
      layerIndex >= int(mv->texture_displacement_layers.size()))
    return false;
  const int slot = mv->texture_displacement_layers[size_t(layerIndex)].slot;
  if (slot < 0)
    return false;
  setLayerEnabledFlag(objectIndex, quint64(mv->id().id), slot, enabled);
  emit layerStackChanged(objectIndex, volumeIndex);
  return true;
}

bool TextureDisplacementService::textureLayerEnabled(int objectIndex, int volumeIndex,
                                                     int layerIndex) const
{
  const Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv || layerIndex < 0 ||
      layerIndex >= int(mv->texture_displacement_layers.size()))
    return false;
  const int slot = mv->texture_displacement_layers[size_t(layerIndex)].slot;
  if (slot < 0)
    return false;
  return layerEnabledFlag(objectIndex, quint64(mv->id().id), slot);
}

// ── state capture / restore ────────────────────────────────────────────────

TextureDisplacementService::VolumeTextureState
TextureDisplacementService::captureVolumeState(int objectIndex, int volumeIndex) const
{
  VolumeTextureState state;
  const Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv)
    return state;
  state.volumeIndex = volumeIndex;
  state.volumeId = quint64(mv->id().id);
  state.layers = mv->texture_displacement_layers;
  state.options = mv->texture_displacement_options;
  for (int slot = 0; slot < int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS); ++slot) {
    state.masks[size_t(slot)] = mv->texture_displacement_facet(slot).get_data();
    state.enabled[size_t(slot)] =
        layerEnabledFlag(objectIndex, state.volumeId, slot);
  }
  return state;
}

bool TextureDisplacementService::restoreVolumeState(int objectIndex,
                                                    const VolumeTextureState &state)
{
  Slic3r::ModelVolume *mv = volumeAt(objectIndex, state.volumeIndex);
  // Staleness guard: a mesh-replacing op (bake/undo/boolean) re-ids the
  // volume; a state captured from a replaced mesh must not write over the
  // replacement (upstream resolve get_model_volume-by-id semantics).
  if (!mv || quint64(mv->id().id) != state.volumeId)
    return false;
  mv->texture_displacement_layers = state.layers;
  mv->texture_displacement_options = state.options;
  for (int slot = 0; slot < int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS); ++slot) {
    Slic3r::TriangleSelector::TriangleSplittingData mask = state.masks[size_t(slot)];
    mv->texture_displacement_facet(slot).set_data(std::move(mask));
    setLayerEnabledFlag(objectIndex, state.volumeId, slot, state.enabled[size_t(slot)]);
  }
  return true;
}

bool TextureDisplacementService::applyTextureStackState(int objectIndex,
                                                        const VolumeTextureState &state)
{
  if (!restoreVolumeState(objectIndex, state))
    return false;
  resyncPaintCaches(objectIndex, state.volumeIndex,
                    int(PaintKind::TextureDisplacement), -1);
  return true;
}

void TextureDisplacementService::pushStackCommand(int objectIndex,
                                                  VolumeTextureState before,
                                                  VolumeTextureState after,
                                                  const QString &text)
{
  if (!m_undoManager)
    return;
  m_undoManager->push(new TextureLayerStackCommand(this, objectIndex,
                                                   std::move(before), std::move(after),
                                                   text));
}

void TextureDisplacementService::touchLayerStack(int objectIndex, int volumeIndex)
{
  // Any stack mutation (params, masks, add/remove/reorder) invalidates the
  // rendered preview: the payload's corner UVs / patch frame / paint flags
  // describe the stack it was built from. Drop it; the next explicit preview
  // request republishes (zero GPU vertices in between).
  clearPreviewRenderData(objectIndex, volumeIndex);
  emit layerStackChanged(objectIndex, volumeIndex);
}

// ── layer add (upstream add_texture_layer) ─────────────────────────────────

QByteArray TextureDisplacementService::grayToPng(int width, int height,
                                                 const QByteArray &gray)
{
  if (width <= 0 || height <= 0 || gray.size() != width * height)
    return {};
  // Format_Grayscale8 -> 8-bit grayscale PNG: the one encoded form
  // decode_height_texture() understands (TextureDisplacementLayer::image_data).
  QImage img(reinterpret_cast<const uchar *>(gray.constData()), width, height,
             width, QImage::Format_Grayscale8);
  QBuffer buffer;
  if (!buffer.open(QIODevice::WriteOnly))
    return {};
  if (!img.save(&buffer, "PNG"))
    return {};
  return buffer.data();
}

QByteArray TextureDisplacementService::imageToPng(const QImage &image)
{
  if (image.isNull())
    return {};
  QBuffer buffer;
  if (!buffer.open(QIODevice::WriteOnly))
    return {};
  const QImage rgb = image.convertToFormat(QImage::Format_RGB888);
  if (!rgb.save(&buffer, "PNG"))
    return {};
  return buffer.data();
}

int TextureDisplacementService::addColorTextureLayerFromFile(int objectIndex,
                                                             int volumeIndex,
                                                             const QString &imagePath)
{
  QImage img(imagePath);
  if (img.isNull()) {
    m_lastError = tr("无法读取图像文件：%1").arg(imagePath);
    return -1;
  }
  const QByteArray png = imageToPng(img);
  if (png.isEmpty()) {
    m_lastError = tr("图像转换为彩色 PNG 失败");
    return -1;
  }
  Slic3r::TextureDisplacementLayer layer;
  layer.name = QFileInfo(imagePath).completeBaseName().toStdString();
  layer.path = imagePath.toStdString();
  layer.image_data =
      std::make_shared<std::vector<unsigned char>>(png.cbegin(), png.cend());
  return pushNewLayer(objectIndex, volumeIndex, std::move(layer),
                      tr("添加彩色纹理置换层"));
}

int TextureDisplacementService::addTextureLayerFromGray(int objectIndex,
                                                        int volumeIndex,
                                                        const QString &name,
                                                        int width, int height,
                                                        const QByteArray &gray)
{
  const QByteArray png = grayToPng(width, height, gray);
  if (png.isEmpty()) {
    m_lastError = tr("灰度图数据无效（需要 宽×高 字节）");
    return -1;
  }
  Slic3r::TextureDisplacementLayer layer;
  layer.name = name.toStdString();
  layer.image_data =
      std::make_shared<std::vector<unsigned char>>(png.cbegin(), png.cend());
  return pushNewLayer(objectIndex, volumeIndex, std::move(layer),
                      tr("添加纹理置换层"));
}

int TextureDisplacementService::addTextureLayerFromFile(int objectIndex,
                                                        int volumeIndex,
                                                        const QString &imagePath)
{
  const QString localPath = imagePath;
  QImage img(localPath);
  if (img.isNull()) {
    m_lastError = tr("无法读取图像文件：%1").arg(localPath);
    return -1;
  }
  // The GUI-side conversion upstream TextureLibrary::load_texture_image_data
  // does (libslic3r only decodes 8-bit grayscale PNG): decode any format,
  // flatten to 8-bit gray, re-encode PNG.
  QImage gray = img.convertToFormat(QImage::Format_Grayscale8);
  const QByteArray png = grayToPng(gray.width(), gray.height(),
                                   QByteArray(reinterpret_cast<const char *>(gray.constBits()),
                                              int(qsizetype(gray.sizeInBytes()))));
  if (png.isEmpty()) {
    m_lastError = tr("图像转换为灰度 PNG 失败");
    return -1;
  }
  Slic3r::TextureDisplacementLayer layer;
  layer.name = QFileInfo(localPath).completeBaseName().toStdString();
  layer.path = localPath.toStdString();
  layer.image_data =
      std::make_shared<std::vector<unsigned char>>(png.cbegin(), png.cend());
  return pushNewLayer(objectIndex, volumeIndex, std::move(layer),
                      tr("添加纹理置换层"));
}

int TextureDisplacementService::pushNewLayer(int objectIndex, int volumeIndex,
                                             Slic3r::TextureDisplacementLayer &&layer,
                                             const QString &undoText)
{
  Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv || !mv->is_model_part()) {
    m_lastError = tr("纹理层只能添加到模型部件上");
    return -1;
  }
  const int freeSlot = firstFreeSlot(*mv);
  if (freeSlot < 0) {
    // Upstream add_texture_layer error path.
    m_lastError = tr("纹理置换层数已达上限（8 层）");
    return -1;
  }
  layer.slot = freeSlot;
  // A volume that carries its own UV channel is mapped by it (upstream
  // add_texture_layer, GLGizmoTextureDisplacement.cpp:4277-4281).
  if (mv->has_texture_uv())
    layer.projection_method = Slic3r::TextureProjectionMethod::ModelUV;

  const VolumeTextureState before = captureVolumeState(objectIndex, volumeIndex);
  mv->texture_displacement_layers.push_back(std::move(layer));
  setLayerEnabledFlag(objectIndex, quint64(mv->id().id), freeSlot, true);
  const VolumeTextureState after = captureVolumeState(objectIndex, volumeIndex);
  pushStackCommand(objectIndex, before, after, undoText);
  touchLayerStack(objectIndex, volumeIndex);
  // The stack index the caller sees is the new layer's position in the
  // slot-sorted sequence. The free slot is the LOWEST unused one, so after a
  // removal it can sort BEFORE existing layers (e.g. slots {1,2} + add ->
  // slot 0 lands at position 0) -- never assume the last row.
  const std::vector<int> order = sortedLayerIndices(*mv);
  for (int i = 0; i < int(order.size()); ++i)
    if (order[size_t(i)] == int(mv->texture_displacement_layers.size()) - 1)
      return i;
  return int(order.size()) - 1;
}

// ── layer remove / duplicate / reorder ─────────────────────────────────────

bool TextureDisplacementService::removeTextureLayer(int objectIndex, int volumeIndex,
                                                    int layerIndex)
{
  Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  Slic3r::ModelObject *mo = objectAt(objectIndex);
  if (!mv || !mo || layerIndex < 0 ||
      layerIndex >= int(mv->texture_displacement_layers.size()))
    return false;
  const std::vector<int> order = sortedLayerIndices(*mv);
  const int slot = mv->texture_displacement_layers[size_t(order[size_t(layerIndex)])].slot;

  const VolumeTextureState before = captureVolumeState(objectIndex, volumeIndex);
  // Erase the layer...
  auto &layers = mv->texture_displacement_layers;
  layers.erase(std::remove_if(layers.begin(), layers.end(),
                              [slot](const Slic3r::TextureDisplacementLayer &l) {
                                return l.slot == slot;
                              }),
               layers.end());
  // ...and reset its slot mask on EVERY model part of the object (upstream
  // remove_texture_layer :5176-5195 -- paint left in the slot on another part
  // would still bake, and the next layer added would reuse the slot).
  if (slot >= 0 && slot < int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS))
    for (Slic3r::ModelVolume *part : mo->volumes)
      if (part && part->is_model_part())
        part->texture_displacement_facet(slot).reset();

  const VolumeTextureState after = captureVolumeState(objectIndex, volumeIndex);
  pushStackCommand(objectIndex, before, after, tr("移除纹理置换层"));
  touchLayerStack(objectIndex, volumeIndex);
  return true;
}

int TextureDisplacementService::duplicateTextureLayer(int objectIndex, int volumeIndex,
                                                      int layerIndex)
{
  Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv || layerIndex < 0 ||
      layerIndex >= int(mv->texture_displacement_layers.size()))
    return -1;
  const std::vector<int> order = sortedLayerIndices(*mv);
  const Slic3r::TextureDisplacementLayer &src =
      mv->texture_displacement_layers[size_t(order[size_t(layerIndex)])];
  if (src.empty()) {
    m_lastError = tr("该层没有纹理可复制");
    return -1;
  }
  Slic3r::TextureDisplacementLayer copy = src; // image_data shares the blob
  // path_in_3mf is per-archive state of the source layer; the duplicate has
  // not been written to any archive yet.
  copy.path_in_3mf.clear();
  return pushNewLayer(objectIndex, volumeIndex, std::move(copy), tr("复制纹理置换层"));
}

bool TextureDisplacementService::moveTextureLayer(int objectIndex, int volumeIndex,
                                                  int fromLayerIndex, int toLayerIndex)
{
  Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  Slic3r::ModelObject *mo = objectAt(objectIndex);
  if (!mv || !mo)
    return false;
  const std::vector<int> order = sortedLayerIndices(*mv);
  if (fromLayerIndex < 0 || fromLayerIndex >= int(order.size()) ||
      toLayerIndex < 0 || toLayerIndex >= int(order.size()) ||
      fromLayerIndex == toLayerIndex)
    return false;

  // Upstream move_texture_layer (:5214-5260): the summary indices address the
  // slot-sorted sequence; moving walks ADJACENT slot swaps so every layer in
  // between shifts by one and keeps its exact paint-mask binding.
  const int fromSlot = mv->texture_displacement_layers[size_t(order[size_t(fromLayerIndex)])].slot;
  const int toSlot = mv->texture_displacement_layers[size_t(order[size_t(toLayerIndex)])].slot;

  const VolumeTextureState before = captureVolumeState(objectIndex, volumeIndex);
  for (int slot = fromSlot; slot != toSlot; slot += (toSlot > fromSlot ? 1 : -1)) {
    const int other = slot + (toSlot > fromSlot ? 1 : -1);
    // swap_layer_slots (:5189-5211): exchange both layers' slot fields and
    // both slots' masks on every model part of the object.
    for (Slic3r::ModelVolume *part : mo->volumes) {
      if (!part || !part->is_model_part())
        continue;
      Slic3r::TriangleSelector::TriangleSplittingData dataA =
          part->texture_displacement_facet(slot).get_data();
      Slic3r::TriangleSelector::TriangleSplittingData dataB =
          part->texture_displacement_facet(other).get_data();
      part->texture_displacement_facet(slot).set_data(std::move(dataB));
      part->texture_displacement_facet(other).set_data(std::move(dataA));
    }
    for (Slic3r::TextureDisplacementLayer &l : mv->texture_displacement_layers) {
      if (l.slot == slot)
        l.slot = other;
      else if (l.slot == other)
        l.slot = slot;
    }
  }
  const VolumeTextureState after = captureVolumeState(objectIndex, volumeIndex);
  pushStackCommand(objectIndex, before, after, tr("调整纹理层顺序"));
  touchLayerStack(objectIndex, volumeIndex);
  return true;
}

// ── parameter / option updates ─────────────────────────────────────────────

bool TextureDisplacementService::updateTextureLayerParam(int objectIndex,
                                                         int volumeIndex,
                                                         int layerIndex,
                                                         const QString &key,
                                                         const QVariant &value)
{
  Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv || layerIndex < 0 ||
      layerIndex >= int(mv->texture_displacement_layers.size()))
    return false;
  const std::vector<int> order = sortedLayerIndices(*mv);
  Slic3r::TextureDisplacementLayer &l =
      mv->texture_displacement_layers[size_t(order[size_t(layerIndex)])];
  const double d = value.toDouble();
  const bool b = value.toBool();
  const int i = value.toInt();
  bool ok = true;
  if (key == QStringLiteral("depth_mm"))
    l.depth_mm = float(d);
  else if (key == QStringLiteral("tiling_scale"))
    l.tiling_scale = float(d);
  else if (key == QStringLiteral("rotation_deg"))
    l.rotation_deg = float(d);
  else if (key == QStringLiteral("offset_x"))
    l.offset.x() = float(d);
  else if (key == QStringLiteral("offset_y"))
    l.offset.y() = float(d);
  else if (key == QStringLiteral("invert"))
    l.invert = b;
  else if (key == QStringLiteral("midlevel"))
    l.midlevel = float(d);
  else if (key == QStringLiteral("smoothing"))
    l.smoothing = float(d);
  else if (key == QStringLiteral("edge_smoothing"))
    l.edge_smoothing = b;
  else if (key == QStringLiteral("edge_smoothing_amount"))
    l.edge_smoothing_amount = float(d);
  else if (key == QStringLiteral("tile_enabled"))
    l.tile_enabled = b;
  else if (key == QStringLiteral("tile_mode"))
    l.tile_method = Slic3r::TextureTileMethod(i);
  else if (key == QStringLiteral("projection_mode"))
    l.projection_method = Slic3r::TextureProjectionMethod(i);
  else if (key == QStringLiteral("blend_mode"))
    l.blend_mode = Slic3r::TextureBlendMode(i);
  else if (key == QStringLiteral("lscm_seam_angle_deg"))
    l.lscm_seam_angle_deg = float(d);
  else if (key == QStringLiteral("auto_connect_islands"))
    l.auto_connect_islands = b;
  else if (key == QStringLiteral("color_enabled"))
    l.color_enabled = b;
  else if (key == QStringLiteral("name"))
    l.name = value.toString().toStdString();
  else if (key == QStringLiteral("view_project_projective"))
    l.view_project_projective = b;
  else if (key == QStringLiteral("view_project_right") ||
           key == QStringLiteral("view_project_up")) {
    const QVariantList v = value.toList();
    if (v.size() != 3)
      return false;
    Slic3r::Vec3f &axis = key == QStringLiteral("view_project_right")
                              ? l.view_project_right
                              : l.view_project_up;
    axis = Slic3r::Vec3f(float(v[0].toDouble()), float(v[1].toDouble()),
                         float(v[2].toDouble()));
  } else if (key == QStringLiteral("view_project_matrix")) {
    // Row-major 3x4 projective map (TextureDisplacementLayer::
    // view_project_matrix, sampled through project_uv_projective()).
    const QVariantList v = value.toList();
    if (v.size() != 12)
      return false;
    for (int k = 0; k < 12; ++k)
      l.view_project_matrix[size_t(k)] = float(v[size_t(k)].toDouble());
    l.view_project_projective = true;
  } else if (key.startsWith(QStringLiteral("preview_adjust."))) {
    // Live image adjustments (TextureAdjustments): applied by
    // decode_height_texture() on every read, deliberately NOT serialized
    // (an open editor's state, not a property of the layer).
    const QString adj = key.mid(QStringView(u"preview_adjust.").size());
    if (adj == QStringLiteral("brightness"))
      l.preview_adjust.brightness = float(d);
    else if (adj == QStringLiteral("contrast"))
      l.preview_adjust.contrast = float(d);
    else if (adj == QStringLiteral("sharpness"))
      l.preview_adjust.sharpness = float(d);
    else if (adj == QStringLiteral("blur"))
      l.preview_adjust.blur = float(d);
    else if (adj == QStringLiteral("hue_deg"))
      l.preview_adjust.hue_deg = float(d);
    else
      ok = false;
  } else {
    ok = false;
  }
  if (!ok) {
    m_lastError = tr("未知纹理层参数：%1").arg(key);
    return false;
  }
  touchLayerStack(objectIndex, volumeIndex);
  return true;
}

bool TextureDisplacementService::updateTextureStackOption(int objectIndex,
                                                          int volumeIndex,
                                                          const QString &key,
                                                          const QVariant &value)
{
  Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv)
    return false;
  Slic3r::TextureDisplacementOptions &o = mv->texture_displacement_options;
  const double d = value.toDouble();
  const bool b = value.toBool();
  bool ok = true;
  if (key == QStringLiteral("displace_border"))
    o.displace_border = b;
  else if (key == QStringLiteral("smooth_enabled"))
    o.smooth_enabled = b;
  else if (key == QStringLiteral("smooth_strength"))
    o.smooth_strength = float(d);
  else if (key == QStringLiteral("smooth_iterations"))
    o.smooth_iterations = value.toInt();
  else if (key == QStringLiteral("smooth_skip_border"))
    o.smooth_skip_border = b;
  else if (key == QStringLiteral("pipeline_v2"))
    o.pipeline_v2 = b;
  else if (key == QStringLiteral("v2_refine_mm"))
    o.v2_refine_mm = float(d);
  else if (key == QStringLiteral("v2_regularize"))
    o.v2_regularize = b;
  else if (key == QStringLiteral("v2_max_triangles_k"))
    o.v2_max_triangles_k = value.toInt();
  else if (key == QStringLiteral("v2_relocate"))
    o.v2_relocate = b;
  else
    ok = false;
  if (!ok) {
    m_lastError = tr("未知纹理堆栈选项：%1").arg(key);
    return false;
  }
  touchLayerStack(objectIndex, volumeIndex);
  return true;
}

bool TextureDisplacementService::clearTextureLayerMask(int objectIndex,
                                                       int volumeIndex,
                                                       int layerIndex)
{
  Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv || layerIndex < 0 ||
      layerIndex >= int(mv->texture_displacement_layers.size()))
    return false;
  const std::vector<int> order = sortedLayerIndices(*mv);
  const int slot = mv->texture_displacement_layers[size_t(order[size_t(layerIndex)])].slot;
  // Undoable paint write (kind 4 + slot): the same PaintCommand route the
  // brush strokes take, so undo/redo restore the mask byte-exactly.
  const QByteArray before =
      m_project ? m_project->capturePaintSnapshot(objectIndex, volumeIndex,
                                                  int(PaintKind::TextureDisplacement), slot)
                : QByteArray{};
  if (!m_project ||
      !m_project->clearPaintOnModelVolume(objectIndex, volumeIndex,
                                          PaintKind::TextureDisplacement, slot))
    return false;
  if (m_undoManager && m_project) {
    auto *cmd = new PaintCommand(objectIndex, volumeIndex,
                                 int(PaintKind::TextureDisplacement), before,
                                 m_project, nullptr, slot);
    cmd->setNewResult(m_project->capturePaintSnapshot(
        objectIndex, volumeIndex, int(PaintKind::TextureDisplacement), slot));
    m_undoManager->push(cmd);
  }
  if (m_paintResync)
    m_paintResync(objectIndex, volumeIndex, int(PaintKind::TextureDisplacement), slot);
  touchLayerStack(objectIndex, volumeIndex);
  return true;
}

// ── queries ────────────────────────────────────────────────────────────────

int TextureDisplacementService::textureLayerCount(int objectIndex, int volumeIndex) const
{
  const Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  return mv ? int(mv->texture_displacement_layers.size()) : 0;
}

QVariantMap TextureDisplacementService::textureStackOptions(int objectIndex,
                                                            int volumeIndex) const
{
  QVariantMap out;
  const Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv)
    return out;
  const Slic3r::TextureDisplacementOptions &o = mv->texture_displacement_options;
  out.insert(QStringLiteral("displace_border"), o.displace_border);
  out.insert(QStringLiteral("smooth_enabled"), o.smooth_enabled);
  out.insert(QStringLiteral("smooth_strength"), double(o.smooth_strength));
  out.insert(QStringLiteral("smooth_iterations"), o.smooth_iterations);
  out.insert(QStringLiteral("smooth_skip_border"), o.smooth_skip_border);
  out.insert(QStringLiteral("pipeline_v2"), o.pipeline_v2);
  out.insert(QStringLiteral("v2_refine_mm"), double(o.v2_refine_mm));
  out.insert(QStringLiteral("v2_regularize"), o.v2_regularize);
  out.insert(QStringLiteral("v2_max_triangles_k"), o.v2_max_triangles_k);
  out.insert(QStringLiteral("v2_relocate"), o.v2_relocate);
  return out;
}

QVariantList TextureDisplacementService::textureLayerSummaries(int objectIndex,
                                                               int volumeIndex) const
{
  QVariantList out;
  const Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv)
    return out;
  const quint64 volumeId = quint64(mv->id().id);
  for (const int layerIdx : sortedLayerIndices(*mv)) {
    const Slic3r::TextureDisplacementLayer &l =
        mv->texture_displacement_layers[size_t(layerIdx)];
    QVariantMap entry;
    entry.insert(QStringLiteral("layerIndex"), layerIdx);
    entry.insert(QStringLiteral("slot"), l.slot);
    entry.insert(QStringLiteral("name"), QString::fromStdString(l.name));
    entry.insert(QStringLiteral("enabled"),
                 layerEnabledFlag(objectIndex, volumeId, l.slot));
    entry.insert(QStringLiteral("depth"), double(l.depth_mm));
    entry.insert(QStringLiteral("tilingScale"), double(l.tiling_scale));
    entry.insert(QStringLiteral("rotation"), double(l.rotation_deg));
    entry.insert(QStringLiteral("offsetX"), double(l.offset.x()));
    entry.insert(QStringLiteral("offsetY"), double(l.offset.y()));
    entry.insert(QStringLiteral("invert"), l.invert);
    entry.insert(QStringLiteral("midlevel"), double(l.midlevel));
    entry.insert(QStringLiteral("smoothing"), double(l.smoothing));
    entry.insert(QStringLiteral("edgeSmoothing"), l.edge_smoothing);
    entry.insert(QStringLiteral("edgeSmoothingAmount"),
                 double(l.edge_smoothing_amount));
    entry.insert(QStringLiteral("tileEnabled"), l.tile_enabled);
    entry.insert(QStringLiteral("tileMode"), int(l.tile_method));
    entry.insert(QStringLiteral("projectionMode"), int(l.projection_method));
    entry.insert(QStringLiteral("blendMode"), int(l.blend_mode));
    entry.insert(QStringLiteral("lscmSeamAngle"), double(l.lscm_seam_angle_deg));
    entry.insert(QStringLiteral("autoConnectIslands"), l.auto_connect_islands);
    entry.insert(QStringLiteral("colorEnabled"), l.color_enabled);
    entry.insert(QStringLiteral("hasTexture"), !l.empty());
    // Source image size straight out of the PNG header (decoded lazily; the
    // bytes never leave C++).
    if (l.image_data && !l.image_data->empty()) {
      QImage img = QImage::fromData(l.image_data->data(), int(l.image_data->size()));
      entry.insert(QStringLiteral("imageWidth"), img.width());
      entry.insert(QStringLiteral("imageHeight"), img.height());
    } else {
      entry.insert(QStringLiteral("imageWidth"), 0);
      entry.insert(QStringLiteral("imageHeight"), 0);
    }
    entry.insert(QStringLiteral("adjustBrightness"), double(l.preview_adjust.brightness));
    entry.insert(QStringLiteral("adjustContrast"), double(l.preview_adjust.contrast));
    entry.insert(QStringLiteral("adjustSharpness"), double(l.preview_adjust.sharpness));
    entry.insert(QStringLiteral("adjustBlur"), double(l.preview_adjust.blur));
    entry.insert(QStringLiteral("adjustHueDeg"), double(l.preview_adjust.hue_deg));

    // paintedFacetCount: ENFORCER leaves of the slot mask, counted via a
    // selector deserialize; cached on the annotation's timestamp so summary
    // refreshes between mask edits are free.
    const Slic3r::FacetsAnnotation &fa = mv->texture_displacement_facet(l.slot);
    const quint64 stamp = quint64(fa.timestamp());
    const auto cacheKey = std::make_pair(volumeId, l.slot);
    int painted = 0;
    const auto cached = m_paintCountCache.find(cacheKey);
    if (cached != m_paintCountCache.end() && cached->second.first == stamp) {
      painted = cached->second.second;
    } else if (!fa.empty() && m_project) {
      if (auto mesh = m_project->volumeMeshTriangleMesh(objectIndex, volumeIndex)) {
        Slic3r::TriangleSelector selector(*mesh);
        if (m_project->deserializePaintIntoSelector(
                objectIndex, volumeIndex, PaintKind::TextureDisplacement, selector,
                l.slot)) {
          const indexed_triangle_set paintedIts =
              selector.get_facets(Slic3r::EnforcerBlockerType::ENFORCER);
          painted = int(paintedIts.indices.size());
        }
      }
      m_paintCountCache[cacheKey] = {stamp, painted};
    }
    entry.insert(QStringLiteral("paintedFacetCount"), painted);
    out.append(entry);
  }
  return out;
}

// ── async preview / bake ───────────────────────────────────────────────────

void TextureDisplacementService::snapshotFromVolume(Slic3r::ModelVolume &mv,
                                                    VolumeBakeInput &input,
                                                    bool isPreview) const
{
  input.volumeId = quint64(mv.id().id);
  input.base_mesh = mv.mesh().its;
  input.layers = mv.texture_displacement_layers;
  input.options = mv.texture_displacement_options;
  // The preview is looked at, not printed: skip simplification like the
  // upstream preview job does (v2_max_triangles_k = 0, same relief, a
  // fraction of the bake's time).
  if (isPreview && input.options.pipeline_v2)
    input.options.v2_max_triangles_k = 0;
  // Disabled layers are excluded session-side (never serialized upstream
  // state; the masks stay intact).
  const auto enabledIt = m_layerEnabled.find({input.objectIndex, input.volumeId});
  const bool anyDisabled =
      enabledIt != m_layerEnabled.end() &&
      std::any_of(enabledIt->second.begin(), enabledIt->second.end(),
                  [](bool v) { return !v; });
  if (anyDisabled) {
    std::vector<Slic3r::TextureDisplacementLayer> enabledOnly;
    enabledOnly.reserve(input.layers.size());
    for (const Slic3r::TextureDisplacementLayer &l : input.layers)
      if (layerEnabledFlag(input.objectIndex, input.volumeId, l.slot))
        enabledOnly.push_back(l);
    input.layers = std::move(enabledOnly);
  }
  input.volume_to_world = Slic3r::texture_displacement_volume_to_world(mv);
  input.texture_anchor =
      Slic3r::Vec3d(input.volume_to_world.translation());
  // resting_drop for a single-part object is exactly 0 (upstream
  // resting_drops: the lowest part's drop is 0 and a single-part object bakes
  // against its own bottom).
  input.resting_drop = 0.f;
  if (mv.has_texture_uv())
    input.model_uv = mv.texture_uv;
  for (int slot = 0; slot < int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS); ++slot)
    input.facets_data[size_t(slot)] = mv.texture_displacement_facet(slot).get_data();

  // Colour mapping is opt-in per layer; the palette + Lab quantizers are
  // captured on the GUI thread from the active filament colours so the worker
  // never touches project config.
  input.colorSettings = buildColorSettings(mv);
  if (!input.colorSettings.empty())
    buildColorQuantizers(input.colorSettings, input);
}

void TextureDisplacementService::reportProgress(int percent, int generation)
{
  // A superseded run never publishes progress (the newer job owns the line).
  if (generation != m_generation.load())
    return;
  const double p = std::clamp(double(percent), 0.0, 100.0);
  m_lastProgress = p;
  emit progressChanged(p, m_lastStatus);
  emit jobStateChanged();
}

void TextureDisplacementService::runJob(VolumeBakeInput input, bool isPreview,
                                         int previewSlot)
{
  // One active job: a new request cancels the previous token and bumps the
  // generation, so the previous completion (queued or racing) is dropped.
  const int generation = ++m_generation;
  if (m_activeCancel)
    m_activeCancel->store(true);
  m_activeCancel = std::make_shared<std::atomic<bool>>(false);
  const std::shared_ptr<std::atomic<bool>> cancel = m_activeCancel;
  m_busy.store(true);
  m_lastError.clear();
  m_lastProgress = 0.0;
  m_lastStatus = isPreview ? tr("计算纹理置换预览") : tr("烘焙纹理置换");
  emit jobStateChanged();

  struct JobResult {
    std::shared_ptr<indexed_triangle_set> mesh;
    std::vector<uint8_t> triangleColor;
    QString workerError;
    bool canceled = false;
  };

  auto *watcher = new QFutureWatcher<JobResult>(this);
  connect(this, &QObject::destroyed, watcher, [cancel] {
    if (cancel)
      cancel->store(true);
  });
  connect(watcher, &QFutureWatcherBase::progressValueChanged, this,
          [this, generation](int percent) {
            reportProgress(percent, generation);
          }, Qt::QueuedConnection);
  connect(watcher, &QFutureWatcherBase::finished, this,
          [this, watcher, generation, input, isPreview, previewSlot]() {
            watcher->deleteLater();
            auto future = watcher->future();
            const JobResult res = (!future.isCanceled() && future.resultCount() > 0)
                ? future.takeResult()
                : JobResult{{}, {}, QString(), true};
            finishJob(generation, input, res.mesh, res.canceled, isPreview,
                      previewSlot, res.workerError, res.triangleColor);
          }, Qt::QueuedConnection);

  watcher->setFuture(QtConcurrent::run([input, cancel](QPromise<JobResult> &promise) mutable {
    promise.setProgressRange(0, 100);
    int reported = -1;
    JobResult out;
    try {
      Slic3r::TextureBakeStats stats;
      Slic3r::TextureColorRequest colorRequest;
      const bool wantColor = !input.colorSettings.empty() && input.colorQuantize;
      if (wantColor) {
        colorRequest.quantize = input.colorQuantize;
        colorRequest.quantize_pure = input.colorQuantizePure;
        colorRequest.despeckle_passes = input.colorSettings.despeckle_passes;
        colorRequest.out_triangle = &out.triangleColor;
      }
      indexed_triangle_set mesh = Slic3r::build_texture_displacement(
          input.base_mesh, input.layers, input.facets_data, input.options,
          // DisplacementProgressFn: false aborts, and the abort path returns
          // an EMPTY mesh -- a cancelled run is never a partial result
          // (TextureDisplacement.hpp build_texture_displacement contract).
          [cancel, &promise, &reported](int percent) -> bool {
            if (cancel->load())
              return false;
            // Throttle to whole percent points; QFutureWatcher delivers
            // progress updates safely to the GUI thread.
            if (percent > reported) {
              reported = percent;
              promise.setProgressValue(percent);
            }
            return true;
          },
          wantColor ? &colorRequest : nullptr,
          input.volume_to_world, /*debug=*/nullptr, &stats,
          input.model_uv.empty() ? nullptr : &input.model_uv, &input.texture_anchor,
          input.resting_drop);
      out.mesh = std::make_shared<indexed_triangle_set>(std::move(mesh));
    } catch (const std::exception &e) {
      out.workerError = QString::fromUtf8(e.what());
    } catch (...) {
      out.workerError = QStringLiteral("unknown engine exception");
    }
    out.canceled = cancel->load();
    promise.addResult(std::move(out));
  }));
}

void TextureDisplacementService::finishJob(int generation, const VolumeBakeInput &input,
                                           std::shared_ptr<indexed_triangle_set> result,
                                           bool canceled, bool isPreview, int previewSlot,
                                           const QString &workerError,
                                           const std::vector<uint8_t> &triangleColor)
{
  // GUI-thread completion. Any newer request invalidates this generation --
  // a stale completion is dropped whole, never half-applied (and never
  // clears the newer job's busy/progress state).
  if (generation != m_generation.load())
    return;
  m_busy.store(false);
  m_lastProgress = 100.0;
  if (canceled) {
    m_lastStatus = tr("已取消");
    emit jobStateChanged();
    if (!isPreview)
      emit bakeFinished(input.objectIndex, input.volumeIndex, false, tr("已取消"));
    return;
  }
  if (!result || result->vertices.empty()) {
    m_lastError = workerError.isEmpty() ? tr("引擎返回空结果") : workerError;
    m_lastStatus = tr("失败");
    emit jobStateChanged();
    if (!isPreview)
      emit bakeFinished(input.objectIndex, input.volumeIndex, false, m_lastError);
    return;
  }
  if (!isPreview) {
    commitBake(input, std::move(*result), triangleColor);
    return;
  }
  // Preview: cache in C++ only; QML learns through previewReady metadata.
  // The B5-B render payload rides along and lands on the C++ bus for the
  // renderer (megabyte-scale vertices/UVs/height pixels never cross QML).
  PreviewCacheEntry entry{generation, input.volumeId, std::move(result), nullptr};
  entry.renderData = buildPreviewPayload(input, *entry.mesh, previewSlot);
  const auto key = std::make_pair(input.objectIndex, input.volumeIndex);
  m_previewCache[key] = entry;
  if (entry.renderData)
    TexturePreviewBus::instance().publish(input.objectIndex, input.volumeIndex,
                                          entry.renderData, quint64(generation));
  m_lastStatus = tr("预览已更新");
  emit jobStateChanged();
  emit previewReady(input.objectIndex, input.volumeIndex, generation);
}

bool TextureDisplacementService::requestPreview(int objectIndex, int volumeIndex)
{
  return requestPreview(objectIndex, volumeIndex, /*textureSlot=*/0);
}

bool TextureDisplacementService::requestPreview(int objectIndex, int volumeIndex,
                                                int textureSlot)
{
  Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv || mv->texture_displacement_layers.empty() ||
      !mv->is_texture_displacement_painted()) {
    m_lastError = tr("该部件没有可预览的纹理置换层");
    emit jobStateChanged();
    return false;
  }
  VolumeBakeInput input;
  input.objectIndex = objectIndex;
  input.volumeIndex = volumeIndex;
  snapshotFromVolume(*mv, input, /*isPreview=*/true);
  runJob(std::move(input), /*isPreview=*/true,
         clampedTextureSlot(textureSlot));
  return true;
}

bool TextureDisplacementService::requestBake(int objectIndex, int volumeIndex)
{
  Slic3r::ModelVolume *mv = volumeAt(objectIndex, volumeIndex);
  if (!mv || mv->texture_displacement_layers.empty() ||
      !mv->is_texture_displacement_painted()) {
    m_lastError = tr("该部件没有可烘焙的纹理置换层");
    emit jobStateChanged();
    return false;
  }
  VolumeBakeInput input;
  input.objectIndex = objectIndex;
  input.volumeIndex = volumeIndex;
  snapshotFromVolume(*mv, input, /*isPreview=*/false);
  runJob(std::move(input), /*isPreview=*/false, /*previewSlot=*/0);
  return true;
}

void TextureDisplacementService::cancelActiveJob()
{
  // The worker's DisplacementProgressFn checks this token; the engine's
  // cancel contract (empty result on abort) means the queued completion
  // carries canceled=true and commits nothing.
  if (m_activeCancel)
    m_activeCancel->store(true);
}

std::shared_ptr<const indexed_triangle_set>
TextureDisplacementService::previewMesh(int objectIndex, int volumeIndex) const
{
  const auto it = m_previewCache.find({objectIndex, volumeIndex});
  if (it == m_previewCache.end())
    return nullptr;
  return it->second.mesh;
}

std::shared_ptr<const TexturePreviewRenderData>
TextureDisplacementService::previewRenderData(int objectIndex, int volumeIndex) const
{
  const auto it = m_previewCache.find({objectIndex, volumeIndex});
  if (it == m_previewCache.end())
    return nullptr;
  return it->second.renderData;
}

void TextureDisplacementService::setPreviewWorldTransform(int objectIndex, int volumeIndex,
                                                          const QMatrix4x4 &worldGl)
{
  const float *v = worldGl.constData();  // column-major, row-major transposed below
  // QMatrix4x4::constData() is column-major; the payload keeps the row-major
  // form the shader/extraction convention uses (transposed read).
  auto &slot = m_previewWorldGl[{objectIndex, volumeIndex}];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      slot[r * 4 + c] = v[c * 4 + r];
}

void TextureDisplacementService::clearPreviewRenderData(int objectIndex, int volumeIndex)
{
  const auto key = std::make_pair(objectIndex, volumeIndex);
  const auto it = m_previewCache.find(key);
  if (it != m_previewCache.end())
    it->second.renderData.reset();
  TexturePreviewBus::instance().clear(objectIndex, volumeIndex);
}

// ── B5-B: render payload build (GUI thread) ────────────────────────────────
// Upstream reference: GLGizmoTextureDisplacement::rebuild_shaded_preview_mesh
// (per-corner UVs for the vertex-uv projections, patch frame for the wrapping
// projections) + layer_projection_frame (texture_displacement_patch_frame in
// the bake frame).
std::shared_ptr<const TexturePreviewRenderData>
TextureDisplacementService::buildPreviewPayload(const VolumeBakeInput &input,
                                                const indexed_triangle_set &displaced,
                                                int previewSlot) const
{
  Slic3r::ModelVolume *mv = volumeAt(input.objectIndex, input.volumeIndex);
  // The volume was replaced since the worker snapshot: no payload.
  if (!mv || quint64(mv->id().id) != input.volumeId)
    return nullptr;

  auto payload = std::make_shared<TexturePreviewRenderData>();
  payload->objectIndex = input.objectIndex;
  payload->volumeIndex = input.volumeIndex;
  payload->volumeId = input.volumeId;
  // Engine ITS -> Qt-POD soup (one conversion per preview; the ITS itself
  // stays in the service's previewMesh cache for direct consumers).
  {
    const size_t triCount = displaced.indices.size();
    payload->triangles.resize(int(triCount * 9));
    float *soup = payload->triangles.data();
    for (size_t f = 0; f < triCount; ++f)
      for (int k = 0; k < 3; ++k) {
        const int idx = displaced.indices[f][k];
        const Slic3r::Vec3f &v = displaced.vertices[size_t(idx)];
        float *dst = soup + f * 9 + size_t(k) * 3;
        dst[0] = v.x();
        dst[1] = v.y();
        dst[2] = v.z();
      }
  }
  // The GL-world chain the VM stamped for this volume (identity until set).
  {
    const auto worldIt = m_previewWorldGl.find({input.objectIndex, input.volumeIndex});
    if (worldIt != m_previewWorldGl.end()) {
      std::copy(worldIt->second.begin(), worldIt->second.end(), payload->worldGl);
      payload->hasWorldGl = true;
    }
  }

  // ── Paint flags onto the displaced topology (the bake's own foot-point
  // transfer, limited to the ACTIVE layer's slot mask). ──
  if (previewSlot >= 0 && previewSlot < int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS)) {
    const Slic3r::TriangleSelector::TriangleSplittingData mask =
        mv->texture_displacement_facet(previewSlot).get_data();
    payload->maskTimestamp = quint64(mv->texture_displacement_facet(previewSlot).timestamp());
    if (!mask.bitstream.empty() || !mask.triangles_to_split.empty()) {
      const std::vector<uint8_t> painted =
          Slic3r::transfer_facet_paint(input.base_mesh, mask, displaced);
      payload->paintedPerTriangle =
          QVector<uint8_t>(painted.cbegin(), painted.cend());
    } else {
      payload->paintedPerTriangle.fill(0, int(displaced.indices.size()));
    }

    // ── Per-corner UVs for the vertex-uv projections, exact only while the
    // preview kept the base topology (the classic path; pipeline_v2 refines
    // and loses the per-triangle source map, so those fall back to the
    // in-shader triplanar reconstruction exactly like upstream's
    // use_vertex_uv=0). ──
    const bool topologyPreserved =
        displaced.indices.size() == input.base_mesh.indices.size();
    const auto layerIt = std::find_if(input.layers.begin(), input.layers.end(),
                                      [previewSlot](const Slic3r::TextureDisplacementLayer &l) {
                                        return l.slot == previewSlot;
                                      });
    if (topologyPreserved && layerIt != input.layers.end()) {
      const Slic3r::TextureDisplacementLayer &layer = *layerIt;
      const bool vertexUvProjection =
          layer.projection_method == Slic3r::TextureProjectionMethod::LSCM ||
          layer.projection_method == Slic3r::TextureProjectionMethod::ModelUV ||
          layer.projection_method == Slic3r::TextureProjectionMethod::ViewProjected;
      if (vertexUvProjection) {
        // Painted patch + its source map (per base-mesh triangle), exactly
        // what extract_painted_patch hands back for the bake.
        Slic3r::TriangleSelector selector(*m_project->volumeMeshTriangleMesh(
            input.objectIndex, input.volumeIndex));
        if (m_project->deserializePaintIntoSelector(
                input.objectIndex, input.volumeIndex,
                PaintKind::TextureDisplacement, selector, previewSlot)) {
          std::vector<int> patchSource;
          const indexed_triangle_set patch =
              selector.get_facets_strict(Slic3r::EnforcerBlockerType::ENFORCER,
                                         &patchSource);
          std::vector<Slic3r::Vec2f> cornerUv;
          if (!patch.indices.empty() &&
              patchSource.size() == patch.indices.size()) {
            if (layer.projection_method == Slic3r::TextureProjectionMethod::LSCM) {
              std::vector<Slic3r::Vec2f> uv =
                  Slic3r::compute_lscm_corner_uvs(patch, layer);
              // apply_uv_transform folds tiling/rotation/aspect/offset in —
              // compute_lscm_corner_uvs returns the raw unwrap coordinates.
              const float aspect = layer.image_data && !layer.image_data->empty()
                                       ? [&] {
                                           const auto decoded = Slic3r::decode_height_texture(layer, /*keep_decoded=*/false);
                                           return decoded.empty() ? 1.f
                                              : float(decoded.width) / float(std::max(1, decoded.height));
                                       }()
                                       : 1.f;
              for (Slic3r::Vec2f &p : uv)
                p = Slic3r::apply_uv_transform(p, layer, aspect);
              cornerUv = std::move(uv);
            } else if (layer.projection_method ==
                           Slic3r::TextureProjectionMethod::ModelUV &&
                       !input.model_uv.empty()) {
              cornerUv = Slic3r::compute_model_corner_uvs(input.base_mesh,
                                                          input.model_uv, patch,
                                                          patchSource);
            } else {
              // ViewProjected: exact projective map per corner (the same
              // project_uv_projective the bake samples through; a corner
              // behind the projector leaves the uv at 0, where the sampler
              // reads a non-tiled placement's outside as height 0).
              cornerUv.assign(patch.indices.size() * 3, Slic3r::Vec2f::Zero());
              for (size_t f = 0; f < patch.indices.size(); ++f)
                for (int k = 0; k < 3; ++k) {
                  const Slic3r::Vec3f &pos =
                      patch.vertices[size_t(patch.indices[f][size_t(k)])];
                  Slic3r::Vec2f uv;
                  if (Slic3r::project_uv_projective(layer.view_project_matrix, pos, uv))
                    cornerUv[f * 3 + size_t(k)] = uv;
                }
            }
          }
          // Fan the patch corner UVs out over the full displaced mesh's
          // triangle list (unpainted triangles keep uv 0; weight 0 gates
          // them out of the shading anyway). Qt layout: uv2 per corner,
          // triangle-major like the soup.
          if (cornerUv.size() == patch.indices.size() * 3) {
            QVector<float> full(int(displaced.indices.size()) * 6, 0.0f);
            for (size_t f = 0; f < patch.indices.size(); ++f) {
              const int base_tri = patchSource[f];
              if (base_tri < 0 || size_t(base_tri) >= displaced.indices.size())
                continue;
              for (int k = 0; k < 3; ++k) {
                full[size_t(base_tri) * 6 + size_t(k) * 2] = cornerUv[f * 3 + size_t(k)].x();
                full[size_t(base_tri) * 6 + size_t(k) * 2 + 1] = cornerUv[f * 3 + size_t(k)].y();
              }
            }
            payload->cornerUv = std::move(full);
          }
        }
      }
    }

    // Decoded height field for the sampler: the decode-cache result packed
    // into the Qt payload (row-major grayscale bytes; the pass uploads them
    // to an R8 texture C++-side).
    if (layerIt != input.layers.end() && !layerIt->empty()) {
      const Slic3r::DecodedHeightTexture decoded =
          Slic3r::decode_height_texture(*layerIt);
      if (!decoded.empty()) {
        payload->heightWidth = decoded.width;
        payload->heightHeight = decoded.height;
        payload->heightPixels = QByteArray(reinterpret_cast<const char *>(decoded.pixels.data()),
                                           int(decoded.pixels.size()));
        if (decoded.has_color() && layerIt->color_enabled) {
          payload->colorPixels =
              QByteArray(reinterpret_cast<const char *>(decoded.rgb.data()),
                         int(decoded.rgb.size()));
          const Slic3r::TextureColorSettings settings = buildColorSettings(*mv);
          for (const Slic3r::PrintableColor &entry : settings.palette) {
            if (payload->paletteCount == 64)
              break;
            payload->paletteRgba.push_back(entry.rgb.x());
            payload->paletteRgba.push_back(entry.rgb.y());
            payload->paletteRgba.push_back(entry.rgb.z());
            payload->paletteRgba.push_back(1.0f);
            ++payload->paletteCount;
          }
        }
      }
    }
  }

  // ── Patch frame for the wrapping projections (Cylindrical/Spherical), in
  // the bake frame — the frame the shader's tex_pos lives in. ──
  const auto layerIt = std::find_if(input.layers.begin(), input.layers.end(),
                                    [previewSlot](const Slic3r::TextureDisplacementLayer &l) {
                                      return l.slot == previewSlot;
                                    });
  if (layerIt != input.layers.end() &&
      (layerIt->projection_method == Slic3r::TextureProjectionMethod::Cylindrical ||
       layerIt->projection_method == Slic3r::TextureProjectionMethod::Spherical)) {
    // The bake frame: world orientation + scale anchored at the texture
    // anchor (texture_displacement_bake_frame), then back into the
    // anchor-relative space the shader projects in (world - tex_anchor).
    const Slic3r::Transform3d bakeFrame =
        Slic3r::texture_displacement_bake_frame(input.volume_to_world,
                                                input.texture_anchor);
    const bool framed = !bakeFrame.matrix().isApprox(Slic3r::Transform3d::Identity().matrix());
    const Slic3r::Transform3d anchorInv =
        Slic3r::Transform3d(Eigen::Translation3d(-input.texture_anchor));
    const auto to_anchor_frame = [&](const indexed_triangle_set &src) {
      indexed_triangle_set out = src;
      if (framed)
        for (Slic3r::Vec3f &v : out.vertices)
          v = (bakeFrame * v.cast<double>()).cast<float>();
      for (Slic3r::Vec3f &v : out.vertices)
        v = (anchorInv * v.cast<double>()).cast<float>();
      return out;
    };
    Slic3r::TriangleSelector selector(*m_project->volumeMeshTriangleMesh(
        input.objectIndex, input.volumeIndex));
    if (m_project->deserializePaintIntoSelector(
            input.objectIndex, input.volumeIndex,
            PaintKind::TextureDisplacement, selector, previewSlot)) {
      const indexed_triangle_set patch = selector.get_facets_strict(
          Slic3r::EnforcerBlockerType::ENFORCER);
      if (!patch.indices.empty()) {
        const indexed_triangle_set framePatch = to_anchor_frame(patch);
        const indexed_triangle_set frameMesh = to_anchor_frame(input.base_mesh);
        Slic3r::Vec3f averageNormal;
        Slic3r::Vec3f centerBake, axisBake;
        Slic3r::texture_displacement_patch_frame(
            framePatch, Slic3r::texture_displacement_vertex_normals(frameMesh),
            centerBake, axisBake, averageNormal);
        // The extraction/shader frame is GL world minus the volume's world
        // origin: carry the patch frame out of the bake frame with the same
        // linear maps (pc_gl = W * B^-1 * pc_bake, axis likewise), where W is
        // the stamped GL chain's linear part and B the bake frame's.
        const auto worldIt = m_previewWorldGl.find({input.objectIndex, input.volumeIndex});
        Eigen::Matrix4f wLin = Eigen::Matrix4f::Identity();
        if (worldIt != m_previewWorldGl.end()) {
          for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
              wLin(r, c) = worldIt->second[size_t(r * 4 + c)];
          wLin.block<3, 1>(0, 3).setZero();  // linear part only
        }
        const Eigen::Matrix4f bLin =
            (input.volume_to_world *
             Slic3r::Transform3d(Eigen::Translation3d(input.texture_anchor)).inverse())
                .matrix()
                .cast<float>();
        const Eigen::Matrix4f bakeToGl = wLin * bLin.inverse();
        const Slic3r::Vec3f pcGl =
            (bakeToGl * centerBake.homogeneous().cast<float>()).head<3>();
        const Slic3r::Vec3f axisGl =
            (bakeToGl.block<3, 3>(0, 0) * axisBake.cast<float>()).normalized();
        if (pcGl.allFinite() && axisGl.allFinite()) {
          payload->patchCenter[0] = pcGl.x();
          payload->patchCenter[1] = pcGl.y();
          payload->patchCenter[2] = pcGl.z();
          payload->patchAxis[0] = axisGl.x();
          payload->patchAxis[1] = axisGl.y();
          payload->patchAxis[2] = axisGl.z();
          payload->hasPatchFrame = true;
        }
      }
    }
  }
  return payload;
}

// ── bake commit (GUI thread; upstream BakeJob::finalize commit lambda) ─────

void TextureDisplacementService::commitBake(const VolumeBakeInput &input,
                                             indexed_triangle_set &&result,
                                             const std::vector<uint8_t> &triangleColor)
{
  Slic3r::ModelVolume *mv = volumeAt(input.objectIndex, input.volumeIndex);
  // Staleness check: anything that replaced the volume re-ids it; a bake
  // computed from a replaced mesh is dropped whole (upstream get_model_volume
  // by id doubles as this check).
  if (!mv || quint64(mv->id().id) != input.volumeId) {
    m_lastError = tr("模型已变化，过期烘焙结果已丢弃");
    m_lastStatus = tr("失败");
    emit jobStateChanged();
    emit bakeFinished(input.objectIndex, input.volumeIndex, false, m_lastError);
    return;
  }

  // A bake that moved nothing must not be committed: committing clears the
  // baked layers' paint, so the user would see the paint vanish with no
  // relief in place (upstream `moved` check, BakeJob.cpp:118-138).
  const indexed_triangle_set &out = result;
  const indexed_triangle_set &base = input.base_mesh;
  bool unchanged = out.indices.size() == base.indices.size() &&
                   out.vertices.size() == base.vertices.size();
  for (size_t v = 0; unchanged && v < out.vertices.size(); ++v)
    unchanged = (out.vertices[v] - base.vertices[v]).cwiseAbs().maxCoeff() < 1e-5f;
  if (out.vertices.empty() || unchanged) {
    m_lastError = tr("烘焙未产生位移：请确认层有纹理且深度非零");
    m_lastStatus = tr("无变化");
    emit jobStateChanged();
    emit bakeFinished(input.objectIndex, input.volumeIndex, false, m_lastError);
    return;
  }

  // Undoable commit: the full-object 3MF snapshots carry the mesh, the layer
  // stack, the PNG payloads and every paint mask losslessly (store_bbs_3mf /
  // load_bbs_3mf), so undo restores the exact pre-bake state.
  ObjectSnapshotCommand *undoCmd =
      m_undoManager ? new ObjectSnapshotCommand(input.objectIndex,
                                                tr("烘焙纹理置换"), m_project)
                    : nullptr;

  // Whether the bake replaced the triangles or only moved the vertices it
  // was given (upstream topology_changed, BakeJob.cpp:188-189).
  const bool topologyChanged =
      input.options.pipeline_v2 || out.indices.size() != base.indices.size();

  std::array<Slic3r::TriangleSelector::TriangleSplittingData, 4> beforePaint;
  if (topologyChanged) {
    beforePaint[0] = mv->supported_facets.get_data();
    beforePaint[1] = mv->seam_facets.get_data();
    beforePaint[2] = mv->mmu_segmentation_facets.get_data();
    beforePaint[3] = mv->fuzzy_skin_facets.get_data();
  }

  mv->set_mesh(Slic3r::TriangleMesh(std::move(result)));
  mv->set_new_unique_id();
  mv->calculate_convex_hull();

  if (topologyChanged) {
    // Carry the 4 standard paint channels across the rebuild via foot-point
    // transfer (restore_painting()'s overlap remap cannot follow a surface
    // displaced by the relief depth -- upstream BakeJob.cpp:196-238).
    const std::array<Slic3r::FacetsAnnotation *, 4> target{
        &mv->supported_facets, &mv->seam_facets, &mv->mmu_segmentation_facets,
        &mv->fuzzy_skin_facets};
    for (size_t ch = 0; ch < target.size(); ++ch) {
      const std::vector<uint8_t> state =
          Slic3r::transfer_facet_paint(input.base_mesh, beforePaint[ch],
                                       mv->mesh().its);
      if (state.empty()) {
        target[ch]->reset();
        continue;
      }
      Slic3r::TriangleSelector selector(mv->mesh());
      bool any = false;
      for (size_t t = 0; t < state.size(); ++t)
        if (state[t] != 0) {
          selector.set_facet(int(t), Slic3r::EnforcerBlockerType(state[t]));
          any = true;
        }
      if (any)
        target[ch]->set(selector);
      else
        target[ch]->reset();
    }
  }

  // Colour mapping: the engine wrote one palette entry per triangle into the
  // bake result. Merge those into mmu_segmentation_facets inside this SAME
  // undoable commit (upstream TextureDisplacementBakeJob.cpp:240-257), so undo
  // restores the original filament assignment together with the mesh.
  if (!triangleColor.empty()
      && triangleColor.size() == mv->mesh().its.indices.size()) {
    Slic3r::TriangleSelector selector(mv->mesh());
    const Slic3r::TriangleSelector::TriangleSplittingData existing =
        mv->mmu_segmentation_facets.get_data();
    if (!existing.bitstream.empty())
      selector.deserialize(existing, false);
    bool anyColor = false;
    for (size_t t = 0; t < triangleColor.size(); ++t) {
      const size_t entry = size_t(triangleColor[t]);
      if (entry > 0 && entry <= input.colorSettings.palette.size()) {
        const Slic3r::PrintableColor &color = input.colorSettings.palette[entry - 1];
        const int filament = color.a;
        if (filament >= 0) {
          selector.set_facet(int(t), Slic3r::EnforcerBlockerType(filament + 1));
          anyColor = true;
        }
      }
    }
    if (anyColor)
      mv->mmu_segmentation_facets.set(selector);
  }

  // Clear the paint mask of every layer the bake consumed (a repeat bake /
  // the paint overlay must not act on triangles that no longer represent the
  // unbaked surface). A mask the bake did not consume only survives when the
  // topology is intact (upstream BakeJob.cpp:269-274).
  for (int slot = 0; slot < int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS); ++slot) {
    const auto it = std::find_if(input.layers.begin(), input.layers.end(),
                                 [slot](const Slic3r::TextureDisplacementLayer &l) {
                                   return l.slot == slot;
                                 });
    if (topologyChanged || (it != input.layers.end() && !it->empty()))
      mv->texture_displacement_facet(slot).reset();
  }

  // The model's own UV channel resampled onto the rebuilt mesh (no distance
  // limit: a displaced vertex sits exactly as far as the relief is deep from
  // its foot point -- upstream BakeJob.cpp:279-282).
  if (!input.model_uv.empty())
    mv->texture_uv = topologyChanged
                         ? Slic3r::transfer_uv_channel(input.base_mesh, input.model_uv,
                                                       mv->mesh().its)
                         : input.model_uv;

  if (undoCmd) {
    undoCmd->setAfterState();
    m_undoManager->push(undoCmd);
  }

  m_lastError.clear();
  m_lastStatus = tr("烘焙完成");
  m_paintCountCache.clear();
  // The displaced preview described the pre-bake surface: drop the payload
  // so the viewport overlay returns to zero vertices (upstream closes the
  // preview when the bake commits).
  clearPreviewRenderData(input.objectIndex, input.volumeIndex);
  emit jobStateChanged();
  emit bakeFinished(input.objectIndex, input.volumeIndex, true, QString());
}

// ── texture library (upstream TextureLibrary, Qt port) ─────────────────────

QString TextureDisplacementService::resolveShippedTexturesDir() const
{
  // Same walk-up search PresetService::resolveProfilesDir uses, pointed at
  // resources/textures/displacement so packaged bundles and build/ CLI runs
  // both find the repo's shipped texture tree.
  const QString appDir = QCoreApplication::applicationDirPath();
  QStringList searchPaths = {
      QDir::currentPath() + QStringLiteral("/third_party/OrcaSlicer/resources/textures/displacement"),
      appDir + QStringLiteral("/resources/textures/displacement"),
      appDir + QStringLiteral("/../Resources/textures/displacement"),
      appDir + QStringLiteral("/../third_party/OrcaSlicer/resources/textures/displacement"),
  };
  {
    QDir probeDir(appDir);
    for (int depth = 0; depth < 6 && probeDir.cdUp(); ++depth) {
      searchPaths.append(probeDir.filePath(
          QStringLiteral("third_party/OrcaSlicer/resources/textures/displacement")));
      searchPaths.append(probeDir.filePath(QStringLiteral("resources/textures/displacement")));
    }
  }
  for (const auto &path : searchPaths) {
    QDir dir(path);
    if (dir.exists() && !dir.isEmpty())
      return QDir::cleanPath(path);
  }
  return {};
}

QString TextureDisplacementService::userTextureDir() const
{
  // <data_dir>/textures/displacement -- an app-update can never overwrite or
  // delete anything the user imported here (upstream user_texture_dir).
  const QString base = QStandardPaths::writableLocation(
      QStandardPaths::AppLocalDataLocation);
  if (base.isEmpty())
    return {};
  QDir().mkpath(base + QStringLiteral("/textures/displacement"));
  return base + QStringLiteral("/textures/displacement");
}

QVariantList TextureDisplacementService::availableLibraryTextures() const
{
  QVariantList out;
  auto appendDir = [&out](const QString &dir, const QString &source) {
    QDir d(dir);
    if (!d.exists())
      return;
    const QFileInfoList files =
        d.entryInfoList({QStringLiteral("*.png")}, QDir::Files, QDir::Name);
    for (const QFileInfo &fi : files) {
      QVariantMap entry;
      entry.insert(QStringLiteral("name"), fi.completeBaseName());
      entry.insert(QStringLiteral("path"), fi.absoluteFilePath());
      entry.insert(QStringLiteral("source"), source);
      out.append(entry);
    }
  };
  // Shipped first (by name), then the user's own (by name) -- the upstream
  // picker order minus the plugin-pack section (no plugin system in OWzx).
  appendDir(resolveShippedTexturesDir(), QStringLiteral("shipped"));
  appendDir(userTextureDir(), QStringLiteral("user"));
  return out;
}

QString TextureDisplacementService::importTextureToLibrary(const QString &sourcePath)
{
  QImage img(sourcePath);
  if (img.isNull()) {
    m_lastError = tr("无法读取图像文件：%1").arg(sourcePath);
    return {};
  }
  QImage gray = img.convertToFormat(QImage::Format_Grayscale8);
  const QString dir = userTextureDir();
  if (dir.isEmpty()) {
    m_lastError = tr("无法创建用户纹理目录");
    return {};
  }
  // Uniquified stem so an existing texture is never overwritten (upstream
  // import_texture_to_library).
  QString stem = QFileInfo(sourcePath).completeBaseName();
  if (stem.isEmpty())
    stem = QStringLiteral("texture");
  QString dest = QDir(dir).filePath(stem + QStringLiteral(".png"));
  for (int copy = 1; QFileInfo::exists(dest); ++copy)
    dest = QDir(dir).filePath(QStringLiteral("%1_%2.png").arg(stem).arg(copy));
  QSaveFile file(dest);
  if (!file.open(QIODevice::WriteOnly)) {
    m_lastError = tr("无法写入纹理库文件：%1").arg(dest);
    return {};
  }
  const QByteArray png = grayToPng(gray.width(), gray.height(),
                                   QByteArray(reinterpret_cast<const char *>(gray.constBits()),
                                              int(qsizetype(gray.sizeInBytes()))));
  if (png.isEmpty() || file.write(png) != png.size()) {
    m_lastError = tr("图像转换为灰度 PNG 失败");
    file.cancelWriting();
    return {};
  }
  if (!file.commit()) {
    m_lastError = tr("纹理库写入失败：%1").arg(dest);
    return {};
  }
  return dest;
}

} // namespace OWzx
