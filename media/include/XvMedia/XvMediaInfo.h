#pragma once

#include "XvExport.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

// All strings of the library are UTF-8, also file names on Windows.

enum class XvBackend {
    Auto,   // FFmpeg, and libVLC for what FFmpeg cannot open
    FFmpeg,
    LibVlc,
};

enum class XvTrackType { Video, Audio, Subtitle, Other };

struct XvTrack {
    int index = 0; // in XvMediaInfo::tracks; used by XvInput::tracks
    XvTrackType type = XvTrackType::Other;
    std::string codec;     // "h264"
    std::string codecName; // "H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10"
    std::string language;  // "eng", may be empty
    std::string title;
    int64_t bitRate = 0;
    bool isDefault = false;
    bool decodable = true;
    bool plainText = false; // subtitles whose encoding can be chosen, see XvInput::textEncoding

    // Video. Sizes are those of the upright picture: a phone's rotation is applied.
    int width = 0, height = 0;
    double pixelAspect = 1; // width of a pixel / height of a pixel
    double frameRate = 0;
    int bitDepth = 0;
    std::string pixelFormat;
    bool interlaced = false;
    bool hdr = false;
    bool coverArt = false; // a picture that belongs to a music file, not a video

    // Audio
    int sampleRate = 0;
    int channels = 0;
    std::string channelLayout;
};

struct XvChapter {
    double start = 0, end = 0; // seconds
    std::string title;
};

// What the pictures of a raw video look like, see XvRawVideo.h
struct XvRawVideo {
    int width = 0, height = 0;           // 0: not known
    std::string pixelFormat = "yuv420p"; // FFmpeg's name, or "yv12"
    double frameRate = 25;

    bool isSet() const { return width > 0 && height > 0; }
    bool operator==(const XvRawVideo &) const = default;
};

struct XvMediaInfo {
    std::string url;                       // of raw video always that of XvRawVideoUrl()
    XvBackend backend = XvBackend::FFmpeg; // the one that opened it
    std::string container;                 // "matroska,webm"
    std::string containerName;             // "Matroska / WebM"
    bool midi = false;                     // notes, see XvMidi.h
    bool live = false;                     // a screen, camera or microphone, see XvCapture.h
    std::optional<XvRawVideo> raw;         // what the pictures of a raw video were taken for
    double duration = 0;                   // seconds, 0 if unknown
    int64_t size = 0;                      // bytes, 0 if unknown
    int64_t bitRate = 0;
    std::vector<XvTrack> tracks;
    std::vector<XvChapter> chapters;
    std::map<std::string, std::string> metadata;

    // The track that is used if nothing else is chosen; nullptr if there is none
    XV_API const XvTrack *best(XvTrackType type) const;
};

// Reads what a file or URL contains. False and a message if it cannot be opened. Another thread can
// end the waiting for a server by setting *abort.
XV_API bool XvProbe(const std::string &url, XvMediaInfo &info, std::string &error, XvBackend backend = XvBackend::Auto,
                    const std::atomic<bool> *abort = nullptr);

struct XvEntry {
    std::string url;
    std::string title;
    double duration = 0; // seconds, 0 if unknown
};

// The entries of a playlist, an archive (ZIP, RAR, 7z, ...) or a disc (its titles; image files and
// folders, too). Empty for everything else, which can be opened as it is.
XV_API std::vector<XvEntry> XvListEntries(const std::string &url);

// Some lines of a file with subtitles, to see whether its letters are right with a text encoding
// (see XvInput::textEncoding). Lines with other letters than those of English come first. Empty if
// the file is not one with subtitles alone.
XV_API std::string XvSubtitleSample(const std::string &url, const std::string &textEncoding = {}, int lines = 3);
