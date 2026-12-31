#pragma once

#include "XvCatalog.h"
#include "XvMediaInfo.h"

#include <string>
#include <vector>

// Raw video (.yuv) is nothing but pixels, one picture after another. The file tells neither the size nor
// the format of its pictures, so they have to come from somewhere else. All functions that take the name
// of a file also take the address of XvRawVideoUrl(). Without it they use XvGuessRawVideo().

XV_API bool XvIsRawVideo(const std::string &file); // by the name; also true for the addresses
XV_API std::string XvRawVideoUrl(const std::string &file, const XvRawVideo &video);

// From the name of the file ("clip_1920x1080_50fps_nv12.yuv"). What it does not tell comes from the size
// of the file and from its pictures: with a wrong width, for example, neighbouring lines do not match.
XV_API XvRawVideo XvGuessRawVideo(const std::string &file);

// The usual pixel formats: {"yuv420p", "4:2:0, 8 bit, planar (I420)"}, ...
XV_API std::vector<XvChoice> XvRawFormats();
XV_API int64_t XvRawPictureBytes(const XvRawVideo &video); // 0: there are no such pictures

// What a file in the container "yuv" will consist of, and the part of a name that tells it:
// "1920x1080_25fps_yuv420p"
XV_API XvRawVideo XvRawResult(const XvTrack &video, const XvEdit &edit, const XvOutputSettings &output);
XV_API std::string XvRawVideoName(const XvRawVideo &video);
