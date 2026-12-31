#include "XvRawVideo.h"

#include "XvEncoder.h"
#include "XvMedia/XvMediaInfo.h"
#include "XvVideoChain.h"

extern "C" {
#include <libavutil/intreadwrite.h>
}

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iterator>
#include <regex>
#include <set>

namespace xv {

namespace {

constexpr char scheme[] = "rawvideo://";

struct RawFormat {
    const char *name, *label;
    int chroma, depth; // 420, 422, 444, 400: only brightness, 0: RGB
    bool guess;        // others only if the name of the file tells it
    bool twin = false; // looks like the one before with other colours, so only its own name tells it
};
// The usual ones first: if pictures fit to several formats, for example because they are grey, the first one is taken
constexpr RawFormat formats[] = {
    {"yuv420p", "4:2:0, 8 bit, planar (I420)", 420, 8, true},
    {"nv12", "4:2:0, 8 bit, NV12", 420, 8, true},
    {"nv21", "4:2:0, 8 bit, NV21", 420, 8, false, true},
    {"yv12", "4:2:0, 8 bit, planar (YV12)", 420, 8, false, true},
    {"yuv420p10le", "4:2:0, 10 bit, planar", 420, 10, true},
    {"p010le", "4:2:0, 10 bit, P010", 420, 10, true},
    {"yuv420p12le", "4:2:0, 12 bit, planar", 420, 12, false},
    {"yuv420p16le", "4:2:0, 16 bit, planar", 420, 16, false},
    {"yuv422p", "4:2:2, 8 bit, planar", 422, 8, true},
    {"uyvy422", "4:2:2, 8 bit, UYVY", 422, 8, true},
    {"yuyv422", "4:2:2, 8 bit, YUY2 (YUYV)", 422, 8, true},
    {"yuv422p10le", "4:2:2, 10 bit, planar", 422, 10, true},
    {"p210le", "4:2:2, 10 bit, P210", 422, 10, false},
    {"yuv422p12le", "4:2:2, 12 bit, planar", 422, 12, false},
    {"yuv422p16le", "4:2:2, 16 bit, planar", 422, 16, false},
    {"yuv444p", "4:4:4, 8 bit, planar", 444, 8, true},
    {"yuv444p10le", "4:4:4, 10 bit, planar", 444, 10, true},
    {"yuv444p12le", "4:4:4, 12 bit, planar", 444, 12, false},
    {"yuv444p16le", "4:4:4, 16 bit, planar", 444, 16, false},
    {"gray", "Only brightness, 8 bit", 400, 8, false},
    {"gray10le", "Only brightness, 10 bit", 400, 10, false},
    {"gray12le", "Only brightness, 12 bit", 400, 12, false},
    {"gray16le", "Only brightness, 16 bit", 400, 16, false},
    {"rgb24", "RGB, 8 bit", 0, 8, false},
    {"bgr24", "BGR, 8 bit", 0, 8, false},
    {"rgba", "RGBA, 8 bit", 0, 8, false},
    {"bgra", "BGRA, 8 bit", 0, 8, false},
};

constexpr std::pair<const char *, const char *> otherNames[] = {
    {"i420", "yuv420p"}, {"iyuv", "yuv420p"}, {"i010", "yuv420p10le"}, {"i422", "yuv422p"}, {"i210", "yuv422p10le"}, {"i444", "yuv444p"},
    {"uyvy", "uyvy422"}, {"yuyv", "yuyv422"}, {"yuy2", "yuyv422"}, {"y800", "gray"}, {"rgb", "rgb24"}, {"bgr", "bgr24"}, {"rgba", "rgba"}, {"bgra", "bgra"},
};

using Size = std::pair<int, int>;
constexpr Size usualSizes[] = {
    {1920, 1080}, {1280, 720}, {3840, 2160}, {352, 288}, {176, 144}, {640, 480}, {720, 576}, {720, 480}, {832, 480}, {416, 240}, {1024, 768},
    {2560, 1600}, {4096, 2160}, {704, 576}, {352, 240}, {640, 360}, {854, 480}, {848, 480}, {960, 540}, {2560, 1440}, {1440, 1080}, {1080, 1920},
    {720, 1280}, {320, 240}, {320, 180}, {480, 270}, {768, 432}, {768, 576}, {800, 600}, {1280, 960}, {1280, 1024}, {1920, 1200}, {1920, 1088}, {2048, 1080},
    {2048, 1152}, {1600, 1200}, {1600, 900}, {1366, 768}, {704, 480}, {640, 512}, {7680, 4320}, {8192, 4320},
};
const std::pair<const char *, std::vector<Size>> namedSizes[] = {
    {"qcif", {{176, 144}}}, {"cif", {{352, 288}}}, {"4cif", {{704, 576}}}, {"sif", {{352, 240}}}, {"qvga", {{320, 240}}}, {"vga", {{640, 480}}},
    {"svga", {{800, 600}}}, {"xga", {{1024, 768}}}, {"fhd", {{1920, 1080}}}, {"uhd", {{3840, 2160}}}, {"4k", {{3840, 2160}, {4096, 2160}}},
    {"8k", {{7680, 4320}, {8192, 4320}}},
};
const std::pair<const char *, std::vector<Size>> lines[] = {
    {"480", {{720, 480}, {854, 480}, {848, 480}, {832, 480}, {640, 480}}}, {"576", {{720, 576}, {1024, 576}, {704, 576}}}, {"720", {{1280, 720}}},
    {"1080", {{1920, 1080}, {1440, 1080}}}, {"1440", {{2560, 1440}}}, {"2160", {{3840, 2160}, {4096, 2160}}}, {"4320", {{7680, 4320}}},
};

// Not strtod: it expects the decimal separator of the user's language
double toNumber(const std::string &text)
{
    double value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

std::string lower(std::string text)
{
    for (char &c : text)
        c = c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    return text;
}

// "clip_1920x1080.yuv" without the folder and without what follows the name in an address
std::string nameOf(const std::string &file)
{
    std::string name = file;
    if (name.find("://") != std::string::npos)
        name = name.substr(0, name.find_first_of("?#"));
    return lower(name.substr(name.find_last_of("/\\") + 1));
}

std::string extensionOf(const std::string &file)
{
    const std::string name = nameOf(file);
    const size_t dot = name.rfind('.');
    return dot == std::string::npos ? "" : name.substr(dot + 1);
}

AVPixelFormat pixelFormat(const std::string &name)
{
    const AVPixelFormat f = av_get_pix_fmt(name == "yv12" ? "yuv420p" : name.c_str());
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(f);
    return d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL) ? f : AV_PIX_FMT_NONE;
}

int64_t pictureBytes(int width, int height, AVPixelFormat format)
{
    return width > 0 && height > 0 && format != AV_PIX_FMT_NONE ? std::max(0, av_image_get_buffer_size(format, width, height, 1)) : 0;
}

// ---- What the name of a file tells ---------------------------------------------------

struct Hints {
    std::vector<Size> sizes;          // empty: nothing
    std::vector<std::string> formats; // empty: nothing
    double frameRate = 0;
};

Hints hintsOf(const std::string &file)
{
    Hints h;
    std::string name = nameOf(file);
    for (size_t at; (at = name.find("\xc3\x97")) != std::string::npos;) // the real multiplication sign
        name.replace(at, 2, "x");
    const std::string extension = extensionOf(file);
    const std::string stem = extension.empty() ? name : name.substr(0, name.size() - extension.size() - 1);
    std::smatch m;
    static const std::regex own("([0-9]{1,5})x([0-9]{1,5})_([0-9.]+)fps_([a-z0-9]+)"); // see XvRawVideoName()
    if (std::regex_search(stem, m, own) && pixelFormat(m[4]) != AV_PIX_FMT_NONE)
        return {{{std::stoi(m[1]), std::stoi(m[2])}}, {m[4]}, toNumber(m[3])};
    std::set<std::string> words;
    static const std::regex word("[a-z0-9]+");
    for (std::sregex_iterator i(name.begin(), name.end(), word), end; i != end; ++i)
        words.insert(i->str());

    const auto usualRate = [](const std::string &text) {
        const double rate = toNumber(text);
        for (const double r : {12.0, 12.5, 15.0, 20.0, 23.976, 23.98, 24.0, 25.0, 29.97, 30.0, 48.0, 50.0, 59.94, 60.0, 90.0, 100.0, 119.88, 120.0, 240.0})
            if (std::abs(rate - r) < 0.0005)
                return rate;
        return 0.0;
    };
    // "_1920x1080_50", "1920x1080p50"
    static const std::regex size("(?:^|[^0-9])([0-9]{2,5})x([0-9]{2,5})(?![0-9])(?:[pi]?[-_@ .]*([0-9]{2,3}(?:\\.[0-9]+)?)(?=$|[-_@ .]|p|hz|fps))?");
    if (std::regex_search(stem, m, size)) {
        const int width = std::stoi(m[1]), height = std::stoi(m[2]);
        if (width >= 16 && height >= 16 && width <= 16384 && height <= 16384) {
            h.sizes = {{width, height}};
            h.frameRate = m[3].matched ? usualRate(m[3]) : 0;
        }
    }
    static const std::regex byLines("(?:^|[^0-9a-z])(480|576|720|1080|1440|2160|4320)[pi]([0-9]{2,3})?(?![0-9a-z])");
    if (h.sizes.empty() && std::regex_search(stem, m, byLines)) {
        for (const auto &[text, sizes] : lines)
            if (m[1] == text)
                h.sizes = sizes;
        h.frameRate = m[2].matched ? usualRate(m[2]) : 0;
    }
    if (h.sizes.empty())
        for (const auto &[text, sizes] : namedSizes)
            if (words.count(text))
                h.sizes = sizes;
    static const std::regex rate("(?:^|[^0-9.])([0-9]{1,3}(?:\\.[0-9]+)?)[-_ ]?(?:fps|hz)");
    if (std::regex_search(stem, m, rate))
        if (const double r = toNumber(m[1]); r >= 1)
            h.frameRate = r;

    for (const std::string &w : words) {
        std::string known;
        for (const auto &[other, usual] : otherNames)
            if (w == other)
                known = usual;
        if (known.empty() && w.size() >= 4 && w.find_first_of("0123456789") != std::string::npos && pixelFormat(w) != AV_PIX_FMT_NONE)
            known = w == "yv12" ? w : av_get_pix_fmt_name(pixelFormat(w));
        // The extension says less than a word in the name
        if (!known.empty() && (h.formats.empty() || w != extension))
            h.formats = {known};
    }
    if (!h.formats.empty())
        return h;
    // "420_10bit", "422p10"
    int chroma = 0, depth = 0;
    static const std::regex sampling("(?:^|[^0-9])(420|422|444)(?:p([0-9]{1,2})(?:le)?)?(?![0-9])");
    if (std::regex_search(stem, m, sampling)) {
        chroma = std::stoi(m[1]);
        depth = m[2].matched ? std::stoi(m[2]) : 0;
    }
    static const std::regex bits("(?:^|[^0-9])(8|10|12|16)[-_ ]?b(?:it|its|pp|pc)?(?![a-z0-9])");
    if (std::regex_search(stem, m, bits))
        depth = std::stoi(m[1]);
    if (chroma || depth)
        for (const RawFormat &f : formats)
            if ((chroma ? f.chroma == chroma : f.chroma > 400) && (depth ? f.depth == depth : f.guess) && !f.twin && pixelFormat(f.name) != AV_PIX_FMT_NONE)
                h.formats.push_back(f.name);
    return h;
}

// ---- What the pictures tell ----------------------------------------------------------

struct Candidate {
    Size size;
    std::string format;
    int64_t bytes = 0;
    size_t rank = 0; // how unusual it is
    double difference = 0;
};

// A part from the middle of the file, where films are rarely black
struct Excerpt {
    std::vector<uint8_t> data;
    int64_t start = 0, fileSize = 0;
};

Excerpt readExcerpt(const std::string &file, int64_t most)
{
    Excerpt e;
    AVIOContext *io = nullptr;
    if (avio_open2(&io, file.c_str(), AVIO_FLAG_READ, nullptr, nullptr) < 0)
        return e;
    e.fileSize = std::max<int64_t>(0, avio_size(io));
    const int64_t length = std::min(e.fileSize, most);
    e.start = (e.fileSize - length) / 2;
    if (e.start == 0 || avio_seek(io, e.start, SEEK_SET) >= 0) {
        e.data.resize(size_t(length));
        e.data.resize(size_t(std::max(0, avio_read(io, e.data.data(), int(length)))));
    }
    avio_closep(&io);
    return e;
}

struct Match {
    bool possible = false;
    double difference = 0; // between neighbours, of 255
    bool convincing = false;
};

// How much neighbouring points differ: to the right, below and in the next picture. With the right size
// and format they differ least. Looks at about `most` points of each plane.
Match match(const Candidate &c, const Excerpt &e, int most)
{
    Match result;
    const AVPixelFormat format = pixelFormat(c.format);
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(format);
    const int64_t end = e.start + int64_t(e.data.size());
    const int64_t first = (e.start + c.bytes - 1) / c.bytes, count = end / c.bytes - first; // pictures that are there completely
    if (count < 1 || d->flags & (AV_PIX_FMT_FLAG_BITSTREAM | AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BE))
        return result;
    std::array<uint8_t *, 4> planes{};
    std::array<int, 4> strides{};
    auto *const base = const_cast<uint8_t *>(e.data.data() + (first * c.bytes - e.start));
    if (av_image_fill_arrays(planes.data(), strides.data(), base, format, c.size.first, c.size.second, 1) < 0)
        return result;

    // Everywhere in the excerpt: a small picture could lie in an even part of a large one
    const int pictures = int(std::clamp<int64_t>(count - 1, 1, 16));
    double around = 0, below = 0, apart = 0, weights = 0;
    std::array<double, 3> spread{};
    bool allDoubled = true;
    for (int n = 0; n < std::min<int>(3, d->nb_components); ++n) {
        const AVComponentDescriptor &comp = d->comp[n];
        const bool chroma = (n == 1 || n == 2) && !(d->flags & AV_PIX_FMT_FLAG_RGB);
        const int width = chroma ? AV_CEIL_RSHIFT(c.size.first, d->log2_chroma_w) : c.size.first;
        const int height = chroma ? AV_CEIL_RSHIFT(c.size.second, d->log2_chroma_h) : c.size.second;
        if (width < 4 || height < 4)
            return result;
        const bool wide = comp.depth + comp.shift > 8;
        const int mask = (1 << comp.depth) - 1;
        int used = 0; // bits that the format leaves empty
        int all = mask, any = 0;
        bool doubled = wide && comp.shift > 0; // older versions of FFmpeg fill P010 with the same byte twice
        const auto value = [&](int64_t picture, int x, int y) {
            const uint8_t *p = planes[size_t(comp.plane)] + picture * c.bytes + int64_t(y) * strides[size_t(comp.plane)] + x * comp.step + comp.offset;
            const int v = wide ? AV_RL16(p) : *p;
            used |= v & ~(mask << comp.shift);
            doubled = doubled && (v & 0xff) == v >> 8;
            all &= v >> comp.shift;
            any |= v >> comp.shift;
            return double((v >> comp.shift) & mask) * 255 / mask;
        };
        const int rows = std::min(24, height - 1), step = std::max(1, int(int64_t(width) * rows * pictures / most));
        double right = 0, down = 0, next = 0, away = 0, points = 0;
        for (int i = 0; i < pictures; ++i) {
            const int64_t picture = i * std::max<int64_t>(count - 1, 1) / pictures;
            for (int k = 0; k < rows; ++k) {
                const int y = int(int64_t(k) * (height - 1) / rows) + (i + k) % std::max(1, (height - 1) / rows);
                for (int x = (i + k) % step; x < width - 1; x += step, ++points) {
                    const double v = value(picture, x, y), other = std::abs(v - value(picture, x, (y + height / 3) % height));
                    right += std::abs(v - value(picture, x + 1, y));
                    down += std::abs(v - value(picture, x, y + 1));
                    next += count > 1 ? std::abs(v - value(picture + 1, x, y)) : other; // nothing speaks for a single picture
                    away += other;
                }
            }
        }
        // Grey pictures in UYVY look like P010 whose lowest bits are always the same
        if (!doubled && (used || (comp.shift > 0 && comp.depth == 10 && (all & 3) == (any & 3) && (any & 3))))
            return result;
        allDoubled = allDoubled && doubled;
        const double weight = double(width) * height;
        around += weight * (right + down + next) / points / 3;
        below += weight * down / points;
        apart += weight * away / points;
        weights += weight;
        spread[size_t(n)] = away / points;
    }
    result.possible = true;
    result.difference = around / weights;
    // There is more to see in the brightness than in the colours. Otherwise they are exchanged.
    if (!(d->flags & AV_PIX_FMT_FLAG_RGB) && std::max(spread[1], spread[2]) > 2 * spread[0] + 0.5)
        result.difference *= 1.5;
    if (allDoubled) // that is no accident
        result.difference *= 0.5;
    result.convincing = below < 0.5 * apart || below / weights < 2;
    return result;
}

XvRawVideo guess(const std::string &file)
{
    const Hints hints = hintsOf(file);
    XvRawVideo out;
    if (hints.frameRate > 0)
        out.frameRate = hints.frameRate;
    std::vector<std::string> names = hints.formats;
    if (names.empty())
        for (const RawFormat &f : formats)
            if (f.guess)
                names.push_back(f.name);
    const auto take = [&](const Size &size, const std::string &format) {
        out.width = size.first;
        out.height = size.second;
        out.pixelFormat = format;
        return out;
    };
    if (hints.sizes.size() == 1 && names.size() == 1)
        return take(hints.sizes[0], names[0]);

    std::vector<Size> sizes = hints.sizes;
    if (sizes.empty())
        sizes.assign(std::begin(usualSizes), std::end(usualSizes));
    std::vector<Candidate> all, fitting;
    int64_t largest = 0;
    for (size_t f = 0; f < names.size(); ++f)
        for (size_t s = 0; s < sizes.size(); ++s)
            if (const int64_t bytes = pictureBytes(sizes[s].first, sizes[s].second, pixelFormat(names[f])); bytes > 0) {
                all.push_back({sizes[s], names[f], bytes, s + 2 * f});
                largest = std::max(largest, bytes);
            }
    const Excerpt excerpt = readExcerpt(file, std::min<int64_t>(3 * largest, 96 << 20)); // two pictures, wherever they begin
    std::erase_if(all, [&](const Candidate &c) { return c.bytes > excerpt.fileSize; });
    std::copy_if(all.begin(), all.end(), std::back_inserter(fitting), [&](const Candidate &c) { return excerpt.fileSize % c.bytes == 0; });
    if (fitting.empty() && !hints.sizes.empty()) // the end can be missing
        fitting = all;
    // First roughly, then the best ones exactly
    for (const int points : {15000, 200000}) {
        std::erase_if(fitting, [&](Candidate &c) {
            const Match m = match(c, excerpt, points);
            c.difference = m.difference;
            return !m.possible || (hints.sizes.empty() && !m.convincing);
        });
        std::stable_sort(fitting.begin(), fitting.end(), [](const Candidate &a, const Candidate &b) { return a.difference < b.difference; });
        fitting.resize(std::min<size_t>(fitting.size(), 6));
    }
    std::stable_sort(fitting.begin(), fitting.end(), [](const Candidate &a, const Candidate &b) { return a.rank < b.rank; });
    const Candidate *best = nullptr;
    for (const Candidate &c : fitting) {
        // Planar pictures look nearly as even when they are read as interleaved ones, but not the other way round
        const bool alike = best && c.size == best->size && c.bytes == best->bytes;
        if (!best || c.difference < (alike ? best->difference * 0.92 : best->difference * 0.98 - 0.02))
            best = &c;
    }
    if (best)
        return take(best->size, best->format);
    if (!hints.sizes.empty())
        return take(hints.sizes[0], names[0]);
    if (!hints.formats.empty())
        out.pixelFormat = names[0];
    return out;
}

} // namespace

bool parseRawVideo(const std::string &url, std::string &file, XvRawVideo &video)
{
    if (url.rfind(scheme, 0) != 0)
        return false;
    auto values = addressValues(url);
    file = values["file"];
    video.width = std::atoi(values["width"].c_str());
    video.height = std::atoi(values["height"].c_str());
    video.pixelFormat = values["format"];
    video.frameRate = toNumber(values["fps"]);
    return true;
}

std::string fileOf(const std::string &url)
{
    std::string file = url;
    XvRawVideo video;
    parseRawVideo(url, file, video);
    return file;
}

AVPixelFormat rawPixelFormat(const XvRawVideo &video) { return pixelFormat(video.pixelFormat); }

AVPixelFormat rawFormatLike(AVPixelFormat source)
{
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(source);
    if (!d)
        return AV_PIX_FMT_YUV420P;
    if (d->flags & AV_PIX_FMT_FLAG_BITSTREAM)
        return AV_PIX_FMT_GRAY8;
    if (isRgb(source) || d->flags & (AV_PIX_FMT_FLAG_BAYER | AV_PIX_FMT_FLAG_FLOAT | AV_PIX_FMT_FLAG_HWACCEL))
        return d->comp[0].depth > 8 ? AV_PIX_FMT_YUV444P10LE : AV_PIX_FMT_YUV444P;
    // "yuvj420p" only differs in the range of its values, which nobody would know later
    if (const std::string name = d->name; name.rfind("yuvj", 0) == 0)
        return av_get_pix_fmt(("yuv" + name.substr(4)).c_str());
    return source;
}

} // namespace xv

