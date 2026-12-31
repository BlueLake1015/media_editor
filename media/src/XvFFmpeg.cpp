#include "XvFFmpeg.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <utility>

namespace xv {

std::string errorString(int err)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof buf);
    return buf;
}

void fail(const std::string &what, int err)
{
    if (err == AVERROR_EXIT)
        throw Cancelled();
    throw Error(what + ": " + errorString(err));
}

FramePtr makeFrame()
{
    FramePtr f(av_frame_alloc());
    if (!f)
        throw std::bad_alloc();
    return f;
}

PacketPtr makePacket()
{
    PacketPtr p(av_packet_alloc());
    if (!p)
        throw std::bad_alloc();
    return p;
}

static LogLevel threshold()
{
    static const LogLevel level = [] {
        const char *env = std::getenv("XV_LOG");
        const std::string s = env ? env : "";
        return s == "debug" ? LogLevel::Debug : s == "info" ? LogLevel::Info : s == "warning" ? LogLevel::Warning : LogLevel::Error;
    }();
    return level;
}

void log(LogLevel level, const std::string &message)
{
    if (level > threshold())
        return;
    static const char *names[] = {"error", "warning", "info", "debug"};
    std::fprintf(stderr, "[xv %s] %s\n", names[int(level)], message.c_str());
}

static thread_local std::string reason;

void forgetReason() { reason.clear(); }

void failWithReason(const std::string &what, int err)
{
    const std::string why = std::exchange(reason, {});
    if (why.empty() || err == AVERROR_EXIT)
        fail(what, err);
    throw Error(what + ": " + why);
}

static void ffmpegLog(void *context, int level, const char *format, va_list args)
{
    if (level <= AV_LOG_ERROR) {
        int start = 1;
        char line[512];
        va_list again;
        va_copy(again, args);
        av_log_format_line(nullptr, level, format, again, line, sizeof line, &start);
        va_end(again);
        reason = line;
        reason.erase(reason.find_last_not_of(" \r\n.") + 1);
    }
    // Damaged packets are errors for FFmpeg; failures of a job are reported by the job
    const LogLevel mapped = level <= AV_LOG_FATAL ? LogLevel::Error
        : level <= AV_LOG_WARNING                 ? LogLevel::Info
                                                  : LogLevel::Debug;
    if (level > AV_LOG_VERBOSE || mapped > threshold())
        return;
    static thread_local int prefix = 1;
    char line[1024];
    av_log_format_line(context, level, format, args, line, sizeof line, &prefix);
    std::string text(line);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
        text.pop_back();
    if (!text.empty())
        log(mapped, text);
}

void initFFmpeg()
{
    static std::once_flag once;
    std::call_once(once, [] {
        avformat_network_init();
#ifndef _WIN32
        setenv("SVT_LOG", "1", 0); // SVT-AV1 writes its settings to the console otherwise
#endif
    });
    // Every time: libVLC can use the same FFmpeg and replaces the callback
    av_log_set_callback(ffmpegLog);
}

std::string number(double value)
{
    // Not printf: it writes the decimal separator of the user's language
    const bool negative = value < 0;
    const auto scaled = int64_t(std::abs(value) * 1e6 + 0.5);
    std::string text = std::to_string(scaled / 1000000);
    if (int64_t rest = scaled % 1000000) {
        std::string digits = std::to_string(1000000 + rest).substr(1);
        digits.erase(digits.find_last_not_of('0') + 1);
        text += "." + digits;
    }
    return negative && scaled ? "-" + text : text;
}

int bitDepth(AVPixelFormat format)
{
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(format);
    return d ? d->comp[0].depth : 0;
}

std::string encodeAddress(const std::string &text)
{
    std::string out;
    for (const unsigned char c : text) {
        char hex[4];
        std::snprintf(hex, sizeof hex, "%%%02X", c);
        out += std::isalnum(c) ? std::string(1, char(c)) : std::string(hex);
    }
    return out;
}

static std::string decode(const std::string &text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] == '%' && i + 2 < text.size()) {
            out += char(std::strtol(text.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else {
            out += text[i];
        }
    return out;
}

std::map<std::string, std::string> addressValues(const std::string &url)
{
    std::map<std::string, std::string> values;
    for (size_t at = url.find('?'); at != std::string::npos;) {
        const size_t next = url.find('&', ++at);
        const std::string part = url.substr(at, next == std::string::npos ? next : next - at);
        if (const size_t equals = part.find('='); equals != std::string::npos)
            values[part.substr(0, equals)] = decode(part.substr(equals + 1));
        at = next;
    }
    return values;
}

bool isRgb(AVPixelFormat format)
{
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(format);
    return d && (d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL));
}

// FFmpeg 7.1 replaced the arrays in AVCodec by a function
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 19, 100)
template <class T>
static std::vector<T> supported(const AVCodec *codec, AVCodecConfig config)
{
    const void *values = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(nullptr, codec, config, 0, &values, &count) < 0 || !values)
        return {};
    return std::vector<T>(static_cast<const T *>(values), static_cast<const T *>(values) + count);
}
std::vector<AVPixelFormat> pixelFormats(const AVCodec *c) { return supported<AVPixelFormat>(c, AV_CODEC_CONFIG_PIX_FORMAT); }
std::vector<AVSampleFormat> sampleFormats(const AVCodec *c) { return supported<AVSampleFormat>(c, AV_CODEC_CONFIG_SAMPLE_FORMAT); }
std::vector<int> sampleRates(const AVCodec *c) { return supported<int>(c, AV_CODEC_CONFIG_SAMPLE_RATE); }
std::vector<AVRational> frameRates(const AVCodec *c) { return supported<AVRational>(c, AV_CODEC_CONFIG_FRAME_RATE); }
static std::vector<AVChannelLayout> layouts(const AVCodec *c)
{
    return supported<AVChannelLayout>(c, AV_CODEC_CONFIG_CHANNEL_LAYOUT);
}
#else
template <class T, class End>
static std::vector<T> listed(const T *values, End isEnd)
{
    std::vector<T> out;
    for (; values && !isEnd(*values); ++values)
        out.push_back(*values);
    return out;
}
std::vector<AVPixelFormat> pixelFormats(const AVCodec *c)
{
    return listed(c->pix_fmts, [](AVPixelFormat f) { return f == AV_PIX_FMT_NONE; });
}
std::vector<AVSampleFormat> sampleFormats(const AVCodec *c)
{
    return listed(c->sample_fmts, [](AVSampleFormat f) { return f == AV_SAMPLE_FMT_NONE; });
}
std::vector<int> sampleRates(const AVCodec *c)
{
    return listed(c->supported_samplerates, [](int r) { return r == 0; });
}
std::vector<AVRational> frameRates(const AVCodec *c)
{
    return listed(c->supported_framerates, [](AVRational r) { return r.num == 0; });
}
static std::vector<AVChannelLayout> layouts(const AVCodec *c)
{
    return listed(c->ch_layouts, [](const AVChannelLayout &l) { return l.nb_channels == 0; });
}
#endif

int maxChannels(const AVCodec *codec)
{
    int channels = 0;
    for (const AVChannelLayout &l : layouts(codec))
        channels = std::max(channels, l.nb_channels);
    return channels;
}

} // namespace xv
