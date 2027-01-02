//
//  ofxOceanodeTimelineMuteTracks.inl
//  ofxOceanodeTimeline
//
//  Mute Tracks (ofxOceanodeTimelineTrack::isMuteTrack): gates drawn on a
//  track that silence other tracks' mixer strips while they are on.
//  Part of ofxOceanodeTimelineMacroSequences.cpp (beside the channel
//  lookups), included at its end. Not compiled on its own.
//
//  The saved track holds its rule (muteAll, muteTracks, muteGlideMs) and its
//  clips, one Toggle lane each, with no bindings. An engine's played copy is
//  where it gets them (bindMuteTracks, from syncPlayer): one per target strip's
//  mute gate, the audio-graph provider's stripMuteGate (Mixer Pro: a hidden,
//  never saved parameter that takes timestamped values), in Max mode so
//  several Mute Tracks on one strip add up as OR. From there it is ordinary
//  automation: the scheduler sends each block's edges ahead, stamped, with
//  the Box notes; corrections, loop wraps and latency work as for any lane.
//  The copy's track latency is its own minus the glide, so a fade out ends
//  on the block's start (a hit there is already silent) and a fade in ends
//  on its end (the next hit's attack is whole). Outside its clips, stopped,
//  or muted, the gates rest at 0 (zeroWhenInactiveBindingsCache).
//
//  Doing it in the copy keeps every edit of the rule and every strip move
//  out of the saved data and its undo: the strips are found again from the
//  patch (muteTracksSignature follows them), and a strip no Mute Track
//  drives any more stays bound in the copy, resting open (a dropped binding
//  would leave its value: closed, if it went mid-block).
//

namespace {
// A Mute or an FX Track's rule (ofxOceanodeTimelineTrack::muteAll / muteTracks,
// fxAll / fxTracks): with `all`, every channel track except those listed;
// else only the listed ones. A listed plain folder stands for the channel
// tracks in it; a return or a group's bus is in only when listed itself.
// One implementation for both kinds: `targetable` says what each can target.
using TrackRuleTargetable = bool (*)(const ofxOceanodeTimelineTrack&);

bool ruleListed(const std::vector<std::string>& list, const std::string& id) {
    return std::find(list.begin(), list.end(), id) != list.end();
}

bool ruleTargets(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& owner, bool all,
                 const std::vector<std::string>& list, const ofxOceanodeTimelineTrack& candidate, TrackRuleTargetable targetable) {
    if(&owner == &candidate || !targetable(candidate)) return false;
    // A return, a group's bus: only when listed (they keep ringing otherwise).
    if(candidate.isMixerTrack()) return ruleListed(list, candidate.id);
    if(!candidate.isChannelTrack()) return false;   // (a plain folder stands for its channel tracks)
    // Listed, or in a listed plain folder.
    bool listed = ruleListed(list, candidate.id);
    size_t steps = 0;
    for(const auto* folder = sequence.parentOf(candidate); !listed && folder != nullptr && steps <= sequence.tracks.size();
        folder = sequence.parentOf(*folder), ++steps)
        listed = !folder->isMixerTrack() && ruleListed(list, folder->id);
    return all ? !listed : listed;
}

// `candidate` in or out of the rule, every other track staying where it is.
// True when the list changed.
bool ruleSetTarget(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& owner, bool all,
                   std::vector<std::string>& list, const ofxOceanodeTimelineTrack& candidate, bool on, TrackRuleTargetable targetable) {
    auto setListed = [&](const std::string& id, bool listed) {
        list.erase(std::remove(list.begin(), list.end(), id), list.end());
        if(listed) list.push_back(id);
    };
    auto targets = [&](const ofxOceanodeTimelineTrack& track) { return ruleTargets(sequence, owner, all, list, track, targetable); };
    // A return, a group or a plain folder: listed means in (a folder: its
    // channel tracks out, with All).
    if(!candidate.isChannelTrack()) {
        const bool listed = ruleListed(list, candidate.id);
        const bool wantListed = all && candidate.isFolder && !candidate.isMixerTrack() ? !on : on;
        if(listed == wantListed) return false;
        setListed(candidate.id, wantListed);
        return true;
    }
    if(targets(candidate) == on) return false;
    // A listed folder around it decides for it: the folder leaves the list,
    // its other tracks keep what they had.
    for(const auto* folder = sequence.parentOf(candidate); folder != nullptr; folder = sequence.parentOf(*folder)) {
        if(folder->isMixerTrack() || !ruleListed(list, folder->id)) continue;
        std::vector<std::pair<const ofxOceanodeTimelineTrack*, bool>> inside;
        for(const auto& other : sequence.tracks) {
            if(!other.isChannelTrack() || &other == &candidate) continue;
            for(const auto* up = sequence.parentOf(other); up != nullptr; up = sequence.parentOf(*up))
                if(up == folder) { inside.emplace_back(&other, targets(other)); break; }
        }
        setListed(folder->id, false);
        for(const auto& [other, was] : inside)
            if(targets(*other) != was) setListed(other->id, !ruleListed(list, other->id));
    }
    if(targets(candidate) != on) setListed(candidate.id, !ruleListed(list, candidate.id));
    return true;
}

// The list for the other mode, the same tracks staying targeted (folders are
// spelled out as their tracks).
std::vector<std::string> ruleListForMode(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& owner, bool all,
                                         const std::vector<std::string>& list, bool newAll, TrackRuleTargetable targetable) {
    std::vector<std::string> rewritten;
    for(const auto& track : sequence.tracks) {
        const bool on = ruleTargets(sequence, owner, all, list, track, targetable);
        if(track.isMixerTrack()) { if(on) rewritten.push_back(track.id); continue; }
        if(!track.isChannelTrack()) continue;
        if(newAll ? !on : on) rewritten.push_back(track.id);
    }
    return rewritten;
}
}

