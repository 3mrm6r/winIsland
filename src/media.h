// Now playing via Windows Global System Media Transport Controls (Spotify, browsers, any app)
#pragma once
#include "common.h"

struct MediaInfo {
    bool has = false;
    bool playing = false;
    bool canPrev = false, canNext = false, canSeek = false;
    std::wstring title, artist, app, aumid;
    double posSec = 0, durSec = 0;
    ULONGLONG sampleTick = 0;  // GetTickCount64 when posSec was sampled
    uint64_t artVersion = 0;
    std::vector<uint32_t> art;  // premultiplied BGRA, artSize x artSize
    int artSize = 0;
    uint32_t artColor = 0x30d158;  // average color of the artwork (for the visualizer)

    double Position() const {
        double p = posSec + (playing ? (GetTickCount64() - sampleTick) / 1000.0 : 0);
        return durSec > 0 ? (p > durSec ? durSec : p) : p;
    }
};

class Media {
public:
    void Start(HWND notify, Worker* worker);
    // Copies the current info; the artwork pixels are only copied when withArt is true.
    MediaInfo Snapshot(bool withArt);
    void PlayPause();
    void Next();
    void Prev();  // previous track; restarts the song when the app has no "previous" (e.g. a single YouTube video)
    void Seek(double seconds);

private:
    struct Impl;
    Impl* impl_ = nullptr;
};