// ---- Public functions --------------------------------------------------------------

bool XvIsRawVideo(const std::string &file)
{
    if (file.rfind(xv::scheme, 0) == 0)
        return true;
    const std::string extension = xv::extensionOf(file);
    for (const char *e : {"yuv", "cif", "qcif", "rgb", "i420", "iyuv", "yv12", "nv12", "nv21", "uyvy", "yuyv", "yuy2", "p010"})
        if (extension == e)
            return true;
    return false;
}

std::string XvRawVideoUrl(const std::string &file, const XvRawVideo &video)
{
    return std::string(xv::scheme) + "?width=" + std::to_string(video.width) + "&height=" + std::to_string(video.height) + "&format="
        + xv::encodeAddress(video.pixelFormat) + "&fps=" + xv::number(video.frameRate) + "&file=" + xv::encodeAddress(file);
}

XvRawVideo XvGuessRawVideo(const std::string &file)
{
    xv::initFFmpeg();
    return xv::guess(xv::fileOf(file));
}

std::vector<XvChoice> XvRawFormats()
{
    std::vector<XvChoice> out;
    for (const xv::RawFormat &f : xv::formats)
        if (xv::pixelFormat(f.name) != AV_PIX_FMT_NONE)
            out.push_back({f.name, f.label});
    return out;
}

int64_t XvRawPictureBytes(const XvRawVideo &video)
{
    return xv::pictureBytes(video.width, video.height, xv::rawPixelFormat(video));
}

XvRawVideo XvRawResult(const XvTrack &video, const XvEdit &edit, const XvOutputSettings &output)
{
    const XvPictureSize size = XvResultSize(video, edit, output);
    const AVRational rate = xv::chooseFrameRate(output.video, video.frameRate > 0 ? xv::exactRate(video.frameRate) : AVRational{25, 1}, output.container);
    std::string format = output.video.pixelFormat;
    if (format.empty())
        format = av_get_pix_fmt_name(xv::rawFormatLike(av_get_pix_fmt(video.pixelFormat.c_str())));
    return {size.width, size.height, format, av_q2d(rate)};
}

std::string XvRawVideoName(const XvRawVideo &video)
{
    return std::to_string(video.width) + "x" + std::to_string(video.height) + "_" + xv::number(std::round(video.frameRate * 1000) / 1000) + "fps_" + video.pixelFormat;
}
