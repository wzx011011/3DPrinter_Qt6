#pragma once

#include <QMatrix4x4>
#include <QVector3D>

// Pure-Qt pick/render world-frame transform chain shared between SceneRaycaster
// and standalone geometry/picking tests without pulling in libslic3r headers.
namespace OWzx {
namespace SceneTransforms {

// The slic3r->GL AXES-ROT permutation A (GL.x=x, GL.y=z, GL.z=-y; det=+1).
inline QMatrix4x4 slic3rToGlAxes()
{
  const float values[16] = {
    1.0f, 0.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 1.0f, 0.0f,
    0.0f, -1.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 0.0f, 1.0f,
  };
  return QMatrix4x4(values);
}

// Pick-side world chain: raw volume-local mesh vertex -> rendered GL world.
inline QMatrix4x4 volumeWorldMatrix(
    const QMatrix4x4 &batchInstanceChannel,
    const QMatrix4x4 &volumeMatrix = QMatrix4x4())
{
  return batchInstanceChannel * slic3rToGlAxes() * volumeMatrix;
}

// Direction back-conversion GL -> slic3r (linear part only; A is orthonormal).
inline QVector3D glDirectionToSlic3r(const QVector3D &glDirection)
{
  return slic3rToGlAxes().transposed().mapVector(glDirection);
}

}  // namespace SceneTransforms
}  // namespace OWzx
