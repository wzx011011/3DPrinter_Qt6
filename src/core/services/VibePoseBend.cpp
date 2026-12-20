#include "core/services/VibePoseBend.h"
#include <algorithm>
#include <cmath>

namespace OWzx::PoseInternal {
namespace {
using Slic3r::Vec3d;
using AxisAngle = Eigen::AngleAxisd;

// C1 ramp with constant slope in the middle. The rounded ends occupy
// 'ease' of the interval each. Its maximum derivative is 1/(1-ease).
struct Ramp {
  double value, derivative;
};

Ramp ramp(double t, double ease)
{
  if (t <= 0) return {0,0};
  if (t >= 1) return {1,0};
  const double speed = 1/(1-ease);
  if (t<ease) return {.5*speed*t*t/ease,speed*t/ease};
  if (1-t<ease) return {1-.5*speed*(1-t)*(1-t)/ease,speed*(1-t)/ease};
  return {speed*(t-.5*ease),speed};
}

constexpr double ease = .125;
}

std::optional<WristBend> WristBend::make(const Point &front, const Point &back,
                                         const Point &goal, const Rotation &motion)
{
  const AxisAngle turn(motion);
  const Point wrist = .5*(front+back);
  const Point delta = goal-wrist;
  WristBend bend;
  bend.axis = turn.axis();
  bend.angle = turn.angle();
  bend.thickness = .5*(front-back).norm();
  if (!(bend.angle>1e-6 && bend.thickness>0)) return {};
  bend.advance = delta.dot(bend.axis);
  const Point chord = delta-bend.advance*bend.axis;
  // The circle centre is on the perpendicular bisector of the chord.
  bend.center = wrist+.5*(chord+bend.axis.cross(chord)/std::tan(.5*bend.angle));
  bend.orbit = (wrist-bend.center).norm();
  if (!(bend.orbit > 1.25*bend.thickness) || !bend.center.allFinite()) return {};
  bend.radial = (wrist-bend.center)/bend.orbit;
  bend.tangent = bend.axis.cross(bend.radial);

  // At most 80% compression along the screw. The other two coordinates
  // (radius, pitch-corrected height) are invariant under the motion.
  bend.span = std::max(bend.angle/(.8*(1-ease)), bend.thickness/bend.orbit);
  bend.lead = 0;
  for (const auto &sample : {front, back}) {
    const Point d = sample-bend.center;
    const double x = d.dot(bend.radial), y = d.dot(bend.tangent);
    bend.lead = std::max(bend.lead, std::atan2(y,x)-std::log(std::hypot(x,y)/bend.orbit));
  }
  // The support must vanish before the angular branch cut. Neither
  // wrist witness may be sacrificed in order to fit the transition.
  if (bend.lead+bend.span+std::log1p(2*bend.thickness/bend.orbit) >= std::acos(-1.)
      || bend.weight(front)<1-1e-8 || bend.weight(back)<1-1e-8) return {};
  return bend;
}

double WristBend::field(const Point &p, Point *gradient) const
{
  const Point d = p-center;
  const double x = d.dot(radial), y = d.dot(tangent), r = std::hypot(x,y);
  const double offset = (r-orbit)/thickness;
  if (offset<=-1.22 || offset>=2) return 0;
  const double theta = std::atan2(y,x);
  const double pitch = advance/angle;
  const double height = (axis.dot(d)-pitch*theta)/thickness;
  if (std::abs(height)>=1.4) return 0;

  // A straight section across a stout sleeve runs into the inside of
  // the elbow. Incline the section in the radial direction, keeping the
  // angular derivative bounded on every orbit, including at the cuff.
  const auto forward = ramp(1-(theta-std::log(r/orbit)-lead)/span,ease);
  const auto behind = ramp((theta*orbit/thickness+1.8)/.6,.4);
  const auto inner = ramp((offset+1.22)/.72,.4);
  const auto outer = ramp((2-offset)/.7,.4);
  const auto lateral = ramp((1.4-std::abs(height))/.4,.4);
  const double arc = forward.value*behind.value;
  const double shell = inner.value*outer.value;
  const double value = arc*shell*lateral.value;
  if (gradient && value>0 && value<1) {
    const double dh = -std::copysign(lateral.derivative,height)*arc*shell/(.4*thickness);
    const double da = (forward.value*behind.derivative*orbit/(.6*thickness)
                       -forward.derivative*behind.value/span)*shell*lateral.value - pitch*dh;
    const double dr = ((inner.derivative*outer.value/.72-inner.value*outer.derivative/.7)
                         *arc/thickness + forward.derivative*behind.value*shell/(r*span))*lateral.value;
    *gradient = dh*axis+(dr/r)*(x*radial+y*tangent)+(da/(r*r))*(x*tangent-y*radial);
  }
  return value;
}

double WristBend::weight(const Point &p) const
{
  return field(p,nullptr);
}

Vec3d WristBend::move(const Point &p) const
{
  const double w = weight(p);
  return center+AxisAngle(angle*w,axis)*(p-center)+axis*(w*advance);
}

bool WristBend::transport(const Point &p, Rotation &rotation) const
{
  Point gradient = Point::Zero();
  const double w = field(p,&gradient);
  rotation = AxisAngle(angle*w,axis);
  // D(move) = R (I + velocity * gradient^T). A large shear changes the
  // local frame too. Use the exact polar rotation of that rank-one update
  // for the normal test, and independently require a positive Jacobian.
  const Point velocity = angle*axis.cross(p-center)+advance*axis;
  const double determinant = 1+gradient.dot(velocity);
  if (!(determinant>=.2-1e-8)) return false;
  const Point cross = gradient.cross(velocity);
  const double length = cross.norm();
  if (length>1e-12)
    rotation = rotation*AxisAngle(std::atan2(length,1+determinant),cross/length);
  return true;
}
}
