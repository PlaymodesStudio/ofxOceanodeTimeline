//
//  ofxOceanodeTimelineLiveInput.inl
//  ofxOceanodeTimeline
//
//  Live input (ofxOceanodeTimelineLiveInput.h): a keyboard plays and records
//  channel tracks.
//  Part of ofxOceanodeTimelineMacroSequences.cpp (it uses that file's
//  includes and helpers), included from it. Not compiled on its own.
//

// ---- Live input: a keyboard plays and records channel tracks ----

void ofxOceanodeTimelineManager::setLiveTrack(const TimelineRef& ref, const std::string& trackId) {
    liveRef = normalizedRef(ref);
    liveTrackId = trackId;
}

bool ofxOceanodeTimelineManager::isTrackArmed(const TimelineRef& ref, const std::string& trackId) const {
    return armedTracks.count(liveKey(normalizedRef(ref), trackId)) > 0;
}

void ofxOceanodeTimelineManager::setTrackArmed(const TimelineRef& ref, const std::string& trackId, bool armed) {
    const auto key = liveKey(normalizedRef(ref), trackId);
    if(armed) armedTracks.insert(key);
    else armedTracks.erase(key);
}

void ofxOceanodeTimelineManager::setRecording(bool on) {
    recording = on;   // (takes are committed at the next update once it is off)
}

bool ofxOceanodeTimelineManager::isLivePlaying(const TimelineRef& ref, const std::string& trackId) const {
    const auto found = liveTracks.find(liveKey(normalizedRef(ref), trackId));
    if(found == liveTracks.end()) return false;
    return std::any_of(found->second.slots.begin(), found->second.slots.end(), [](int note) { return note >= 0; });
}

bool ofxOceanodeTimelineManager::timelinePlaying(const TimelineRef& ref) const {
    const auto transport = transportFor(ref);
    return transport != nullptr && transport->getState().isPlaying;
}

namespace {
// A track's notes inputs (its first note group's), and how many voices it has.
struct LiveTargets {
    ofxOceanodeAbstractParameter *pitch = nullptr, *gate = nullptr, *velocity = nullptr;
    int voices = 0;
};
bool floats(ofxOceanodeAbstractParameter* parameter) {
    return parameter != nullptr && parameter->valueType() == typeid(std::vector<float>).name();
}
}

void ofxOceanodeTimelineManager::liveNoteOn(LiveTrack& target, int pitch, float velocity) {
    auto* sequence = timelineFor(target.ref);
    const auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, target.trackId);
    if(track == nullptr || track->noteGroups.empty() || container == nullptr) return;
    const auto& group = track->noteGroups.front();
    auto bound = [&](const std::string& id) -> ofxOceanodeAbstractParameter* {
        if(id.empty()) return nullptr;
        for(const auto& binding : track->bindings)
            if(binding.id == id && !binding.parameterPath.empty()) return container->findTimelineParameter(binding.parameterPath);
        return nullptr;
    };
    LiveTargets to;
    to.gate = bound(group.gateBindingId);
    to.pitch = bound(group.pitchBindingId);
    to.velocity = bound(group.velocityBindingId);
    if(!floats(to.gate)) return;
    if(!floats(to.pitch)) to.pitch = nullptr;
    if(!floats(to.velocity)) to.velocity = nullptr;
    to.voices = group.voices;
    if(to.voices <= 0) {
        ofxOceanodeTimelineInstrument instrument;
        if(auto* node = to.gate->getNodeModel(); node != nullptr && node->getTimelineInstrument(instrument) && instrument.voices > 0)
            to.voices = instrument.voices;
    }
    auto& gate = to.gate->cast<std::vector<float>>().getParameter();
    if(to.voices <= 0) to.voices = std::max<int>(1, static_cast<int>(gate.get().size()));
    // (Voices past a smaller count let go of what they held.)
    for(size_t v = static_cast<size_t>(to.voices); v < target.written.size(); ++v)
        for(const void* input : target.written[v]) if(input != nullptr) ofxOceanodeTimelineLiveOverlay::clear(input, static_cast<int>(v));
    target.slots.resize(to.voices, -1);
    target.ages.resize(to.voices, 0);
    target.written.resize(to.voices, {nullptr, nullptr, nullptr});
    auto gates = gate.get();
    gates.resize(std::max<size_t>(gates.size(), to.voices), 0.0f);
    // The same note again: its voice closes first, so it starts anew.
    bool closed = false;
    for(int v = 0; v < to.voices; ++v)
        if(target.slots[v] == pitch) { gates[v] = 0.0f; target.slots[v] = -1; closed = true; }
    // A free voice, from the top (the timeline's notes take them from the
    // bottom); else the oldest held.
    int slot = -1;
    for(int v = to.voices - 1; v >= 0 && slot < 0; --v) if(target.slots[v] < 0) slot = v;
    if(slot < 0) {
        slot = 0;
        for(int v = 1; v < to.voices; ++v) if(target.ages[v] < target.ages[slot]) slot = v;
        if(gates[slot] != 0.0f) { gates[slot] = 0.0f; closed = true; }
    }
    if(closed) gate.set(gates);
    if(to.pitch != nullptr) {
        auto& p = to.pitch->cast<std::vector<float>>().getParameter();
        auto values = p.get();
        values.resize(std::max<size_t>(values.size(), to.voices), 60.0f);
        values[slot] = static_cast<float>(pitch);
        p.set(values);
    }
    if(to.velocity != nullptr) {
        auto& p = to.velocity->cast<std::vector<float>>().getParameter();
        auto values = p.get();
        values.resize(std::max<size_t>(values.size(), to.voices), 0.0f);
        values[slot] = velocity;
        p.set(values);
    }
    gates[slot] = to.velocity != nullptr ? 1.0f : velocity;
    // Kept in the timeline's own writes while it plays.
    ofxOceanodeTimelineLiveOverlay::set(to.gate, slot, gates[slot]);
    if(to.pitch != nullptr) ofxOceanodeTimelineLiveOverlay::set(to.pitch, slot, static_cast<float>(pitch));
    if(to.velocity != nullptr) ofxOceanodeTimelineLiveOverlay::set(to.velocity, slot, velocity);
    gate.set(gates);
    target.slots[slot] = pitch;
    target.ages[slot] = ++liveClock;
    target.written[slot] = {to.gate, to.pitch, to.velocity};
}

