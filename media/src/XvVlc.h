#pragma once

// What the parts that use libVLC share

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>

#ifdef _MSC_VER // the headers of libVLC expect it
#include <BaseTsd.h>
typedef SSIZE_T ssize_t;
#endif
#include <vlc/vlc.h>

namespace xv {

struct MediaRelease {
    void operator()(libvlc_media_t *m) const { libvlc_media_release(m); }
};
struct PlayerRelease {
    void operator()(libvlc_media_player_t *p) const { libvlc_media_player_release(p); }
};
using MediaPtr = std::unique_ptr<libvlc_media_t, MediaRelease>;
using PlayerPtr = std::unique_ptr<libvlc_media_player_t, PlayerRelease>;

inline MediaPtr makeMedia(libvlc_instance_t *vlc, const std::string &url)
{
    if (url.find("://") != std::string::npos)
        return MediaPtr(libvlc_media_new_location(vlc, url.c_str()));
#ifdef _WIN32
    std::string path = url;
    std::replace(path.begin(), path.end(), '/', '\\');
#else
    std::error_code ec;
    const std::string path = std::filesystem::absolute(std::filesystem::path(url), ec).string();
#endif
    return MediaPtr(libvlc_media_new_path(vlc, path.c_str()));
}

} // namespace xv
