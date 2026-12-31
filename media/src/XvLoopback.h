#pragma once

#include "XvFFmpeg.h"
#include "XvMedia/XvCapture.h"

#include <memory>
#include <string>
#include <vector>

namespace xv {

// What the computer plays, on Windows. FFmpeg cannot record this there. The sound has the form of an
// endless WAV file; while nothing is played it is silent.
class Loopback {
public:
    Loopback(const std::string &device, const Interrupt &interrupt); // empty: what is used at the moment
    ~Loopback();
    int read(uint8_t *buffer, int size); // bytes, -1 if interrupted or if the device is gone

    static std::vector<XvDevice> devices();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace xv
