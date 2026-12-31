#include "XvCatalogTables.h"
#include "XvFFmpeg.h"
#include "XvMedia/XvCatalog.h"

#include <algorithm>

namespace {

XvVideoSettings quality(const std::string &encoder, double value = -1, const std::string &speed = {})
{
    XvVideoSettings v;
    v.encoder = encoder;
    v.quality = value;
    v.speed = speed;
    return v;
}

XvVideoSettings bitrate(const std::string &encoder, int kbps, int max = 0, int buffer = 0)
{
    XvVideoSettings v;
    v.encoder = encoder;
    v.rateControl = XvRateControl::Bitrate;
    v.bitrate = kbps;
    v.maxBitrate = max;
    v.bufferSize = buffer;
    return v;
}

XvAudioSettings audio(const std::string &encoder, int kbps = 0, int rate = 0, int channels = 0)
{
    XvAudioSettings a;
    a.encoder = encoder;
    a.bitrate = kbps;
    a.sampleRate = rate;
    a.channels = channels;
    return a;
}

XvAudioSettings audioQuality(const std::string &encoder, double value)
{
    XvAudioSettings a;
    a.encoder = encoder;
    a.rateControl = XvRateControl::Quality;
    a.quality = value;
    return a;
}

XvVideoSettings sized(XvVideoSettings v, int width, int height, XvFit fit = XvFit::Fit)
{
    v.size = {width, height, fit, fit != XvFit::Fit}; // "1080p" does not enlarge small videos
    return v;
}

// Formats with a fixed frame: size, rate and shape of the picture
XvVideoSettings standard(XvVideoSettings v, int width, int height, double rate, double aspect, const std::string &pixelFormat)
{
    v.size = {width, height, XvFit::Pad, true};
    v.frameRate = rate;
    v.displayAspect = aspect;
    v.pixelFormat = pixelFormat;
    return v;
}

XvVideoSettings with(XvVideoSettings v, int gop, int bFrames, const std::string &level = {}, const std::string &options = {})
{
    v.gop = gop;
    v.bFrames = bFrames;
    v.level = level;
    v.options = options;
    return v;
}

XvVideoSettings profiled(XvVideoSettings v, const std::string &profile)
{
    v.profile = profile;
    return v;
}

XvVideoSettings rated(XvVideoSettings v, double rate)
{
    v.frameRate = rate;
    return v;
}

XvOutputSettings output(const std::string &container, const XvVideoSettings &video, const XvAudioSettings &audio)
{
    XvOutputSettings o;
    o.container = container;
    o.video = video;
    o.audio = audio;
    return o;
}

const std::vector<XvPreset> &table()
{
    static const std::vector<XvPreset> presets = [] {
        const XvVideoSettings copy = quality(XvCopy), none = quality(XvNone);
        const XvAudioSettings silent = audio(XvNone);
        const double ntsc = 30000.0 / 1001;

        const std::string web = "Web and devices", keep = "Without re-encoding", edit = "Editing and production",
                          disc = "Disc and broadcast", archive = "Lossless archive", old = "Older devices", pictures = "Animations and pictures",
                          sound = "Audio";
        return std::vector<XvPreset>{
            {"mp4-h264", web, "MP4, H.264", "Plays everywhere. Size of the source.", output("mp4", quality("libx264", 21), audio("aac", 192))},
            {"mp4-h264-1080p", web, "MP4, H.264, 1080p", "Full HD at most.", output("mp4", sized(quality("libx264", 21), 1920, 1080), audio("aac", 192))},
            {"mp4-h264-720p", web, "MP4, H.264, 720p", "HD at most.", output("mp4", sized(quality("libx264", 21), 1280, 720), audio("aac", 160))},
            {"mp4-h264-480p", web, "MP4, H.264, 480p", "Small files for slow connections.", output("mp4", sized(quality("libx264", 22), 854, 480), audio("aac", 128, 0, 2))},
            {"mp4-h265", web, "MP4, H.265", "About half the size of H.264. Keeps HDR.", output("mp4", quality("libx265", 24), audio("aac", 192))},
            {"mp4-h265-4k", web, "MP4, H.265, 4K 10 bit", "4K at most, 10 bit colour. Keeps HDR.", output("mp4", profiled(sized(quality("libx265", 22), 3840, 2160), "main10"), audio("aac", 256))},
            {"mp4-av1", web, "MP4, AV1", "Smaller than H.265, for recent devices.", output("mp4", quality("libsvtav1", 32, "6"), audio("aac", 192))},
            {"mkv-av1", web, "MKV, AV1 and Opus", "The most efficient codecs, all tracks and subtitles.", output("mkv", quality("libsvtav1", 30, "5"), audio("libopus", 0))},
            {"webm-vp9", web, "WebM, VP9 and Opus", "Free codecs for web pages.", output("webm", quality("libvpx-vp9", 31), audio("libopus", 128))},
            {"webm-av1", web, "WebM, AV1 and Opus", "Free codecs for current browsers.", output("webm", quality("libsvtav1", 32, "6"), audio("libopus", 128))},
            {"youtube", web, "Upload to YouTube", "High quality for sites that encode again.", output("mp4", with(profiled(quality("libx264", 17, "slow"), "high"), 0, 2), audio("aac", 384, 48000))},
            {"vertical", web, "Vertical video, 1080 × 1920", "For phones; the picture is cut to fit.", output("mp4", sized(quality("libx264", 20), 1080, 1920, XvFit::Fill), audio("aac", 192, 48000))},
            {"hls", web, "HTTP Live Streaming, 1080p", "Playlist and segments for a web server.", output("hls", sized(bitrate("libx264", 5000, 6000), 1920, 1080), audio("aac", 128, 48000, 2))},

            {"copy-mp4", keep, "Into MP4", "Only changes the container. Fast and without loss.", output("mp4", copy, audio(XvCopy))},
            {"copy-mkv", keep, "Into MKV", "Holds almost every codec.", output("mkv", copy, audio(XvCopy))},
            {"copy-mov", keep, "Into MOV", "For Apple programs.", output("mov", copy, audio(XvCopy))},
            {"copy-ts", keep, "Into TS", "Transport stream.", output("ts", copy, audio(XvCopy))},

            {"prores-hq", edit, "Apple ProRes 422 HQ", "MOV with uncompressed sound.", output("mov", profiled(quality("prores_ks"), "3"), audio("pcm_s24le", 0, 48000))},
            {"prores-422", edit, "Apple ProRes 422", "MOV with uncompressed sound.", output("mov", profiled(quality("prores_ks"), "2"), audio("pcm_s24le", 0, 48000))},
            {"prores-proxy", edit, "Apple ProRes 422 Proxy", "Small files for offline editing.", output("mov", profiled(sized(quality("prores_ks"), 1920, 1080), "0"), audio("pcm_s16le", 0, 48000))},
            {"prores-4444", edit, "Apple ProRes 4444", "Full colour resolution.", output("mov", profiled(quality("prores_ks"), "4"), audio("pcm_s24le", 0, 48000))},
            {"dnxhr-hq", edit, "Avid DNxHR HQ (MXF)", "8 bit 4:2:2.", output("mxf", profiled(quality("dnxhd"), "dnxhr_hq"), audio("pcm_s24le", 0, 48000))},
            {"dnxhr-hqx", edit, "Avid DNxHR HQX (MOV)", "10 bit 4:2:2.", output("mov", profiled(quality("dnxhd"), "dnxhr_hqx"), audio("pcm_s24le", 0, 48000))},
            {"cineform", edit, "GoPro CineForm", "10 bit 4:2:2 in MOV.", output("mov", quality("cfhd"), audio("pcm_s24le", 0, 48000))},
            {"xdcam-hd422", edit, "XDCAM HD422, 1080p25", "MPEG-2 50 Mbit/s in MXF.", output("mxf", with(standard(bitrate("mpeg2video", 50000, 50000, 17825), 1920, 1080, 25, 0, "yuv422p"), 12, 2, "", "minrate=50M:intra_vlc=1:non_linear_quant=1:qmin=1:qmax=12"), audio("pcm_s24le", 0, 48000, 2))},
            {"dv-pal", edit, "DV PAL", "720 x 576, 25 Mbit/s.", output("dv", standard(quality("dvvideo"), 720, 576, 25, 4.0 / 3, "yuv420p"), audio("pcm_s16le", 0, 48000, 2))},
            {"dv-ntsc", edit, "DV NTSC", "720 x 480, 25 Mbit/s.", output("dv", standard(quality("dvvideo"), 720, 480, ntsc, 4.0 / 3, "yuv411p"), audio("pcm_s16le", 0, 48000, 2))},

            {"dvd-pal", disc, "DVD PAL 16:9", "720 x 576, MPEG-2 and AC-3, for authoring.", output("vob", with(standard(bitrate("mpeg2video", 6000, 9000, 1835), 720, 576, 25, 16.0 / 9, "yuv420p"), 15, 2), audio("ac3", 448, 48000))},
            {"dvd-ntsc", disc, "DVD NTSC 16:9", "720 x 480, MPEG-2 and AC-3, for authoring.", output("vob", with(standard(bitrate("mpeg2video", 6000, 9000, 1835), 720, 480, ntsc, 16.0 / 9, "yuv420p"), 18, 2), audio("ac3", 448, 48000))},
            {"bluray", disc, "Blu-ray, 1080p24", "H.264 and AC-3 in M2TS.", output("m2ts", with(profiled(standard(bitrate("libx264", 25000, 38000, 30000), 1920, 1080, 24000.0 / 1001, 0, "yuv420p"), "high"), 24, 3, "4.1", "bluray-compat=1:aud=1:slices=4:refs=4"), audio("ac3", 640, 48000))},
            {"dvb-hd", disc, "Broadcast HD, 1080p25", "H.264 and MPEG audio in TS.", output("ts", with(profiled(standard(bitrate("libx264", 8000, 10000), 1920, 1080, 25, 0, "yuv420p"), "high"), 25, 2, "4.1"), audio("mp2", 256, 48000, 2))},
            {"atsc-hd", disc, "Broadcast HD, MPEG-2, 1080p29.97", "MPEG-2 and AC-3 in TS.", output("ts", with(standard(bitrate("mpeg2video", 15000, 18000, 9781), 1920, 1080, ntsc, 0, "yuv420p"), 15, 2), audio("ac3", 384, 48000))},
            {"uhd-tv", disc, "Broadcast UHD, H.265, 2160p50", "10 bit H.265 in TS. Keeps HDR.", output("ts", with(profiled(standard(bitrate("libx265", 25000, 30000), 3840, 2160, 50, 0, "yuv420p10le"), "main10"), 50, 3, "5.1"), audio("eac3", 384, 48000))},

            {"ffv1", archive, "FFV1 and FLAC (MKV)", "Exact copy of picture and sound.", output("mkv", quality("ffv1"), audio("flac"))},
            {"utvideo", archive, "Ut Video and PCM (AVI)", "Fast to edit, large files.", output("avi", quality("utvideo"), audio("pcm_s16le"))},
            {"yuv", archive, "Raw video (YUV)", "Nothing but pixels, without sound. The file name tells their size and format.", output("yuv", quality("rawvideo"), silent)},

            {"avi-xvid", old, "AVI, Xvid and MP3", "For DivX players.", output("avi", with(sized(quality("libxvid", 4), 720, 576), 250, 0), audio("libmp3lame", 192, 0, 2))},
            {"wmv", old, "Windows Media (WMV)", "For old Windows programs.", output("wmv", quality("wmv2", 4), audio("wmav2", 192))},
            {"flv", old, "Flash video (FLV)", "H.264 and AAC.", output("flv", quality("libx264", 22), audio("aac", 160, 44100, 2))},
            {"3gp", old, "3GP for mobile phones", "352 x 288 at most.", output("3gp", profiled(sized(bitrate("libx264", 384, 768), 352, 288), "baseline"), audio("aac", 64, 44100, 1))},
            {"mpeg1-vcd", old, "MPEG-1, Video CD PAL", "352 x 288, 1150 kbit/s.", output("mpg", with(standard(bitrate("mpeg1video", 1150, 1150, 327), 352, 288, 25, 4.0 / 3, "yuv420p"), 15, 2), audio("mp2", 224, 44100, 2))},

            {"gif", pictures, "Animated GIF", "480 pixels wide, 15 pictures per second.", output("gif", rated(sized(quality("gif"), 480, 0), 15), silent)},
            {"webp", pictures, "Animated WebP", "720 pixels wide, much smaller than GIF.", output("webp", rated(sized(quality("libwebp_anim", 75), 720, 0), 20), silent)},
            {"png-sequence", pictures, "PNG pictures", "Every picture as a file.", output("images", quality("png"), silent)},
            {"jpeg-sequence", pictures, "JPEG pictures, one per second", "One picture for each second.", output("images", rated(quality("mjpeg", 2), 1), silent)},

            {"mp3-320", sound, "MP3, 320 kbit/s", "Best MP3 quality.", output("mp3", none, audio("libmp3lame", 320))},
            {"mp3-vbr", sound, "MP3, variable bit rate", "V2, about 190 kbit/s.", output("mp3", none, audioQuality("libmp3lame", 2))},
            {"mp3-128", sound, "MP3, 128 kbit/s", "Small files.", output("mp3", none, audio("libmp3lame", 128))},
            {"m4a-aac", sound, "AAC (M4A), 256 kbit/s", "For Apple devices and phones.", output("m4a", none, audio("aac", 256))},
            {"m4a-alac", sound, "Apple Lossless (M4A)", "Exact copy.", output("m4a", none, audio("alac"))},
            {"opus", sound, "Opus, 128 kbit/s", "The best quality for its size.", output("opus", none, audio("libopus", 128))},
            {"ogg-vorbis", sound, "Ogg Vorbis", "Quality 6, about 190 kbit/s.", output("ogg", none, audioQuality("libvorbis", 6))},
            {"flac", sound, "FLAC", "Exact copy, about half the size of WAV.", output("flac", none, audio("flac"))},
            {"wav-cd", sound, "WAV, CD quality", "16 bit, 44.1 kHz, stereo.", output("wav", none, audio("pcm_s16le", 0, 44100, 2))},
            {"wav-studio", sound, "WAV, 24 bit, 48 kHz", "For audio programs.", output("wav", none, audio("pcm_s24le", 0, 48000))},
            {"ac3", sound, "Dolby Digital (AC-3)", "448 kbit/s, up to 5.1.", output("ac3", none, audio("ac3", 448, 48000))},
            {"wma", sound, "Windows Media Audio", "192 kbit/s.", output("wma", none, audio("wmav2", 192))},
            {"aiff", sound, "AIFF", "Uncompressed, for Apple programs.", output("aiff", none, audio("pcm_s16be"))},
        };
    }();
    return presets;
}

bool available(const std::string &encoder)
{
    return encoder == XvCopy || encoder == XvNone || avcodec_find_encoder_by_name(encoder.c_str());
}

} // namespace

const std::vector<XvPreset> &XvCatalog::presets()
{
    static const std::vector<XvPreset> usable = [] {
        std::vector<XvPreset> out = table();
        std::erase_if(out, [](const XvPreset &p) {
            const xv::ContainerRecipe *c = xv::containerRecipe(p.settings.container.c_str());
            return !available(p.settings.video.encoder) || !available(p.settings.audio.encoder) || !c || !av_guess_format(c->muxer, nullptr, nullptr);
        });
        return out;
    }();
    return usable;
}

const XvPreset *XvCatalog::preset(const std::string &id)
{
    for (const XvPreset &p : presets())
        if (p.id == id)
            return &p;
    return nullptr;
}
