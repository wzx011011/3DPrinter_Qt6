// SliceDoctorViewModel implementation — see the header for the contract.

#include "SliceDoctorViewModel.h"

namespace OWzx
{

SliceDoctorReportModel::SliceDoctorReportModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int SliceDoctorReportModel::rowCount(const QModelIndex &parent) const
{
  return parent.isValid() ? 0 : entries_.size();
}

QVariant SliceDoctorReportModel::data(const QModelIndex &index, int role) const
{
  if (!index.isValid() || index.row() < 0 || index.row() >= entries_.size())
    return {};
  const QVariantMap &entry = entries_.at(index.row());
  switch (role) {
    case EntryRole: return entry;
    case KindRole: return entry.value(QStringLiteral("kind"));
    default: return {};
  }
}

QHash<int, QByteArray> SliceDoctorReportModel::roleNames() const
{
  return {
      {EntryRole, "entry"},
      {KindRole, "kind"},
  };
}

QVariantMap SliceDoctorReportModel::entryAt(int row) const
{
  return (row >= 0 && row < entries_.size()) ? entries_.at(row) : QVariantMap();
}

void SliceDoctorReportModel::appendEntry(const QVariantMap &entry)
{
  const int row = entries_.size();
  beginInsertRows(QModelIndex(), row, row);
  entries_.append(entry);
  endInsertRows();
  while (entries_.size() > kMaxReports) {
    beginRemoveRows(QModelIndex(), 0, 0);
    entries_.removeFirst();
    endRemoveRows();
  }
}

void SliceDoctorReportModel::resetEntries(const QList<QVariantMap> &entries)
{
  beginResetModel();
  entries_ = entries;
  endResetModel();
}

SliceDoctorViewModel::SliceDoctorViewModel(QObject *parent)
    : QObject(parent), model_(new SliceDoctorReportModel(this))
{
}

QVariantList SliceDoctorViewModel::reports() const
{
  QVariantList out;
  out.reserve(model_->count());
  for (int i = 0; i < model_->count(); ++i)
    out.append(model_->entryAt(i));
  return out;
}

void SliceDoctorViewModel::appendReport(const QVariantMap &card)
{
  QVariantMap entry = card;
  if (entry.value(QStringLiteral("reportId")).toString().isEmpty())
    entry.insert(QStringLiteral("reportId"),
                 QStringLiteral("slice-report-%1").arg(++m_nextReportId));
  entry.insert(QStringLiteral("kind"), QStringLiteral("slice_report"));
  model_->appendEntry(entry);
  emit reportsChanged();
}

void SliceDoctorViewModel::clearReports()
{
  model_->resetEntries({});
  emit reportsChanged();
}

QVariantMap SliceDoctorViewModel::reportAt(int row) const
{
  return model_->entryAt(row);
}

} // namespace OWzx
