#pragma once

#include "XvFFmpeg.h"
#include "XvMedia/XvMediaInfo.h"

#include <atomic>
#include <deque>

namespace xv {

class VlcBridge;

// An opened file. Whoever opened it, FFmpeg demuxes it, so that everything after this looks alike.
class Source {
public:
    // `abort` ends every wait of network and libVLC when it becomes true.
    Source(const std::string &url, XvBackend backend, const std::atomic<bool> &abort, double startTime = 0);
    ~Source();

    const XvMediaInfo &info() const { return m_info; }
    AVFormatContext *format() const { return m_format.get(); }
    AVStream *stream(int track) const { return m_format->streams[m_streams[size_t(track)]]; }

    // The next packet with times that start at 0 and do not jump. Its stream_index is the track. False
    // at the end.
    bool read(AVPacket *packet);
    // Whether subtitles were in an old encoding. They are taken for Windows-1252, as VLC does.
    bool hadOldText() const { return m_oldText; }
    // To the key frame before this time. A libVLC source is opened again.
    void seek(double seconds);

    CodecContextPtr openDecoder(int track) const;
    // Degrees that the picture has to be turned clockwise: 0, 90, 180, 270, and whether it is mirrored
    struct Orientation {
        int turn = 0;
        bool flip = false;
    };
    Orientation orientation(int track) const;
    struct Picture {
        Orientation orientation;
        AVRational timeBase{1, 1000}, pixelAspect{1, 1}, frameRate{25, 1};
        bool interlaced = false;
        bool untimed = false; // the format stores no times
    };
    Picture picture(int track) const;

private:
    void openFFmpeg();
    void openVlc(double startTime);
    void readInfo();
    void orderTracks();
    void skipStray();
    int64_t timeOf(const AVPacket *packet) const; // in AV_TIME_BASE, as in the file
    bool usable() const;

    std::string m_url;
    const std::atomic<bool> &m_abort;
    std::unique_ptr<VlcBridge> m_bridge;
    std::unique_ptr<AVIOContext, void (*)(AVIOContext *)> m_io;
    InputPtr m_format;
    XvMediaInfo m_info;
    std::vector<int> m_streams; // of m_format, for each track
    int64_t m_offset = 0;        // added to all times, in AV_TIME_BASE
    int64_t m_lastTime = AV_NOPTS_VALUE; // to notice jumps
    std::deque<PacketPtr> m_ahead;       // read already
    bool m_oldText = false;
};

} // namespace xv
