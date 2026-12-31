#pragma once

#include "XvFFmpeg.h"
#include "XvMedia/XvRawVideo.h"

namespace xv {

// False if this is the name of an ordinary file. Then `file` stays as it is.
bool parseRawVideo(const std::string &url, std::string &file, XvRawVideo &video);
// The name of the file, also for the address of raw video
std::string fileOf(const std::string &url);
AVPixelFormat rawPixelFormat(const XvRawVideo &video); // AV_PIX_FMT_NONE: unknown
// For a .yuv file whose format was not chosen: like the source, but no RGB
AVPixelFormat rawFormatLike(AVPixelFormat source);

} // namespace xv
