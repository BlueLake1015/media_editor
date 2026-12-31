#pragma once

#include "XvCapture.h"
#include "XvFFmpeg.h"
#include "XvMedia/XvMediaInfo.h"
#include "XvMedia/XvRawVideo.h"

#include <atomic>
#include <deque>

namespace xv {

class Loopback;
class MidiReader;
class VlcBridge;

// An opened file. Whoever opened it, FFmpeg demuxes it, so that everything after this looks alike.
class Source {
public:
    struct Options {
        double startTime = 0;
        const std::atomic<bool> *stop = nullptr; // when it becomes true, the source ends there
        std::string textEncoding;                // of subtitles
        const LiveClock *clock = nullptr;        // of a recording; without it a device begins at 0
    };
    // `abort` ends every wait of network and libVLC when it becomes true.
    Source(const std::string &url, XvBackend backend, const std::atomic<bool> &abort, const Options &options);
    Source(const std::string &url, XvBackend backend, const std::atomic<bool> &abort) : Source(url, backend, abort, Options()) {}
    ~Source();

    const XvMediaInfo &info() const { return m_info; }
    AVFormatContext *format() const { return m_format.get(); }
    AVStream *stream(int track) const { return m_format->streams[m_streams[size_t(track)]]; }

    // The next packet with times that start at 0 and do not jump. Its stream_index is the track. False
    // at the end.
    bool read(AVPacket *packet);
    // Whether subtitles were not in UTF-8 although no encoding was given. They are taken for
    // Windows-1252, as VLC does.
    bool hadOldText() const { return m_oldText; }
    // Why the reading ended before the end of the file; empty if it did not
    const std::string &broken() const { return m_broken; }
    // Of a device: seconds since the last packet was captured, and the number of pictures until now
    double age() const { return double(m_age) / AV_TIME_BASE; }
    int64_t pictures() const { return m_pictures; }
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
    void openMidi(double startTime);
    void openCapture();
    void openRaw(const std::string &file, XvRawVideo video);
    bool readLive(AVPacket *packet);
    void readInfo();
    void orderTracks();
    void skipStray();
    int64_t timeOf(const AVPacket *packet) const; // in AV_TIME_BASE, as in the file
    bool usable() const;
    // False if it can stay as it is
    bool convertText(const uint8_t *text, int size, std::string &converted);

    std::string m_url;
    const Interrupt m_interrupt;
    const std::string m_textEncoding;
    std::unique_ptr<VlcBridge> m_bridge;
    std::unique_ptr<MidiReader> m_midi;
    std::unique_ptr<Loopback> m_loopback;
    std::unique_ptr<AVIOContext, void (*)(AVIOContext *)> m_io;
    InputPtr m_format;
    XvMediaInfo m_info;
    std::vector<int> m_streams; // of m_format, for each track
    int64_t m_offset = 0;        // added to all times, in AV_TIME_BASE
    int64_t m_lastTime = AV_NOPTS_VALUE; // to notice jumps
    std::deque<PacketPtr> m_ahead;       // read already
    bool m_oldText = false;

    // Of a device, for each track
    struct Live {
        DeviceClock clock;
        int64_t last = -1;
        int64_t samples = 0;  // of sound: the only time that can be relied on
        bool waiting = true;  // for the end of what has collected before the recording
    };
    const LiveClock *m_clock;
    std::vector<Live> m_live;
    int64_t m_firstWall = 0;
    std::atomic<int64_t> m_age{0}, m_pictures{0};
    std::string m_broken;
    int64_t m_pictureBytes = 0; // of raw video
};

} // namespace xv
