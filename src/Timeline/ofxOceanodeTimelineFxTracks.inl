//
//  ofxOceanodeTimelineFxTracks.inl
//  ofxOceanodeTimeline
//
//  FX Tracks (ofxOceanodeTimelineTrack::isFxTrack): effects played on chosen
//  tracks, in blocks, each block drawing which effect it plays.
//  Part of ofxOceanodeTimelineMacroSequences.cpp (beside the channel
//  lookups), included at its end. Not compiled on its own.
//
//  The sound path, made by the audio provider (never patched by hand): the
//  mixer strips the track targets write into the mixer's FX output fxSlot
//  instead of the master (setFxRoutes: transient, from the rule); that output
//  feeds the track's return node, a one-block bridge (so the effects can play
//  back into the same mixer), whose audio goes to a dry strip and to every
//  effect node, each effect into a strip of its own. Outside blocks the dry
//  strip is open and the effects' strips closed; a block closes the dry strip
//  and opens the chosen effect's. They are the strips' mute gates (the Mute
//  Track's), so the crossfades are timestamped on the grid with the notes and
//  glide fxGlideMs, ending on the block's edges. The effects never need a
//  dry/wet control of their own, and only one plays at a time.
//
//  The saved track holds its rule, its return and its effects (node names,
//  the values their blocks set), and its clips, one Toggle lane each, with
//  no bindings. An engine's played copy is where it gets them (bindFxTracks,
//  from syncPlayer): the copy of the track binds the strips' gates (its
//  latency the glide early, as a Mute Track's), and a second track, added to
//  the copy, binds the effects' values (on the grid itself: a repeater's Go
//  lands on the beat). Both are evaluated here (fxTrackValues), not by their
//  lanes: at a beat, the block there (if any) draws its effect from its
//  clip's fxChance and fxWeights with a hash of the block, its repeat and the
//  play context, so the frame path and the scheduler's lookahead agree. A
//  ramp steps every 1/64 beat, each step a scheduled change (fxRampBeats).
//
//  Nodes are made in the root update (serviceFxTracks): a new track's return
//  and an added effect, in one undo step with the track's edit. A return or
//  effect whose node is missing (a demo written by hand, a node deleted) is
//  made again once per session.
//

