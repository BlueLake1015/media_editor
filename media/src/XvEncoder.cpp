#include "XvEncoder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

namespace xv {

namespace {

const AVCodec *findEncoder(const std::string &id, const char *kind)
{
    if (const AVCodec *codec = avcodec_find_encoder_by_name(id.c_str()))
        return codec;
    throw Error("This FFmpeg has no " + std::string(kind) + " encoder " + id);
}

bool contains(const std::vector<AVPixelFormat> &list, AVPixelFormat f)
{
    return std::find(list.begin(), list.end(), f) != list.end();
}

bool isVaapi(const std::string &id)
{
    return id.size() > 6 && id.compare(id.size() - 6, 6, "_vaapi") == 0;
}

// Formats in the memory of the computer. For VA-API these are what is uploaded.
std::vector<AVPixelFormat> inputFormats(const std::string &id, const AVCodec *codec)
{
    if (isVaapi(id))
        return {AV_PIX_FMT_NV12, AV_PIX_FMT_P010};
    std::vector<AVPixelFormat> list = pixelFormats(codec);
    std::erase_if(list, [](AVPixelFormat f) { return av_pix_fmt_desc_get(f)->flags & AV_PIX_FMT_FLAG_HWACCEL; });
    return list;
}

// Some profiles only exist for certain pixel formats
AVPixelFormat formatOfProfile(const std::string &id, const std::string &profile)
{
    if (id == "prores_ks")
        return profile == "4" || profile == "5" ? AV_PIX_FMT_YUV444P10 : AV_PIX_FMT_YUV422P10;
    if (id == "dnxhd")
        return profile == "dnxhr_444" ? AV_PIX_FMT_YUV444P10 : profile == "dnxhr_hqx" ? AV_PIX_FMT_YUV422P10 : AV_PIX_FMT_YUV422P;
    static const struct {
        const char *profile;
        AVPixelFormat format;
    } known[] = {{"high10", AV_PIX_FMT_YUV420P10},     {"high422", AV_PIX_FMT_YUV422P10},     {"high444", AV_PIX_FMT_YUV444P},
                 {"main10", AV_PIX_FMT_YUV420P10},     {"main422-10", AV_PIX_FMT_YUV422P10}, {"main444-10", AV_PIX_FMT_YUV444P10},
                 {"baseline", AV_PIX_FMT_YUV420P},     {"main", AV_PIX_FMT_YUV420P},          {"high", AV_PIX_FMT_YUV420P}};
    for (const auto &k : known)
        if (profile == k.profile)
            return k.format;
    return AV_PIX_FMT_NONE;
}

int nearest(int value, std::initializer_list<int> list)
{
    return *std::min_element(list.begin(), list.end(), [=](int a, int b) { return std::abs(a - value) < std::abs(b - value); });
}

void appendParams(AVDictionary **options, const char *name, const std::string &text)
{
    if (av_dict_get(*options, name, nullptr, 0))
        av_dict_set(options, name, ":", AV_DICT_APPEND);
    av_dict_set(options, name, text.c_str(), AV_DICT_APPEND);
}

void parseOptions(Dictionary &options, const std::string &text)
{
    if (!text.empty() && !options.parse(text))
        throw Error("The additional options are not in the form name=value:name=value: " + text);
}

void open(AVCodecContext *c, const AVCodec *codec, Dictionary &options)
{
    forgetReason();
    const int error = avcodec_open2(c, codec, &options.d);
    if (error < 0)
        failWithReason(std::string("The encoder ") + codec->name + " does not accept these settings", error);
    if (const std::string unknown = options.firstKey(); !unknown.empty())
        throw Error(std::string("The encoder ") + codec->name + " has no option \"" + unknown + "\"");
}

} // namespace

PassLog::~PassLog()
{
    if (file.empty())
        return;
    std::error_code ec;
    for (const char *end : {"", ".mbtree", ".temp", ".mbtree.temp", ".cutree", ".cutree.temp"})
        std::filesystem::remove(toPath(file + end), ec);
}

AVPixelFormat choosePixelFormat(const XvVideoSettings &settings, AVPixelFormat source)
{
    const AVCodec *codec = findEncoder(settings.encoder, "video");
    std::vector<AVPixelFormat> list = inputFormats(settings.encoder, codec);
    if (!settings.pixelFormat.empty()) {
        const AVPixelFormat f = av_get_pix_fmt(settings.pixelFormat.c_str());
        if (f == AV_PIX_FMT_NONE || (!list.empty() && !contains(list, f)))
            throw Error("The encoder " + settings.encoder + " does not support the pixel format " + settings.pixelFormat);
        return f;
    }
    // Raw data of cameras and floating point only if there is nothing else
    const auto special = [](AVPixelFormat f) { return av_pix_fmt_desc_get(f)->flags & (AV_PIX_FMT_FLAG_BAYER | AV_PIX_FMT_FLAG_FLOAT); };
    if (!std::all_of(list.begin(), list.end(), special))
        std::erase_if(list, special);
    const bool deep = bitDepth(source) > 8;
    std::vector<AVPixelFormat> wanted;
    const AVPixelFormat profile = formatOfProfile(settings.encoder, settings.profile);
    if (profile != AV_PIX_FMT_NONE)
        wanted.push_back(profile);
    if (profile == AV_PIX_FMT_YUV420P10)
        wanted.push_back(AV_PIX_FMT_P010);
    const VideoRecipe *recipe = videoRecipe(settings.encoder.c_str());
    const AutoFormat automatic = recipe ? recipe->autoFormat : KeepDepth;
    if (automatic == KeepDepth && deep)
        wanted.insert(wanted.end(), {AV_PIX_FMT_YUV420P10, AV_PIX_FMT_P010});
    if (automatic != LikeSource)
        wanted.insert(wanted.end(), {AV_PIX_FMT_YUV420P, AV_PIX_FMT_NV12, AV_PIX_FMT_YUVJ420P});
    for (const AVPixelFormat f : wanted)
        if (list.empty() || contains(list, f))
            return f;
    if (list.empty())
        return source;
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(source);
    std::vector<AVPixelFormat> ended = list;
    ended.push_back(AV_PIX_FMT_NONE);
    return avcodec_find_best_pix_fmt_of_list(ended.data(), source, d && (d->flags & AV_PIX_FMT_FLAG_ALPHA), nullptr);
}

AVRational exactRate(double rate)
{
    for (const int fps : {24, 30, 48, 60, 120}) // 23.976 means 24000/1001
        if (std::abs(rate - fps * 1000.0 / 1001) < 0.006)
            return {fps * 1000, 1001};
    return av_d2q(rate, 1001000);
}

AVRational chooseFrameRate(const XvVideoSettings &settings, AVRational source, const std::string &container)
{
    AVRational rate = source;
    if (settings.frameRate > 0) {
        rate = exactRate(settings.frameRate);
    } else if (rate.num <= 0 || rate.den <= 0) {
        rate = {25, 1};
    }
    // Animated GIFs count hundredths of a second; more than 50 pictures are slowed down by browsers
    if (container == "gif" && av_q2d(rate) > 50)
        rate = {50, 1};
    std::vector<AVRational> list = frameRates(findEncoder(settings.encoder, "video"));
    if (settings.encoder == "dvvideo" || (container == "mxf" && settings.encoder != "libx264"))
        list = {{25, 1}, {30000, 1001}, {24000, 1001}, {50, 1}, {60000, 1001}, {24, 1}, {30, 1}, {60, 1}};
    if (!list.empty()) {
        AVRational best = list.front();
        for (const AVRational r : list)
            if (std::abs(av_q2d(r) - av_q2d(rate)) < std::abs(av_q2d(best) - av_q2d(rate)))
                best = r;
        rate = best;
    }
    // Encoders such as MPEG-4 store the time base in 16 bits
    if (rate.num > 65535 || rate.den > 65535)
        av_reduce(&rate.num, &rate.den, rate.num, rate.den, 65535);
    return rate;
}

VideoEncoder::VideoEncoder(const XvVideoSettings &s, const VideoFormat &format, bool globalHeader, const AVFrame *first, int pass, PassLog *log)
{
    const AVCodec *codec = findEncoder(s.encoder, "video");
    const VideoRecipe *recipe = videoRecipe(s.encoder.c_str());
    m_context.reset(avcodec_alloc_context3(codec));
    AVCodecContext *c = m_context.get();
    if (!c)
        throw std::bad_alloc();
    c->width = format.width;
    c->height = format.height;
    c->sample_aspect_ratio = format.pixelAspect;
    c->framerate = format.frameRate;
    c->time_base = av_inv_q(format.frameRate);
    c->pix_fmt = format.format;
    c->color_primaries = format.colour.primaries;
    c->color_trc = format.colour.transfer;
    c->colorspace = format.colour.matrix;
    c->color_range = format.colour.range;
    c->thread_count = 0;
    c->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    if (globalHeader)
        c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    Dictionary options;
    if (recipe)
        parseOptions(options, recipe->fixed);

    // How many bits
    const bool hasQuality = recipe && recipe->qualityOption;
    const bool hasBitrate = recipe ? recipe->bitrate > 0 : true;
    if (hasQuality && (s.rateControl == XvRateControl::Quality || !hasBitrate)) {
        parseOptions(options, recipe->qualityOnly);
        const double quality = s.quality < recipe->qualityMin ? recipe->qualityDefault : std::min(s.quality, recipe->qualityMax);
        const std::string option = recipe->qualityOption;
        if (option == "@q") {
            c->flags |= AV_CODEC_FLAG_QSCALE;
            c->global_quality = int(std::lround(quality * FF_QP2LAMBDA));
        } else {
            options.set(option.c_str(), number(quality));
            if (option == "qp_i") { // AMF
                options.set("qp_p", number(quality));
                if (s.encoder == "h264_amf")
                    options.set("qp_b", number(quality));
            }
        }
    } else if (hasBitrate && recipe) {
        parseOptions(options, recipe->bitrateOnly);
        const double load = format.width * double(format.height) * av_q2d(format.frameRate) / (1920.0 * 1080 * 30);
        c->bit_rate = s.bitrate > 0 ? s.bitrate * 1000LL : std::max(int64_t(100000), int64_t(recipe->bitrate * 1000 * std::pow(load, 0.75)));
    } else if (s.bitrate > 0) {
        c->bit_rate = s.bitrate * 1000LL;
    }
    if (s.maxBitrate > 0) {
        c->rc_max_rate = s.maxBitrate * 1000LL;
        c->rc_buffer_size = s.bufferSize > 0 ? s.bufferSize * 1000 : s.maxBitrate * 2000;
    }

    // How hard to try, and for what
    if (recipe && recipe->speedOption) {
        const std::string speed = s.speed.empty() ? recipe->speedDefault : s.speed;
        options.set(recipe->speedOption, speed);
    }
    if (!s.tune.empty())
        options.set("tune", s.tune);
    if (!s.profile.empty())
        options.set("profile", s.profile);
    else if (s.encoder == "dnxhd")
        options.set("profile", "dnxhr_hq");
    else if (s.encoder == "prores_ks")
        options.set("profile", "3");
    if (!s.level.empty()) {
        if (s.encoder == "libx265")
            appendParams(&options.d, "x265-params", "level-idc=" + s.level);
        else if (s.encoder.find("_qsv") != std::string::npos)
            c->level = int(std::lround(std::atof(s.level.c_str()) * 10));
        else
            options.set("level", s.level);
    }
    if (s.gop > 0)
        c->gop_size = s.gop;
    if (s.bFrames >= 0)
        c->max_b_frames = s.bFrames;
    if (s.refFrames >= 0)
        c->refs = s.refFrames;
    if (s.encoder == "libx265")
        appendParams(&options.d, "x265-params", "log-level=error");
    if (s.encoder == "libkvazaar" && s.rateControl == XvRateControl::Quality)
        c->bit_rate = 0;

    // Two passes. FFmpeg passes the data of the first one through stats_out, except for these.
    if (pass > 0 && log) {
        const std::string name = s.encoder;
        if (name == "libx264" || name == "libx265") {
            if (log->file.empty()) {
                const auto dir = std::filesystem::temp_directory_path();
                const std::u8string file = (dir / ("xvmedia-" + std::to_string(std::random_device{}()) + ".log")).generic_u8string();
                log->file.assign(file.begin(), file.end());
            }
            if (name == "libx264") {
                c->flags |= pass == 1 ? AV_CODEC_FLAG_PASS1 : AV_CODEC_FLAG_PASS2;
                options.set("stats", log->file);
            } else {
                std::string escaped; // ":" separates the parameters of x265
                for (const char ch : log->file)
                    escaped += ch == ':' ? std::string("\\:") : std::string(1, ch);
                appendParams(&options.d, "x265-params", "pass=" + std::to_string(pass) + ":stats=" + escaped);
            }
        } else if (pass == 1) {
            c->flags |= AV_CODEC_FLAG_PASS1;
            m_log = log;
        } else {
            c->flags |= AV_CODEC_FLAG_PASS2;
            c->stats_in = av_strdup(log->data.c_str());
        }
    }

#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 3, 100)
    // Brightness of the display that HDR was made for
    if (first && (format.colour.transfer == AVCOL_TRC_SMPTE2084 || format.colour.transfer == AVCOL_TRC_ARIB_STD_B67)) {
        for (const AVFrameSideDataType type : {AV_FRAME_DATA_MASTERING_DISPLAY_METADATA, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL})
            if (const AVFrameSideData *side = av_frame_get_side_data(first, type))
                av_frame_side_data_clone(&c->decoded_side_data, &c->nb_decoded_side_data, side, 0);
    }
#else
    (void)first;
#endif

    if (isVaapi(s.encoder)) {
        AVBufferRef *device = nullptr;
        check(av_hwdevice_ctx_create(&device, AV_HWDEVICE_TYPE_VAAPI, nullptr, nullptr, 0), "VA-API");
        m_device.reset(device);
        AVBufferRef *frames = av_hwframe_ctx_alloc(device);
        if (!frames)
            throw std::bad_alloc();
        auto *f = reinterpret_cast<AVHWFramesContext *>(frames->data);
        f->format = AV_PIX_FMT_VAAPI;
        f->sw_format = format.format;
        f->width = format.width;
        f->height = format.height;
        f->initial_pool_size = 20;
        c->hw_frames_ctx = frames; // freed with the context
        check(av_hwframe_ctx_init(frames), "VA-API");
        c->pix_fmt = AV_PIX_FMT_VAAPI;
    }

    parseOptions(options, s.options); // last, to win over everything else
    open(c, codec, options);
}

VideoEncoder::~VideoEncoder()
{
    av_freep(&m_context->stats_in); // FFmpeg leaves this one to us
}

void VideoEncoder::send(AVFrame *frame)
{
    FramePtr uploaded;
    if (frame && m_device) {
        uploaded = makeFrame();
        check(av_hwframe_get_buffer(m_context->hw_frames_ctx, uploaded.get(), 0), "Memory of the graphics card");
        check(av_hwframe_transfer_data(uploaded.get(), frame, 0), "Transfer to the graphics card");
        check(av_frame_copy_props(uploaded.get(), frame), "Transfer to the graphics card");
        frame = uploaded.get();
    }
    check(avcodec_send_frame(m_context.get(), frame), "Encoding of the video failed");
}

bool VideoEncoder::receive(AVPacket *packet)
{
    const int error = avcodec_receive_packet(m_context.get(), packet);
    if (m_log && m_context->stats_out && (error >= 0 || error == AVERROR_EOF))
        m_log->data += m_context->stats_out;
    if (error == AVERROR(EAGAIN) || error == AVERROR_EOF) {
        if (m_log && m_context->stats_out)
            m_context->stats_out[0] = 0;
        return false;
    }
    check(error, "Encoding of the video failed");
    return true;
}

AudioFormat chooseAudioFormat(const XvAudioSettings &settings, const AudioFormat &source, const std::string &container)
{
    const AVCodec *codec = findEncoder(settings.encoder, "audio");
    const std::string &id = settings.encoder;
    AudioFormat out = source;

    // Limits that FFmpeg does not tell
    int most = maxChannels(codec);
    std::vector<int> rates = sampleRates(codec);
    if (id == "wmav1" || id == "wmav2" || id.rfind("adpcm", 0) == 0)
        most = 2;
    else if (id == "libopencore_amrnb" || id == "g723_1" || id == "g726" || id == "g726le")
        most = 1, rates = {8000};
    else if (id == "roq_dpcm")
        most = 2, rates = {22050};
    else if (most == 0)
        most = 8;
    if (id == "libmp3lame" && container == "flv")
        rates = {44100, 22050, 11025};
    if (id == "libopus" || container == "mxf" || container == "dv" || container == "vob" || container == "m2ts")
        rates = {48000}; // discs and studios know nothing else
    if ((id == "wmav1" || id == "wmav2") && rates.empty())
        rates = {48000, 44100, 32000, 22050, 16000, 11025, 8000};

    out.channels = std::clamp(settings.channels > 0 ? settings.channels : source.channels, 1, most);
    const int rate = settings.sampleRate > 0 ? settings.sampleRate : source.sampleRate;
    out.sampleRate = rate;
    if (!rates.empty() && std::find(rates.begin(), rates.end(), rate) == rates.end()) {
        // The next higher one keeps all frequencies
        std::sort(rates.begin(), rates.end());
        const auto higher = std::upper_bound(rates.begin(), rates.end(), rate);
        out.sampleRate = higher != rates.end() ? *higher : rates.back();
    }

    const std::vector<AVSampleFormat> formats = sampleFormats(codec);
    if (!settings.sampleFormat.empty()) {
        const AVSampleFormat wanted = av_get_sample_fmt(settings.sampleFormat.c_str());
        for (const AVSampleFormat f : formats)
            if (av_get_packed_sample_fmt(f) == av_get_packed_sample_fmt(wanted))
                out.format = f;
        if (wanted == AV_SAMPLE_FMT_NONE || out.format == AV_SAMPLE_FMT_NONE)
            throw Error("The encoder " + id + " does not support the sample format " + settings.sampleFormat);
    } else if (!formats.empty()) {
        // The smallest one that holds all bits of the source
        const auto rank = [&](AVSampleFormat f) {
            const int bits = av_get_bytes_per_sample(f) * 8;
            return bits >= source.bits ? bits : 1000 - bits;
        };
        out.format = *std::min_element(formats.begin(), formats.end(), [&](auto a, auto b) { return rank(a) < rank(b); });
    }
    out.bits = std::min(24, av_get_bytes_per_sample(out.format) * 8);
    if (settings.sampleFormat == "s32" || id == "pcm_s32le" || id == "pcm_f32le")
        out.bits = id == "flac" || id == "alac" ? 24 : 32;
    return out;
}

CodecContextPtr openAudioEncoder(const XvAudioSettings &s, const AudioFormat &format, bool globalHeader)
{
    const AVCodec *codec = findEncoder(s.encoder, "audio");
    const AudioRecipe *recipe = audioRecipe(s.encoder.c_str());
    CodecContextPtr context(avcodec_alloc_context3(codec));
    AVCodecContext *c = context.get();
    if (!c)
        throw std::bad_alloc();
    c->sample_rate = format.sampleRate;
    c->sample_fmt = format.format;
    c->time_base = {1, format.sampleRate};
    c->bits_per_raw_sample = format.bits;
    c->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
    av_channel_layout_default(&c->ch_layout, format.channels);
    if (globalHeader)
        c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    Dictionary options;
    if (recipe)
        parseOptions(options, recipe->fixed);
    if (s.rateControl == XvRateControl::Quality && recipe && recipe->qualityOption) {
        const double quality = s.quality < recipe->qualityMin ? recipe->qualityDefault : std::min(s.quality, recipe->qualityMax);
        if (std::strcmp(recipe->qualityOption, "@q") == 0) {
            c->flags |= AV_CODEC_FLAG_QSCALE;
            c->global_quality = int(std::lround(quality * FF_QP2LAMBDA));
        } else {
            options.set(recipe->qualityOption, number(quality));
        }
    } else if (!recipe || recipe->bitratePerChannel > 0) {
        const int each = recipe ? recipe->bitratePerChannel : 96;
        int kbps = s.bitrate > 0 ? s.bitrate : format.channels <= 2 ? each * format.channels : each * 2 + each * (format.channels - 2) / 2;
        // Formats that only know certain rates
        if (s.encoder == "ac3" || s.encoder == "eac3")
            kbps = nearest(kbps, {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640});
        else if (s.encoder == "libmp3lame")
            kbps = format.sampleRate >= 32000 ? nearest(kbps, {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320})
                                              : nearest(kbps, {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160});
        else if (s.encoder == "mp2" || s.encoder == "libtwolame")
            kbps = format.sampleRate < 32000    ? nearest(kbps, {32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160})
                : format.channels == 1 ? nearest(kbps, {32, 48, 56, 64, 80, 96, 112, 128, 160, 192})
                                       : nearest(kbps, {64, 96, 112, 128, 160, 192, 224, 256, 320, 384});
        c->bit_rate = kbps * 1000LL;
        for (const auto &[id, rate] : {std::pair("libopencore_amrnb", 12200), std::pair("g723_1", 6300), std::pair("g726", 32000), std::pair("g726le", 32000)})
            if (s.encoder == id)
                c->bit_rate = rate;
    }
    // The default method of FFmpeg 9.1 never comes back from one channel with about 192 kbit/s that begins
    // after silence, and the older one sometimes neither
    if (s.encoder == "aac" && format.channels == 1)
        options.set("aac_coder", "fast");
    parseOptions(options, s.options);
    open(c, codec, options);
    return context;
}

} // namespace xv
