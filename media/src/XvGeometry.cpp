#include "XvGeometry.h"

#include <algorithm>
#include <cmath>

namespace xv {

static int aligned(double value, int align)
{
    return std::max(align, int(std::lround(value / align)) * align);
}

Geometry planGeometry(int width, int height, double pixelAspect, const XvCrop &crop, const XvSize &size, double displayAspect,
                      int alignX, int alignY)
{
    Geometry g;
    if (!(pixelAspect > 0))
        pixelAspect = 1;
    g.cropWidth = width;
    g.cropHeight = height;
    if (crop.isSet()) {
        g.cropX = std::clamp(crop.x, 0, width - 1);
        g.cropY = std::clamp(crop.y, 0, height - 1);
        g.cropWidth = std::clamp(crop.width, 1, width - g.cropX);
        g.cropHeight = std::clamp(crop.height, 1, height - g.cropY);
    }

    // The size in square pixels
    const double sourceWidth = g.cropWidth * pixelAspect, sourceHeight = g.cropHeight;
    const double aspect = sourceWidth / sourceHeight;

    if (!size.isSet() && !(displayAspect > 0)) {
        g.scaleWidth = g.width = aligned(sourceWidth, alignX);
        g.scaleHeight = g.height = aligned(sourceHeight, alignY);
        return g;
    }

    // The frame to work with; a missing side follows from the other one
    double boxWidth = size.width, boxHeight = size.height;
    if (!size.isSet()) {
        boxWidth = sourceWidth;
        boxHeight = sourceHeight;
    }
    // Pixels of the result that are not square: DVD has 720x576 for 16:9
    if (displayAspect > 0 && boxWidth > 0 && boxHeight > 0)
        g.pixelAspect = displayAspect * boxHeight / boxWidth;
    const double pixelAspectRatio = aspect / g.pixelAspect; // width / height of the picture in pixels of the result
    if (boxWidth <= 0)
        boxWidth = boxHeight * pixelAspectRatio;
    if (boxHeight <= 0)
        boxHeight = boxWidth / pixelAspectRatio;

    g.width = aligned(boxWidth, alignX);
    g.height = aligned(boxHeight, alignY);
    g.scaleWidth = g.width;
    g.scaleHeight = g.height;
    switch (size.fit) {
    case XvFit::Stretch:
        break;
    case XvFit::Fill: {
        // Cut off before scaling what would stand out
        const double wanted = double(g.width) / g.height;
        if (pixelAspectRatio > wanted) {
            const int w = std::clamp(int(std::lround(g.cropWidth * wanted / pixelAspectRatio)), 1, g.cropWidth);
            g.cropX += (g.cropWidth - w) / 2;
            g.cropWidth = w;
        } else {
            const int h = std::clamp(int(std::lround(g.cropHeight * pixelAspectRatio / wanted)), 1, g.cropHeight);
            g.cropY += (g.cropHeight - h) / 2;
            g.cropHeight = h;
        }
        break;
    }
    case XvFit::Fit:
    case XvFit::Pad: {
        double w = std::min(boxWidth, boxHeight * pixelAspectRatio);
        double h = w / pixelAspectRatio;
        if (size.fit == XvFit::Fit && !size.enlarge && g.pixelAspect == 1 && w > sourceWidth) {
            w = sourceWidth;
            h = sourceHeight;
        }
        g.scaleWidth = aligned(w, alignX);
        g.scaleHeight = aligned(h, alignY);
        if (size.fit == XvFit::Fit && !(displayAspect > 0)) {
            g.width = g.scaleWidth;
            g.height = g.scaleHeight;
        } else { // a fixed frame such as that of a DVD cannot become smaller
            g.scaleWidth = std::min(g.scaleWidth, g.width);
            g.scaleHeight = std::min(g.scaleHeight, g.height);
            g.padX = (g.width - g.scaleWidth) / 2 / alignX * alignX;
            g.padY = (g.height - g.scaleHeight) / 2 / alignY * alignY;
        }
        break;
    }
    }
    return g;
}

} // namespace xv
