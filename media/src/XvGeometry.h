#pragma once

#include "XvMedia/XvSettings.h"

namespace xv {

// What happens to a picture on the way from source to result: crop, scale, pad.
struct Geometry {
    int cropX = 0, cropY = 0, cropWidth = 0, cropHeight = 0;
    int scaleWidth = 0, scaleHeight = 0;
    int padX = 0, padY = 0;
    int width = 0, height = 0; // of the result
    double pixelAspect = 1;    // of the result
};

// width, height and pixelAspect describe the upright source picture. The sizes of the result are
// multiples of alignX and alignY, as the pixel format of the encoder requires.
Geometry planGeometry(int width, int height, double pixelAspect, const XvCrop &crop, const XvSize &size, double displayAspect,
                      int alignX, int alignY);

} // namespace xv
