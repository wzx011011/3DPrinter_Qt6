#pragma once

#include <QList>
#include <utility>
#include <vector>

namespace Slic3r {
class Model;
struct PlateData;
}

namespace OWzx::ProjectInternal {

// Both 3MF readers call this while the importer still owns PlateData.
// The result contains validated model indices only, safe for queued delivery.
QList<QList<std::pair<int, int>>> plateArchiveMembers(
    const Slic3r::Model &model, const std::vector<Slic3r::PlateData *> &plates);

} // namespace OWzx::ProjectInternal
