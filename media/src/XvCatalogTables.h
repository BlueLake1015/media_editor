#pragma once

// What the library knows about encoders and containers beyond what FFmpeg tells about them.

#include <cstddef>

namespace xv {

enum class AutoFormat {
    Compatible, // 8 bit 4:2:0, which every player shows
    KeepDepth,  // 4:2:0 with the bit depth of the source
    LikeSource, // as close to the source as the encoder can
};

struct VideoRecipe {
    const char *id, *label;
    AutoFormat autoFormat;
    bool lossless, hardware;
    // Constant quality: name of the option, "@q" for FFmpeg's own quantizer scale, nullptr if there is none
    const char *qualityOption, *qualityLabel;
    double qualityMin, qualityMax, qualityDefault;
    bool lowerIsBetter;
    int bitrate; // default for 1080p in kbit/s, 0: no bit rate mode
    bool twoPass;
    const char *speedOption, *speedLabel, *speeds, *speedDefault; // "value=label,value=label"
    const char *tunes, *profiles, *levels;
    const char *fixed;       // options that are always set
    const char *qualityOnly; // options for constant quality
    const char *bitrateOnly;
    bool gop;
};

struct AudioRecipe {
    const char *id, *label;
    bool lossless;
    const char *qualityOption, *qualityLabel;
    double qualityMin, qualityMax, qualityDefault;
    bool lowerIsBetter;
    int bitratePerChannel; // kbit/s for stereo and more channels
    const char *fixed;
};

struct ContainerRecipe {
    const char *id, *muxer, *extension, *label;
    const char *video, *audio, *subtitles; // names of encoders, the usual ones first
    bool severalAudioTracks;
    const char *options; // for the muxer
};

#define XV_X26X_SPEEDS "ultrafast,superfast,veryfast,faster,fast,medium,slow,slower,veryslow,placebo"
#define XV_NVENC_SPEEDS "p1=P1 (fastest),p2=P2,p3=P3,p4=P4 (medium),p5=P5,p6=P6,p7=P7 (best)"
#define XV_QSV_SPEEDS "veryfast,faster,fast,medium,slow,slower,veryslow"
#define XV_AMF_SPEEDS "speed=Speed,balanced=Balanced,quality=Quality"
#define XV_H264_LEVELS "3.0,3.1,4.0,4.1,4.2,5.0,5.1,5.2,6.0,6.1,6.2"
#define XV_H265_LEVELS "3.0,3.1,4.0,4.1,5.0,5.1,5.2,6.0,6.1,6.2"

using enum AutoFormat;

inline constexpr VideoRecipe videoRecipes[] = {
    // H.264
    {"libx264", "H.264 (x264)", Compatible, false, false, "crf", "CRF", 0, 51, 21, true, 6000, true, "preset", "Preset", XV_X26X_SPEEDS, "medium",
     "film,animation,grain,stillimage,fastdecode,zerolatency", "baseline,main,high,high10,high422,high444", XV_H264_LEVELS, "", "", "", true},
    {"h264_nvenc", "H.264 (NVIDIA NVENC)", Compatible, false, true, "cq", "CQ", 1, 51, 23, true, 8000, false, "preset", "Preset", XV_NVENC_SPEEDS, "p5",
     "hq=High quality,ll=Low latency,ull=Ultra low latency", "baseline,main,high", XV_H264_LEVELS, "rc=vbr:spatial-aq=1:rc-lookahead=20", "b=0", "multipass=fullres", true},
    {"h264_qsv", "H.264 (Intel Quick Sync)", Compatible, false, true, "global_quality", "ICQ", 1, 51, 23, true, 8000, false, "preset", "Preset", XV_QSV_SPEEDS, "medium",
     "", "baseline,main,high", XV_H264_LEVELS, "", "", "", true},
    {"h264_amf", "H.264 (AMD AMF)", Compatible, false, true, "qp_i", "QP", 0, 51, 22, true, 8000, false, "quality", "Quality", XV_AMF_SPEEDS, "quality",
     "", "main,high", XV_H264_LEVELS, "", "rc=cqp", "rc=vbr_peak", true},
    {"h264_vaapi", "H.264 (VA-API)", Compatible, false, true, "qp", "QP", 1, 51, 22, true, 8000, false, nullptr, "", "", "",
     "", "main,high", "", "", "rc_mode=CQP", "rc_mode=VBR", true},
    {"h264_mf", "H.264 (Media Foundation)", Compatible, false, true, "quality", "Quality", 0, 100, 70, false, 8000, false, nullptr, "", "", "",
     "", "", "", "hw_encoding=0", "rate_control=quality", "rate_control=u_vbr", false},
    {"libopenh264", "H.264 (OpenH264)", Compatible, false, false, nullptr, "", 0, 0, 0, true, 6000, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    // H.265
    {"libx265", "H.265 / HEVC (x265)", KeepDepth, false, false, "crf", "CRF", 0, 51, 24, true, 3500, true, "preset", "Preset", XV_X26X_SPEEDS, "medium",
     "grain,animation,psnr,ssim,fastdecode,zerolatency", "main,main10,main422-10,main444-10", XV_H265_LEVELS, "", "", "", true},
    {"hevc_nvenc", "H.265 / HEVC (NVIDIA NVENC)", KeepDepth, false, true, "cq", "CQ", 1, 51, 26, true, 5000, false, "preset", "Preset", XV_NVENC_SPEEDS, "p5",
     "hq=High quality,uhq=Ultra high quality,ll=Low latency", "main,main10,rext", XV_H265_LEVELS, "rc=vbr:spatial-aq=1:rc-lookahead=20", "b=0", "multipass=fullres", true},
    {"hevc_qsv", "H.265 / HEVC (Intel Quick Sync)", KeepDepth, false, true, "global_quality", "ICQ", 1, 51, 25, true, 5000, false, "preset", "Preset", XV_QSV_SPEEDS, "medium",
     "", "main,main10", "", "", "", "", true},
    {"hevc_amf", "H.265 / HEVC (AMD AMF)", KeepDepth, false, true, "qp_i", "QP", 0, 51, 24, true, 5000, false, "quality", "Quality", XV_AMF_SPEEDS, "quality",
     "", "main,main10", "", "", "rc=cqp", "rc=vbr_peak", false},
    {"hevc_vaapi", "H.265 / HEVC (VA-API)", KeepDepth, false, true, "qp", "QP", 1, 51, 24, true, 5000, false, nullptr, "", "", "",
     "", "main,main10", "", "", "rc_mode=CQP", "rc_mode=VBR", true},
    {"hevc_mf", "H.265 / HEVC (Media Foundation)", Compatible, false, true, "quality", "Quality", 0, 100, 70, false, 5000, false, nullptr, "", "", "",
     "", "", "", "", "rate_control=quality", "rate_control=u_vbr", false},
    {"libkvazaar", "H.265 / HEVC (Kvazaar)", Compatible, false, false, nullptr, "", 0, 0, 0, true, 3500, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    // H.266
    {"libvvenc", "H.266 / VVC (VVenC)", KeepDepth, false, false, "qp", "QP", 0, 63, 32, true, 2500, false, "preset", "Preset", "faster,fast,medium,slow,slower", "faster",
     "", "", "", "qpa=1", "", "", false},
    // AV1
    {"libsvtav1", "AV1 (SVT-AV1)", KeepDepth, false, false, "crf", "CRF", 1, 63, 32, true, 3000, false, "preset", "Preset", "0=0 (best),1,2,3,4,5,6,7,8,9,10=10 (fastest)", "7",
     "", "", "", "svtav1-params=tune=0", "", "", true},
    {"av1_nvenc", "AV1 (NVIDIA NVENC)", KeepDepth, false, true, "cq", "CQ", 1, 63, 32, true, 4000, false, "preset", "Preset", XV_NVENC_SPEEDS, "p5",
     "hq=High quality,uhq=Ultra high quality,ll=Low latency", "", "", "rc=vbr:spatial-aq=1:rc-lookahead=20", "b=0", "multipass=fullres", true},
    {"av1_qsv", "AV1 (Intel Quick Sync)", KeepDepth, false, true, "global_quality", "ICQ", 1, 51, 27, true, 4000, false, "preset", "Preset", XV_QSV_SPEEDS, "medium",
     "", "", "", "", "", "", true},
    {"av1_amf", "AV1 (AMD AMF)", KeepDepth, false, true, "qp_i", "QP", 0, 255, 110, true, 4000, false, "quality", "Quality", XV_AMF_SPEEDS, "quality",
     "", "", "", "", "rc=cqp", "rc=vbr_peak", false},
    {"av1_vaapi", "AV1 (VA-API)", KeepDepth, false, true, "global_quality", "Quality index", 1, 255, 110, true, 4000, false, nullptr, "", "", "",
     "", "", "", "", "rc_mode=CQP", "rc_mode=VBR", true},
    {"libaom-av1", "AV1 (libaom)", KeepDepth, false, false, "crf", "CRF", 0, 63, 30, true, 3000, true, "cpu-used", "Speed", "0=0 (best),1,2,3,4,5,6,7,8=8 (fastest)", "5",
     "", "", "", "row-mt=1:tiles=2x2", "b=0", "", true},
    {"librav1e", "AV1 (rav1e)", KeepDepth, false, false, "qp", "Quantizer", 0, 255, 100, true, 3000, false, "speed", "Speed", "0=0 (best),1,2,3,4,5,6,7,8,9,10=10 (fastest)", "6",
     "", "", "", "tiles=8", "", "", true},
    // VP9, VP8
    {"libvpx-vp9", "VP9 (libvpx)", KeepDepth, false, false, "crf", "CRF", 0, 63, 31, true, 4000, true, "cpu-used", "Speed", "0=0 (best),1,2,3,4,5=5 (fastest)", "2",
     "", "", "", "deadline=good:row-mt=1:tile-columns=2:frame-parallel=0:auto-alt-ref=1:lag-in-frames=25", "b=0", "", true},
    {"vp9_qsv", "VP9 (Intel Quick Sync)", KeepDepth, false, true, nullptr, "", 0, 0, 0, true, 5000, false, "preset", "Preset", XV_QSV_SPEEDS, "medium", "", "", "", "", "", "", true},
    {"vp9_vaapi", "VP9 (VA-API)", KeepDepth, false, true, "global_quality", "Quality index", 1, 255, 90, true, 5000, false, nullptr, "", "", "", "", "", "", "", "rc_mode=CQP", "rc_mode=VBR", true},
    {"libvpx", "VP8 (libvpx)", Compatible, false, false, "crf", "CRF", 4, 63, 14, true, 5000, true, "cpu-used", "Speed", "0=0 (best),1,2,3,4,5=5 (fastest)", "2",
     "", "", "", "deadline=good:auto-alt-ref=1:lag-in-frames=16", "b=20000000", "", true},
    // Production
    {"prores_ks", "Apple ProRes", LikeSource, false, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "",
     "", "0=422 Proxy,1=422 LT,2=422,3=422 HQ,4=4444,5=4444 XQ", "", "vendor=apl0", "", "", false},
    {"dnxhd", "Avid DNxHR / DNxHD", LikeSource, false, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "",
     "", "dnxhr_lb=DNxHR LB,dnxhr_sq=DNxHR SQ,dnxhr_hq=DNxHR HQ,dnxhr_hqx=DNxHR HQX (10 bit),dnxhr_444=DNxHR 444 (10 bit)", "", "", "", "", false},
    {"cfhd", "GoPro CineForm", LikeSource, false, false, nullptr, "", 0, 0, 0, true, 0, false, "quality", "Quality",
     "film3+=Film scan 3+,film3=Film scan 3,film2=Film scan 2,film1=Film scan 1,high=High,medium=Medium,low=Low", "film2", "", "", "", "", "", "", false},
    {"liboapv", "APV (OpenAPV)", LikeSource, false, false, "qp", "QP", 0, 63, 28, true, 0, false, "preset", "Preset", "fastest,fast,medium,slow,placebo", "medium", "", "", "", "", "", "", false},
    {"mjpeg", "Motion JPEG", Compatible, false, false, "@q", "Quantizer", 1, 31, 3, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"libopenjpeg", "JPEG 2000 (OpenJPEG)", LikeSource, false, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    // Older formats
    {"mpeg2video", "MPEG-2", Compatible, false, false, "@q", "Quantizer", 1, 31, 3, true, 15000, true, nullptr, "", "", "", "", "", "", "", "", "", true},
    {"mpeg1video", "MPEG-1", Compatible, false, false, "@q", "Quantizer", 1, 31, 3, true, 1150, true, nullptr, "", "", "", "", "", "", "", "", "", true},
    {"mpeg4", "MPEG-4 Part 2", Compatible, false, false, "@q", "Quantizer", 1, 31, 4, true, 5000, true, nullptr, "", "", "", "", "", "", "", "", "", true},
    {"libxvid", "MPEG-4 (Xvid)", Compatible, false, false, "@q", "Quantizer", 1, 31, 4, true, 5000, true, nullptr, "", "", "", "", "", "", "", "", "", true},
    {"msmpeg4", "DivX 3 (MS MPEG-4 v3)", Compatible, false, false, "@q", "Quantizer", 1, 31, 4, true, 5000, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"wmv2", "Windows Media Video 8", Compatible, false, false, "@q", "Quantizer", 1, 31, 4, true, 5000, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"wmv1", "Windows Media Video 7", Compatible, false, false, "@q", "Quantizer", 1, 31, 4, true, 5000, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"flv", "Sorenson Spark (FLV1)", Compatible, false, false, "@q", "Quantizer", 1, 31, 4, true, 3000, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"h263", "H.263", Compatible, false, false, "@q", "Quantizer", 1, 31, 5, true, 1000, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"libtheora", "Theora", Compatible, false, false, "@q", "Quality", 0, 10, 8, false, 5000, true, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"dvvideo", "DV", LikeSource, false, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    // Lossless
    {"ffv1", "FFV1 (lossless)", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "level=3:coder=1:context=1:slices=24:slicecrc=1:g=1", "", "", false},
    {"utvideo", "Ut Video (lossless)", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"ffvhuff", "FFmpeg Huffyuv (lossless)", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"huffyuv", "Huffyuv (lossless)", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"qtrle", "QuickTime Animation (lossless)", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"v210", "Uncompressed 4:2:2 10 bit (v210)", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"rawvideo", "Uncompressed", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    // Pictures
    {"gif", "GIF", LikeSource, false, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"libwebp_anim", "Animated WebP", LikeSource, false, false, "quality", "Quality", 0, 100, 80, false, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"libjxl_anim", "Animated JPEG XL", LikeSource, false, false, "distance", "Distance", 0, 15, 1, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"apng", "Animated PNG (lossless)", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"png", "PNG (lossless)", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
    {"tiff", "TIFF (lossless)", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "compression_algo=lzw", "", "", false},
    {"bmp", "BMP (uncompressed)", LikeSource, true, false, nullptr, "", 0, 0, 0, true, 0, false, nullptr, "", "", "", "", "", "", "", "", "", false},
};

inline constexpr AudioRecipe audioRecipes[] = {
    {"aac", "AAC", false, nullptr, "", 0, 0, 0, true, 96, ""},
    {"libfdk_aac", "AAC (Fraunhofer FDK)", false, "vbr", "VBR", 1, 5, 4, false, 80, ""},
    {"aac_mf", "AAC (Media Foundation)", false, nullptr, "", 0, 0, 0, true, 96, ""},
    {"libmp3lame", "MP3 (LAME)", false, "@q", "V", 0, 9, 2, true, 96, ""},
    {"libopus", "Opus", false, nullptr, "", 0, 0, 0, true, 64, "vbr=on"},
    {"libvorbis", "Vorbis", false, "@q", "Quality", -1, 10, 5, false, 80, ""},
    {"ac3", "Dolby Digital (AC-3)", false, nullptr, "", 0, 0, 0, true, 96, ""},
    {"eac3", "Dolby Digital Plus (E-AC-3)", false, nullptr, "", 0, 0, 0, true, 96, ""},
    {"truehd", "Dolby TrueHD (lossless)", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"dca", "DTS", false, nullptr, "", 0, 0, 0, true, 256, ""},
    {"mp2", "MPEG Layer II", false, nullptr, "", 0, 0, 0, true, 128, ""},
    {"libtwolame", "MPEG Layer II (TwoLAME)", false, nullptr, "", 0, 0, 0, true, 128, ""},
    {"flac", "FLAC (lossless)", true, nullptr, "", 0, 0, 0, true, 0, "compression_level=8"},
    {"alac", "Apple Lossless (ALAC)", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"wavpack", "WavPack (lossless)", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"tta", "True Audio (lossless)", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"pcm_s16le", "PCM 16 bit", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"pcm_s24le", "PCM 24 bit", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"pcm_s32le", "PCM 32 bit", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"pcm_f32le", "PCM 32 bit float", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"pcm_s16be", "PCM 16 bit (big endian)", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"pcm_s24be", "PCM 24 bit (big endian)", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"pcm_bluray", "PCM (Blu-ray)", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"pcm_dvd", "PCM (DVD)", true, nullptr, "", 0, 0, 0, true, 0, ""},
    {"pcm_alaw", "G.711 A-law", false, nullptr, "", 0, 0, 0, true, 0, ""},
    {"pcm_mulaw", "G.711 mu-law", false, nullptr, "", 0, 0, 0, true, 0, ""},
    {"wmav2", "Windows Media Audio 2", false, nullptr, "", 0, 0, 0, true, 96, ""},
    {"wmav1", "Windows Media Audio 1", false, nullptr, "", 0, 0, 0, true, 96, ""},
    {"libopencore_amrnb", "AMR narrow band", false, nullptr, "", 0, 0, 0, true, 12, ""},
    {"adpcm_ima_wav", "ADPCM (IMA)", false, nullptr, "", 0, 0, 0, true, 0, ""},
    {"adpcm_ms", "ADPCM (Microsoft)", false, nullptr, "", 0, 0, 0, true, 0, ""},
};

#define XV_H264 "libx264,h264_nvenc,h264_qsv,h264_amf,h264_vaapi,h264_mf,libopenh264"
#define XV_HEVC "libx265,hevc_nvenc,hevc_qsv,hevc_amf,hevc_vaapi,hevc_mf,libkvazaar"
#define XV_AV1 "libsvtav1,av1_nvenc,av1_qsv,av1_amf,av1_vaapi,libaom-av1,librav1e"
#define XV_AAC "aac,libfdk_aac,aac_mf"
#define XV_LOSSLESS_VIDEO "ffv1,utvideo,ffvhuff,huffyuv"
// Moves the index to the front so that playing over the network starts at once
#define XV_MOV_OPTIONS "movflags=+faststart"

inline constexpr ContainerRecipe containerRecipes[] = {
    {"mp4", "mp4", "mp4", "MP4", XV_H264 "," XV_HEVC ",libvvenc," XV_AV1 ",libvpx-vp9,mpeg4,mpeg2video,liboapv", XV_AAC ",libmp3lame,ac3,eac3,libopus,flac,alac,dca,truehd", "mov_text", true, XV_MOV_OPTIONS},
    {"mkv", "matroska", "mkv", "Matroska (MKV)", XV_H264 "," XV_HEVC "," XV_AV1 ",libvvenc,libvpx-vp9,vp9_qsv,vp9_vaapi,libvpx,mpeg2video,mpeg4,libxvid,libtheora,mjpeg,prores_ks," XV_LOSSLESS_VIDEO,
     XV_AAC ",libopus,flac,ac3,eac3,libmp3lame,libvorbis,truehd,dca,alac,mp2,wavpack,pcm_s16le,pcm_s24le,pcm_f32le", "subrip,ass,webvtt", true, ""},
    {"webm", "webm", "webm", "WebM", XV_AV1 ",libvpx-vp9,vp9_qsv,vp9_vaapi,libvpx", "libopus,libvorbis", "webvtt", true, ""},
    {"mov", "mov", "mov", "QuickTime (MOV)", "libx264,h264_nvenc,h264_qsv,h264_amf,h264_vaapi,h264_mf," XV_HEVC ",prores_ks,dnxhd,cfhd,liboapv,mjpeg,qtrle,v210,mpeg4,libopenjpeg",
     XV_AAC ",alac,pcm_s16le,pcm_s24le,pcm_f32le,ac3,eac3,libmp3lame", "mov_text", true, XV_MOV_OPTIONS},
    {"avi", "avi", "avi", "AVI", "libxvid,mpeg4,libx264,msmpeg4,mjpeg,dvvideo," XV_LOSSLESS_VIDEO ",rawvideo", "libmp3lame,ac3,mp2,pcm_s16le,pcm_s24le,adpcm_ms", "", true, ""},
    {"ts", "mpegts", "ts", "MPEG transport stream (TS)", XV_H264 "," XV_HEVC ",libvvenc,mpeg2video", XV_AAC ",ac3,eac3,mp2,libmp3lame,libopus", "", true, ""},
    {"m2ts", "mpegts", "m2ts", "Blu-ray / AVCHD (M2TS)", XV_H264 "," XV_HEVC ",mpeg2video", "ac3,eac3,dca,truehd,pcm_bluray", "", true, "mpegts_m2ts_mode=1"},
    {"mpg", "mpeg", "mpg", "MPEG program stream (MPG)", "mpeg2video,mpeg1video", "mp2,libtwolame,ac3,libmp3lame", "", true, ""},
    {"vob", "dvd", "vob", "DVD video (VOB)", "mpeg2video", "ac3,mp2,libtwolame,dca,pcm_dvd", "", true, "muxrate=10080000:packetsize=2048"},
    {"mxf", "mxf", "mxf", "MXF", "mpeg2video,dnxhd,prores_ks,libx264,libopenjpeg,dvvideo", "pcm_s16le,pcm_s24le", "", true, ""},
    {"wmv", "asf", "wmv", "Windows Media (WMV)", "wmv2,wmv1,msmpeg4", "wmav2,wmav1,libmp3lame", "", true, ""},
    {"flv", "flv", "flv", "Flash video (FLV)", "libx264,h264_nvenc,h264_qsv,h264_amf,flv", XV_AAC ",libmp3lame", "", false, ""},
    {"3gp", "3gp", "3gp", "3GP", "libx264,mpeg4,h263", XV_AAC ",libopencore_amrnb", "mov_text", true, ""},
    {"ogv", "ogg", "ogv", "Ogg video (OGV)", "libtheora", "libvorbis,libopus,flac", "", true, ""},
    {"dv", "dv", "dv", "DV", "dvvideo", "pcm_s16le", "", false, ""},
    {"hls", "hls", "m3u8", "HTTP Live Streaming (HLS)", XV_H264 "," XV_HEVC, XV_AAC ",ac3,eac3", "", false, "hls_time=6:hls_playlist_type=vod:hls_segment_type=mpegts"},
    {"dash", "dash", "mpd", "MPEG-DASH", XV_H264 "," XV_HEVC "," XV_AV1 ",libvpx-vp9", XV_AAC ",libopus,ac3,eac3", "", true, "seg_duration=6"},
    {"gif", "gif", "gif", "Animated GIF", "gif", "", "", false, "loop=0"},
    {"webp", "webp", "webp", "Animated WebP", "libwebp_anim", "", "", false, "loop=0"},
    {"apng", "apng", "png", "Animated PNG", "apng", "", "", false, "plays=0"},
    {"images", "image2", "png", "Image sequence", "png,mjpeg,tiff,bmp", "", "", false, ""},
    {"y4m", "yuv4mpegpipe", "y4m", "Y4M (uncompressed)", "rawvideo", "", "", false, ""},
    {"yuv", "rawvideo", "yuv", "Raw video (YUV, without a header)", "rawvideo", "", "", false, ""},
    // Audio only
    {"mp3", "mp3", "mp3", "MP3", "", "libmp3lame", "", false, "id3v2_version=3"},
    {"m4a", "ipod", "m4a", "M4A", "", XV_AAC ",alac", "", false, XV_MOV_OPTIONS},
    {"aac", "adts", "aac", "AAC (ADTS)", "", XV_AAC, "", false, ""},
    {"flac", "flac", "flac", "FLAC", "", "flac", "", false, ""},
    {"wav", "wav", "wav", "WAV", "", "pcm_s16le,pcm_s24le,pcm_s32le,pcm_f32le,pcm_alaw,pcm_mulaw,adpcm_ima_wav,adpcm_ms", "", false, "rf64=auto"},
    {"opus", "opus", "opus", "Opus", "", "libopus", "", false, ""},
    {"ogg", "ogg", "ogg", "Ogg audio", "", "libvorbis,libopus,flac", "", false, ""},
    {"wma", "asf", "wma", "Windows Media Audio (WMA)", "", "wmav2,wmav1", "", false, ""},
    {"ac3", "ac3", "ac3", "Dolby Digital (AC3)", "", "ac3", "", false, ""},
    {"eac3", "eac3", "eac3", "Dolby Digital Plus (EAC3)", "", "eac3", "", false, ""},
    {"mka", "matroska", "mka", "Matroska audio (MKA)", "", "flac,libopus," XV_AAC ",libmp3lame,libvorbis,ac3,eac3,alac,wavpack,pcm_s16le,pcm_s24le", "", true, ""},
    {"aiff", "aiff", "aiff", "AIFF", "", "pcm_s16be,pcm_s24be", "", false, ""},
    {"caf", "caf", "caf", "Core Audio (CAF)", "", "alac,pcm_s16le,pcm_s24le,pcm_f32le", "", false, ""},
    {"mp2", "mp2", "mp2", "MPEG Layer II (MP2)", "", "mp2,libtwolame", "", false, ""},
    {"amr", "amr", "amr", "AMR", "", "libopencore_amrnb", "", false, ""},
    {"wv", "wv", "wv", "WavPack", "", "wavpack", "", false, ""},
    {"tta", "tta", "tta", "True Audio (TTA)", "", "tta", "", false, ""},
};

const VideoRecipe *videoRecipe(const char *id);
const AudioRecipe *audioRecipe(const char *id);
const ContainerRecipe *containerRecipe(const char *id);

} // namespace xv
