#pragma once

#include "XvMediaInfo.h"

// ---- Editing -----------------------------------------------------------------------

// The part of the picture that is kept, in pixels of the upright source picture.
struct XvCrop {
    int x = 0, y = 0;
    int width = 0, height = 0; // 0: everything

    bool isSet() const { return width > 0 && height > 0; }
    bool operator==(const XvCrop &) const = default;
};

enum class XvFit {
    Fit,     // as large as possible within width x height; the result can be smaller
    Pad,     // like Fit, with black borders up to width x height
    Fill,    // fills width x height; what is too much is cut off evenly
    Stretch, // exactly width x height, distorted if necessary
};

struct XvSize {
    int width = 0, height = 0; // one of them can be 0 for "as it results"; both: source size
    XvFit fit = XvFit::Fit;
    bool enlarge = true; // false: smaller pictures keep their size (Fit only)

    bool isSet() const { return width > 0 || height > 0; }
    bool operator==(const XvSize &) const = default;
};

struct XvLogo {
    std::string path; // any picture that FFmpeg reads; empty: no logo
    // Position within the room that the logo leaves: 0 = left or top edge, 1 = right or
    // bottom edge, 0.5 = centre. This way it fits every picture size.
    double x = 0.97, y = 0.04;
    double width = 0.15;  // part of the picture's width
    double opacity = 1.0; // 0 to 1

    bool isSet() const { return !path.empty() && width > 0 && opacity > 0; }
    bool operator==(const XvLogo &) const = default;
};

struct XvEdit {
    XvCrop crop;
    XvSize size; // replaces the size of XvVideoSettings if it is set
    XvLogo logo;

    bool operator==(const XvEdit &) const = default;
};

// ---- Encoding ----------------------------------------------------------------------

enum class XvRateControl {
    Quality, // constant quality, the size depends on the content
    Bitrate, // average bit rate
};

enum class XvDeinterlace {
    Auto, // only if the source is interlaced
    Off,
    On,
};

inline const std::string XvCopy = "copy"; // takes the track over without encoding it again
inline const std::string XvNone = "none"; // leaves the tracks out

struct XvVideoSettings {
    std::string encoder = "libx264"; // XvEncoderInfo::id, XvCopy or XvNone
    XvRateControl rateControl = XvRateControl::Quality;
    double quality = -1;    // on the scale of the encoder; -1: its default
    int bitrate = 0;        // kbit/s
    int maxBitrate = 0;     // kbit/s, 0: no limit
    int bufferSize = 0;     // kbit, 0: twice maxBitrate
    bool twoPass = false;   // with XvRateControl::Bitrate
    std::string speed;      // value from XvEncoderInfo; empty: default of the encoder
    std::string tune;
    std::string profile;
    std::string level;       // "4.1"
    std::string pixelFormat; // "yuv420p10le"; empty: chosen from encoder and source
    double frameRate = 0;    // 0: as in the source
    int gop = 0;             // frames between key frames, 0: default of the encoder
    int bFrames = -1;        // -1: default of the encoder
    int refFrames = -1;
    XvSize size;
    double displayAspect = 0; // 16.0/9 for formats with non-square pixels such as DVD; 0: square pixels
    XvDeinterlace deinterlace = XvDeinterlace::Auto;
    std::string options; // more options of the encoder in FFmpeg's notation "name=value:name=value"

    bool operator==(const XvVideoSettings &) const = default;
};

struct XvAudioSettings {
    std::string encoder = "aac"; // XvEncoderInfo::id, XvCopy or XvNone
    XvRateControl rateControl = XvRateControl::Bitrate;
    double quality = -1;
    int bitrate = 0;          // kbit/s, 0: default for the encoder and the channels
    int sampleRate = 0;       // 0: as in the source
    int channels = 0;         // 0: as in the source
    std::string sampleFormat; // "s16", "s32"; empty: chosen from encoder and source
    std::string options;

    bool operator==(const XvAudioSettings &) const = default;
};

struct XvOutputSettings {
    std::string container = "mp4"; // XvContainerInfo::id
    XvVideoSettings video;
    XvAudioSettings audio;
    bool subtitles = true; // as far as the container can hold them
    bool chapters = true;
    bool metadata = true;
    std::string muxerOptions; // "name=value:name=value"

    bool operator==(const XvOutputSettings &) const = default;
};

struct XvPreset {
    std::string id;
    std::string group; // "Web and devices"
    std::string name;
    std::string description;
    XvOutputSettings settings;
};
