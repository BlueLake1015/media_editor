#include "XvSource.h"

#include "XvCharset.h"
#include "XvEncoder.h"
#include "XvLoopback.h"
#include "XvMidi.h"
#include "XvRawVideo.h"
#include "XvVlcBridge.h"

extern "C" {
#include <libavutil/time.h>
}

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace xv {

namespace {

// Text files with subtitles are often older than UTF-8. FFmpeg would leave their lines out.
bool isPlainText(const AVCodecParameters *p)
{
    const AVCodecDescriptor *d = avcodec_descriptor_get(p->codec_id);
    return d && (d->props & AV_CODEC_PROP_TEXT_SUB) && p->codec_id != AV_CODEC_ID_MOV_TEXT && p->codec_id != AV_CODEC_ID_EIA_608
        && p->codec_id != AV_CODEC_ID_DVB_TELETEXT && p->codec_id != AV_CODEC_ID_ARIB_CAPTION;
}

int interrupted(void *interrupt)
{
    return (*static_cast<const Interrupt *>(interrupt))();
}

std::string tag(const AVDictionary *metadata, const char *key)
{
    const AVDictionaryEntry *e = av_dict_get(metadata, key, nullptr, 0);
    return e ? e->value : "";
}

// "dvdsimple:///movie%20disc.iso#2-2" -> path and title
struct DvdTitle {
    std::string path;
    int title = 0;
};
bool parseDvd(const std::string &url, DvdTitle &out)
{
    if (url.rfind("dvdsimple://", 0) != 0)
        return false;
    out.path = pathOrUrl(url);
    if (const size_t number = url.find('#'); number != std::string::npos)
        out.title = std::atoi(url.c_str() + number + 1);
    return true;
}

// Some files are called .yuv although they have a header
bool isY4m(const std::string &file)
{
    AVIOContext *io = nullptr;
    char start[10] = {};
    if (avio_open2(&io, file.c_str(), AVIO_FLAG_READ, nullptr, nullptr) < 0)
        return false;
    avio_read(io, reinterpret_cast<unsigned char *>(start), sizeof start);
    avio_closep(&io);
    return std::memcmp(start, "YUV4MPEG2 ", sizeof start) == 0;
}

InputPtr openInput(const std::string &url, const AVInputFormat *format, Dictionary &options, const Interrupt &interrupt, int &error)
{
    AVFormatContext *c = avformat_alloc_context();
    c->flags |= AVFMT_FLAG_GENPTS; // for old AVI files, whose times would be missing when copied
    c->interrupt_callback = {interrupted, const_cast<Interrupt *>(&interrupt)};
    error = avformat_open_input(&c, url.c_str(), format, &options.d); // frees c if it fails
    InputPtr input(error < 0 ? nullptr : c);
    if (input && (error = avformat_find_stream_info(input.get(), nullptr)) < 0)
        input.reset();
    return input;
}

} // namespace

Source::Source(const std::string &url, XvBackend backend, const std::atomic<bool> &abort, const Options &options)
    : m_url(url), m_interrupt{&abort, options.stop}, m_textEncoding(options.textEncoding), m_io(nullptr, [](AVIOContext *io) {
          if (io)
              av_freep(&io->buffer);
          avio_context_free(&io);
      }),
      m_clock(options.clock)
{
    initFFmpeg();
    m_info.url = url;
    if (XvIsCapture(url)) {
        openCapture();
        readInfo();
        return;
    }
    std::string file = url;
    if (XvRawVideo video; parseRawVideo(url, file, video) || (XvIsRawVideo(url) && !isY4m(url))) {
        openRaw(file, video);
        readInfo();
        if (options.startTime > 0)
            seek(options.startTime);
        return;
    }
    DvdTitle dvd;
    const bool disc = isDisc(url);
    const bool readableDisc = parseDvd(url, dvd) && av_find_input_format("dvdvideo");
    std::string error;
    if (isMidi(pathOrUrl(url))) {
        openMidi(options.startTime);
        readInfo();
        return;
    }
    if (backend != XvBackend::LibVlc && (!disc || readableDisc)) {
        try {
            openFFmpeg();
            if (!usable())
                throw Error("It contains nothing that FFmpeg can decode");
        } catch (const Error &e) {
            error = e.what();
            m_format.reset();
        }
    }
    std::error_code ec;
    const bool missing = url.find("://") == std::string::npos && !std::filesystem::exists(toPath(url), ec);
    if (!m_format) {
        if (missing)
            throw Error("The file does not exist");
        if (backend == XvBackend::FFmpeg || !VlcBridge::available())
            throw Error(error.empty() ? "This cannot be read" : error);
        try {
            openVlc(options.startTime);
        } catch (const Error &e) {
            throw Error(error.empty() ? e.what() : error);
        }
    } else if (options.startTime > 0) {
        seek(options.startTime);
    }
    readInfo();
}

Source::~Source()
{
    m_format.reset(); // reads from the bridge
}

void Source::openFFmpeg()
{
    Dictionary options;
    // More than the default: tracks of transport streams and DVDs can begin late
    options.set("probesize", "20000000");
    options.set("analyzeduration", "10000000");
    if (m_url.find("://") != std::string::npos)
        options.set("rw_timeout", "20000000"); // for a server that does not answer
    std::string url = pathOrUrl(m_url);
    const AVInputFormat *format = nullptr;
    if (DvdTitle dvd; parseDvd(m_url, dvd)) {
        url = dvd.path;
        format = av_find_input_format("dvdvideo");
        options.set("title", std::to_string(dvd.title));
    }
    int error = 0;
    m_format = openInput(url, format, options, m_interrupt, error);
    if (!m_format)
        fail("This cannot be read", error);
    m_info.backend = XvBackend::FFmpeg;
    m_offset = m_format->start_time != AV_NOPTS_VALUE ? -m_format->start_time : 0;
    orderTracks();
}

void Source::openRaw(const std::string &file, XvRawVideo video)
{
    std::error_code ec;
    if (file.find("://") == std::string::npos && !std::filesystem::exists(toPath(file), ec))
        throw Error("The file does not exist");
    if (!video.isSet())
        video = XvGuessRawVideo(file);
    if (!video.isSet())
        throw Error("This raw video does not tell the size of its pictures");
    const AVPixelFormat format = rawPixelFormat(video);
    m_pictureBytes = XvRawPictureBytes(video);
    if (m_pictureBytes <= 0)
        throw Error("There are no pictures with " + std::to_string(video.width) + " x " + std::to_string(video.height) + " points in the format \"" + video.pixelFormat + "\"");
    if (!(video.frameRate > 0 && video.frameRate <= 1000))
        video.frameRate = XvRawVideo().frameRate;
    const AVRational rate = exactRate(video.frameRate);

    Dictionary options;
    options.set("video_size", std::to_string(video.width) + "x" + std::to_string(video.height));
    options.set("pixel_format", av_get_pix_fmt_name(format));
    options.set("framerate", std::to_string(rate.num) + "/" + std::to_string(rate.den));
    int error = 0;
    m_format = openInput(file, av_find_input_format("rawvideo"), options, m_interrupt, error);
    if (!m_format)
        fail("This cannot be read", error);
    const int64_t size = avio_size(m_format->pb);
    if (size >= 0 && size < m_pictureBytes)
        throw Error("The file is smaller than one picture with " + std::to_string(video.width) + " x " + std::to_string(video.height) + " points");
    m_format->streams[0]->avg_frame_rate = m_format->streams[0]->r_frame_rate = rate;
    if (video.pixelFormat == "yv12")
        m_format->streams[0]->codecpar->codec_tag = MKTAG('Y', 'V', '1', '2'); // the decoder exchanges the colours
    m_info.url = XvRawVideoUrl(file, video);
    m_info.backend = XvBackend::FFmpeg;
    m_info.raw = video;
    m_info.duration = size > 0 ? double(size / m_pictureBytes) * rate.den / rate.num : 0;
    orderTracks();
}

void Source::openCapture()
{
    const CaptureRequest request = parseCapture(m_url);
    // Some devices never deliver anything, and FFmpeg would wait for good
    struct Patience {
        const Interrupt &interrupt;
        int64_t end = av_gettime() + 15 * int64_t(AV_TIME_BASE);
    } patience{m_interrupt};
    const AVIOInterruptCB impatient = {[](void *p) { return int(static_cast<Patience *>(p)->interrupt() || av_gettime() > static_cast<Patience *>(p)->end); }, &patience};

    std::vector<CaptureAttempt> attempts;
#ifdef _WIN32
    if (request.kind == XvDeviceKind::SystemSound && request.device.rfind("lavfi:", 0) != 0) {
        m_loopback = std::make_unique<Loopback>(request.device, m_interrupt);
        constexpr int bufferSize = 4096;
        m_io.reset(avio_alloc_context(static_cast<unsigned char *>(av_malloc(bufferSize)), bufferSize, 0, m_loopback.get(),
                                      [](void *sound, uint8_t *buffer, int size) {
                                          const int count = static_cast<Loopback *>(sound)->read(buffer, size);
                                          return count > 0 ? count : AVERROR_EXIT;
                                      },
                                      nullptr, nullptr));
        attempts = {{"wav", "", {{"ignore_length", "1"}}}};
    }
#endif
    if (attempts.empty())
        attempts = captureAttempts(request);

    int error = AVERROR_UNKNOWN;
    for (const CaptureAttempt &a : attempts) {
        const AVInputFormat *format = av_find_input_format(a.format.c_str());
        if (!format)
            throw Error("This FFmpeg cannot record from here: it lacks \"" + a.format + "\"");
        AVFormatContext *c = avformat_alloc_context();
        c->interrupt_callback = impatient;
        c->video_codec_id = a.codec;
        if (m_io)
            c->pb = m_io.get();
        c->flags |= AVFMT_FLAG_NONBLOCK | AVFMT_FLAG_NOBUFFER;
        c->probesize = 100000000; // uncompressed pictures are large
        c->max_analyze_duration = AV_TIME_BASE / 2;
        c->fps_probe_size = 0;
        Dictionary options;
        for (const auto &[name, text] : a.options)
            options.set(name.c_str(), text);
        forgetReason();
        error = avformat_open_input(&c, a.url.c_str(), format, &options.d);
        if (error >= 0) {
            m_format.reset(c);
            error = avformat_find_stream_info(c, nullptr);
            if (error >= 0 && usable())
                break;
            m_format.reset();
            error = std::min(error, AVERROR_INVALIDDATA);
        }
        log(LogLevel::Info, a.format + " " + a.url + ": " + errorString(error));
        if (m_interrupt())
            throw Cancelled();
        if (error == AVERROR(EBUSY))
            throw Error("Another program uses this device");
        if (av_gettime() > patience.end)
            throw Error("The device delivers nothing");
    }
    if (!m_format)
        failWithReason("This device cannot be used", error);
    m_format->interrupt_callback = {interrupted, const_cast<Interrupt *>(&m_interrupt)};
    m_info.backend = XvBackend::FFmpeg;
    m_info.live = true;
    orderTracks();
    m_live.resize(m_streams.size());
}

// Data with the time at which it was captured
bool Source::readLive(AVPacket *packet)
{
    int64_t since = av_gettime();
    for (;; av_packet_unref(packet)) {
        if (*m_interrupt.abort)
            throw Cancelled();
        if (m_interrupt()) // stopped
            return false;
        const int64_t before = av_gettime();
        const int error = av_read_frame(m_format.get(), packet);
        const int64_t now = av_gettime();
        if (error == AVERROR(EAGAIN) || now - before > 2000) // some devices say that there is nothing, others wait
            for (Live &live : m_live)
                live.waiting = false;
        if (error == AVERROR(EAGAIN)) {
            if (now - since > 10 * int64_t(AV_TIME_BASE)) {
                m_broken = "the device no longer delivers anything";
                return false;
            }
            av_usleep(2000);
            continue;
        }
        if (error < 0) {
            if (!m_interrupt())
                m_broken = error == AVERROR_EOF ? "the device was removed" : errorString(error);
            else if (*m_interrupt.abort)
                throw Cancelled();
            return false;
        }
        since = now;
        const auto track = std::find(m_streams.begin(), m_streams.end(), packet->stream_index);
        if (track == m_streams.end() || track - m_streams.begin() >= std::ptrdiff_t(m_live.size()))
            continue;
        packet->stream_index = int(track - m_streams.begin());
        const AVStream *s = stream(packet->stream_index);
        Live &live = m_live[size_t(packet->stream_index)];
        const bool sound = s->codecpar->codec_type == AVMEDIA_TYPE_AUDIO;
        int64_t begin = 0, length = 0;
        if (sound && s->codecpar->sample_rate > 0) {
            const int samples = av_get_audio_frame_duration2(s->codecpar, packet->size);
            begin = av_rescale(live.samples, AV_TIME_BASE, s->codecpar->sample_rate);
            live.samples += samples;
            length = av_rescale(live.samples, AV_TIME_BASE, s->codecpar->sample_rate) - begin;
        } else {
            const int64_t stamp = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
            begin = stamp != AV_NOPTS_VALUE ? av_rescale_q(stamp, s->time_base, AV_TIME_BASE_Q) : now;
        }
        const int64_t wall = live.clock.wall(begin + length, now) - length;
        if (sound && live.waiting && m_clock)
            continue;
        m_age = now - wall;
        if (m_firstWall == 0)
            m_firstWall = wall;
        const int64_t time = m_clock ? m_clock->map(wall) : wall - m_firstWall;
        if (time < 0 || time <= live.last)
            continue;
        live.last = time;
        if (!sound)
            ++m_pictures;
        packet->pts = packet->dts = av_rescale_q(time, AV_TIME_BASE_Q, s->time_base);
        packet->pos = -1;
        return true;
    }
}

// The sound comes from the synthesizer in the form of a WAV file
void Source::openMidi(double startTime)
{
    m_format.reset();
    m_io.reset();
    if (!m_midi)
        m_midi = std::make_unique<MidiReader>(pathOrUrl(m_url));
    m_midi->restart(startTime);
    constexpr int bufferSize = 64 * 1024;
    m_io.reset(avio_alloc_context(
        static_cast<unsigned char *>(av_malloc(bufferSize)), bufferSize, 0, m_midi.get(),
        [](void *midi, uint8_t *buffer, int size) {
            const int count = static_cast<MidiReader *>(midi)->read(buffer, size);
            return count > 0 ? count : count < 0 ? AVERROR_EXTERNAL : AVERROR_EOF;
        },
        nullptr, nullptr));
    AVFormatContext *c = avformat_alloc_context();
    c->pb = m_io.get();
    check(avformat_open_input(&c, "", av_find_input_format("wav"), nullptr), "This cannot be played");
    m_format.reset(c);
    m_info.backend = XvBackend::FFmpeg;
    m_offset = std::llround(startTime * AV_TIME_BASE);
    m_lastTime = AV_NOPTS_VALUE;
    orderTracks();
}

void Source::openVlc(double startTime)
{
    // First with the data as it is. If the container cannot hold it, decoded by libVLC.
    for (const bool decode : {false, true}) {
        m_format.reset();
        m_io.reset();
        m_bridge = std::make_unique<VlcBridge>(m_url, startTime, decode, m_interrupt);
        constexpr int bufferSize = 256 * 1024;
        m_io.reset(avio_alloc_context(
            static_cast<unsigned char *>(av_malloc(bufferSize)), bufferSize, 0, m_bridge.get(),
            [](void *bridge, uint8_t *buffer, int size) {
                const int count = static_cast<VlcBridge *>(bridge)->read(buffer, size);
                return count > 0 ? count : count < 0 ? AVERROR_EXIT : AVERROR_EOF;
            },
            nullptr, nullptr));
        AVFormatContext *c = avformat_alloc_context();
        c->pb = m_io.get();
        c->interrupt_callback = {interrupted, const_cast<Interrupt *>(&m_interrupt)};
        if (avformat_open_input(&c, "", av_find_input_format("matroska"), nullptr) >= 0) {
            m_format.reset(c);
            if (avformat_find_stream_info(c, nullptr) >= 0 && usable())
                break;
        }
        m_format.reset();
        if (m_interrupt())
            throw Cancelled();
        if (m_bridge->failed())
            break;
    }
    if (!m_format)
        throw Error("libVLC cannot open this");
    m_info.backend = XvBackend::LibVlc;
    m_offset = std::llround(startTime * AV_TIME_BASE);
    if (m_format->start_time != AV_NOPTS_VALUE)
        m_offset -= m_format->start_time;
    m_lastTime = AV_NOPTS_VALUE;
    orderTracks();
    m_ahead.clear();
    if (startTime > 0)
        skipStray();
}

int64_t Source::timeOf(const AVPacket *packet) const
{
    const int64_t time = packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
    return time == AV_NOPTS_VALUE ? time : av_rescale_q(time, m_format->streams[packet->stream_index]->time_base, AV_TIME_BASE_Q);
}

// When libVLC starts in the middle, it sometimes hands over a packet from the beginning first
void Source::skipStray()
{
    size_t begin = 0;
    int64_t last = AV_NOPTS_VALUE;
    while (m_ahead.size() < 16) {
        PacketPtr packet = makePacket();
        if (av_read_frame(m_format.get(), packet.get()) < 0)
            break;
        const int64_t time = timeOf(packet.get());
        if (time != AV_NOPTS_VALUE) {
            if (last != AV_NOPTS_VALUE && std::abs(time - last) > AV_TIME_BASE / 2)
                begin = m_ahead.size();
            last = time;
        }
        m_ahead.push_back(std::move(packet));
    }
    if (begin == 0)
        return;
    m_ahead.erase(m_ahead.begin(), m_ahead.begin() + std::ptrdiff_t(begin));
    if (const int64_t first = timeOf(m_ahead.front().get()); first != AV_NOPTS_VALUE)
        m_offset = m_offset + (m_format->start_time != AV_NOPTS_VALUE ? m_format->start_time : 0) - first;
}

// libVLC can deliver the tracks in another order each time a file is opened
void Source::orderTracks()
{
    m_streams.clear();
    for (unsigned i = 0; i < m_format->nb_streams; ++i)
        m_streams.push_back(int(i));
    if (m_bridge)
        std::stable_sort(m_streams.begin(), m_streams.end(), [this](int a, int b) {
            return m_format->streams[a]->codecpar->codec_type < m_format->streams[b]->codecpar->codec_type; // video, audio, ...
        });
}

bool Source::usable() const
{
    for (unsigned i = 0; i < m_format->nb_streams; ++i) {
        const AVCodecParameters *p = m_format->streams[i]->codecpar;
        const bool picture = p->codec_type == AVMEDIA_TYPE_VIDEO && p->width > 0;
        const bool sound = p->codec_type == AVMEDIA_TYPE_AUDIO && p->sample_rate > 0;
        if ((picture || sound || p->codec_type == AVMEDIA_TYPE_SUBTITLE) && avcodec_find_decoder(p->codec_id))
            return true;
    }
    return false;
}

void Source::readInfo()
{
    const AVFormatContext *f = m_format.get();
    m_info.container = m_bridge ? "" : f->iformat->name;
    m_info.containerName = m_bridge ? "" : f->iformat->long_name;
    if (m_info.raw)
        m_info.containerName = "Raw video";
    else
        m_info.duration = f->duration > 0 ? double(f->duration) / AV_TIME_BASE : 0;
    if (m_bridge)
        m_info.duration = m_bridge->duration();
    m_info.bitRate = m_bridge ? 0 : f->bit_rate;
    if (m_info.live) {
        m_info.duration = 0;
        m_info.containerName = "Live";
    }
    if (m_midi) {
        m_info.midi = true;
        m_info.container = "midi";
        m_info.containerName = "MIDI";
        m_info.duration = m_midi->duration();
        m_info.bitRate = 0;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(toPath(fileOf(m_url)), ec);
    m_info.size = ec ? 0 : int64_t(size);

    for (int i = 0; i < int(m_streams.size()); ++i) {
        AVStream *s = stream(i);
        const AVCodecParameters *p = s->codecpar;
        XvTrack t;
        t.index = i;
        t.codec = avcodec_get_name(p->codec_id);
        if (const AVCodecDescriptor *d = avcodec_descriptor_get(p->codec_id); d && d->long_name)
            t.codecName = d->long_name;
        if (m_midi) {
            t.codec = "midi";
            t.codecName = "Notes, played by FluidSynth";
        }
        t.language = tag(s->metadata, "language");
        if (t.language == "und")
            t.language.clear();
        t.title = tag(s->metadata, "title");
        t.bitRate = m_midi ? 0 : p->bit_rate;
        t.isDefault = s->disposition & AV_DISPOSITION_DEFAULT;
        t.decodable = avcodec_find_decoder(p->codec_id) != nullptr;
        t.plainText = isPlainText(p);
        if (std::string text; t.plainText && p->extradata && convertText(p->extradata, p->extradata_size, text)) { // styles
            AVCodecParameters *q = s->codecpar;
            av_freep(&q->extradata);
            q->extradata_size = 0;
            q->extradata = static_cast<uint8_t *>(av_mallocz(text.size() + AV_INPUT_BUFFER_PADDING_SIZE));
            if (!q->extradata)
                throw std::bad_alloc();
            std::memcpy(q->extradata, text.data(), text.size());
            q->extradata_size = int(text.size());
        }
        switch (p->codec_type) {
        case AVMEDIA_TYPE_VIDEO: {
            t.type = XvTrackType::Video;
            t.width = p->width;
            t.height = p->height;
            const AVRational sar = av_guess_sample_aspect_ratio(m_format.get(), s, nullptr);
            t.pixelAspect = sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1;
            if (orientation(i).turn % 180) {
                std::swap(t.width, t.height);
                t.pixelAspect = 1 / t.pixelAspect;
            }
            const auto format = AVPixelFormat(p->format);
            t.bitDepth = bitDepth(format);
            if (const char *name = av_get_pix_fmt_name(format))
                t.pixelFormat = name;
            t.interlaced = p->field_order != AV_FIELD_UNKNOWN && p->field_order != AV_FIELD_PROGRESSIVE;
            t.hdr = p->color_trc == AVCOL_TRC_SMPTE2084 || p->color_trc == AVCOL_TRC_ARIB_STD_B67;
            t.coverArt = s->disposition & AV_DISPOSITION_ATTACHED_PIC;
            break;
        }
        case AVMEDIA_TYPE_AUDIO: {
            t.type = XvTrackType::Audio;
            t.sampleRate = p->sample_rate;
            t.channels = p->ch_layout.nb_channels;
            char layout[64] = {};
            av_channel_layout_describe(&p->ch_layout, layout, sizeof layout);
            t.channelLayout = layout;
            break;
        }
        case AVMEDIA_TYPE_SUBTITLE:
            t.type = XvTrackType::Subtitle;
            break;
        default:
            break;
        }
        m_info.tracks.push_back(std::move(t));
        if (p->codec_type == AVMEDIA_TYPE_VIDEO)
            m_info.tracks.back().frameRate = av_q2d(picture(i).frameRate);
    }
    for (unsigned i = 0; i < f->nb_chapters; ++i) {
        const AVChapter *c = f->chapters[i];
        const double begin = f->start_time != AV_NOPTS_VALUE && c->start > 0 ? double(f->start_time) / AV_TIME_BASE : 0;
        m_info.chapters.push_back({std::max(0.0, double(c->start) * av_q2d(c->time_base) - begin),
                                   std::max(0.0, double(c->end) * av_q2d(c->time_base) - begin), tag(c->metadata, "title")});
    }
    const AVDictionaryEntry *e = nullptr;
    while ((e = av_dict_get(f->metadata, "", e, AV_DICT_IGNORE_SUFFIX)))
        m_info.metadata[e->key] = e->value;
    if (m_bridge)
        m_info.metadata.erase("ENCODER");
}

bool Source::convertText(const uint8_t *text, int size, std::string &converted)
{
    // Short lines in another encoding can look like UTF-8, so what was chosen counts
    if (m_textEncoding.empty() && isUtf8(text, size))
        return false;
    if (std::all_of(text, text + size, [](uint8_t c) { return c < 0x80; }))
        return false;
    m_oldText = m_textEncoding.empty();
    converted = toUtf8(m_oldText ? "windows-1252" : m_textEncoding, text, size);
    return true;
}

bool Source::read(AVPacket *packet)
{
    if (m_info.live)
        return readLive(packet);
    for (;;) {
        if (*m_interrupt.abort)
            throw Cancelled();
        if (m_interrupt()) // stopped
            return false;
        int error = 0;
        if (!m_ahead.empty()) {
            av_packet_move_ref(packet, m_ahead.front().get());
            m_ahead.pop_front();
        } else {
            error = av_read_frame(m_format.get(), packet);
        }
        if (error == AVERROR(EAGAIN))
            continue;
        if (error < 0 && m_interrupt() && !*m_interrupt.abort)
            return false;
        if (error < 0 && m_midi && !m_midi->error().empty())
            throw Error(m_midi->error());
        if (error == AVERROR_EXIT)
            throw Cancelled();
        if (error >= 0 && packet->size < m_pictureBytes) {
            av_packet_unref(packet);
            m_broken = "the last picture is not complete";
            return false;
        }
        if (error < 0) {
            if (error != AVERROR_EOF)
                m_broken = errorString(error);
            return false;
        }
        // The tracks were chosen when the file was opened; one that appears later is left out
        const auto track = std::find(m_streams.begin(), m_streams.end(), packet->stream_index);
        if (track != m_streams.end() && track - m_streams.begin() < std::ptrdiff_t(m_info.tracks.size())) {
            packet->stream_index = int(track - m_streams.begin());
            break;
        }
        av_packet_unref(packet);
    }

    const AVStream *s = stream(packet->stream_index);
    if (std::string text; isPlainText(s->codecpar) && convertText(packet->data, packet->size, text)) {
        const PacketPtr converted = makePacket();
        check(av_new_packet(converted.get(), int(text.size())), "Subtitles");
        std::memcpy(converted->data, text.data(), text.size());
        check(av_packet_copy_props(converted.get(), packet), "Subtitles");
        converted->stream_index = packet->stream_index;
        av_packet_unref(packet);
        av_packet_move_ref(packet, converted.get());
    }
    const bool timed = s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO || s->codecpar->codec_type == AVMEDIA_TYPE_AUDIO;
    int64_t time = packet->dts != AV_NOPTS_VALUE ? packet->dts : packet->pts;
    if (time != AV_NOPTS_VALUE && timed) {
        time = av_rescale_q(time, s->time_base, AV_TIME_BASE_Q);
        // Recordings and DVDs start their clock again in the middle
        if ((m_format->iformat->flags & AVFMT_TS_DISCONT) && m_lastTime != AV_NOPTS_VALUE) {
            const int64_t step = time + m_offset - m_lastTime;
            if (step > 10 * int64_t(AV_TIME_BASE) || step < -10 * int64_t(AV_TIME_BASE)) {
                log(LogLevel::Info, "The time jumps by " + number(double(step) / AV_TIME_BASE) + " s");
                m_offset -= step;
            }
        }
        m_lastTime = time + m_offset;
    }
    const int64_t offset = av_rescale_q(m_offset, AV_TIME_BASE_Q, s->time_base);
    if (packet->pts != AV_NOPTS_VALUE)
        packet->pts += offset;
    if (packet->dts != AV_NOPTS_VALUE)
        packet->dts += offset;
    return true;
}

void Source::seek(double seconds)
{
    if (m_info.live)
        return;
    if (m_midi) {
        openMidi(seconds);
        return;
    }
    if (m_bridge) {
        openVlc(seconds);
        return;
    }
    if (m_info.raw) { // FFmpeg would read everything up to there
        const auto picture = int64_t(std::max(0.0, seconds) * exactRate(m_info.raw->frameRate).num / exactRate(m_info.raw->frameRate).den + 0.001);
        const int64_t count = avio_size(m_format->pb) / m_pictureBytes;
        av_seek_frame(m_format.get(), -1, std::clamp<int64_t>(picture, 0, std::max<int64_t>(count - 1, 0)) * m_pictureBytes, AVSEEK_FLAG_BYTE);
        return;
    }
    const int64_t target = std::llround(seconds * AV_TIME_BASE) - m_offset;
    if (avformat_seek_file(m_format.get(), -1, INT64_MIN, target, target, 0) < 0)
        av_seek_frame(m_format.get(), -1, target, AVSEEK_FLAG_BACKWARD);
    m_lastTime = AV_NOPTS_VALUE;
}

CodecContextPtr Source::openDecoder(int track) const
{
    AVStream *s = stream(track);
    const AVCodec *codec = avcodec_find_decoder(s->codecpar->codec_id);
    if (!codec)
        throw Error(std::string("There is no decoder for ") + avcodec_get_name(s->codecpar->codec_id));
    CodecContextPtr c(avcodec_alloc_context3(codec));
    check(avcodec_parameters_to_context(c.get(), s->codecpar), "Decoder");
    c->pkt_timebase = s->time_base;
    c->framerate = av_guess_frame_rate(m_format.get(), s, nullptr);
    c->thread_count = 0; // as many as there are processors
    check(avcodec_open2(c.get(), codec, nullptr), std::string("Cannot decode ") + codec->long_name);
    return c;
}

Source::Orientation Source::orientation(int track) const
{
    const AVCodecParameters *p = stream(track)->codecpar;
    const AVPacketSideData *side =
        av_packet_side_data_get(p->coded_side_data, p->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (!side || side->size < 9 * sizeof(int32_t))
        return {};
    int32_t matrix[9];
    std::copy_n(reinterpret_cast<const int32_t *>(side->data), 9, matrix);
    Orientation o;
    // A mirrored matrix has a negative determinant
    o.flip = double(matrix[0]) * matrix[4] - double(matrix[1]) * matrix[3] < 0;
    if (o.flip)
        av_display_matrix_flip(matrix, 1, 0);
    const double angle = -av_display_rotation_get(matrix); // clockwise
    if (std::isfinite(angle))
        o.turn = (int(std::lround(angle / 90)) * 90 % 360 + 360) % 360;
    return o;
}

Source::Picture Source::picture(int track) const
{
    AVStream *s = stream(track);
    Picture p;
    p.orientation = orientation(track);
    p.timeBase = s->time_base;
    const auto valid = [](AVRational r) { return r.num > 0 && r.den > 0; };
    if (const AVRational aspect = av_guess_sample_aspect_ratio(m_format.get(), s, nullptr); valid(aspect))
        p.pixelAspect = aspect;
    if (const AVRational rate = av_guess_frame_rate(m_format.get(), s, nullptr); valid(rate))
        p.frameRate = rate;
    // Some files claim the resolution of their clock as frame rate
    if (av_q2d(p.frameRate) > 121 && !m_info.raw)
        p.frameRate = valid(s->avg_frame_rate) ? av_d2q(std::round(av_q2d(s->avg_frame_rate) * 100) / 100, 1000) : AVRational{30, 1};
    p.untimed = m_format->iformat->flags & AVFMT_NOTIMESTAMPS;
    p.interlaced = m_info.tracks[size_t(track)].interlaced;
    return p;
}

} // namespace xv

// ---- Public functions --------------------------------------------------------------

const XvTrack *XvMediaInfo::best(XvTrackType type) const
{
    const XvTrack *found = nullptr;
    for (const XvTrack &t : tracks) {
        if (t.type != type || t.coverArt || !t.decodable)
            continue;
        const auto rank = [](const XvTrack &x) { return int64_t(x.width) * x.height * 2 + (x.isDefault ? 1 : 0); };
        if (!found || rank(t) > rank(*found))
            found = &t;
    }
    return found;
}

bool XvProbe(const std::string &url, XvMediaInfo &info, std::string &error, XvBackend backend, const std::atomic<bool> *abort)
{
    try {
        const std::atomic<bool> never{false};
        info = xv::Source(url, backend, abort ? *abort : never).info();
        return true;
    } catch (const std::exception &e) {
        error = e.what();
    } catch (const xv::Cancelled &) {
        error = "Cancelled";
    }
    return false;
}

std::vector<XvEntry> XvListEntries(const std::string &url)
{
    xv::initFFmpeg();
    if (XvIsRawVideo(url))
        return {};
    try {
        std::vector<XvEntry> entries;
        if (xv::isDisc(url)) {
            // FFmpeg reads a DVD to its very end, libVLC leaves out the last half second of a title
            const std::string disc = xv::discUrl(url);
            xv::DvdTitle dvd;
            const AVInputFormat *format = av_find_input_format("dvdvideo");
            if (format && disc.find('#') == std::string::npos && xv::parseDvd(disc, dvd)) {
                for (int title = 1; title <= 99; ++title) {
                    xv::Dictionary options;
                    options.set("title", std::to_string(title));
                    AVFormatContext *c = nullptr;
                    if (avformat_open_input(&c, dvd.path.c_str(), format, &options.d) < 0)
                        break;
                    const double duration = c->duration > 0 ? double(c->duration) / AV_TIME_BASE : 0;
                    avformat_close_input(&c);
                    if (duration >= 1) {
                        const std::string number = std::to_string(title);
                        entries.push_back({disc + "#" + number + "-" + number, "Title " + number, duration});
                    }
                }
            }
            return entries.empty() ? xv::VlcBridge::entries(url) : entries;
        }
        XvMediaInfo info;
        std::string error;
        // FFmpeg opens some playlists itself (m3u8, ffconcat): those are one continuous film
        if (XvProbe(url, info, error, XvBackend::FFmpeg))
            return {};
        return xv::VlcBridge::entries(url);
    } catch (const std::exception &e) {
        xv::log(xv::LogLevel::Warning, e.what());
        return {};
    }
}

std::string XvSubtitleSample(const std::string &url, const std::string &textEncoding, int lines)
{
    try {
        const std::atomic<bool> never{false};
        xv::Source::Options options;
        options.textEncoding = textEncoding;
        xv::Source source(url, XvBackend::FFmpeg, never, options);
        for (const XvTrack &t : source.info().tracks)
            if (!t.plainText || !t.decodable)
                return {};
        if (source.info().tracks.empty())
            return {};
        const xv::CodecContextPtr decoder = source.openDecoder(0);
        const xv::PacketPtr packet = xv::makePacket();
        std::vector<std::string> foreign, english;
        for (int i = 0; i < 2000 && int(foreign.size()) < lines && source.read(packet.get()); ++i) {
            AVSubtitle subtitle{};
            int found = 0;
            if (packet->stream_index == 0 && avcodec_decode_subtitle2(decoder.get(), &subtitle, &found, packet.get()) >= 0 && found) {
                for (unsigned r = 0; r < subtitle.num_rects; ++r) {
                    // "0,0,Default,,0,0,0,,{\i1}Text\Nsecond line"
                    std::string text = subtitle.rects[r]->ass ? subtitle.rects[r]->ass : "";
                    for (int comma = 0; comma < 8; ++comma)
                        text.erase(0, text.find(',') == std::string::npos ? 0 : text.find(',') + 1);
                    std::string line;
                    bool command = false;
                    for (size_t c = 0; c < text.size(); ++c) {
                        if (text[c] == '{' || text[c] == '}')
                            command = text[c] == '{';
                        else if (!command && text[c] == '\\' && c + 1 < text.size() && std::strchr("Nnh", text[c + 1]))
                            line += ' ', ++c;
                        else if (!command)
                            line += text[c];
                    }
                    if (line.find_first_not_of(' ') == std::string::npos)
                        continue;
                    const bool other = std::any_of(line.begin(), line.end(), [](char c) { return uint8_t(c) >= 0x80; });
                    (other ? foreign : english).push_back(line);
                }
                avsubtitle_free(&subtitle);
            }
            av_packet_unref(packet.get());
        }
        std::vector<std::string> &chosen = foreign.empty() ? english : foreign;
        std::string out;
        for (size_t i = 0; i < chosen.size() && int(i) < lines; ++i)
            out += (i ? "\n" : "") + chosen[i];
        return out;
    } catch (const std::exception &) {
    } catch (const xv::Cancelled &) {
    }
    return {};
}
