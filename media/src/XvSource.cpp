#include "XvSource.h"

#include "XvVlcBridge.h"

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

bool isUtf8(const uint8_t *text, int size)
{
    int32_t character;
    for (const uint8_t *p = text; p < text + size;)
        if (av_utf8_decode(&character, &p, text + size, 0) < 0)
            return false;
    return true;
}

std::string fromWindows1252(const uint8_t *text, int size)
{
    static constexpr uint16_t special[32] = {0x20AC, 0x81,   0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                             0x2039, 0x0152, 0x8D,   0x017D, 0x8F,   0x90,   0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                             0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D,   0x017E, 0x0178};
    std::string result;
    for (int i = 0; i < size; ++i) {
        const unsigned c = text[i] >= 0x80 && text[i] < 0xA0 ? special[text[i] - 0x80] : text[i];
        if (c < 0x80) {
            result += char(c);
        } else if (c < 0x800) {
            result += char(0xC0 | c >> 6);
            result += char(0x80 | (c & 0x3F));
        } else {
            result += char(0xE0 | c >> 12);
            result += char(0x80 | (c >> 6 & 0x3F));
            result += char(0x80 | (c & 0x3F));
        }
    }
    return result;
}

int interrupted(void *abort)
{
    return static_cast<const std::atomic<bool> *>(abort)->load();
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

InputPtr openInput(const std::string &url, const AVInputFormat *format, Dictionary &options, const std::atomic<bool> *abort, int &error)
{
    AVFormatContext *c = avformat_alloc_context();
    c->flags |= AVFMT_FLAG_GENPTS; // for old AVI files, whose times would be missing when copied
    if (abort)
        c->interrupt_callback = {interrupted, const_cast<std::atomic<bool> *>(abort)};
    error = avformat_open_input(&c, url.c_str(), format, &options.d); // frees c if it fails
    InputPtr input(error < 0 ? nullptr : c);
    if (input && (error = avformat_find_stream_info(input.get(), nullptr)) < 0)
        input.reset();
    return input;
}

} // namespace

Source::Source(const std::string &url, XvBackend backend, const std::atomic<bool> &abort, double startTime)
    : m_url(url), m_abort(abort), m_io(nullptr, [](AVIOContext *io) {
          if (io)
              av_freep(&io->buffer);
          avio_context_free(&io);
      })
{
    initFFmpeg();
    m_info.url = url;
    DvdTitle dvd;
    const bool disc = isDisc(url);
    const bool readableDisc = parseDvd(url, dvd) && av_find_input_format("dvdvideo");
    std::string error;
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
            openVlc(startTime);
        } catch (const Error &e) {
            throw Error(error.empty() ? e.what() : error);
        }
    } else if (startTime > 0) {
        seek(startTime);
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
    m_format = openInput(url, format, options, &m_abort, error);
    if (!m_format)
        fail("This cannot be read", error);
    m_info.backend = XvBackend::FFmpeg;
    m_offset = m_format->start_time != AV_NOPTS_VALUE ? -m_format->start_time : 0;
    orderTracks();
}

void Source::openVlc(double startTime)
{
    // First with the data as it is. If the container cannot hold it, decoded by libVLC.
    for (const bool decode : {false, true}) {
        m_format.reset();
        m_io.reset();
        m_bridge = std::make_unique<VlcBridge>(m_url, startTime, decode, m_abort);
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
        c->interrupt_callback = {interrupted, const_cast<std::atomic<bool> *>(&m_abort)};
        if (avformat_open_input(&c, "", av_find_input_format("matroska"), nullptr) >= 0) {
            m_format.reset(c);
            if (avformat_find_stream_info(c, nullptr) >= 0 && usable())
                break;
        }
        m_format.reset();
        if (m_abort)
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
    m_info.duration = f->duration > 0 ? double(f->duration) / AV_TIME_BASE : 0;
    if (m_bridge)
        m_info.duration = m_bridge->duration();
    m_info.bitRate = m_bridge ? 0 : f->bit_rate;
    std::error_code ec;
    const auto size = std::filesystem::file_size(toPath(m_url), ec);
    m_info.size = ec ? 0 : int64_t(size);

    for (int i = 0; i < int(m_streams.size()); ++i) {
        AVStream *s = stream(i);
        const AVCodecParameters *p = s->codecpar;
        XvTrack t;
        t.index = i;
        t.codec = avcodec_get_name(p->codec_id);
        if (const AVCodecDescriptor *d = avcodec_descriptor_get(p->codec_id); d && d->long_name)
            t.codecName = d->long_name;
        t.language = tag(s->metadata, "language");
        if (t.language == "und")
            t.language.clear();
        t.title = tag(s->metadata, "title");
        t.bitRate = p->bit_rate;
        t.isDefault = s->disposition & AV_DISPOSITION_DEFAULT;
        t.decodable = avcodec_find_decoder(p->codec_id) != nullptr;
        if (isPlainText(p) && p->extradata && !isUtf8(p->extradata, p->extradata_size)) { // styles
            const std::string text = fromWindows1252(p->extradata, p->extradata_size);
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

bool Source::read(AVPacket *packet)
{
    for (;;) {
        if (m_abort)
            throw Cancelled();
        int error = 0;
        if (!m_ahead.empty()) {
            av_packet_move_ref(packet, m_ahead.front().get());
            m_ahead.pop_front();
        } else {
            error = av_read_frame(m_format.get(), packet);
        }
        if (error == AVERROR(EAGAIN))
            continue;
        if (error == AVERROR_EXIT)
            throw Cancelled();
        if (error < 0) {
            if (error != AVERROR_EOF)
                log(LogLevel::Warning, "Reading of " + m_url + " ended early: " + errorString(error));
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
    if (isPlainText(s->codecpar) && !isUtf8(packet->data, packet->size)) {
        const std::string text = fromWindows1252(packet->data, packet->size);
        const PacketPtr converted = makePacket();
        check(av_new_packet(converted.get(), int(text.size())), "Subtitles");
        std::memcpy(converted->data, text.data(), text.size());
        check(av_packet_copy_props(converted.get(), packet), "Subtitles");
        converted->stream_index = packet->stream_index;
        av_packet_unref(packet);
        av_packet_move_ref(packet, converted.get());
        m_oldText = true;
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
    if (m_bridge) {
        openVlc(seconds);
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
    if (av_q2d(p.frameRate) > 121)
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
