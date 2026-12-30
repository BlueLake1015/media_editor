#include "XvMuxer.h"

#include "XvCatalogTables.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace xv {

bool canStore(const XvContainerInfo &container, AVCodecID codec)
{
    const AVOutputFormat *format = av_guess_format(container.muxer.c_str(), nullptr, nullptr);
    if (!format)
        return false;
    const int known = avformat_query_codec(format, codec, FF_COMPLIANCE_EXPERIMENTAL);
    if (known >= 0)
        return known > 0;
    // Muxers without a list
    if (container.muxer == "mpegts") {
        for (const AVCodecID id : {AV_CODEC_ID_H264, AV_CODEC_ID_HEVC, AV_CODEC_ID_MPEG1VIDEO, AV_CODEC_ID_MPEG2VIDEO, AV_CODEC_ID_MPEG4,
                                   AV_CODEC_ID_AAC, AV_CODEC_ID_AAC_LATM, AV_CODEC_ID_MP2, AV_CODEC_ID_MP3, AV_CODEC_ID_AC3, AV_CODEC_ID_EAC3,
                                   AV_CODEC_ID_DTS, AV_CODEC_ID_TRUEHD, AV_CODEC_ID_OPUS, AV_CODEC_ID_DVB_SUBTITLE, AV_CODEC_ID_DVB_TELETEXT})
            if (id == codec)
                return true;
        if (codec == AV_CODEC_ID_HDMV_PGS_SUBTITLE)
            return container.id == "m2ts";
    }
    if (codec == format->video_codec || codec == format->audio_codec)
        return true;
    for (const auto *list : {&container.videoEncoders, &container.audioEncoders})
        for (const std::string &id : *list)
            if (avcodec_find_encoder_by_name(id.c_str())->id == codec)
                return true;
    return false;
}

Muxer::Muxer(const std::string &path, const XvContainerInfo &container, const std::string &options, const std::atomic<bool> &abort)
    : m_path(path)
{
    const ContainerRecipe *recipe = containerRecipe(container.id.c_str());
    if (container.muxer == "image2" && m_path.find('%') == std::string::npos) {
        const size_t dot = m_path.rfind('.');
        m_path.insert(dot != std::string::npos && m_path.find('/', dot) == std::string::npos ? dot : m_path.size(), "_%05d");
    }
    for (const std::string &text : {std::string(recipe ? recipe->options : ""), options})
        if (!text.empty() && !m_options.parse(text))
            throw Error("The options for the container are not in the form name=value:name=value: " + text);

    AVFormatContext *c = nullptr;
    check(avformat_alloc_output_context2(&c, nullptr, container.muxer.c_str(), m_path.c_str()), "Container");
    m_format.reset(c);
    c->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL; // TrueHD in MP4, ...
    c->interrupt_callback = {[](void *a) { return int(static_cast<const std::atomic<bool> *>(a)->load()); }, const_cast<std::atomic<bool> *>(&abort)};
    if (!(c->oformat->flags & AVFMT_NOFILE)) {
        check(avio_open2(&c->pb, m_path.c_str(), AVIO_FLAG_WRITE, &c->interrupt_callback, nullptr), "Cannot write " + m_path);
        m_open = true;
    }
}

Muxer::~Muxer()
{
    if (m_open)
        avio_closep(&m_format->pb);
    if (!m_finished && (m_open || m_started)) {
        std::error_code ec;
        std::filesystem::remove(toPath(m_path), ec);
    }
}

int Muxer::announce()
{
    m_slots.emplace_back();
    return int(m_slots.size()) - 1;
}

void Muxer::setMetadata(const AVDictionary *metadata)
{
    av_dict_copy(&m_format->metadata, metadata, 0);
    // These describe the old file
    for (const char *key : {"major_brand", "minor_version", "compatible_brands", "encoder", "duration", "DURATION", "ENCODER"})
        av_dict_set(&m_format->metadata, key, nullptr, 0);
}

void Muxer::addChapter(double start, double end, const std::string &title)
{
    m_chapters.push_back({std::llround(start * 1000), std::llround(end * 1000), title});
}

void Muxer::endChapters(double seconds)
{
    const int64_t end = std::llround(seconds * 1000);
    std::erase_if(m_chapters, [&](const Chapter &c) { return c.start >= end; });
    for (Chapter &c : m_chapters)
        c.end = std::min(c.end, end);
}

void Muxer::writeChapters()
{
    for (const Chapter &c : m_chapters) {
        auto *chapter = static_cast<AVChapter *>(av_mallocz(sizeof(AVChapter)));
        auto **list = static_cast<AVChapter **>(av_realloc_array(m_format->chapters, m_format->nb_chapters + 1, sizeof(AVChapter *)));
        if (!chapter || !list)
            throw std::bad_alloc();
        chapter->id = int64_t(m_format->nb_chapters) + 1;
        chapter->time_base = {1, 1000};
        chapter->start = c.start;
        chapter->end = c.end;
        if (!c.title.empty())
            av_dict_set(&chapter->metadata, "title", c.title.c_str(), 0);
        m_format->chapters = list;
        list[m_format->nb_chapters++] = chapter;
    }
    m_chapters.clear();
}

