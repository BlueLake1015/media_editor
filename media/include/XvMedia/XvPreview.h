#pragma once

#include "XvSettings.h"

#include <memory>

struct XvImage {
    int width = 0, height = 0;
    double pixelAspect = 1;
    std::vector<uint8_t> rgba; // width * height * 4 bytes: red, green, blue, 255

    bool isValid() const { return !rgba.empty(); }
};

// Single pictures of a file, as they are or as they will be in the result. The time is exact with
// FFmpeg; with libVLC the picture is that of a key frame nearby. A device always gives its current
// picture. For one thread at a time.
class XV_API XvPreview {
public:
    XvPreview();
    ~XvPreview();
    XvPreview(const XvPreview &) = delete;
    XvPreview &operator=(const XvPreview &) = delete;

    bool open(const std::string &url, XvBackend backend = XvBackend::Auto);
    void close();
    void abort(); // from another thread: ends the waiting for a device or a server for good
    const XvMediaInfo &info() const;

    // The source picture at a time in seconds, not larger than maxWidth x maxHeight (0: any)
    XvImage source(double seconds, int maxWidth = 0, int maxHeight = 0);
    // The same after cropping, resizing and adding the logo, made by the filters that also make
    // the file. Its size is that of the result.
    XvImage result(double seconds, const XvEdit &edit, const XvOutputSettings &output);

    std::string error() const;

private:
    class Impl;
    std::unique_ptr<Impl> d;
};

// The picture size that a source track gets with these settings. Does not need the file.
struct XvPictureSize {
    int width = 0, height = 0;
    double pixelAspect = 1;
};
XV_API XvPictureSize XvResultSize(const XvTrack &video, const XvEdit &edit, const XvOutputSettings &output);