namespace {
using ofxOceanodeTimelineDetail::clipCoversBeat;
using ofxOceanodeTimelineDetail::laneAudible;

bool fxListed(const ofxOceanodeTimelineTrack& fx, const std::string& id) {
    return std::find(fx.fxTracks.begin(), fx.fxTracks.end(), id) != fx.fxTracks.end();
}

uint64_t fxMix(uint64_t z) {
    z += 0x9e3779b97f4a7c15ULL;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

double fxUniform(uint64_t key) { return static_cast<double>(fxMix(key) >> 11) * (1.0 / 9007199254740992.0); }

// Ramps step this often (timeline beats), each step a scheduled change.
constexpr double kFxRampStepBeats = 1.0 / 64.0;
// An effect's values for a block are set this much before it starts (toggles,
// a repeater's Go, on the beat): a control the effect reads a block late (an
// OceanodeParameter.ar's A2K, BeatRepeat Pro's Repeat) is in place when the
// block starts. Its strip is still closed then (the glide opens it later, up
// to 14 ms early at 132 BPM).
constexpr double kFxValueLeadBeats = 1.0 / 32.0;

std::string fxNumberText(float value, const std::string& valueType) {
    if(valueType == typeid(bool).name()) return value >= 0.5f ? "1" : "0";
    if(valueType == typeid(int).name() || valueType == typeid(std::vector<int>).name())
        return std::to_string(static_cast<int>(std::lround(value)));
    char text[32];
    std::snprintf(text, sizeof(text), "%.6g", value);
    return text;
}

// A played copy's binding: what it is, from its id ("<track>#dry",
// "<track>#fx:<effect>", "<track>#v:<effect>:<value>").
struct FxBindingKind { int kind = -1; int effect = -1; int value = -1; };   // kind 0 dry, 1 effect gate, 2 value
FxBindingKind fxBindingKind(const std::string& id) {
    FxBindingKind result;
    const auto hash = id.rfind('#');
    if(hash == std::string::npos) return result;
    const std::string tail = id.substr(hash + 1);
    if(tail == "dry") { result.kind = 0; return result; }
    if(tail.rfind("fx:", 0) == 0) { result.kind = 1; result.effect = std::atoi(tail.c_str() + 3); return result; }
    if(tail.rfind("v:", 0) == 0) {
        const auto colon = tail.find(':', 2);
        if(colon == std::string::npos) return result;
        result.kind = 2;
        result.effect = std::atoi(tail.substr(2, colon - 2).c_str());
        result.value = std::atoi(tail.c_str() + colon + 1);
    }
    return result;
}

const std::array<ofColor, 6>& fxPalette() {
    static const std::array<ofColor, 6> palette{ofColor(110, 170, 230), ofColor(230, 150, 90), ofColor(150, 210, 120),
                                               ofColor(200, 120, 210), ofColor(230, 210, 100), ofColor(110, 210, 200)};
    return palette;
}

// A block of an FX track's clip at a beat: where it is, which repeat.
struct FxBlockAt {
    const ofxOceanodeTimelineClip* clip = nullptr;
    double sourceStart = 0.0;      // the block's start in its clip's content
    int64_t cycle = 0;             // the clip's repeat
    double timelineStart = 0.0, timelineLength = 0.0;
};

bool fxBlockAt(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelinePlayContext& context, double beat, FxBlockAt& out) {
    using namespace ofxOceanodeTimelineClipTime;
    bool found = false;
    for(const auto& clip : track.clips) {
        if(clip.muted || ofxOceanodeTimelineClipChanceSilenced(clip, context) || !clipCoversBeat(clip, beat)) continue;
        if(found && clip.startBeat < out.clip->startBeat) continue;   // the later clip wins where two overlap
        const ofxOceanodeTimelineLane* lane = nullptr;
        for(const auto& candidate : clip.lanes)
            if(candidate.type == ofxOceanodeTimelineLaneType::MultiGate && laneAudible(clip, candidate)) { lane = &candidate; break; }
        if(lane == nullptr || lane->multiGateRows.empty()) continue;
        const double source = timelineToSourceBeat(clip, beat);
        const double perSource = clip.repeatContent ? stretch(clip)
                                                    : std::max(1.0 / 24.0, clip.durationBeats) / std::max(1e-9, sourceDuration(clip));
        for(const auto& block : lane->multiGateRows.front()) {
            if(block.velocity <= 0.0f || source < block.startBeat - 1e-9 || source >= block.end() - 1e-9) continue;
            out.clip = &clip;
            out.sourceStart = block.startBeat;
            out.cycle = clip.repeatContent
                ? static_cast<int64_t>(std::floor((beat - clip.startBeat) / std::max(1e-9, cycleDuration(clip)) + 1e-9)) : 0;
            out.timelineStart = beat - (source - block.startBeat) * perSource;
            out.timelineLength = block.durationBeats * perSource;
            found = true;
            break;
        }
    }
    return found;
}

// A block's draws' key: its track (the values' copy draws as the gates'
// one), its clip, its place in it, its repeat, and the play context.
// Seed 0: fresh draws on every pass and every play (the session's salt); a
// seed: the same draws every time, every pass (the clip's repeats still
// differ from each other).
uint64_t fxBlockKey(const ofxOceanodeTimelineTrack& track, const FxBlockAt& block, const ofxOceanodeTimelinePlayContext& context) {
    const auto& clip = *block.clip;
    const std::string trackId = track.fxRole == 2 && track.id.rfind("~fxv:", 0) == 0 ? track.id.substr(5) : track.id;
    uint64_t key = std::hash<std::string>{}(trackId) * 0x9e3779b97f4a7c15ULL ^ std::hash<std::string>{}(clip.id);
    key = fxMix(key ^ static_cast<uint64_t>(std::llround(block.sourceStart * 960.0)) * 0xd6e8feb86659fd93ULL);
    key = fxMix(key ^ static_cast<uint64_t>(block.cycle) * 0xbf58476d1ce4e5b9ULL);
    if(track.fxSeed > 0) key ^= fxMix(static_cast<uint64_t>(track.fxSeed));
    else key ^= context.salt ^ context.generation * 0xbf58476d1ce4e5b9ULL ^ context.pass * 0x94d049bb133111ebULL ^
                fxMix(context.instanceKey);
    return key;
}

// The effect a block plays (-1: none), drawn from its clip's chance and weights.
int fxChoose(const ofxOceanodeTimelineTrack& track, const FxBlockAt& block, const ofxOceanodeTimelinePlayContext& context) {
    const auto& clip = *block.clip;
    if(track.fxEffects.empty() || clip.fxChance <= 0.0f) return -1;
    auto weightOf = [&](const ofxOceanodeTimelineFxEffect& effect) {
        const auto found = clip.fxWeights.find(effect.id);
        return found == clip.fxWeights.end() ? 1.0f : std::max(0.0f, found->second);
    };
    double total = 0.0;
    for(const auto& effect : track.fxEffects) total += weightOf(effect);
    if(total <= 0.0) return -1;
    const uint64_t key = fxBlockKey(track, block, context);
    if(clip.fxChance < 1.0f && fxUniform(key) >= clip.fxChance) return -1;
    double target = fxUniform(key ^ 0x5851f42d4c957f2dULL) * total;
    int last = -1;
    for(size_t index = 0; index < track.fxEffects.size(); ++index) {
        const float weight = weightOf(track.fxEffects[index]);
        if(weight <= 0.0f) continue;
        last = static_cast<int>(index);
        target -= weight;
        if(target < 0.0) return last;
    }
    return last;
}
}

// ---- The rule ----

bool ofxOceanodeTimelineManager::fxTrackTargetable(const ofxOceanodeTimelineTrack& candidate) {
    if(candidate.isMuteTrack || candidate.isFxTrack) return false;
    if(candidate.isChannelTrack()) return true;
    if(candidate.isMixerTrack()) return candidate.mixerRole == "group" || candidate.mixerRole == "return";
    return candidate.isFolder;
}

bool ofxOceanodeTimelineManager::fxTrackTargets(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& fx,
                                                const ofxOceanodeTimelineTrack& candidate) {
    if(!fx.isFxTrack || &fx == &candidate || !fxTrackTargetable(candidate)) return false;
    // A group's bus, a return: only when listed.
    if(candidate.isMixerTrack()) return fxListed(fx, candidate.id);
    if(!candidate.isChannelTrack()) return false;
    bool listed = fxListed(fx, candidate.id);
    size_t steps = 0;
    for(const auto* folder = sequence.parentOf(candidate); !listed && folder != nullptr && steps <= sequence.tracks.size();
        folder = sequence.parentOf(*folder), ++steps)
        listed = !folder->isMixerTrack() && fxListed(fx, folder->id);
    return fx.fxAll ? !listed : listed;
}

std::string ofxOceanodeTimelineManager::createFxTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName) {
    if(!isLiveSequence(sequence)) return std::string();
    // Its FX output: the first no other FX track uses (any timeline: they share the Song's mixer).
    std::set<int> used;
    for(const auto& entry : allTimelineSequences())
        for(const auto& track : entry.second->tracks) if(track.isFxTrack && track.fxSlot >= 0) used.insert(track.fxSlot);
    for(const auto& track : sequence.tracks) if(track.isFxTrack && track.fxSlot >= 0) used.insert(track.fxSlot);
    int slot = 0;
    while(used.count(slot) > 0) ++slot;
    const auto trackId = createTrack(sequence, requestedName);
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return std::string();
    track->isFxTrack = true;
    track->fxAll = true;
    track->fxSlot = slot;
    track->color = ofColor(120, 96, 170, 255);
    // Its return and dry strip: made in the root update, with this step.
    for(const auto& entry : allTimelineSequences())
        if(entry.second == &sequence) pendingFxRequests.push_back({entry.first, trackId, std::string(), std::string(), std::string(), false});
    invalidateEvaluationIndexes();
    return trackId;
}

