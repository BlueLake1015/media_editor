#pragma once

#include "XvPreview.h"
#include "XvSettings.h"

#include <functional>
#include <memory>

struct XvInput {
    std::string url;
    XvBackend backend = XvBackend::Auto;
    XvEdit edit;
    std::vector<int> tracks; // XvTrack::index; empty: the best video, all audio and subtitle tracks
    // Of its subtitles, from XvCatalog::textEncodings(). Empty: UTF-8, and Windows-1252 for what is not UTF-8
    std::string textEncoding;
};

enum class XvMerge {
    Join,    // one after another. They can differ in every respect unless XvCopy is used.
    Combine, // at the same time: the video of one file with audio or subtitles of others
};

struct XvJob {
    std::vector<XvInput> inputs; // more than one: merged
    XvMerge merge = XvMerge::Join;
    XvOutputSettings output;
    std::string outputPath; // is overwritten
};

struct XvProgress {
    double fraction = 0;  // 0 to 1, -1 if the duration is unknown
    double position = 0;  // seconds of the result
    double speed = 0;     // 2 = twice as fast as playing
    double framesPerSecond = 0;
    double remaining = -1; // seconds, -1 if unknown
    int64_t bytes = 0;
    int pass = 1, passes = 1;
};

enum class XvResult { Done, Cancelled, Failed };

class XV_API XvTranscoder {
public:
    explicit XvTranscoder(XvJob job);
    ~XvTranscoder();
    XvTranscoder(const XvTranscoder &) = delete;
    XvTranscoder &operator=(const XvTranscoder &) = delete;

    // Blocks until the job is finished and calls back about five times a second. An unfinished
    // output file is deleted. May be called once. `picture` gets what is being encoded, scaled down and
    // up to ten times a second, from another thread.
    XvResult run(const std::function<void(const XvProgress &)> &progress = {}, const std::function<void(const XvImage &)> &picture = {});

    // From any thread
    void cancel();
    void setPaused(bool paused);
    // Ends the sources here, as if they were over: run() completes the file with what there is and
    // returns Done. This is how a live stream is recorded. Like cancel() as long as there is nothing to
    // keep, which includes the first of two passes.
    void finish();

    // After run()
    std::string error() const;
    std::vector<std::string> warnings() const; // tracks that had to be left out, ...

    class Impl; // private to the library
private:
    std::unique_ptr<Impl> d;
};
