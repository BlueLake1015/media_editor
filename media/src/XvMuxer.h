#pragma once

#include "XvFFmpeg.h"
#include "XvMedia/XvCatalog.h"

#include <atomic>
#include <mutex>

namespace xv {

// Can this container hold the codec?
bool canStore(const XvContainerInfo &container, AVCodecID codec);

// Writes the file. Streams are announced first and described later, each from its own thread; the
// file begins when all are known. Until then packets are kept.
class Muxer {
public:
    Muxer(const std::string &path, const XvContainerInfo &container, const std::string &options, const std::atomic<bool> &abort);
    ~Muxer(); // deletes the file unless finish() was successful

    bool wantsGlobalHeader() const { return m_format->oformat->flags & AVFMT_GLOBALHEADER; }

    // Before the threads start
    int announce();
    void setMetadata(const AVDictionary *metadata);
    // Leaves out the chapters after this time, for a source that was stopped
    void endChapters(double seconds);
    void addChapter(double start, double end, const std::string &title);

    struct Description {
        const AVCodecParameters *parameters = nullptr;
        AVRational timeBase{1, 1000};
        AVRational frameRate{0, 1};
        std::string language, title;
        int disposition = 0;
    };
    void describe(int stream, const Description &description);
    void drop(int stream); // nothing came for it

    void write(int stream, PacketPtr packet, AVRational timeBase);
    void finish();
    int64_t bytes() const { return m_bytes; }

private:
    struct Slot {
        ParametersPtr parameters;
        Description description;
        AVStream *stream = nullptr;
        bool dropped = false;
        int64_t last = AV_NOPTS_VALUE;
        std::vector<std::pair<PacketPtr, AVRational>> waiting;
    };
    struct Chapter {
        int64_t start, end; // milliseconds
        std::string title;
    };
    void writeChapters();
    bool chaptersAtEnd() const;
    void begin();
    void send(Slot &slot, AVPacket *packet, AVRational timeBase);

    std::string m_path;
    Dictionary m_options;
    OutputPtr m_format;
    bool m_open = false, m_started = false, m_finished = false;
    std::vector<Slot> m_slots;
    std::vector<Chapter> m_chapters; // not written yet
    std::mutex m_mutex;
    std::atomic<int64_t> m_bytes{0};
};

} // namespace xv
