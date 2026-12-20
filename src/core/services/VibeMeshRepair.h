#pragma once
#include "core/services/VibePartEdit.h"

namespace OWzx {
// Worker only. Require a closed, oriented volume without self-intersections.
bool validEditSolid(const Slic3r::TriangleMesh &mesh);

// Worker only. Identity means clean input. Null means no safe repair.
PartMesh prepareEditMesh(const PartMesh &source);
}
