#pragma once

#include "XvCatalogTables.h"
#include "XvFFmpeg.h"
#include "XvMedia/XvSettings.h"

namespace xv {

struct Colour {
    AVColorPrimaries primaries = AVCOL_PRI_UNSPECIFIED;
    AVColorTransferCharacteristic transfer = AVCOL_TRC_UNSPECIFIED;
    AVColorSpace matrix = AVCOL_SPC_UNSPECIFIED;
    AVColorRange range = AVCOL_RANGE_UNSPECIFIED;
};

struct VideoFormat {
    int width = 0, height = 0;
    AVRational pixelAspect{1, 1};
    AVRational frameRate{25, 1};
    AVPixelFormat format = AV_PIX_FMT_NONE;
    Colour colour;
};

struct AudioFormat {
    int sampleRate = 48000;
    int channels = 2;
    AVSampleFormat format = AV_SAMPLE_FMT_NONE;
    int bits = 16;
};

// The pixel format in which the encoder gets its pictures
AVPixelFormat choosePixelFormat(const XvVideoSettings &settings, AVPixelFormat source);
// The nearest rate that the encoder can write, or that is usual for a source with an odd one
AVRational exactRate(double rate); // 29.97 is 30000/1001
AVRational chooseFrameRate(const XvVideoSettings &settings, AVRational source, const std::string &container);
AudioFormat chooseAudioFormat(const XvAudioSettings &settings, const AudioFormat &source, const std::string &container);

// What the first of two passes found out
struct PassLog {
    std::string file; // for encoders that write it themselves; deleted with this object
    std::string data;
    ~PassLog();
};

class VideoEncoder {
public:
    // pass: 0 = the only one, 1 or 2. `first` has the metadata of HDR, may be nullptr.
    VideoEncoder(const XvVideoSettings &settings, const VideoFormat &format, bool globalHeader, const AVFrame *first, int pass = 0,
                 PassLog *log = nullptr);

    ~VideoEncoder();
    VideoEncoder(const VideoEncoder &) = delete;
    VideoEncoder &operator=(const VideoEncoder &) = delete;

    void send(AVFrame *frame); // nullptr: no more pictures follow
    bool receive(AVPacket *packet); // false: needs more pictures, or is at the end
    AVCodecContext *context() const { return m_context.get(); }

private:
    CodecContextPtr m_context;
    BufferPtr m_device;
    PassLog *m_log = nullptr; // set in pass 1
};

CodecContextPtr openAudioEncoder(const XvAudioSettings &settings, const AudioFormat &format, bool globalHeader);

} // namespace xv
