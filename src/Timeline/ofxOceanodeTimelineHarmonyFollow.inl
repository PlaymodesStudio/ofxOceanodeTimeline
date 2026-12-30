//
//  ofxOceanodeTimelineHarmonyFollow.inl
//  ofxOceanodeTimeline
//
//  The Harmony track's followers: Global Pitch nodes, the piano roll tools
//  that write notes from it, reharmonize, audition and fill.
//  Part of ofxOceanodeTimelineMacroSequences.cpp (it uses that file's
//  includes and helpers), included from it. Not compiled on its own.
//

// ---- Harmony track: Global Pitch follows it ----

std::vector<std::pair<std::string, std::string>> ofxOceanodeTimelineManager::globalPitchNodes() const {
    std::vector<std::pair<std::string, std::string>> found;
    if(container == nullptr) return found;
    std::function<void(ofxOceanodeContainer&, const std::string&)> visit = [&](ofxOceanodeContainer& canvas, const std::string& where) {
        for(auto* node : canvas.getAllModules()) {
            auto& model = node->getNodeModel();
            if(model.nodeName() == "Global Pitch")
                found.emplace_back(canvas.getCanvasID() + "::" + model.getParameterGroup().getEscapedName(),
                                   (where.empty() ? std::string() : where + " / ") + model.getParameterGroup().getName());
            if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model); macro != nullptr && macro->getContainer() != nullptr)
                visit(*macro->getContainer(), (where.empty() ? std::string() : where + " / ") + model.getParameterGroup().getName());
        }
    };
    visit(*container, std::string());
    return found;
}

void ofxOceanodeTimelineManager::applyHarmonyFollowers() {
    if(container == nullptr) return;
    // What was sent, by timeline and follower; a follower no longer listed
    // is forgotten, so ticking it again sends at once.
    std::set<std::string> listed;
    for(auto& [ref, sequence] : allTimelineSequences()) {
        if(sequence->harmony.followers.empty() || (sequence->harmony.keys.empty() && sequence->harmony.chords.empty())) continue;
        ofxOceanodeTimelineHarmony scratch;   // (as it sounds in this pass: drawn, varied, Transpose, Shift... applied)
        const auto& harmony = ofxOceanodeTimelineHarmonyTheory::soundingAt(sequence->harmony, scratch,
                                                                           ofxOceanodeTimelineHarmonyTheory::rollOf(playContextOf(ref)));
        double beat = 0.0;
        if(!timelinePlayheadBeat(ref, beat)) beat = 0.0;
        int root = 0;
        std::vector<float> degrees;
        ofxOceanodeTimelineHarmonyTheory::scaleAt(harmony, beat, sequence->harmony.follow, root, degrees);
        std::string text = std::to_string(root) + ":";
        for(float d : degrees) text += std::to_string(static_cast<int>(d)) + ",";
        // The chord-change glide, in seconds at the timeline's tempo (sent
        // again when the tempo moves it; off: the follower keeps its own).
        float glideSeconds = -1.0f;
        if(sequence->harmony.glide >= 0.0f) {
            auto transport = transportFor(ref);
            const float bpm = std::max(1.0f, transport != nullptr ? transport->getState().bpm
                                       : container->getRootTransport() != nullptr ? container->getRootTransport()->getState().bpm : 120.0f);
            glideSeconds = ofClamp(sequence->harmony.glide * 60.0f / bpm, 0.0f, 10.0f);
            text += "|g" + std::to_string(static_cast<int>(std::lround(glideSeconds * 1000.0f)));
        }
        for(const auto& follower : sequence->harmony.followers) {
            // Only when what it should take changes: a hand edit in between stays.
            const std::string sentKey = timeSourceId(ref) + "|" + follower;
            listed.insert(sentKey);
            auto& sent = harmonySent[sentKey];
            if(sent == text) continue;
            const auto cut = follower.rfind("::");
            if(cut == std::string::npos) continue;
            auto* canvas = container->getContainerForCanvasID(follower.substr(0, cut));
            if(canvas == nullptr) continue;
            const auto& nodes = canvas->getParameterGroupNodesMap();
            const auto found = nodes.find(follower.substr(cut + 2));
            if(found == nodes.end() || found->second == nullptr) continue;
            auto& model = found->second->getNodeModel();
            auto& group = model.getParameterGroup();
            // (The glide first: the change that follows slides by it.)
            if(glideSeconds >= 0.0f && group.contains("Shift Glide") &&
               std::abs(model.getParameter<float>("Shift Glide").get() - glideSeconds) > 1e-4f)
                model.getParameter<float>("Shift Glide").set(glideSeconds);
            if(group.contains("Scale Root")) model.getParameter<int>("Scale Root").set(root);
            if(group.contains("Scale")) model.getParameter<std::vector<float>>("Scale").set(degrees);
            // (Following: its scale applies.)
            if(group.contains("Scale Bypass") && model.getParameter<bool>("Scale Bypass").get())
                model.getParameter<bool>("Scale Bypass").set(false);
            sent = text;
        }
    }
    for(auto it = harmonySent.begin(); it != harmonySent.end();) it = listed.count(it->first) ? std::next(it) : harmonySent.erase(it);
}

