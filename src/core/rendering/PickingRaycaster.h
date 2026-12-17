#pragma once

#include <QList>
#include <QVector3D>

#include "core/rendering/ObjectPicking.h"

#include <vector>

// BVH-accelerated scene picking -- the Qt6 counterpart of the upstream
// per-volume GUI::MeshRaycaster AABB tree (MeshUtils.hpp:159): the tree is
// built once per scene revision and each ray test descends O(log n) nodes
// instead of sweeping every triangle (ObjectPicking::pick stays the
// brute-force reference path).
//
// The tree is a binned-SAH BVH over per-triangle AABBs of all pickable
// batches (same validBatchSpan predicate as the brute-force sweep). Leaf
// tests read vertices from the caller's list, so the raycaster stores only
// indices and node bounds; pick() reproduces ObjectPicking::pick nearest-hit
// semantics exactly (parity asserted by ObjectPickingTests and PerfBench).
//
// FIX-5M: geometry may be indexed (blob v3) — `indices` then carries the
// triangle corners and every corner read goes through it. Empty `indices`
// selects the legacy soup path (consecutive vertex runs), so existing
// synthetic test scenes keep working unchanged.
class PickingRaycaster final
{
 public:
  // Rebuilds the tree over every pickable triangle of `batches`. Triangles
  // with non-finite coordinates are excluded (they can never produce a hit
  // in the brute-force sweep either).
  void build(const QList<PrepareSceneData::ModelVertex> &vertices,
             const QList<quint32> &indices,
             const QList<PrepareSceneData::ModelBatch> &batches);

  // Nearest-hit semantics identical to ObjectPicking::pick. `vertices`,
  // `indices` and `batches` must be the same lists the tree was built from.
  ObjectPicking::Hit pick(const QVector3D &rayOrigin,
                          const QVector3D &rayDirection,
                          const QList<PrepareSceneData::ModelVertex> &vertices,
                          const QList<quint32> &indices,
                          const QList<PrepareSceneData::ModelBatch> &batches) const;

  // Builds a single-chunk volume-local BVH directly over tightly packed XYZ
  // float positions (3 floats per vertex) and triangle corner indices.
  // Used by MeshChunk so every instance shares one immutable BVH with zero
  // vertex duplication and zero rebuilds during transforms.
  void buildPositions(const std::vector<float> &positions,
                      const std::vector<quint32> &indices);

  // Intersects a volume-local ray (normalized localDirection) against the
  // positions/indices tree built by buildPositions(). Returns true when a hit
  // closer than maxLocalT is found and writes the hit distance into outLocalT.
  bool pickPositions(const QVector3D &localOrigin,
                     const QVector3D &localDirection,
                     const std::vector<float> &positions,
                     const std::vector<quint32> &indices,
                     float maxLocalT,
                     float &outLocalT,
                     QVector3D *outLocalNormal = nullptr) const;

  bool isValid() const { return m_triangleCount > 0 && !m_nodes.empty(); }
  int triangleCount() const { return m_triangleCount; }
  int nodeCount() const { return int(m_nodes.size()); }

 private:
  struct Node
  {
    float minX = 0.0f;
    float minY = 0.0f;
    float minZ = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    float maxZ = 0.0f;
    // Leaf (triangleCount > 0): first slot in m_triangleOrder.
    // Internal (triangleCount == 0): left child node index.
    int firstChildOrTriangle = 0;
    // Internal only: right child node index (subtrees are not contiguous,
    // so the right root must be stored explicitly).
    int secondChildOrZero = 0;
    int triangleCount = 0;

    PrepareSceneData::ModelBounds bounds() const
    {
      return {minX, minY, minZ, maxX, maxY, maxZ};
    }
  };

  // Transient build state (allocated and freed per build()).
  struct BuildScratch;
  struct FrontierTask;

  // Builds a single-threaded subtree inside `outNodes` over
  // `orderData[first, first + count)`. Returns the subtree root's index in `outNodes`.
  static int buildRangeLocal(const BuildScratch &scratch,
                             int *orderData,
                             std::vector<Node> &outNodes,
                             int first,
                             int count,
                             int depth);

  // Expands the upper BVH levels up to the frontier threshold, then builds all
  // subtrees (plus leaf permutation) in parallel using std::thread.
  void buildFromScratch(BuildScratch &scratch, bool buildBatchLookup);

  std::vector<Node> m_nodes;
  // Triangle ordinals permuted by the build partitions; leaf slots index in.
  std::vector<int> m_triangleOrder;
  // Per ordinal: owning batch index into the batches list, and the triangle
  // locator — for indexed geometry the triangle's first slot in the caller's
  // corner-index stream, for soup the first of its 3 consecutive vertices.
  std::vector<int> m_triangleBatch;
  std::vector<int> m_triangleCornerStart;
  // PERF (pick_ray): the same two arrays permuted into leaf-slot order at
  // the end of build(), so the per-ray leaf loop reads dense slot-indexed
  // entries instead of chasing the scattered ordinal indirection.
  std::vector<int> m_leafTriangleBatch;
  std::vector<int> m_leafTriangleCornerStart;
  bool m_indexedTriangles = false;
  int m_triangleCount = 0;
};