void ofxOceanodeTimelineManager::liveNoteOff(LiveTrack& target, int pitch) {
    auto* sequence = timelineFor(target.ref);
    const auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, target.trackId);
    ofxOceanodeAbstractParameter* gate = nullptr;
    if(track != nullptr && !track->noteGroups.empty() && container != nullptr)
        for(const auto& binding : track->bindings)
            if(binding.id == track->noteGroups.front().gateBindingId && !binding.parameterPath.empty())
                gate = container->findTimelineParameter(binding.parameterPath);
    ofxOceanodeAbstractParameter *pitchInput = nullptr, *velocityInput = nullptr;
    if(track != nullptr && !track->noteGroups.empty() && container != nullptr)
        for(const auto& binding : track->bindings) {
            if(binding.parameterPath.empty()) continue;
            if(binding.id == track->noteGroups.front().pitchBindingId) pitchInput = container->findTimelineParameter(binding.parameterPath);
            if(binding.id == track->noteGroups.front().velocityBindingId) velocityInput = container->findTimelineParameter(binding.parameterPath);
        }
    bool any = false;
    std::vector<float> gates;
    if(floats(gate)) gates = gate->cast<std::vector<float>>().getParameter().get();
    for(size_t v = 0; v < target.slots.size(); ++v) {
        if(target.slots[v] != pitch) continue;
        target.slots[v] = -1;
        // The voice is the timeline's again: its gate, pitch and velocity
        // (as found now, and as written at its note-on).
        for(auto* input : {gate, pitchInput, velocityInput})
            if(input != nullptr) ofxOceanodeTimelineLiveOverlay::clear(input, static_cast<int>(v));
        if(v < target.written.size()) {
            for(const void* input : target.written[v]) if(input != nullptr) ofxOceanodeTimelineLiveOverlay::clear(input, static_cast<int>(v));
            target.written[v] = {nullptr, nullptr, nullptr};
        }
        if(v < gates.size()) { gates[v] = 0.0f; any = true; }
    }
    if(any) gate->cast<std::vector<float>>().getParameter().set(gates);
    captureLive(target.ref, target.trackId, pitch, 0.0f, false);
}