namespace {
// Whether a piano roll tool (the Arp) is on in a lane: it writes the notes.
bool laneToolOn(const ofxOceanodeTimelineLane& lane) {
    if(!lane.pianoToolState.is_object()) return false;
    for(const auto& [name, state] : lane.pianoToolState.items())
        if(state.is_object() && state.value("on", false)) return true;
    return false;
}
}

int ofxOceanodeTimelineManager::refreshPianoTools(ofxOceanodeTimelineSequence& sequence) {
    const auto& tools = ofxOceanodeTimelinePianoTools();
    const auto& drumTools = ofxOceanodeTimelineDrumTools();
    if(tools.empty() && drumTools.empty()) return 0;
    int changed = 0;
    const bool open = timelineEditOpen(sequence);
    // The Drum Grid's generators, the same way: a lane one is on, asked first, written on a copy.
    if(!drumTools.empty())
        for(auto& track : sequence.tracks)
            for(auto& clip : track.clips)
                for(auto& lane : clip.lanes) {
                    if(lane.type != ofxOceanodeTimelineLaneType::DrumGrid || !laneToolOn(lane)) continue;
                    for(const auto& tool : drumTools) {
                        if(!tool.refresh) continue;
                        if(tool.stale) {
                            ofxOceanodeTimelineDrumToolContext probe{lane, -1, ofxOceanodeTimelineClipTime::sourceDuration(clip)};
                            if(!tool.stale(probe)) continue;
                        }
                        auto trial = lane;
                        ofxOceanodeTimelineDrumToolContext context{trial, -1, ofxOceanodeTimelineClipTime::sourceDuration(clip)};
                        tool.refresh(context);
                        if(trial.pianoToolState == lane.pianoToolState) continue;
                        beginTimelineEdit(sequence);   // (closed and recorded by the editor)
                        lane = std::move(trial);
                        ++changed;
                    }
                }
    // (The tools read the harmony as it sounds.)
    ofxOceanodeTimelineHarmony scratch;
    const auto& heard = ofxOceanodeTimelineHarmonyTheory::sounding(sequence.harmony, scratch);
    for(auto& track : sequence.tracks)
        for(auto& clip : track.clips)
            for(auto& lane : clip.lanes) {
                if(lane.type != ofxOceanodeTimelineLaneType::PianoRoll || !lane.pianoToolState.is_object()) continue;
                if(!laneToolOn(lane)) continue;   // (only a lane a tool is on: the others cost nothing)
                for(const auto& tool : tools) {
                    if(!tool.refresh) continue;
                    // (Asked first, on the lane itself: nearly always nothing to do.)
                    if(tool.stale) {
                        std::set<int> none;
                        ofxOceanodeTimelinePianoToolContext probe{lane, none, ofxOceanodeTimelineClipTime::sourceDuration(clip)};
                        probe.harmony = &heard;
                        const auto* at = &clip;
                        probe.toTimeline = [at](double beat) { return ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*at, beat, 0); };
                        if(!tool.stale(probe)) continue;
                    }
                    // On a copy: the edit is opened only when it writes.
                    auto trial = lane;
                    std::set<int> none;
                    ofxOceanodeTimelinePianoToolContext context{trial, none, ofxOceanodeTimelineClipTime::sourceDuration(clip)};
                    context.harmony = &heard;
                    const auto* at = &clip;
                    context.toTimeline = [at](double beat) { return ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*at, beat, 0); };
                    tool.refresh(context);
                    if(trial.pianoToolState == lane.pianoToolState && trial.pianoNotes.size() == lane.pianoNotes.size()) continue;
                    beginTimelineEdit(sequence);   // (closed and recorded by the editor)
                    lane = std::move(trial);
                    ++changed;
                }
            }
    if(changed > 0) {
        // (Into the step of the edit it follows, when that one is closed.)
        if(!open && !replayingTimelineEdit) foldTimelineEdit(sequence);
        invalidateEvaluationIndexes();
        invalidateSchedule();
    }
    return changed;
}

