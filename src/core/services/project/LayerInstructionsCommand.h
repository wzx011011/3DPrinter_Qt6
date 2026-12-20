#pragma once

#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoCommands.h"

#include <libslic3r/Model.hpp>
#include <QPointer>
#include <functional>
#include <optional>
#include <utility>

namespace OWzx {

// Keep only the opposite instruction list. Reordering plates changes map
// keys, so resolve the original print identity on every history traversal.
class LayerInstructionsCommand final : public PlateScopedEditCommand
{
public:
  using Info = Slic3r::CustomGCode::Info;
  LayerInstructionsCommand(ProjectService *project, SliceService *slice, int printIndex,
                           Info next, std::function<void(int)> refresh, const QString &text)
      : PlateScopedEditCommand(text), project_(project), slice_(slice),
        printIndex_(printIndex), other_(std::move(next)), refresh_(std::move(refresh))
  {}

  void undo() override { exchange(true); }
  void redo() override { exchange(std::exchange(applied_, true)); }

private:
  void exchange(bool replay)
  {
    const int plate = project_ ? project_->plateIndexForPrintIndex(printIndex_) : -1;
    auto *model = project_ ? project_->rawModel() : nullptr;
    if (!model || plate < 0) {
      setObsolete(true);
      return;
    }
    auto &codes = model->plates_custom_gcodes;
    const auto existing = codes.find(plate);
    if (existing == codes.end()) {
      if (other_)
        codes.emplace(plate, std::move(*other_));
      other_.reset();
    } else if (!other_) {
      other_.emplace(std::move(existing->second));
      codes.erase(existing);
    } else {
      std::swap(existing->second, *other_);
    }
    // Initial dispatch follows the preview's normal re-slice policy. A
    // history traversal may address a different, currently hidden plate.
    if (replay) {
      if (slice_)
        slice_->removePlateResult(plate);
      refresh_(plate);
    }
  }

  QPointer<ProjectService> project_;
  QPointer<SliceService> slice_;
  int printIndex_;
  std::optional<Info> other_;
  std::function<void(int)> refresh_;
  bool applied_ = false;
};

} // namespace OWzx