// The fade of a Turns region's Mixer solo at each change of floor: short
// enough to read as a cut, long enough not to click.
static constexpr float kTurnSoloGlideMs = 3.0f;

bool ofxOceanodeTimelineManager::muteTrackTargetable(const ofxOceanodeTimelineTrack& candidate) {
    if(candidate.isMuteTrack) return false;
    if(candidate.isChannelTrack()) return true;
    if(candidate.isMixerTrack()) return candidate.mixerRole != "master";
    return candidate.isFolder;
}

bool ofxOceanodeTimelineManager::muteTrackTargets(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& mute,
                                                  const ofxOceanodeTimelineTrack& candidate) {
    return mute.isMuteTrack && ruleTargets(sequence, mute, mute.muteAll, mute.muteTracks, candidate, &muteTrackTargetable);
}

std::string ofxOceanodeTimelineManager::createMuteTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName) {
    if(!isLiveSequence(sequence)) return std::string();
    const auto trackId = createTrack(sequence, requestedName);
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return std::string();
    track->isMuteTrack = true;
    track->muteAll = true;
    track->color = ofColor(90, 90, 98, 255);
    invalidateEvaluationIndexes();
    return trackId;
}

bool ofxOceanodeTimelineManager::setMuteTrackTarget(ofxOceanodeTimelineSequence& sequence, const std::string& muteId,
                                                    const std::string& candidateId, bool on) {
    auto* mute = getTrack(sequence, muteId);
    const auto* candidate = getTrack(sequence, candidateId);
    if(mute == nullptr || !mute->isMuteTrack || candidate == nullptr || !muteTrackTargetable(*candidate)) return false;
    if(!ruleSetTarget(sequence, *mute, mute->muteAll, mute->muteTracks, *candidate, on, &muteTrackTargetable)) return false;
    invalidateEvaluationIndexes();
    return true;
}

bool ofxOceanodeTimelineManager::setMuteTrackAll(ofxOceanodeTimelineSequence& sequence, const std::string& muteId, bool all) {
    auto* mute = getTrack(sequence, muteId);
    if(mute == nullptr || !mute->isMuteTrack || mute->muteAll == all) return false;
    // The same tracks stay targeted: the list is rewritten for the new mode.
    mute->muteTracks = ruleListForMode(sequence, *mute, mute->muteAll, mute->muteTracks, all, &muteTrackTargetable);
    mute->muteAll = all;
    invalidateEvaluationIndexes();
    return true;
}

