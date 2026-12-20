#pragma once
#include <libslic3r/MeshBoolean.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <algorithm>
#include <cmath>

namespace VibePoseFixture {
using Slic3r::TriangleMesh;
using Slic3r::Vec3d;
namespace Boolean = Slic3r::MeshBoolean::cgal;

// A single watertight T-pose. The arm rings give known front/back
// landmarks, including one exactly at each elbow and each fist centre.
inline TriangleMesh figure()
{
  indexed_triangle_set arms;
  constexpr int n = 16;
  auto ring = [&](float x, float radius) {
    const int base = int(arms.vertices.size());
    for (int j=0; j<n; ++j) {
      const double angle = j*2*std::acos(-1.)/n;
      arms.vertices.emplace_back(x,radius*std::cos(angle),52+radius*std::sin(angle));
      if (!base) continue;
      const int a = base+j, b = base+(j+1)%n;
      arms.indices.emplace_back(a-n,b-n,a);
      arms.indices.emplace_back(a,b-n,b);
    }
  };
  ring(-50.6f,1.5f);
  for (int i=-32; i<=32; ++i) {
    const int k = std::abs(i);
    ring(i*1.5f,k==32 ? 3.2f : k==31 ? 2.8f : k>=28 ? 1.8f : k==20 ? 2.6f : 2.3f);
  }
  ring(50.6f,1.5f);
  const int cap = int(arms.vertices.size());
  arms.vertices.emplace_back(-51.2f,0,52);
  arms.vertices.emplace_back(51.2f,0,52);
  for (int j=0; j<n; ++j) {
    arms.indices.emplace_back(cap,(j+1)%n,j);
    arms.indices.emplace_back(cap+1,cap-n+j,cap-n+(j+1)%n);
  }
  TriangleMesh body = Slic3r::make_cube(20,12,32);
  body.translate(-10,-6,24);
  for (int sign : {-1,1}) {
    auto leg = Slic3r::make_cube(7,9,26);
    leg.translate(5*sign-3.5f,-4.5f,0);
    Boolean::plus(body,leg);
  }
  auto neck = Slic3r::make_cube(6,6,6);
  neck.translate(-3,-3,55);
  Boolean::plus(body,neck);
  auto head = Slic3r::make_sphere(8,std::acos(-1.)/16);
  head.translate(0,0,66);
  Boolean::plus(body,head);
  TriangleMesh bar(std::move(arms));
  Boolean::plus(body,bar);
  return body;
}

inline Vec3d centerAt(const TriangleMesh &source, const TriangleMesh &posed, double x)
{
  Vec3d sum = Vec3d::Zero();
  int count = 0;
  for (size_t i=0; i<source.its.vertices.size(); ++i) {
    if (source.its.vertices[i].x()!=x) continue;
    sum += posed.its.vertices.at(i).cast<double>();
    ++count;
  }
  return sum/std::max(count,1);
}
} // namespace VibePoseFixture