// These can also write them at the end, when it is known how long the file has become
bool Muxer::chaptersAtEnd() const
{
    const std::string name = m_format->oformat->name;
    return name == "mp4" || name == "mov" || name == "ipod" || name == "matroska" || name == "webm";
}

void Muxer::describe(int stream, const Description &description)
{
    std::lock_guard lock(m_mutex);
    Slot &slot = m_slots[size_t(stream)];
    slot.description = description;
    slot.parameters.reset(avcodec_parameters_alloc());
    check(avcodec_parameters_copy(slot.parameters.get(), description.parameters), "Container");
    slot.description.parameters = nullptr;
    begin();
}

void Muxer::drop(int stream)
{
    std::lock_guard lock(m_mutex);
    Slot &slot = m_slots[size_t(stream)];
    if (!slot.parameters) {
        slot.dropped = true;
        begin();
    }
}

void Muxer::begin()
{
    for (const Slot &slot : m_slots)
        if (!slot.dropped && !slot.parameters)
            return;
    AVFormatContext *c = m_format.get();
    for (Slot &slot : m_slots) {
        if (slot.dropped)
            continue;
        AVStream *s = slot.stream = avformat_new_stream(c, nullptr);
        if (!s)
            throw std::bad_alloc();
        AVCodecParameters *p = slot.parameters.get();
        // The tag of the old container is only valid if this one knows it
        const auto *tags = c->oformat->codec_tag;
        unsigned tag = 0;
        if (tags && av_codec_get_id(tags, p->codec_tag) != p->codec_id && av_codec_get_tag2(tags, p->codec_id, &tag))
            p->codec_tag = 0;
        if (p->codec_id == AV_CODEC_ID_HEVC && tags && av_codec_get_id(tags, MKTAG('h', 'v', 'c', '1')) == AV_CODEC_ID_HEVC)
            p->codec_tag = MKTAG('h', 'v', 'c', '1'); // Apple's players accept no other one
        check(avcodec_parameters_copy(s->codecpar, p), "Container");
        s->time_base = slot.description.timeBase;
        s->avg_frame_rate = slot.description.frameRate;
        s->sample_aspect_ratio = p->sample_aspect_ratio;
        s->disposition = slot.description.disposition;
        if (!slot.description.language.empty())
            av_dict_set(&s->metadata, "language", slot.description.language.c_str(), 0);
        if (!slot.description.title.empty())
            av_dict_set(&s->metadata, "title", slot.description.title.c_str(), 0);
    }
    if (c->nb_streams == 0)
        throw Error("Nothing in the source could be read");
    if (!chaptersAtEnd())
        writeChapters();
    forgetReason();
    const int error = avformat_write_header(c, &m_options.d);
    if (error < 0)
        failWithReason(std::string("The container ") + c->oformat->name + " does not accept these tracks", error);
    if (const std::string unknown = m_options.firstKey(); !unknown.empty())
        throw Error(std::string("The container ") + c->oformat->name + " has no option \"" + unknown + "\"");
    m_started = true;
    for (Slot &slot : m_slots) {
        for (auto &[packet, timeBase] : slot.waiting)
            if (slot.stream)
                send(slot, packet.get(), timeBase);
        slot.waiting.clear();
    }
}

void Muxer::send(Slot &slot, AVPacket *packet, AVRational timeBase)
{
    packet->stream_index = slot.stream->index;
    av_packet_rescale_ts(packet, timeBase, slot.stream->time_base);
    packet->pos = -1;
    packet->duration = std::max<int64_t>(packet->duration, 0); // some subtitles have no end
    // Where copied files were joined, the first packet can begin a little before the last one
    if (packet->dts != AV_NOPTS_VALUE) {
        if (slot.last != AV_NOPTS_VALUE && packet->dts <= slot.last) {
            packet->dts = slot.last + 1;
            packet->pts = std::max(packet->pts, packet->dts);
        }
        slot.last = packet->dts;
    }
    m_bytes += packet->size;
    check(av_interleaved_write_frame(m_format.get(), packet), "Cannot write " + m_path);
}

void Muxer::write(int stream, PacketPtr packet, AVRational timeBase)
{
    std::lock_guard lock(m_mutex);
    Slot &slot = m_slots[size_t(stream)];
    if (m_started && slot.stream)
        send(slot, packet.get(), timeBase);
    else if (!m_started)
        slot.waiting.emplace_back(std::move(packet), timeBase);
}

void Muxer::finish()
{
    std::lock_guard lock(m_mutex);
    if (!m_started)
        throw Error("Nothing in the source could be read");
    writeChapters();
    check(av_write_trailer(m_format.get()), "Cannot write " + m_path);
    if (m_open) {
        m_open = false;
        check(avio_closep(&m_format->pb), "Cannot write " + m_path); // a full disk can show here
    }
    m_finished = true;
}

} // namespace xv
