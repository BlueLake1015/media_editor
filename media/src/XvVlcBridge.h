#pragma once

#include "XvMedia/XvMediaInfo.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace xv {

// Lets libVLC open a file, disc, archive or network address and hands out its audio and video as a
// Matroska stream that FFmpeg can read. By default the data stays as it is and only gets into the new
// container; with `decode` libVLC decodes it, for codecs that FFmpeg does not know.
class VlcBridge {
public:
    // `abort` ends all waiting when it becomes true.
    VlcBridge(const std::string &url, double startTime, bool decode, const std::atomic<bool> &abort);
    ~VlcBridge();

    int read(uint8_t *buffer, int size); // bytes, 0 at the end, -1 if aborted
    double duration() const;             // seconds, 0 if unknown
    bool failed() const;                 // libVLC could not open it

    static bool available();
    static std::string version();
    static std::vector<XvEntry> entries(const std::string &url);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

// Images and folders of DVD and Blu-ray, which FFmpeg can misread as something else
bool isDisc(const std::string &url);
// "/films/disc.iso" -> "dvdsimple:///films/disc.iso" or "bluray://...". "#2-2" after it selects a title.
std::string discUrl(const std::string &url);

// "file:///a%20b.mp4" -> "/a b.mp4", also for the image in dvdsimple:// URLs. Others stay as they are.
std::string pathOrUrl(const std::string &url);

} // namespace xv