void ofxOceanodeTimelineManager::captureLive(const TimelineRef& ref, const std::string& trackId, int pitch, float velocity, bool on) {
    const auto key = liveKey(ref, trackId);
    double beat = 0.0;
    if(!recording || armedTracks.count(key) == 0 || !timelinePlaying(ref) || !timelinePlayheadBeat(ref, beat)) {
        // A note held when Record went off still ends in its take.
        auto found = takes.find(key);
        if(on || found == takes.end() || found->second.open.count(pitch) == 0 || !timelinePlayheadBeat(ref, beat)) return;
    }
    auto& take = takes[key];
    if(take.trackId.empty()) {
        take.ref = ref;
        take.trackId = trackId;
        take.startBeat = beat;
    }
    take.lastBeat = beat;
    if(on) {
        take.open[pitch] = {beat, velocity};
        return;
    }
    const auto open = take.open.find(pitch);
    if(open == take.open.end()) return;
    ofxOceanodeTimelinePianoNote note;
    note.startBeat = open->second.first;
    // (Past a loop's end the playhead went back: a short note.)
    note.durationBeats = beat > note.startBeat ? std::max(1.0 / 64.0, beat - note.startBeat) : 0.25;
    note.pitch = pitch;
    note.velocity = open->second.second;
    take.notes.push_back(note);
    take.open.erase(open);
}

void ofxOceanodeTimelineManager::commitTake(Take& take) {
    // Notes still held end now.
    double now = take.lastBeat;
    // (Stopped with a rewind: the playhead is back at the start; the take
    // ends where it was last seen playing.)
    if(double playhead = 0.0; timelinePlayheadBeat(take.ref, playhead) && playhead > now) now = playhead;
    for(const auto& [pitch, start] : take.open) {
        ofxOceanodeTimelinePianoNote note;
        note.startBeat = start.first;
        note.durationBeats = now > start.first ? std::max(1.0 / 64.0, now - start.first) : 0.25;
        note.pitch = pitch;
        note.velocity = start.second;
        take.notes.push_back(note);
    }
    take.open.clear();
    if(take.notes.empty()) return;
    // From its earliest note: past a loop's end the playhead came back, and
    // notes played then start before the first one.
    for(const auto& note : take.notes) take.startBeat = std::min(take.startBeat, note.startBeat);
    auto* sequence = timelineFor(take.ref);
    const auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, take.trackId);
    if(track == nullptr || track->noteGroups.empty()) return;
    const std::string groupId = track->noteGroups.front().id;
    beginTimelineEdit(*sequence);   // one step; closed and recorded by the editor
    // The piano roll clip under where the take began, else a new one there.
    std::string clipId, laneId;
    for(const auto& clip : track->clips) {
        if(take.startBeat < clip.startBeat - 1e-9 || take.startBeat >= clip.startBeat + clip.durationBeats) continue;
        for(const auto& lane : clip.lanes)
            if(lane.type == ofxOceanodeTimelineLaneType::PianoRoll) { clipId = clip.id; laneId = lane.id; break; }
        if(!clipId.empty()) break;
    }
    if(clipId.empty()) {
        const double bar = std::max(1.0 / 24.0, beatsPerBarOf(*sequence));
        double end = take.startBeat;
        for(const auto& note : take.notes) end = std::max(end, note.startBeat + note.durationBeats);
        const double start = std::floor(take.startBeat / bar + 1e-9) * bar;
        const double length = std::max(bar, std::ceil((end - start) / bar - 1e-9) * bar);
        clipId = createNoteGroupClip(*sequence, take.trackId, groupId, "Take", start, length, &laneId);
    }
    const auto* clip = clipId.empty() ? nullptr : getClip(*sequence, take.trackId, clipId);
    const auto* lane = clip == nullptr ? nullptr : getLane(*sequence, take.trackId, clipId, laneId);
    if(clip == nullptr || lane == nullptr) return;
    auto notes = lane->pianoNotes;
    const double stretch = std::max(1e-6, ofxOceanodeTimelineClipTime::effectiveStretch(*clip));
    for(auto note : take.notes) {
        // Within the clip's content, as the roll shows it (a looping clip:
        // its first pass).
        const double start = ofxOceanodeTimelineClipTime::timelineToSourceBeat(*clip, note.startBeat);
        note.durationBeats = note.durationBeats / stretch;
        note.startBeat = std::max(0.0, start);
        notes.push_back(note);
    }
    setPianoLaneNotes(*sequence, take.trackId, clipId, laneId, std::move(notes));
}

