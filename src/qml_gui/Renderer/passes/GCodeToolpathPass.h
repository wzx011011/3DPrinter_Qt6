#pragma once

#include <rhi/qrhi.h>

namespace OWzx
{

// QRhi consumes the same instance ABI for onscreen rendering and readback.
QRhiVertexInputLayout previewExtrusionInputLayout();
QRhiVertexInputLayout previewLineInputLayout();
QRhiVertexInputLayout previewMarkerInputLayout();

} // namespace OWzx
