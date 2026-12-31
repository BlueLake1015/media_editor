#pragma once

#include "XvExport.h"

#include <string>
#include <vector>

// Screens, cameras and microphones. Each has an address that can be used like a file name: XvProbe()
// tells what it delivers, XvPreview shows it, and as XvInput it is recorded until
// XvTranscoder::finish(). Several of them, for example a screen and a microphone, are recorded at the
// same time with XvMerge::Combine. While the job is paused nothing is recorded.

enum class XvDeviceKind {
    Screen,
    Camera,
    Microphone,
    SystemSound, // what the computer plays
};

struct XvDevice {
    XvDeviceKind kind = XvDeviceKind::Screen;
    std::string id;   // for the computer
    std::string name; // for people
    int x = 0, y = 0, width = 0, height = 0; // of a screen, in pixels of the whole desktop
};

struct XvCaptureSettings {
    double frameRate = 30;
    int width = 0, height = 0; // wish for the picture of a camera; 0: up to 1920 x 1080
    bool cursor = true;        // of a screen: also the mouse pointer
};

// The devices of this kind. If there are none, `problem` can tell why.
XV_API std::vector<XvDevice> XvDevices(XvDeviceKind kind, std::string *problem = nullptr);

XV_API std::string XvCaptureUrl(const XvDevice &device, const XvCaptureSettings &settings = {});
XV_API bool XvIsCapture(const std::string &url);