void ofxOceanodeTimelineManager::serviceLiveInput() {
    if(!liveListening && container != nullptr) {
#ifdef OFXOCEANODE_USE_MIDI
        // Never deleted: the ports may call it until the app ends.
        container->addNewMidiMessageListener(new ofxOceanodeTimelineMidiListener(liveQueue));
#endif
        liveListening = true;
    }
    // Takes end when Record goes off or their timeline stops.
    for(auto it = takes.begin(); it != takes.end();) {
        if(recording && armedTracks.count(it->first) > 0 && timelinePlaying(it->second.ref)) { ++it; continue; }
        commitTake(it->second);
        it = takes.erase(it);
    }
    // Auditioned notes end on time.
    if(!auditionOffs.empty()) {
        const float now = ofGetElapsedTimef();
        for(auto it = auditionOffs.begin(); it != auditionOffs.end();) {
            if(it->at > now) { ++it; continue; }
            if(auto found = liveTracks.find(it->key); found != liveTracks.end()) liveNoteOff(found->second, it->pitch);
            it = auditionOffs.erase(it);
        }
    }
    const auto notes = liveQueue->drain();
    if(notes.empty()) return;
    // Who plays: the armed tracks, else the selected one.
    auto exists = [&](const std::string& key, TimelineRef& ref, std::string& trackId) {
        for(auto& [entryRef, sequence] : allTimelineSequences())
            for(const auto& track : sequence->tracks)
                if(liveKey(entryRef, track.id) == key && !track.noteGroups.empty()) { ref = entryRef; trackId = track.id; return true; }
        return false;
    };
    std::vector<std::string> targets;
    for(auto it = armedTracks.begin(); it != armedTracks.end();) {
        TimelineRef ref; std::string trackId;
        if(!exists(*it, ref, trackId)) { it = armedTracks.erase(it); continue; }
        auto& live = liveTracks[*it];
        live.ref = ref;
        live.trackId = trackId;
        targets.push_back(*it);
        ++it;
    }
    if(targets.empty() && !liveTrackId.empty()) {
        // (Only a channel track: a preset's own instrument tracks play the
        // keyboard only when armed, so nothing changes for them.)
        const auto key = liveKey(liveRef, liveTrackId);
        TimelineRef ref; std::string trackId;
        auto* liveSequence = timelineFor(liveRef);
        const auto* selected = liveSequence == nullptr ? nullptr : getTrack(*liveSequence, liveTrackId);
        if(selected != nullptr && selected->isChannelTrack() && exists(key, ref, trackId)) {
            auto& live = liveTracks[key];
            live.ref = ref;
            live.trackId = trackId;
            targets.push_back(key);
        }
    }
    auto release = [&](const std::string& key, int pitch) {
        const auto found = liveTracks.find(key);
        if(found != liveTracks.end()) liveNoteOff(found->second, pitch);
    };
    for(const auto& note : notes) {
        if(note.allOff) {
            for(auto& [key, live] : liveTracks) {
                for(int pitch : std::vector<int>(live.slots.begin(), live.slots.end())) if(pitch >= 0) liveNoteOff(live, pitch);
                live.sustained.clear();
            }
            liveHeld.clear();
            liveSustain = false;
            ofxOceanodeTimelineLiveOverlay::voices().clear();   // (panic: nothing held is kept over the timeline)
        } else if(note.sustain) {
            liveSustain = note.on;
            if(!liveSustain)
                for(auto& [key, live] : liveTracks) {
                    const auto held = live.sustained;
                    live.sustained.clear();
                    for(int pitch : held) liveNoteOff(live, pitch);
                }
        } else if(note.on) {
            // A note still sounding on other tracks (the targets changed) ends there.
            if(const auto held = liveHeld.find(note.pitch); held != liveHeld.end())
                for(const auto& key : held->second) release(key, note.pitch);
            liveHeld[note.pitch] = targets;
            for(const auto& key : targets) {
                auto& live = liveTracks[key];
                live.sustained.erase(note.pitch);
                liveNoteOn(live, note.pitch, note.velocity);
                captureLive(live.ref, live.trackId, note.pitch, note.velocity, true);
            }
        } else {
            const auto held = liveHeld.find(note.pitch);
            if(held == liveHeld.end()) continue;
            for(const auto& key : held->second) {
                const auto found = liveTracks.find(key);
                if(found == liveTracks.end()) continue;
                if(liveSustain) found->second.sustained.insert(note.pitch);
                else liveNoteOff(found->second, note.pitch);
            }
            liveHeld.erase(held);
        }
    }
}
