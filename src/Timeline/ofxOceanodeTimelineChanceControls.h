//
//  ofxOceanodeTimelineChanceControls.h
//  ofxOceanodeTimeline
//
//  A channel track's chance controls: four knobs on its Macro pad (routers
//  in the track's macro, by these names) that the timeline reads at every
//  update, as it reads the Song macro's BPM and Track Switch:
//
//    Chance        the chance of every note of the track's Piano Rolls
//                  (multiplies each note's own probability and what the
//                  chance curve and a Relation leave of it): trigger chance
//    Level Chance  the chance of the track's other lanes (gates, values,
//                  curves: a level held at 1 or resting at 0 for a clip),
//                  multiplied into each lane's own chance, and of a
//                  generator's level shape (Random notes: Shape chance)
//    Relation      how much of the notes' chance the track's Relations can
//                  take (multiplies each lane's Relation amount)
//    Clip Chance   the chance each clip of the track plays at all, notes and
//                  every other lane together (multiplies the clip's own
//                  chance): a chance per phrase, a clip being the phrase
//
//  1 leaves everything as written. Being pins of a macro they take cables
//  and automation like any other.
//
//  The values live here, outside the timeline's data: one snapshot for the
//  process, published by the primary timeline's update and read by every
//  evaluation (its engines too). `serial` moves when a value does, so what
//  playback remembers of its rolls is dropped (PlaybackState::chanceSerial).
//  Tracks by the node they play (canvas and source), lanes by id. Header only.
//

#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace ofxOceanodeTimelineChanceControls {

constexpr const char* kChance = "Chance";
constexpr const char* kLevelChance = "Level Chance";
constexpr const char* kRelation = "Relation";
constexpr const char* kClipChance = "Clip Chance";

struct Values {
    float chance = 1.0f, level = 1.0f, relation = 1.0f, clip = 1.0f;
    bool neutral() const { return chance >= 1.0f && level >= 1.0f && relation >= 1.0f && clip >= 1.0f; }
    bool operator==(const Values& other) const { return chance == other.chance && level == other.level && relation == other.relation && clip == other.clip; }
};
struct Snapshot {
    std::unordered_map<std::string, Values> tracks;      // by trackKey
    std::unordered_map<std::string, float> valueLanes;   // Level Chance of a lane that is not notes, by lane id
    std::unordered_map<std::string, float> noteLanes;    // Level Chance of a Piano Roll lane (its level shape), by lane id
    std::unordered_map<std::string, float> clips;        // Clip Chance, by clip id
    uint64_t serial = 0;
};
// A channel track, by what it plays.
inline std::string trackKey(const std::string& channelCanvas, const std::string& channelSource) {
    return channelCanvas + "::" + channelSource;
}

inline std::shared_ptr<const Snapshot>& slot() {
    static std::shared_ptr<const Snapshot> current = std::make_shared<Snapshot>();
    return current;
}
inline std::shared_ptr<const Snapshot> current() { return std::atomic_load(&slot()); }
inline uint64_t serial() { return current()->serial; }

// The update's values; true when any changed (the serial moved).
inline bool publish(std::unordered_map<std::string, Values> tracks, std::unordered_map<std::string, float> valueLanes,
                    std::unordered_map<std::string, float> noteLanes, std::unordered_map<std::string, float> clips = {}) {
    const auto before = current();
    if(before->tracks == tracks && before->valueLanes == valueLanes && before->noteLanes == noteLanes && before->clips == clips) return false;
    auto next = std::make_shared<Snapshot>();
    next->tracks = std::move(tracks);
    next->valueLanes = std::move(valueLanes);
    next->noteLanes = std::move(noteLanes);
    next->clips = std::move(clips);
    next->serial = before->serial + 1;
    std::atomic_store(&slot(), std::shared_ptr<const Snapshot>(std::move(next)));
    return true;
}
inline void clear() { publish({}, {}, {}, {}); }

inline Values of(const std::string& channelCanvas, const std::string& channelSource) {
    if(channelSource.empty()) return {};
    const auto snapshot = current();
    if(snapshot->tracks.empty()) return {};
    const auto found = snapshot->tracks.find(trackKey(channelCanvas, channelSource));
    return found == snapshot->tracks.end() ? Values() : found->second;
}
inline float valueLane(const std::string& laneId) {
    const auto snapshot = current();
    if(snapshot->valueLanes.empty()) return 1.0f;
    const auto found = snapshot->valueLanes.find(laneId);
    return found == snapshot->valueLanes.end() ? 1.0f : found->second;
}
inline float noteLane(const std::string& laneId) {
    const auto snapshot = current();
    if(snapshot->noteLanes.empty()) return 1.0f;
    const auto found = snapshot->noteLanes.find(laneId);
    return found == snapshot->noteLanes.end() ? 1.0f : found->second;
}
inline float clip(const std::string& clipId) {
    const auto snapshot = current();
    if(snapshot->clips.empty()) return 1.0f;
    const auto found = snapshot->clips.find(clipId);
    return found == snapshot->clips.end() ? 1.0f : found->second;
}
inline float unit(float value) { return std::isfinite(value) ? (value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value) : 1.0f; }

}  // namespace ofxOceanodeTimelineChanceControls
