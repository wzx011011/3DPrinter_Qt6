#include "core/viewmodels/editor/EditorViewModelInternal.h"

bool EditorViewModel::addMixedFilamentRolls(int templateSlot, const QStringList &colors)
{
  if (!configViewModel_ || !projectService_ || projectService_->isSaving() || colors.isEmpty())
    return false;
  OWzx::FilamentSlotEdit edit{OWzx::FilamentSlotEdit::Insert, configViewModel_->physicalFilamentSlotCount()};
  edit.insertCount = int(colors.size());
  return changeFilamentSlot(edit, tr("添加配方所需实体耗材"), [this, templateSlot, &colors] {
    return configViewModel_->insertRecipeRolls(templateSlot, colors);
  });
}

QVariantMap EditorViewModel::commitMixedFilamentSlot(int slot, const QVariantMap &draft)
{
  QVariantMap result{{QStringLiteral("ok"), false}, {QStringLiteral("slot"), slot}};
  if (!configViewModel_ || !projectService_ || projectService_->isSaving())
    return result;
  const bool adding = slot < 0;
  using Edit = OWzx::FilamentSlotEdit;
  const Edit edit{adding ? Edit::Insert : Edit::Update,
                  adding ? configViewModel_->filamentSlotCount() : slot};
  const bool ok = changeFilamentSlot(edit, adding ? tr("Add mixed filament") : tr("Edit mixed filament"),
                                     [this, slot, &draft, &result] {
                                       result = configViewModel_->commitMixedFilamentSlot(slot, draft);
                                       return result.value(QStringLiteral("ok")).toBool();
                                     });
  result.insert(QStringLiteral("ok"), ok);
  return result;
}