bool ofxOceanodeTimelineManager::setFxTrackTarget(ofxOceanodeTimelineSequence& sequence, const std::string& fxId,
                                                  const std::string& candidateId, bool on) {
    auto* fx = getTrack(sequence, fxId);
    const auto* candidate = getTrack(sequence, candidateId);
    if(fx == nullptr || !fx->isFxTrack || candidate == nullptr || !fxTrackTargetable(*candidate)) return false;
    auto& list = fx->fxTracks;
    auto setListed = [&](const std::string& id, bool listed) {
        list.erase(std::remove(list.begin(), list.end(), id), list.end());
        if(listed) list.push_back(id);
    };
    if(!candidate->isChannelTrack()) {
        const bool listed = fxListed(*fx, candidateId);
        const bool wantListed = fx->fxAll && candidate->isFolder && !candidate->isMixerTrack() ? !on : on;
        if(listed == wantListed) return false;
        setListed(candidateId, wantListed);
        invalidateEvaluationIndexes();
        return true;
    }
    if(fxTrackTargets(sequence, *fx, *candidate) == on) return false;
    for(const auto* folder = sequence.parentOf(*candidate); folder != nullptr; folder = sequence.parentOf(*folder)) {
        if(folder->isMixerTrack() || !fxListed(*fx, folder->id)) continue;
        std::vector<std::pair<const ofxOceanodeTimelineTrack*, bool>> inside;
        for(const auto& other : sequence.tracks) {
            if(!other.isChannelTrack() || &other == candidate) continue;
            for(const auto* up = sequence.parentOf(other); up != nullptr; up = sequence.parentOf(*up))
                if(up == folder) { inside.emplace_back(&other, fxTrackTargets(sequence, *fx, other)); break; }
        }
        setListed(folder->id, false);
        for(const auto& [other, was] : inside)
            if(fxTrackTargets(sequence, *fx, *other) != was) setListed(other->id, !fxListed(*fx, other->id));
    }
    if(fxTrackTargets(sequence, *fx, *candidate) != on) setListed(candidateId, !fxListed(*fx, candidateId));
    invalidateEvaluationIndexes();
    return true;
}

bool ofxOceanodeTimelineManager::setFxTrackAll(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, bool all) {
    auto* fx = getTrack(sequence, fxId);
    if(fx == nullptr || !fx->isFxTrack || fx->fxAll == all) return false;
    std::vector<std::string> targeted;
    for(const auto& track : sequence.tracks)
        if(fxTrackTargets(sequence, *fx, track)) targeted.push_back(track.id);
    std::vector<std::string> list;
    for(const auto& track : sequence.tracks) {
        const bool on = std::find(targeted.begin(), targeted.end(), track.id) != targeted.end();
        if(track.isMixerTrack()) { if(on) list.push_back(track.id); continue; }
        if(!track.isChannelTrack()) continue;
        if(all ? !on : on) list.push_back(track.id);
    }
    fx->fxAll = all;
    fx->fxTracks = std::move(list);
    invalidateEvaluationIndexes();
    return true;
}

