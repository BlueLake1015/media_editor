#pragma once

#include "XvExport.h"

#include <memory>
#include <string>
#include <vector>

// Plays the sound of a file through the loudspeakers, to listen to it before it is converted. libVLC does
// this; MIDI files are played with the sound bank of XvMidi.h. To be used from one thread.
class XV_API XvPlayer {
public:
    enum class State { Stopped, Playing, Paused, Failed };

    // `options` are more ones of libVLC such as "--aout=adummy"
    explicit XvPlayer(std::vector<std::string> options = {});
    ~XvPlayer();
    XvPlayer(const XvPlayer &) = delete;
    XvPlayer &operator=(const XvPlayer &) = delete;

    void open(const std::string &url); // ends what is playing
    void play();                       // from position()
    void pause();
    void stop(); // the position is 0 again, as at the end of the file
    void seek(double seconds);
    void setVolume(int percent);

    State state();
    double position(); // seconds
    double duration(); // seconds, 0 if unknown
    std::string error() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