bool ofxOceanodeTimelineManager::setMuteTrackGlide(ofxOceanodeTimelineSequence& sequence, const std::string& muteId, float milliseconds) {
    auto* mute = getTrack(sequence, muteId);
    milliseconds = ofClamp(milliseconds, 0.0f, 100.0f);
    if(mute == nullptr || !mute->isMuteTrack || std::abs(mute->muteGlideMs - milliseconds) < 1e-4f) return false;
    mute->muteGlideMs = milliseconds;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

std::vector<ofxOceanodeTimelineManager::MuteTarget> ofxOceanodeTimelineManager::muteStripsOf(
        const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& mute) const {
    std::vector<MuteTarget> strips;
    if(!mute.isMuteTrack || container == nullptr) return strips;
    for(const auto& track : sequence.tracks) {
        if(!muteTrackTargets(sequence, mute, track)) continue;
        MuteTarget target;
        if(track.isChannelTrack()) {
            auto* node = channelNode(track);
            if(node == nullptr) continue;
            target.mixer = channelMixerOf(*node);
            target.index = channelStripOf(*node);
        } else {
            target.mixer = mixerOf(track);
            target.kind = mixerKind(track);
            target.index = mixerIndexOf(track);
        }
        if(target.mixer == nullptr || target.index < 0 || target.kind < 0 || target.kind > 2) continue;
        // Two tracks on one strip (a hand-patched merge): one.
        if(std::any_of(strips.begin(), strips.end(), [&](const auto& t) {
            return t.mixer == target.mixer && t.kind == target.kind && t.index == target.index;
        })) continue;
        strips.push_back(std::move(target));
    }
    return strips;
}

std::vector<ofxOceanodeTimelineManager::MuteTarget> ofxOceanodeTimelineManager::muteTargetsOf(
        const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& mute) const {
    std::vector<MuteTarget> targets;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) return targets;
    const auto resolver = resolverFor(sequence);
    for(auto& target : muteStripsOf(sequence, mute)) {
        // (Made on demand by the mixer: only here, in the update, never while drawing.)
        auto* gate = provider->stripMuteGate(*target.mixer, target.kind, target.index);
        if(gate == nullptr) continue;
        target.path = resolver.pathOf(*gate);
        if(target.path.empty()) target.path = resolver.outsidePathOf(*gate);
        if(target.path.empty()) continue;
        targets.push_back(std::move(target));
    }
    return targets;
}

std::vector<std::pair<std::string, ofxOceanodeTimelineManager::MuteTarget>> ofxOceanodeTimelineManager::turnSoloStripsOf(
        const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTurn& turn) const {
    std::vector<std::pair<std::string, MuteTarget>> strips;
    if(!turn.mixerSolo || container == nullptr) return strips;
    for(const auto& entry : turn.weights) {
        const auto* track = getTrack(sequence, entry.first);
        if(track == nullptr || !track->isChannelTrack()) continue;
        auto* node = channelNode(*track);
        if(node == nullptr) continue;
        MuteTarget target;
        target.mixer = channelMixerOf(*node);
        target.index = channelStripOf(*node);
        if(target.mixer == nullptr || target.index < 0) continue;
        // Two listed tracks on one strip (a hand-patched merge) cannot be told apart there: the first one's turn decides.
        if(std::any_of(strips.begin(), strips.end(), [&](const auto& s) {
            return s.second.mixer == target.mixer && s.second.kind == target.kind && s.second.index == target.index;
        })) continue;
        strips.emplace_back(entry.first, std::move(target));
    }
    return strips;
}

int ofxOceanodeTimelineManager::muteTrackStripCount(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& mute,
                                                    int* missing) const {
    int targeted = 0;
    for(const auto& track : sequence.tracks)
        if(muteTrackTargets(sequence, mute, track) && !track.isFolder) ++targeted;
    const int found = static_cast<int>(muteStripsOf(sequence, mute).size());
    if(missing != nullptr) *missing = std::max(0, targeted - found);
    return found;
}