bool ofxOceanodeTimelineManager::setFxTrackGlide(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, float milliseconds) {
    auto* fx = getTrack(sequence, fxId);
    milliseconds = ofClamp(milliseconds, 0.0f, 100.0f);
    if(fx == nullptr || !fx->isFxTrack || std::abs(fx->fxGlideMs - milliseconds) < 1e-4f) return false;
    fx->fxGlideMs = milliseconds;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setFxTrackSeed(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, int seed) {
    auto* fx = getTrack(sequence, fxId);
    seed = std::max(0, seed);
    if(fx == nullptr || !fx->isFxTrack || fx->fxSeed == seed) return false;
    fx->fxSeed = seed;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

// ---- Effects and their values ----

void ofxOceanodeTimelineManager::requestFxEffect(ofxOceanodeTimelineSequence& sequence, const std::string& fxId,
                                                 const std::string& model, const std::string& name) {
    for(const auto& entry : allTimelineSequences())
        if(entry.second == &sequence) pendingFxRequests.push_back({entry.first, fxId, model, name, std::string(), false});
}

void ofxOceanodeTimelineManager::requestFxEffectRemoval(ofxOceanodeTimelineSequence& sequence, const std::string& fxId,
                                                        const std::string& effectId) {
    for(const auto& entry : allTimelineSequences())
        if(entry.second == &sequence) pendingFxRequests.push_back({entry.first, fxId, std::string(), std::string(), effectId, true});
}

ofxOceanodeTimelineFxEffect* ofxOceanodeTimelineManager::getFxEffect(ofxOceanodeTimelineSequence& sequence, const std::string& fxId,
                                                                     const std::string& effectId) {
    auto* fx = getTrack(sequence, fxId);
    if(fx == nullptr || !fx->isFxTrack) return nullptr;
    for(auto& effect : fx->fxEffects) if(effect.id == effectId) return &effect;
    return nullptr;
}

bool ofxOceanodeTimelineManager::addFxValue(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& effectId,
                                            const std::string& node, const std::string& parameter) {
    auto* fx = getTrack(sequence, fxId);
    auto* effect = getFxEffect(sequence, fxId, effectId);
    if(fx == nullptr || effect == nullptr || parameter.empty()) return false;
    for(const auto& value : effect->values) if(value.node == node && value.parameter == parameter) return false;
    ofxOceanodeTimelineFxValue value;
    value.node = node;
    value.parameter = parameter;
    // It starts where the parameter is now, everywhere: the block value is then set apart.
    if(auto* host = container == nullptr ? nullptr : container->getContainerForCanvasID(fx->fxCanvas)) {
        const auto& nodes = host->getParameterGroupNodesMap();
        const auto found = nodes.find(node);
        if(found != nodes.end() && found->second != nullptr) {
            auto& group = found->second->getNodeModel().getParameterGroup();
            for(auto& entry : group) {
                if(entry->getEscapedName() != parameter) continue;
                if(auto* p = dynamic_cast<ofxOceanodeAbstractParameter*>(entry.get())) {
                    const auto text = ofxOceanodeTimelineDetail::parameterValueForAutomation(*p);
                    const float now = text.empty() ? 0.0f : ofToFloat(ofSplitString(text, ",", true, true).empty() ? text
                                                                       : ofSplitString(text, ",", true, true).front());
                    value.block = value.end = value.rest = now;
                }
                break;
            }
        }
    }
    effect->values.push_back(std::move(value));
    invalidateEvaluationIndexes();
    return true;
}

bool ofxOceanodeTimelineManager::removeFxValue(ofxOceanodeTimelineSequence& sequence, const std::string& fxId,
                                               const std::string& effectId, size_t index) {
    auto* effect = getFxEffect(sequence, fxId, effectId);
    if(effect == nullptr || index >= effect->values.size()) return false;
    effect->values.erase(effect->values.begin() + static_cast<std::ptrdiff_t>(index));
    invalidateEvaluationIndexes();
    return true;
}

bool ofxOceanodeTimelineManager::setClipFxChance(ofxOceanodeTimelineSequence& sequence, const std::string& fxId,
                                                 const std::string& clipId, float chance) {
    auto* fx = getTrack(sequence, fxId);
    auto* clip = getClip(sequence, fxId, clipId);
    chance = ofClamp(chance, 0.0f, 1.0f);
    if(fx == nullptr || !fx->isFxTrack || clip == nullptr || clip->fxChance == chance) return false;
    clip->fxChance = chance;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setClipFxWeight(ofxOceanodeTimelineSequence& sequence, const std::string& fxId,
                                                 const std::string& clipId, const std::string& effectId, float weight) {
    auto* fx = getTrack(sequence, fxId);
    auto* clip = getClip(sequence, fxId, clipId);
    weight = std::max(0.0f, weight);
    if(fx == nullptr || !fx->isFxTrack || clip == nullptr) return false;
    const auto found = clip->fxWeights.find(effectId);
    const float was = found == clip->fxWeights.end() ? 1.0f : found->second;
    if(std::abs(was - weight) < 1e-6f) return false;
    if(std::abs(weight - 1.0f) < 1e-6f) clip->fxWeights.erase(effectId);   // (1: the default, not written)
    else clip->fxWeights[effectId] = weight;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::fillFxPattern(ofxOceanodeTimelineSequence& sequence, const std::string& fxId, const std::string& clipId,
                                               int everyBars, double lastBeats) {
    auto* fx = getTrack(sequence, fxId);
    auto* clip = getClip(sequence, fxId, clipId);
    if(fx == nullptr || !fx->isFxTrack || clip == nullptr || everyBars < 1 || lastBeats <= 0.0) return false;
    ofxOceanodeTimelineLane* lane = nullptr;
    for(auto& candidate : clip->lanes) if(candidate.type == ofxOceanodeTimelineLaneType::MultiGate) { lane = &candidate; break; }
    if(lane == nullptr) return false;
    const double period = everyBars * getBeatsPerBar();
    const double length = std::min(lastBeats, period);
    const double content = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
    std::vector<ofxOceanodeTimelineGateRegion> row;
    for(double start = period - length; start < content - 1e-9; start += period)
        row.push_back({start, std::min(length, content - start), 1.0f});
    lane->multiRowCount = 1;
    lane->multiGateRows.assign(1, std::move(row));
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

// ---- The patch ----

ofxOceanodeNodeModel* ofxOceanodeTimelineManager::fxReturnNode(const ofxOceanodeTimelineTrack& fx) const {
    return fx.isFxTrack && !fx.fxReturn.empty() ? nodeAt(fx.fxCanvas, fx.fxReturn) : nullptr;
}

ofxOceanodeNodeModel* ofxOceanodeTimelineManager::fxEffectNode(const ofxOceanodeTimelineTrack& fx,
                                                                const ofxOceanodeTimelineFxEffect& effect) const {
    return fx.isFxTrack && !effect.node.empty() ? nodeAt(fx.fxCanvas, effect.node) : nullptr;
}

namespace {
// The FX track's targets' strips on `mixer` (kind 0 tracks playing to the
// master, kind 1 groups' buses); `missing` counts the targets without one.
std::vector<std::pair<int, int>> fxStripsOf(const ofxOceanodeTimelineManager& manager, const ofxOceanodeTimelineSequence& sequence,
                                           const ofxOceanodeTimelineTrack& fx, ofxOceanodeNodeModel* mixer, int* missing) {
    std::vector<std::pair<int, int>> strips;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    int lost = 0;
    for(const auto& track : sequence.tracks) {
        if(!ofxOceanodeTimelineManager::fxTrackTargets(sequence, fx, track) || (track.isFolder && !track.isMixerTrack())) continue;
        std::pair<int, int> strip{-1, -1};
        if(provider != nullptr && mixer != nullptr) {
            if(track.isChannelTrack()) {
                auto* node = manager.channelNode(track);
                // (Into a group's bus: the group is the target, not the track.)
                if(node != nullptr && manager.channelMixerOf(*node) == mixer) {
                    const int index = manager.channelStripOf(*node);
                    if(index >= 0 && provider->stripOutput(*mixer, index) == 0) strip = {0, index};
                }
            } else if(manager.mixerOf(track) == mixer) {
                const int kind = ofxOceanodeTimelineManager::mixerKind(track);
                if(kind == 1 || kind == 2) strip = {kind, manager.mixerIndexOf(track)};
            }
        }
        if(strip.second < 0) { ++lost; continue; }
        if(std::find(strips.begin(), strips.end(), strip) == strips.end()) strips.push_back(strip);
    }
    if(missing != nullptr) *missing = lost;
    return strips;
}
}

int ofxOceanodeTimelineManager::fxTrackStripCount(const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTrack& fx,
                                                  int* missing) const {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    auto* bridge = fxReturnNode(fx);
    auto* mixer = provider == nullptr || bridge == nullptr ? nullptr : provider->channelMixer(*bridge);
    return static_cast<int>(fxStripsOf(*this, sequence, fx, mixer, missing).size());
}

void ofxOceanodeTimelineManager::serviceFxTracks() {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(container == nullptr) { pendingFxRequests.clear(); return; }
    releaseStaleFxRoutes();
    auto requests = std::move(pendingFxRequests);
    pendingFxRequests.clear();
    // Makes `track`'s return in its timeline's canvas's Song mixer: true when there.
    auto makeReturn = [&](const TimelineRef& ref, ofxOceanodeTimelineSequence& sequence, const std::string& trackId, bool linked) {
        auto* track = getTrack(sequence, trackId);
        if(track == nullptr || !track->isFxTrack || provider == nullptr) return false;
        if(fxReturnNode(*track) != nullptr) return true;
        auto* canvas = canvasContainer(ref.canvas);
        auto* mixer = canvas == nullptr ? nullptr : provider->songMixer(*canvas, false, projectChannels);
        if(mixer == nullptr) {
            channelErrors.push_back("An FX track needs the Song's mixer: add an instrument track first.");
            return false;
        }
        std::string error;
        const uint64_t canvasBefore = canvasSerial();
        const auto stripsBefore = mixerStrips(*this);
        auto* bridge = provider->createFxReturn(*mixer, std::max(0, track->fxSlot), track->name + " Dry", track->color,
                                                projectChannels, error);
        if(bridge == nullptr) {
            channelErrors.push_back(error);
            return false;
        }
        if(linked) beginTimelineEdit(sequence);   // closed and recorded by the editor, with the click that made the track
        track = getTrack(sequence, trackId);
        auto* host = bridge->getHostContainer();
        if(track != nullptr && host != nullptr) {
            track->fxReturn = bridge->getParameterGroup().getEscapedName();
            track->fxCanvas = host->getCanvasID();
            track->fxSlot = std::max(0, track->fxSlot);
        }
        if(linked) linkChannelAction(sequence, canvasBefore, appendedStripsOf(stripsBefore, mixerStrips(*this)));
        forgetChannelMemo();
        invalidateEvaluationIndexes();
        return true;
    };
    auto makeEffect = [&](ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& model,
                          const std::string& name, const std::string& existingId, bool linked) {
        auto* track = getTrack(sequence, trackId);
        auto* bridge = track == nullptr ? nullptr : fxReturnNode(*track);
        if(track == nullptr || provider == nullptr) return false;
        if(bridge == nullptr) {
            channelErrors.push_back("The FX track's return node is gone: its effects can't be made.");
            return false;
        }
        // Its colour: the next of the palette, or the one it had.
        ofColor color = fxPalette()[track->fxEffects.size() % fxPalette().size()];
        for(const auto& effect : track->fxEffects) if(effect.id == existingId) color = effect.color;
        std::string label = name;
        if(label.empty()) {
            label = model;
            if(label.rfind("SC ", 0) == 0) label = label.substr(3);
            if(!label.empty() && label.back() == '*') label.pop_back();
        }
        std::string error;
        const uint64_t canvasBefore = canvasSerial();
        const auto stripsBefore = mixerStrips(*this);
        auto* node = provider->addFxEffect(*bridge, model, track->name + " " + label, color, error);
        if(node == nullptr) {
            channelErrors.push_back(error);
            return false;
        }
        if(linked) beginTimelineEdit(sequence);
        track = getTrack(sequence, trackId);
        if(track != nullptr) {
            const std::string nodeName = node->getParameterGroup().getEscapedName();
            auto existing = std::find_if(track->fxEffects.begin(), track->fxEffects.end(), [&](const auto& e) { return e.id == existingId; });
            if(existing != track->fxEffects.end()) {
                // Made again: the values it had point at the new node.
                const std::string old = existing->node;
                existing->node = nodeName;
                for(auto& value : existing->values) if(value.node == old) value.node = nodeName;
            } else {
                ofxOceanodeTimelineFxEffect effect;
                int number = 1;
                for(bool taken = true; taken; ++number) {
                    taken = false;
                    for(const auto& other : track->fxEffects) if(other.id == "fx" + std::to_string(number)) taken = true;
                    if(!taken) break;
                }
                effect.id = "fx" + std::to_string(number);
                effect.name = label;
                effect.model = model;
                effect.node = nodeName;
                effect.color = color;
                // A repeater repeats while its blocks play (its Go).
                for(auto& entry : node->getParameterGroup())
                    if(entry->getEscapedName() == "Go" && entry->type() == typeid(ofParameter<bool>).name())
                        effect.values.push_back({nodeName, "Go", 1.0f, 1.0f, false, 0.0f});
                track->fxEffects.push_back(std::move(effect));
            }
        }
        if(linked) linkChannelAction(sequence, canvasBefore, appendedStripsOf(stripsBefore, mixerStrips(*this)));
        forgetChannelMemo();
        invalidateEvaluationIndexes();
        return true;
    };
    for(const auto& request : requests) {
        auto* sequence = timelineFor(request.ref);
        auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, request.trackId);
        if(track == nullptr || !track->isFxTrack) continue;
        const std::string key = request.ref.canvas + "|" + request.ref.timeline + "|" + request.trackId;
        if(request.model.empty() && !request.remove) {
            if(makeReturn(request.ref, *sequence, request.trackId, true)) fxMadeOnce.insert(key + "|return");
            else fxFailedAt[key + "|return"] = canvasSerial();
        } else if(request.remove) {
            auto effect = std::find_if(track->fxEffects.begin(), track->fxEffects.end(), [&](const auto& e) { return e.id == request.effectId; });
            if(effect == track->fxEffects.end()) continue;
            const uint64_t canvasBefore = canvasSerial();
            std::string error;
            if(auto* node = fxEffectNode(*track, *effect); node != nullptr && provider != nullptr && !provider->removeFxEffect(*node, error))
                channelErrors.push_back(error);
            beginTimelineEdit(*sequence);
            track = getTrack(*sequence, request.trackId);
            if(track != nullptr) {
                track->fxEffects.erase(std::remove_if(track->fxEffects.begin(), track->fxEffects.end(),
                                                      [&](const auto& e) { return e.id == request.effectId; }), track->fxEffects.end());
                for(auto& clip : track->clips) clip.fxWeights.erase(request.effectId);
            }
            linkChannelAction(*sequence, canvasBefore);
            forgetChannelMemo();
            invalidateEvaluationIndexes();
        } else {
            makeEffect(*sequence, request.trackId, request.model, request.name, std::string(), true);
        }
    }
    // Missing nodes (a file written by hand, a duplicated track, a node
    // deleted): made again, outside history: once each until the next load
    // (a node deleted by hand stays deleted); one that could not be made is
    // tried again when the patch has changed (no Song mixer yet...).
    if(provider == nullptr) return;
    auto due = [&](const std::string& key) {
        if(fxMadeOnce.count(key) > 0) return false;
        const auto failed = fxFailedAt.find(key);
        return failed == fxFailedAt.end() || failed->second != canvasSerial();
    };
    auto note = [&](const std::string& key, bool made) {
        if(made) { fxMadeOnce.insert(key); fxFailedAt.erase(key); }
        else fxFailedAt[key] = canvasSerial();
    };
    for(auto& [ref, sequence] : allTimelineSequences()) {
        for(size_t i = 0; i < sequence->tracks.size(); ++i) {
            const auto& track = sequence->tracks[i];
            if(!track.isFxTrack) continue;
            const std::string trackId = track.id;
            const std::string key = ref.canvas + "|" + ref.timeline + "|" + trackId;
            if(fxReturnNode(track) == nullptr) {
                if(!due(key + "|return")) continue;
                const bool made = makeReturn(ref, *sequence, trackId, false);
                note(key + "|return", made);
                if(!made) continue;
            }
            const auto* current = getTrack(*sequence, trackId);
            if(current == nullptr) continue;
            std::vector<std::pair<std::string, std::string>> missing;   // id, model
            for(const auto& effect : current->fxEffects)
                if(fxEffectNode(*current, effect) == nullptr && !effect.model.empty() && due(key + "|" + effect.id))
                    missing.emplace_back(effect.id, effect.model);
            for(const auto& [id, model] : missing) note(key + "|" + id, makeEffect(*sequence, trackId, model, std::string(), id, false));
        }
    }
}

// ---- Playback: the engine's played copy ----

uint64_t ofxOceanodeTimelineManager::fxTracksSignature(const ofxOceanodeTimelineSequence& sequence) const {
    const auto routed = fxRoutesSet.find(&sequence);
    const size_t released = routed == fxRoutesSet.end() ? 0 : routed->second.size();
    if(std::none_of(sequence.tracks.begin(), sequence.tracks.end(), [](const auto& track) { return track.isFxTrack; }))
        return released == 0 ? 0 : static_cast<uint64_t>(released) * 4 + 1;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    uint64_t hash = 1469598103934665603ULL ^ static_cast<uint64_t>(released);
    auto mixPointer = [&](const void* pointer) { hash ^= static_cast<uint64_t>(reinterpret_cast<uintptr_t>(pointer)); hash *= 1099511628211ULL; };
    auto mixNumber = [&](int64_t number) { hash ^= static_cast<uint64_t>(number) + 0x9e37; hash *= 1099511628211ULL; };
    for(const auto& track : sequence.tracks) {
        if(!track.isFxTrack) continue;
        auto* bridge = fxReturnNode(track);
        auto* mixer = provider == nullptr || bridge == nullptr ? nullptr : provider->channelMixer(*bridge);
        mixPointer(bridge);
        mixPointer(mixer);
        // (A preset loaded into the mixer dropped the routes: set again.)
        if(mixer != nullptr) mixNumber(static_cast<int64_t>(provider->fxRouteEpoch(*mixer)));
        if(provider != nullptr && bridge != nullptr) mixNumber(provider->channelStrip(*bridge));
        for(const auto& effect : track.fxEffects) {
            auto* node = fxEffectNode(track, effect);
            mixPointer(node);
            if(provider != nullptr && node != nullptr) mixNumber(provider->channelStrip(*node));
            for(const auto& value : effect.values) mixPointer(nodeAt(track.fxCanvas, value.node));
        }
        for(const auto& strip : fxStripsOf(*this, sequence, track, mixer, nullptr)) mixNumber(strip.first * 4096 + strip.second);
    }
    return hash | 2;
}

void ofxOceanodeTimelineManager::bindFxTracks(ofxOceanodeTimelineSequence& copy, const ofxOceanodeTimelineSequence& source) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    const auto resolver = resolverFor(source);
    auto pathOf = [&](ofxOceanodeAbstractParameter& parameter) {
        auto path = resolver.pathOf(parameter);
        return path.empty() ? resolver.outsidePathOf(parameter) : path;
    };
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
    auto parameterOf = [&](const std::string& canvas, const std::string& node, const std::string& name) -> ofxOceanodeAbstractParameter* {
        auto* model = nodeAt(canvas, node);
        if(model == nullptr) return nullptr;
        for(auto& entry : model->getParameterGroup())
            if(entry->getEscapedName() == name) return dynamic_cast<ofxOceanodeAbstractParameter*>(entry.get());
        return nullptr;
    };
    std::set<std::pair<ofxOceanodeNodeModel*, int>> routesNow;
    std::set<std::tuple<ofxOceanodeNodeModel*, int, int>> claimed;   // a strip goes to the first FX track that targets it
    std::vector<ofxOceanodeTimelineTrack> valueTracks;
    for(size_t i = 0; i < source.tracks.size() && i < copy.tracks.size(); ++i) {
        const auto& fx = source.tracks[i];
        if(!fx.isFxTrack) continue;
        auto& played = copy.tracks[i];
        played.bindings.clear();
        played.noteGroups.clear();
        played.fxRole = 1;
        auto* bridge = fxReturnNode(fx);
        auto* mixer = provider == nullptr || bridge == nullptr ? nullptr : provider->channelMixer(*bridge);
        const int dry = mixer == nullptr ? -1 : provider->channelStrip(*bridge);
        std::vector<std::string> gateIds;
        if(mixer != nullptr && dry >= 0) {
            provider->setFxStripRole(*mixer, 0, dry, 1);
            provider->setStripMuteGlide(*mixer, 0, dry, fx.fxGlideMs);
            if(auto* gate = provider->stripMuteGate(*mixer, 0, dry)) {
                played.bindings.push_back(gateBinding(fx.id + "#dry", pathOf(*gate)));
                gateIds.push_back(played.bindings.back().id);
            }
            for(size_t k = 0; k < fx.fxEffects.size(); ++k) {
                auto* node = fxEffectNode(fx, fx.fxEffects[k]);
                if(node == nullptr || provider->channelMixer(*node) != mixer) continue;
                const int strip = provider->channelStrip(*node);
                if(strip < 0) continue;
                provider->setFxStripRole(*mixer, 0, strip, 2);
                provider->setStripMuteGlide(*mixer, 0, strip, fx.fxGlideMs);
                if(auto* gate = provider->stripMuteGate(*mixer, 0, strip)) {
                    played.bindings.push_back(gateBinding(fx.id + "#fx:" + std::to_string(k), pathOf(*gate)));
                    gateIds.push_back(played.bindings.back().id);
                }
            }
            // The targets play through it now.
            std::vector<std::pair<int, int>> strips;
            for(const auto& strip : fxStripsOf(*this, source, fx, mixer, nullptr))
                if(claimed.insert({mixer, strip.first, strip.second}).second) strips.push_back(strip);
            if(fx.fxSlot >= 0) {
                provider->setFxRoutes(*mixer, fx.fxSlot, strips);
                routesNow.insert({mixer, fx.fxSlot});
            }
        }
        for(auto& clip : played.clips)
            for(auto& lane : clip.lanes) {
                if(lane.type != ofxOceanodeTimelineLaneType::MultiGate) { lane.bindingIds.clear(); continue; }
                lane.bindingIds = gateIds;
                lane.hiddenBindingIds.clear();
                lane.multiRowCount = 1;
                if(lane.multiGateRows.empty()) lane.multiGateRows.resize(1);
            }
        // The crossfades end on the blocks' edges (as a Mute Track's).
        played.latencyOffsetMs = ofClamp(fx.latencyOffsetMs - fx.fxGlideMs, -kMaxTrackLatencyOffsetMs, kMaxTrackLatencyOffsetMs);
        // The effects' values: a track of their own, on the grid.
        ofxOceanodeTimelineTrack values = played;
        values.id = "~fxv:" + fx.id;
        values.name = fx.name + " (values)";
        values.fxRole = 2;
        values.bindings.clear();
        values.latencyOffsetMs = fx.latencyOffsetMs;
        std::vector<std::string> valueIds;
        for(size_t k = 0; k < fx.fxEffects.size(); ++k)
            for(size_t j = 0; j < fx.fxEffects[k].values.size(); ++j) {
                const auto& value = fx.fxEffects[k].values[j];
                auto* parameter = parameterOf(fx.fxCanvas, value.node, value.parameter);
                if(parameter == nullptr) continue;
                ofxOceanodeTimelineParameterBinding binding;
                binding.id = fx.id + "#v:" + std::to_string(k) + ":" + std::to_string(j);
                binding.parameterPath = pathOf(*parameter);
                binding.valueType = parameter->valueType();
                binding.defaultValue = fxNumberText(value.rest, binding.valueType);
                binding.mode = ofxOceanodeTimelineAutomationMode::Replace;
                if(binding.parameterPath.empty()) continue;
                valueIds.push_back(binding.id);
                values.bindings.push_back(std::move(binding));
            }
        for(auto& clip : values.clips)
            for(auto& lane : clip.lanes) lane.bindingIds = lane.type == ofxOceanodeTimelineLaneType::MultiGate ? valueIds : std::vector<std::string>{};
        if(!values.bindings.empty()) valueTracks.push_back(std::move(values));
    }
    for(auto& values : valueTracks) copy.tracks.push_back(std::move(values));
    // Routes this timeline set that no FX track sets now: back to the master.
    auto& ever = fxRoutesSet[&source];
    std::set<std::pair<ofxOceanodeNodeModel*, int>> keep;
    if(provider != nullptr && container != nullptr)
        for(const auto& [mixer, slot] : ever) {
            if(routesNow.count({mixer, slot}) > 0) continue;
            // (Only a mixer still in the patch: the pointer may be gone.)
            if(fxMixerInPatch(mixer)) provider->setFxRoutes(*mixer, slot, {});
        }
    keep.insert(routesNow.begin(), routesNow.end());
    ever = std::move(keep);
    if(ever.empty()) fxRoutesSet.erase(&source);
}

bool ofxOceanodeTimelineManager::fxMixerInPatch(const ofxOceanodeNodeModel* mixer) const {
    if(mixer == nullptr || container == nullptr) return false;
    for(const auto& [ref, sequence] : allTimelineSequences())
        for(const auto& track : sequence->tracks)
            if(auto* node = channelNode(track); node != nullptr && channelMixerOf(*node) == mixer) return true;
    return false;
}

// bindFxTracks clears the routes of a timeline that still plays. One that is
// gone never binds again, and its routes would stay on a mixer that outlives
// it (a preset loaded over the same nodes, a timeline deleted): the strips
// writing into an FX output nothing reads.
void ofxOceanodeTimelineManager::releaseStaleFxRoutes() {
    if(fxRoutesSet.empty()) return;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    // The timelines there are, and the ones the players play (the keys).
    std::set<const ofxOceanodeTimelineSequence*> live;
    for(const auto& [ref, sequence] : allTimelineSequences()) live.insert(sequence);
    for(const auto& player : players)
        if(player != nullptr)
            if(auto* sequence = timelineFor(player->ref)) live.insert(sequence);
    // (A new timeline may sit where a deleted one was: without an FX track
    // it holds no routes either.)
    auto holds = [&](const ofxOceanodeTimelineSequence* key) {
        return live.count(key) > 0 &&
               std::any_of(key->tracks.begin(), key->tracks.end(), [](const auto& track) { return track.isFxTrack; });
    };
    std::set<std::pair<ofxOceanodeNodeModel*, int>> held;   // timelines share the Song's mixer
    for(const auto& [key, routes] : fxRoutesSet)
        if(holds(key)) held.insert(routes.begin(), routes.end());
    for(auto it = fxRoutesSet.begin(); it != fxRoutesSet.end();) {
        if(holds(it->first)) { ++it; continue; }
        if(provider != nullptr)
            for(const auto& [mixer, slot] : it->second)
                if(held.count({mixer, slot}) == 0 && fxMixerInPatch(mixer)) provider->setFxRoutes(*mixer, slot, {});
        it = fxRoutesSet.erase(it);
    }
}

// ---- Evaluation ----

int ofxOceanodeTimelineManager::fxTrackChoiceAt(const ofxOceanodeTimelineSequence&, const ofxOceanodeTimelineTrack& fx, double beat,
                                                double* position) const {
    FxBlockAt block;
    if(!fx.isFxTrack || !fxBlockAt(fx, playContext, beat, block)) return -1;
    if(position != nullptr)
        *position = block.timelineLength > 0.0 ? ofClamp((beat - block.timelineStart) / block.timelineLength, 0.0, 1.0) : 0.0;
    return fxChoose(fx, block, playContext);
}

std::vector<std::pair<const ofxOceanodeTimelineParameterBinding*, std::string>> ofxOceanodeTimelineManager::fxTrackValues(
        const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelinePlayContext& context, double beat, bool isPlaying) const {
    std::vector<std::pair<const ofxOceanodeTimelineParameterBinding*, std::string>> values;
    FxBlockAt block;
    int choice = -1;
    if(isPlaying && fxBlockAt(track, context, beat, block)) choice = fxChoose(track, block, context);
    // A ramp's place: the 1/64 beat step reached (fxRampBeats), 0 at the block's start.
    double position = 0.0;
    if(choice >= 0 && block.timelineLength > 0.0) {
        const double stepped = std::floor(beat / kFxRampStepBeats + 1e-6) * kFxRampStepBeats;
        position = ofClamp((stepped - block.timelineStart) / block.timelineLength, 0.0, 1.0);
    }
    // The next block, when it starts within the lead and is not this one.
    FxBlockAt next;
    int nextChoice = -1;
    if(isPlaying && track.fxRole == 2 && fxBlockAt(track, context, beat + kFxValueLeadBeats, next) && next.timelineStart > beat + 1e-9)
        nextChoice = fxChoose(track, next, context);
    // A value as a block plays it at `at` (0..1 through it).
    auto blockValue = [&](const ofxOceanodeTimelineFxValue& value, int valueIndex, const FxBlockAt& at, double where) {
        if(!value.choices.empty()) {
            // One of its choices, drawn per block (a repeat length).
            const double u = fxUniform(fxBlockKey(track, at, context) ^ 0x2545f4914f6cdd1dULL * static_cast<uint64_t>(valueIndex + 1));
            return value.choices[std::min(value.choices.size() - 1, static_cast<size_t>(u * value.choices.size()))];
        }
        return value.ramp ? value.block + (value.end - value.block) * static_cast<float>(where) : value.block;
    };
    values.reserve(track.bindings.size());
    for(const auto& binding : track.bindings) {
        const auto kind = fxBindingKind(binding.id);
        switch(kind.kind) {
            case 0: values.emplace_back(&binding, choice >= 0 ? "1" : "0"); break;
            case 1: values.emplace_back(&binding, choice == kind.effect ? "0" : "1"); break;
            case 2: {
                // (Stopped: left as they are, to be set on the node and heard.)
                if(!isPlaying) break;
                if(kind.effect < 0 || kind.effect >= static_cast<int>(track.fxEffects.size())) break;
                const auto& effect = track.fxEffects[kind.effect];
                if(kind.value < 0 || kind.value >= static_cast<int>(effect.values.size())) break;
                const auto& value = effect.values[kind.value];
                float number = value.rest;
                if(choice == kind.effect) number = blockValue(value, kind.value, block, position);
                else if(nextChoice == kind.effect && binding.valueType != typeid(bool).name())
                    number = blockValue(value, kind.value, next, 0.0);   // set ahead (kFxValueLeadBeats)
                values.emplace_back(&binding, fxNumberText(number, binding.valueType));
                break;
            }
            default: break;
        }
    }
    return values;
}

void ofxOceanodeTimelineManager::fxRampBeats(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelinePlayContext& context,
                                             double fromBeat, double toBeat, std::vector<double>& beats) const {
    if(track.fxRole != 2 || toBeat <= fromBeat) return;
    // The lead before each block whose effect has values (kFxValueLeadBeats).
    {
        std::vector<double> starts;
        const double from = fromBeat + kFxValueLeadBeats, to = toBeat + kFxValueLeadBeats;
        int guard = 0;
        for(double probe = std::floor(from / kFxRampStepBeats) * kFxRampStepBeats; probe <= to + 1e-9 && guard < 512;
            probe += kFxRampStepBeats, ++guard) {
            FxBlockAt block;
            if(!fxBlockAt(track, context, probe + 1e-7, block)) continue;
            const double lead = block.timelineStart - kFxValueLeadBeats;
            if(lead < fromBeat - 1e-9 || lead > toBeat + 1e-9) continue;
            if(std::any_of(starts.begin(), starts.end(), [&](double s) { return std::abs(s - lead) < 1e-7; })) continue;
            const int choice = fxChoose(track, block, context);
            if(choice < 0 || track.fxEffects[choice].values.empty()) continue;
            starts.push_back(lead);
        }
        beats.insert(beats.end(), starts.begin(), starts.end());
    }
    bool anyRamp = false;
    for(const auto& effect : track.fxEffects) for(const auto& value : effect.values) anyRamp = anyRamp || value.ramp;
    if(!anyRamp) return;
    const double first = std::ceil(fromBeat / kFxRampStepBeats - 1e-6) * kFxRampStepBeats;
    int guard = 0;
    for(double beat = first; beat <= toBeat + 1e-9 && guard < 512; beat += kFxRampStepBeats, ++guard) {
        FxBlockAt block;
        if(!fxBlockAt(track, context, beat + 1e-7, block)) continue;
        const int choice = fxChoose(track, block, context);
        if(choice < 0) continue;
        const auto& effect = track.fxEffects[choice];
        if(std::any_of(effect.values.begin(), effect.values.end(), [](const auto& value) { return value.ramp; }))
            beats.push_back(beat);
    }
}