int ofxOceanodeTimelineManager::reharmonize(ofxOceanodeTimelineSequence& sequence, bool apply) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    int changes = 0;
    // (As it sounds: a knob turned moves the following notes too.)
    ofxOceanodeTimelineHarmony scratch;
    const auto& harmony = theory::sounding(sequence.harmony, scratch);
    // What the pass reads, as one number: the harmony, and each following
    // lane's notes and where its clip sits. Unchanged since a pass found
    // nothing to do: nothing to do (each frame asks; few edits change it).
    uint64_t gate = 1469598103934665603ULL;
    auto mix = [&gate](uint64_t v) { gate ^= v; gate *= 1099511628211ULL; };
    for(const auto& key : harmony.keys) { mix(static_cast<uint64_t>(std::llround(key.beat * 960.0))); mix(static_cast<uint64_t>(key.tonic * 16 + key.mode)); }
    for(const auto& chord : harmony.chords) {
        mix(static_cast<uint64_t>(std::llround(chord.beat * 960.0)));
        mix(static_cast<uint64_t>(std::llround(chord.length * 960.0)));
        mix(static_cast<uint64_t>(chord.root * 31 + chord.bass + 7 + (chord.scale ? 1000 : 0)));
        for(int v : chord.intervals) mix(static_cast<uint64_t>(v + 101));
    }
    bool anyFollowing = false;
    for(const auto& track : sequence.tracks)
        for(const auto& clip : track.clips)
            for(const auto& lane : clip.lanes) {
                if(lane.type != ofxOceanodeTimelineLaneType::PianoRoll || lane.pianoHarmony != 3 || laneToolOn(lane)) continue;
                anyFollowing = true;
                mix(static_cast<uint64_t>(std::llround(ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, 0.0, 0) * 960.0)));
                mix(static_cast<uint64_t>(std::llround(ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, 1.0, 0) * 960.0)));
                mix(static_cast<uint64_t>(lane.pianoFollowAs + 7));
                for(const auto& note : lane.pianoNotes) {
                    mix(static_cast<uint64_t>(std::llround(note.startBeat * 960.0)));
                    mix(static_cast<uint64_t>(note.pitch * 4 + (note.harmonyRelative ? 1 : 0) + (note.slide ? 2 : 0)));
                    mix(static_cast<uint64_t>(note.harmonyPitch + 300));
                    mix(static_cast<uint64_t>(note.harmonyAnchor + 300));
                }
            }
    if(!anyFollowing) return 0;
    if(!apply) {
        const auto known = reharmonizeGates.find(&sequence);
        if(known != reharmonizeGates.end() && known->second == gate) return 0;
    }
    for(auto& track : sequence.tracks)
        for(auto& clip : track.clips)
            for(auto& lane : clip.lanes) {
                if(lane.type != ofxOceanodeTimelineLaneType::PianoRoll || lane.pianoHarmony != 3) continue;
                // (A lane a tool writes, the Arp, follows through the tool:
                // re-voiced here, its notes would look edited by hand to it.)
                if(laneToolOn(lane)) continue;
                for(auto& note : lane.pianoNotes) {
                    if(note.slide) continue;
                    const double beat = ofxOceanodeTimelineClipTime::sourceToTimelineBeat(clip, note.startBeat, 0);
                    if(!note.harmonyRelative || note.pitch != note.harmonyPitch) {
                        // New, or edited: where it is now.
                        ++changes;
                        if(!apply) continue;
                        theory::placeOf(harmony, beat, lane.pianoFollowAs, note.pitch, note.harmonyDegree, note.harmonyOctave, note.harmonyOffset);
                        note.harmonyRelative = true;
                        note.harmonyPitch = note.pitch;
                        note.harmonyAnchor = note.pitch;
                        continue;
                    }
                    // (In the octave nearest where it was written: it keeps its
                    // register, not climbing with a root that rose, and the same
                    // chords always give the same notes, whatever came between.)
                    int octave = note.harmonyOctave;
                    const int anchor = note.harmonyAnchor >= 0 ? note.harmonyAnchor : note.harmonyPitch;
                    const int pitch = lane.keptInRange(theory::pitchNear(harmony, beat, lane.pianoFollowAs, note.harmonyDegree, octave, note.harmonyOffset, anchor));
                    if(pitch == note.pitch) continue;
                    ++changes;
                    if(!apply) continue;
                    note.pitch = pitch;
                    note.harmonyPitch = pitch;
                }
            }
    if(apply && changes > 0) {
        invalidateEvaluationIndexes();
        invalidateSchedule();
    }
    if(!apply && changes == 0) reharmonizeGates[&sequence] = gate;   // (in step: the next frames skip)
    return changes;
}

