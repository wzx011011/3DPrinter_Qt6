#pragma once

#include "VehicleFit.h"
#include <QDir>

namespace OWzx::VehicleFit
{
inline constexpr auto reviewModel = "gpt-6.3-astra";
enum class ReviewStatus { Ready, Unavailable, Invalid, Unchanged, Timeout };
// Runs on a worker thread with an immutable local build. No project, settings
// store, user prompt, or tools are exposed to the vision request.
ReviewStatus prepareReview(const ReviewInput &input, const MultiView::Views &views, const QDir &task);
}
