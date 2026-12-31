#pragma once

#include "XvFFmpeg.h"
#include "XvMedia/XvCapture.h"

#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace xv {

// The clock of a recording: all devices begin at the same moment, and what happens in pauses is left out
class LiveClock {
public:
    void start();
    void setPaused(bool paused);
    // The time in the recording of something that was captured at av_gettime() == wall. -1: is not recorded
    int64_t map(int64_t wall) const;

private:
    mutable std::mutex m_mutex;
    int64_t m_start = 0;
    std::vector<std::pair<int64_t, int64_t>> m_pauses; // begin and end, 0: not over
};

// Matches the times that a device gives to its data with the clock of the computer
class DeviceClock {
public:
    // `end`: when the data was complete by the clock of the device, `now`: when it arrived
    int64_t wall(int64_t end, int64_t now);

private:
    bool m_known = false;
    int64_t m_shift = 0, m_least = INT64_MAX, m_since = 0;
};

// A way to open a device with FFmpeg
struct CaptureAttempt {
    std::string format, url;
    std::vector<std::pair<std::string, std::string>> options;
    AVCodecID codec = AV_CODEC_ID_NONE; // what a camera should deliver
};
struct CaptureRequest {
    XvDeviceKind kind = XvDeviceKind::Screen;
    std::string device;
    std::map<std::string, std::string> values;
};
CaptureRequest parseCapture(const std::string &url);
std::vector<CaptureAttempt> captureAttempts(const CaptureRequest &request);

} // namespace xv
