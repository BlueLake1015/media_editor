#include "XvCharset.h"

#include "XvFFmpeg.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <iconv.h>
#endif

namespace xv {

namespace {

struct Encoding {
    const char *id, *label;
    unsigned codePage;     // on Windows
    const char *iconvName; // elsewhere
};

constexpr Encoding encodings[] = {
    {"windows-1252", "Western European (Windows-1252)", 1252, "CP1252"},
    {"iso-8859-15", "Western European (ISO 8859-15)", 28605, "ISO-8859-15"},
    {"ibm850", "Western European (DOS 850)", 850, "CP850"},
    {"windows-1250", "Central European (Windows-1250)", 1250, "CP1250"},
    {"iso-8859-2", "Central European (ISO 8859-2)", 28592, "ISO-8859-2"},
    {"ibm852", "Central European (DOS 852)", 852, "CP852"},
    {"windows-1251", "Cyrillic (Windows-1251)", 1251, "CP1251"},
    {"koi8-r", "Cyrillic, Russian (KOI8-R)", 20866, "KOI8-R"},
    {"koi8-u", "Cyrillic, Ukrainian (KOI8-U)", 21866, "KOI8-U"},
    {"ibm866", "Cyrillic (DOS 866)", 866, "CP866"},
    {"windows-1253", "Greek (Windows-1253)", 1253, "CP1253"},
    {"iso-8859-7", "Greek (ISO 8859-7)", 28597, "ISO-8859-7"},
    {"windows-1254", "Turkish (Windows-1254)", 1254, "CP1254"},
    {"windows-1255", "Hebrew (Windows-1255)", 1255, "CP1255"},
    {"windows-1256", "Arabic (Windows-1256)", 1256, "CP1256"},
    {"windows-1257", "Baltic (Windows-1257)", 1257, "CP1257"},
    {"windows-1258", "Vietnamese (Windows-1258)", 1258, "CP1258"},
    {"windows-874", "Thai (Windows-874)", 874, "CP874"},
    {"gb18030", "Chinese, simplified (GB 18030, GBK)", 54936, "GB18030"},
    {"big5", "Chinese, traditional (Big5)", 950, "BIG5"},
    {"shift_jis", "Japanese (Shift JIS)", 932, "CP932"},
    {"euc-jp", "Japanese (EUC-JP)", 20932, "EUC-JP"},
    {"euc-kr", "Korean (EUC-KR, CP949)", 949, "CP949"},
};

#ifndef _WIN32
class Converter {
public:
    explicit Converter(const Encoding &e) : m_iconv(iconv_open("UTF-8", e.iconvName)) {}
    ~Converter()
    {
        if (isValid())
            iconv_close(m_iconv);
    }
    Converter(const Converter &) = delete;
    Converter &operator=(const Converter &) = delete;
    bool isValid() const { return m_iconv != iconv_t(-1); }

    std::string convert(const uint8_t *text, size_t size)
    {
        std::string result;
        char *in = const_cast<char *>(reinterpret_cast<const char *>(text));
        while (size > 0) {
            char part[1024];
            char *out = part;
            size_t room = sizeof part;
            const size_t done = iconv(m_iconv, &in, &size, &out, &room);
            const int error = errno;
            result.append(part, out);
            if (done == size_t(-1) && error != E2BIG) { // no character of this encoding
                result += "\xEF\xBF\xBD";
                ++in;
                --size;
            }
        }
        // Some encodings keep a character back that the next one could change
        char rest[16];
        char *out = rest;
        size_t room = sizeof rest;
        iconv(m_iconv, nullptr, nullptr, &out, &room);
        return result.append(rest, out);
    }

private:
    iconv_t m_iconv;
};
#endif

bool isKnown(const Encoding &e)
{
#ifdef _WIN32
    return IsValidCodePage(e.codePage);
#else
    return Converter(e).isValid();
#endif
}

} // namespace

std::vector<XvChoice> textEncodings()
{
    std::vector<XvChoice> out;
    for (const Encoding &e : encodings)
        if (isKnown(e))
            out.push_back({e.id, e.label});
    return out;
}

bool isUtf8(const uint8_t *text, int size)
{
    int32_t character;
    for (const uint8_t *p = text; p < text + size;)
        if (av_utf8_decode(&character, &p, text + size, 0) < 0)
            return false;
    return true;
}

std::string toUtf8(const std::string &encoding, const uint8_t *text, int size)
{
    if (size <= 0)
        return {};
    for (const Encoding &e : encodings) {
        if (encoding != e.id || !isKnown(e))
            continue;
#ifdef _WIN32
        const char *in = reinterpret_cast<const char *>(text);
        std::wstring wide(size_t(MultiByteToWideChar(e.codePage, 0, in, size, nullptr, 0)), L'\0');
        MultiByteToWideChar(e.codePage, 0, in, size, wide.data(), int(wide.size()));
        std::string result(size_t(WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), nullptr, 0, nullptr, nullptr)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), result.data(), int(result.size()), nullptr, nullptr);
        return result;
#else
        return Converter(e).convert(text, size_t(size));
#endif
    }
    throw Error("Unknown text encoding: " + encoding);
}

} // namespace xv
