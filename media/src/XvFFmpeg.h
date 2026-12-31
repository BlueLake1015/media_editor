#pragma once

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/avstring.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#if LIBAVCODEC_VERSION_INT < AV_VERSION_INT(60, 31, 0)
#error "XvMedia needs FFmpeg 6.1 or newer"
#endif

namespace xv {

template <auto Free>
struct PointerFree {
    template <class T>
    void operator()(T *p) const { Free(&p); }
};
struct FormatOutputFree {
    void operator()(AVFormatContext *c) const { avformat_free_context(c); }
};
struct FifoFree {
    void operator()(AVAudioFifo *f) const { av_audio_fifo_free(f); }
};

using FramePtr = std::unique_ptr<AVFrame, PointerFree<av_frame_free>>;
using PacketPtr = std::unique_ptr<AVPacket, PointerFree<av_packet_free>>;
using CodecContextPtr = std::unique_ptr<AVCodecContext, PointerFree<avcodec_free_context>>;
using ParametersPtr = std::unique_ptr<AVCodecParameters, PointerFree<avcodec_parameters_free>>;
using FilterGraphPtr = std::unique_ptr<AVFilterGraph, PointerFree<avfilter_graph_free>>;
using InputPtr = std::unique_ptr<AVFormatContext, PointerFree<avformat_close_input>>;
using OutputPtr = std::unique_ptr<AVFormatContext, FormatOutputFree>;
using BufferPtr = std::unique_ptr<AVBufferRef, PointerFree<av_buffer_unref>>;
using FifoPtr = std::unique_ptr<AVAudioFifo, FifoFree>;

struct Dictionary {
    AVDictionary *d = nullptr;
    Dictionary() = default;
    Dictionary(const Dictionary &) = delete;
    Dictionary &operator=(const Dictionary &) = delete;
    ~Dictionary() { av_dict_free(&d); }
    void set(const char *key, const std::string &value) { av_dict_set(&d, key, value.c_str(), 0); }
    // "name=value:name=value"
    bool parse(const std::string &text) { return av_dict_parse_string(&d, text.c_str(), "=", ":", 0) >= 0; }
    std::string firstKey() const
    {
        const AVDictionaryEntry *e = av_dict_get(d, "", nullptr, AV_DICT_IGNORE_SUFFIX);
        return e ? e->key : "";
    }
};

// What the user gets to read when a job fails
struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct Cancelled {};

std::string errorString(int err);
// What ends the waiting for a file, a server or libVLC
struct Interrupt {
    const std::atomic<bool> *abort = nullptr; // the work is given up
    const std::atomic<bool> *stop = nullptr;  // the source is taken for finished
    bool operator()() const { return (abort && *abort) || (stop && *stop); }
};

[[noreturn]] void fail(const std::string &what, int err);
// FFmpeg only logs why it does not like something. This keeps what it said in this thread.
void forgetReason();
[[noreturn]] void failWithReason(const std::string &what, int err);
inline int check(int err, const std::string &what)
{
    if (err < 0)
        fail(what, err);
    return err;
}

FramePtr makeFrame();
PacketPtr makePacket();

enum class LogLevel { Error, Warning, Info, Debug };
// To stderr when the environment variable XV_LOG allows the level ("error", "warning", "info",
// "debug"; default "error")
void log(LogLevel level, const std::string &message);
void initFFmpeg();

inline std::filesystem::path toPath(const std::string &utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}
std::string number(double value); // "0.5", never "0,5"
// For own addresses, "scheme://what?name=value&name=value"
std::string encodeAddress(const std::string &text);
std::map<std::string, std::string> addressValues(const std::string &url);
int bitDepth(AVPixelFormat format);
bool isRgb(AVPixelFormat format);

std::vector<AVPixelFormat> pixelFormats(const AVCodec *codec);
std::vector<AVSampleFormat> sampleFormats(const AVCodec *codec);
std::vector<int> sampleRates(const AVCodec *codec);
std::vector<AVRational> frameRates(const AVCodec *codec);
int maxChannels(const AVCodec *codec); // 0: any

} // namespace xv
