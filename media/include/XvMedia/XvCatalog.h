#pragma once

#include "XvSettings.h"

struct XvChoice {
    std::string value;
    std::string label;
};

struct XvEncoderInfo {
    std::string id;    // "libx264"
    std::string codec; // "h264"
    std::string label; // "H.264 (x264)"
    XvTrackType type = XvTrackType::Video;
    bool common = false; // false: found in FFmpeg, but not described here in detail
    bool hardware = false;
    bool lossless = false;

    bool hasQuality = false;
    std::string qualityLabel; // "CRF"
    double qualityMin = 0, qualityMax = 0, qualityDefault = 0;
    bool lowerIsBetter = true;

    bool hasBitrate = false;
    int bitrateDefault = 0; // kbit/s
    bool twoPass = false;

    std::string speedLabel; // "Preset"
    std::vector<XvChoice> speeds;
    std::string speedDefault;
    std::vector<XvChoice> tunes;
    std::vector<XvChoice> profiles;
    std::vector<std::string> levels;
    std::vector<std::string> pixelFormats;  // what the encoder accepts
    std::vector<std::string> sampleFormats;
    std::vector<int> sampleRates; // empty: any
    int maxChannels = 0;          // 0: any
    bool gopControl = false;      // key frame distance, B-frames and reference frames can be set
};

struct XvContainerInfo {
    std::string id;        // "mp4"
    std::string muxer;     // FFmpeg's name, "mp4"
    std::string extension; // without dot
    std::string label;     // "MP4"
    bool common = false;
    bool video = false, audio = false, subtitles = false;
    std::vector<std::string> videoEncoders; // the usual ones first
    std::vector<std::string> audioEncoders;
    bool severalAudioTracks = true;
};

namespace XvCatalog {

// The usual containers, or with `all` also every other one that FFmpeg writes
XV_API std::vector<XvContainerInfo> containers(bool all = false);
XV_API const XvContainerInfo *container(const std::string &id);

// Encoders for a container. Without `all`, only those that are usual in it. Hardware encoders
// are listed if they work on this computer; the first call tries them, which takes a moment.
XV_API std::vector<XvEncoderInfo> encoders(XvTrackType type, const std::string &containerId, bool all = false);
XV_API const XvEncoderInfo *encoder(const std::string &id);

// Encodes a few frames. True if the encoder is there and works.
XV_API bool encoderWorks(const std::string &id);

// Of the output file, without dot: that of the container, or "jpg" for a sequence of JPEG pictures
XV_API std::string extension(const XvOutputSettings &settings);

XV_API const std::vector<XvPreset> &presets();
XV_API const XvPreset *preset(const std::string &id);

// For subtitles that are not in UTF-8: {"windows-1251", "Cyrillic (Windows-1251)"}, ...
XV_API std::vector<XvChoice> textEncodings();

// "FFmpeg 9.1, libVLC 3.0.24"
XV_API std::string versions();

} // namespace XvCatalog
