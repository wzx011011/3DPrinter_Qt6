#pragma once

#include <libslic3r/Point.hpp>

namespace Slic3r
{
class DynamicPrintConfig;
class Model;
struct Calib_Params;
}

namespace OWzx
{
void applyBeltTemperatureOverhang(Slic3r::DynamicPrintConfig &config, Slic3r::Model &model,
                                   const Slic3r::Calib_Params &params);

// Apply once after the mode-specific overlay, on the slice job's model and config.
void applyBeltCalibration(Slic3r::DynamicPrintConfig &config, Slic3r::Model &model,
                          const Slic3r::Calib_Params &params, const Slic3r::Vec2d &plateOrigin);
}