void ofxOceanodeTimelineManager::audition(const TimelineRef& ref, const std::string& trackId, const std::vector<int>& pitches, float seconds) {
    const auto normalized = normalizedRef(ref);
    const auto key = liveKey(normalized, trackId);
    auto& live = liveTracks[key];
    live.ref = normalized;
    live.trackId = trackId;
    // (Not recorded: a take hears only the keyboard.)
    const bool wasRecording = recording;
    recording = false;
    for(int pitch : pitches) {
        liveNoteOn(live, pitch, 0.7f);
        auditionOffs.push_back({key, pitch, static_cast<float>(ofGetElapsedTimef()) + seconds});
    }
    recording = wasRecording;
}

std::string ofxOceanodeTimelineManager::fillFromHarmony(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                        double from, double to, bool bass) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    const auto* track = getTrack(sequence, trackId);
    if(track == nullptr || track->noteGroups.empty() || to <= from) return {};
    ofxOceanodeTimelineHarmony scratch;
    const auto held = theory::partFromHarmony(theory::sounding(sequence.harmony, scratch), from, to, bass, bass ? 36 : 60);
    if(held.empty()) return {};
    beginTimelineEdit(sequence);
    std::string laneId;
    const auto clipId = createNoteGroupClip(sequence, trackId, track->noteGroups.front().id, bass ? "Bass" : "Pad", from, to - from, &laneId);
    auto* lane = clipId.empty() ? nullptr : getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr) return {};
    std::vector<ofxOceanodeTimelinePianoNote> notes;
    for(const auto& note : held) notes.push_back({note.beat - from, note.length, note.pitch, 0.75f, 1.0f});
    setPianoLaneNotes(sequence, trackId, clipId, laneId, std::move(notes), to - from);
    if(auto* following = getLane(sequence, trackId, clipId, laneId)) {
        following->pianoHarmony = 3;
        following->pianoFollowAs = bass ? 2 : 0;
    }
    reharmonize(sequence);
    return clipId;
}
