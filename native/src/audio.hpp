#pragma once
#include "platform.hpp"

namespace nouva {
// The window only submits intent and reads snapshots. COM device handles,
// discovery and every transport transition belong to the coordinator.
class Audio {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    Audio();
    ~Audio();
    Audio(const Audio&) = delete;
    void update(const Settings&, bool play, bool dim, bool tick,
                SyncMode sync = SyncMode::Off, int markerPercent = 2);
    void refresh();
    void resume();
    void ping(const Id&);
    void testSpeaker(const Settings& draft, const Id&, bool dim);
    void measure();
    void cancelMeasurement();
    Snapshot snapshot() const;
};
}