uint64_t ofxOceanodeTimelineManager::muteTracksSignature(const ofxOceanodeTimelineSequence& sequence) const {
    const auto driven = muteGatesDriven.find(&sequence);
    const size_t released = driven == muteGatesDriven.end() ? 0 : driven->second.size();
    const bool turnSolos = std::any_of(sequence.turns.regions.begin(), sequence.turns.regions.end(), [](const auto& turn) { return turn.mixerSolo; });
    if(!turnSolos && std::none_of(sequence.tracks.begin(), sequence.tracks.end(), [](const auto& track) { return track.isMuteTrack; }))
        return released == 0 ? 0 : static_cast<uint64_t>(released) * 4 + 1;
    uint64_t hash = 1469598103934665603ULL ^ static_cast<uint64_t>(released);
    auto mix = [&hash](const std::string& text) {
        for(unsigned char ch : text) { hash ^= ch; hash *= 1099511628211ULL; }
        hash ^= 0xff; hash *= 1099511628211ULL;
    };
    for(const auto& track : sequence.tracks) {
        if(!track.isMuteTrack) continue;
        mix(track.id);
        // The strips, not their gates' paths (no strings each frame). (A new
        // mixer, after a load, takes the glides again.)
        for(const auto& strip : muteStripsOf(sequence, track)) {
            hash ^= static_cast<uint64_t>(reinterpret_cast<uintptr_t>(strip.mixer)); hash *= 1099511628211ULL;
            hash ^= static_cast<uint64_t>(strip.kind * 4096 + strip.index + 1); hash *= 1099511628211ULL;
        }
    }
    // The Turns regions with Mixer solo: their tracks' strips.
    for(const auto& turn : sequence.turns.regions) {
        if(!turn.mixerSolo) continue;
        mix(turn.id);
        for(const auto& [trackId, strip] : turnSoloStripsOf(sequence, turn)) {
            mix(trackId);
            hash ^= static_cast<uint64_t>(reinterpret_cast<uintptr_t>(strip.mixer)); hash *= 1099511628211ULL;
            hash ^= static_cast<uint64_t>(strip.kind * 4096 + strip.index + 1); hash *= 1099511628211ULL;
        }
    }
    return hash | 2;
}

void ofxOceanodeTimelineManager::bindMuteTracks(ofxOceanodeTimelineSequence& copy, const ofxOceanodeTimelineSequence& source) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    std::set<std::string> driven;                                  // as the source keeps paths
    std::map<std::string, std::pair<MuteTarget, float>> glides;    // path -> strip, longest glide
    auto gateBinding = [](const std::string& id, const std::string& path) {
        ofxOceanodeTimelineParameterBinding binding;
        binding.id = id;
        binding.parameterPath = path;
        binding.valueType = typeid(float).name();
        binding.defaultValue = "0";
        binding.mode = ofxOceanodeTimelineAutomationMode::Max;
        binding.laneType = ofxOceanodeTimelineLaneType::MultiGate;
        return binding;
    };
    for(size_t i = 0; i < source.tracks.size() && i < copy.tracks.size(); ++i) {
        const auto& mute = source.tracks[i];
        if(!mute.isMuteTrack) continue;
        auto& played = copy.tracks[i];
        played.bindings.clear();
        played.noteGroups.clear();
        for(const auto& target : muteTargetsOf(source, mute)) {
            played.bindings.push_back(gateBinding(mute.id + "#mute" + std::to_string(played.bindings.size() + 1), target.path));
            driven.insert(target.path);
            auto& glide = glides[target.path];
            if(glide.first.mixer == nullptr || mute.muteGlideMs > glide.second) glide = {target, mute.muteGlideMs};
        }
        std::vector<std::string> ids;
        for(const auto& binding : played.bindings) ids.push_back(binding.id);
        for(auto& clip : played.clips)
            for(auto& lane : clip.lanes) {
                if(lane.type != ofxOceanodeTimelineLaneType::MultiGate) { lane.bindingIds.clear(); continue; }
                lane.bindingIds = ids;
                lane.hiddenBindingIds.clear();
                lane.multiRowCount = 1;
                if(lane.multiGateRows.empty()) lane.multiGateRows.resize(1);
            }
        // The fades end on the blocks' edges (see the top of this file).
        played.latencyOffsetMs = ofClamp(mute.latencyOffsetMs - mute.muteGlideMs, -kMaxTrackLatencyOffsetMs, kMaxTrackLatencyOffsetMs);
    }
    // A Turns region with Mixer solo: one track of the copy per listed track,
    // with one clip over the region and one gate lane on that track's strip
    // gate, closed while the track is without the floor (turnSoloSilences:
    // the same draw its notes are held back by). Max mode, like a Mute
    // Track's: the two add up as OR on a strip. Only the copy has them.
    if(provider != nullptr) {
        const auto resolver = resolverFor(source);
        for(const auto& turn : source.turns.regions) {
            if(!turn.mixerSolo) continue;
            for(auto& [trackId, target] : turnSoloStripsOf(source, turn)) {
                auto* gate = provider->stripMuteGate(*target.mixer, target.kind, target.index);
                if(gate == nullptr) continue;
                target.path = resolver.pathOf(*gate);
                if(target.path.empty()) target.path = resolver.outsidePathOf(*gate);
                if(target.path.empty()) continue;
                ofxOceanodeTimelineTrack solo;
                solo.id = "~turnSolo#" + turn.id + "#" + trackId;
                solo.name = "Turns solo";
                solo.isMuteTrack = true;
                solo.bindings.push_back(gateBinding(solo.id + "#mute", target.path));
                ofxOceanodeTimelineClip clip;
                clip.id = solo.id + "#clip";
                clip.startBeat = turn.startBeat;
                clip.durationBeats = turn.durationBeats;
                clip.contentDurationBeats = turn.durationBeats;   // (its source beats are the region's own)
                clip.repeatContent = false;
                ofxOceanodeTimelineLane lane;
                lane.id = solo.id + "#lane";
                lane.name = "Solo";
                lane.type = ofxOceanodeTimelineLaneType::MultiGate;
                lane.bindingIds = {solo.bindings.front().id};
                lane.multiRowCount = 1;
                lane.multiGateRows.resize(1);
                lane.turnSoloId = turn.id;
                lane.turnSoloTrack = trackId;
                clip.lanes.push_back(std::move(lane));
                solo.clips.push_back(std::move(clip));
                // The fades end on the steps (as a Mute Track's do on its blocks' edges).
                // (A control block more: the glide starts up to 1.5 ms after its message, and a kick's first
                // millisecond was still fading in.)
                solo.latencyOffsetMs = -(kTurnSoloGlideMs + 1.5f);
                driven.insert(target.path);
                auto& glide = glides[target.path];
                if(glide.first.mixer == nullptr || kTurnSoloGlideMs > glide.second) glide = {target, kTurnSoloGlideMs};
                copy.tracks.push_back(std::move(solo));
            }
        }
    }
    if(provider != nullptr)
        for(const auto& [path, glide] : glides)
            provider->setStripMuteGlide(*glide.first.mixer, glide.first.kind, glide.first.index, glide.second);
    // A gate this timeline drove and no Mute Track drives now (untargeted, or
    // its track deleted) stays bound, to a track of the copy with no clips:
    // it rests open (0) like any gate outside its clips, through the
    // scheduler. (Dropped, the scheduler's correction would land on the
    // value in effect: closed, mid-block.)
    auto& ever = muteGatesDriven[&source];
    ever.insert(driven.begin(), driven.end());
    ofxOceanodeTimelineTrack rest;
    rest.id = "~muteRest";
    rest.name = "Mute (released)";
    rest.isMuteTrack = true;
    for(const auto& path : ever)
        if(driven.count(path) == 0) rest.bindings.push_back(gateBinding("~muteRest#" + std::to_string(rest.bindings.size() + 1), path));
    if(!rest.bindings.empty()) copy.tracks.push_back(std::move(rest));
    if(ever.empty()) muteGatesDriven.erase(&source);
}
