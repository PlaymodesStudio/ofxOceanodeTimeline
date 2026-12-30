// Macro canvases: the timelines each macro owns, where they are saved and
// who shares them (copies of a library macro share one list).

#include "ofxOceanodeTimelineChanceControls.h"
#include "Timeline/ofxOceanodeTimeline.h"

#include "Managers/ofxOceanodeContainer.h"
#include "ofxOceanodeShared.h"
#include "Timeline/ofxOceanodeTimelineSampleEmbedding.h"
#include "Nodes/ofxOceanodeNode.h"
#include "Nodes/ofxOceanodeNodeMacro.h"
#include "Nodes/ofxOceanodeMorph.h"
#include "Nodes/MacroMixerProfile.h"
#include "Timeline/ofxOceanodeTimelineInternal.h"
#include "Timeline/ofxOceanodeTimelineHarmony.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>

namespace {
constexpr const char* kSequenceFile = "sequence.json";

// The macro node whose container is `target`, searched from `from` down:
// through its macros, and through its timeline guests (a MacroMixer's graphs,
// each a canvas holding the source as a Macro).
ofxOceanodeNodeMacro* owningMacro(ofxOceanodeContainer& from, const ofxOceanodeContainer& target) {
    for(auto* node : from.getAllModules()) {
        auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel());
        if(macro == nullptr || !macro->getContainer()) continue;
        if(macro->getContainer().get() == &target) return macro;
        if(auto* inner = owningMacro(*macro->getContainer(), target)) return inner;
    }
    for(const auto& guest : from.getTimelineGuests())
        if(auto* inner = owningMacro(*guest, target)) return inner;
    return nullptr;
}

// Every macro's container with its macro node, in owningMacro's order.
void listMacroOwners(ofxOceanodeContainer& from, std::unordered_map<const ofxOceanodeContainer*, ofxOceanodeNodeMacro*>& owners) {
    for(auto* node : from.getAllModules()) {
        auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel());
        if(macro == nullptr || !macro->getContainer()) continue;
        owners.emplace(macro->getContainer().get(), macro);
        listMacroOwners(*macro->getContainer(), owners);
    }
    for(const auto& guest : from.getTimelineGuests()) listMacroOwners(*guest, owners);
}

// owningMacro for a load that asks about many containers in a row (a morph
// starting in place loads the timelines of each Macro of its source, with no
// node made in between): the second question while no node was made or
// removed walks the graph once, for all of them. A preset load makes nodes
// between its questions, so each of those is searched as before.
ofxOceanodeNodeMacro* owningMacroListed(ofxOceanodeContainer& from, const ofxOceanodeContainer& target) {
    struct Listed {
        const ofxOceanodeContainer* root = nullptr;
        uint64_t generation = 0;
        int asked = 0;
        bool listed = false;
        std::unordered_map<const ofxOceanodeContainer*, ofxOceanodeNodeMacro*> owners;
    };
    static Listed cache;
    const uint64_t generation = ofxOceanodeNode::graphGeneration() + ofxOceanodeContainer::canvasIdGeneration();
    if(cache.root != &from || cache.generation != generation) {
        cache = Listed();
        cache.root = &from;
        cache.generation = generation;
    }
    if(!cache.listed) {
        if(++cache.asked < 2) return owningMacro(from, target);
        listMacroOwners(from, cache.owners);
        cache.listed = true;
    }
    const auto found = cache.owners.find(&target);
    return found == cache.owners.end() ? nullptr : found->second;
}

// One spelling per library folder, however the core wrote the path.
std::string libraryKey(const std::string& folder) {
    if(folder.empty()) return std::string();
    std::error_code error;
    const auto resolved = std::filesystem::weakly_canonical(std::filesystem::path(ofToDataPath(folder, true)), error);
    return error ? folder : resolved.string();
}
} // namespace

uint64_t ofxOceanodeTimelineManager::nodeGraphGeneration() {
    // (Plus canvas id changes: a path naming a renamed canvas resolves elsewhere.)
    return ofxOceanodeNode::graphGeneration() + ofxOceanodeContainer::canvasIdGeneration();
}

void ofxOceanodeTimelineManager::pruneMacroSequences() const {
    macroSequences.erase(std::remove_if(macroSequences.begin(), macroSequences.end(),
        [](const auto& entry) { return entry.container.expired(); }), macroSequences.end());
    // A shared list resolves through a live copy (the first one may be gone).
    for(auto& entry : macroSequences) {
        entry.timelines->base = const_cast<ofxOceanodeContainer*>(entry.address);
        for(auto& timeline : entry.timelines->timelines) timeline->base = entry.timelines->base;
    }
    // A history belongs to a live timeline of the root's or a macro's canvas.
    auto liveHistory = [&](const ofxOceanodeTimelineSequence* sequence) {
        for(const auto& timeline : rootTimelines.timelines) if(timeline.get() == sequence) return true;
        for(const auto& entry : macroSequences)
            for(const auto& timeline : entry.timelines->timelines) if(timeline.get() == sequence) return true;
        return false;
    };
    for(auto it = sequenceHistories.begin(); it != sequenceHistories.end();) {
        if(liveHistory(it->first)) ++it; else it = sequenceHistories.erase(it);
    }
    // A source document no graph plays now resolves through no canvas.
    for(const auto& document : morphDocuments) {
        const auto& list = document.second.timelines;
        if(!list || std::any_of(macroSequences.begin(), macroSequences.end(),
                                [&](const auto& entry) { return entry.timelines == list; })) continue;
        list->base = nullptr;
        for(auto& timeline : list->timelines) timeline->base = nullptr;
    }
}

// ---- Macro Morphing Track: source documents ----

ofxOceanodeTimelineManager::MorphDocument* ofxOceanodeTimelineManager::morphDocumentOf(const std::string& folder) {
    if(folder.empty()) return nullptr;
    auto key = morphDocumentKeys.find(folder);
    if(key == morphDocumentKeys.end()) key = morphDocumentKeys.emplace(folder, libraryKey(folder)).first;
    const auto found = morphDocuments.find(key->second);
    return found == morphDocuments.end() || !found->second.timelines ? nullptr : &found->second;
}

ofxOceanodeTimelineManager::MorphDocument* ofxOceanodeTimelineManager::ensureMorphDocument(const std::string& folder) {
    if(auto* document = morphDocumentOf(folder)) return document;
    if(folder.empty()) return nullptr;
    // As loadMacroSequence reads a source: a macro's own timelines
    // (sequence.json), else a preset's (timeline.json); none: an empty list.
    auto& document = morphDocuments[morphDocumentKeys.at(folder)];
    document.timelines = std::make_shared<ofxOceanodeTimelineCanvas>();
    std::string file = ofFilePath::join(folder, kSequenceFile);
    const bool macroFile = ofFile::doesFileExist(file);
    if(!macroFile) file = ofFilePath::join(folder, "timeline.json");
    if(ofFile::doesFileExist(file)) {
        ofJson json = ofLoadJson(file);
        ofxOceanodeTimelineSamples::rebaseWavePaths(json, folder);
        canvasFromJson(*document.timelines, upgradeTimelineDocument(std::move(json), macroFile));
    }
    for(auto& timeline : document.timelines->timelines) timeline->loadStamp = ofxOceanodeTimelineSequence::nextLoadStamp();
    document.folder = folder;
    document.macroFile = macroFile;
    document.savedSignature = morphDocumentSignature(document);
    document.seenAt = -1.0f;
    return &document;
}

std::vector<ofxOceanodeTimelineManager::MorphDocument*> ofxOceanodeTimelineManager::dirtyMorphDocuments() {
    std::vector<MorphDocument*> dirty;
    const float now = ofGetElapsedTimef();
    for(auto& entry : morphDocuments) {
        auto& document = entry.second;
        if(!document.timelines) continue;
        if(document.seenAt < 0.0f || now - document.seenAt > 0.25f || now < document.seenAt) {
            document.seenSignature = morphDocumentSignature(document);
            document.seenAt = now;
        }
        if(document.seenSignature != document.savedSignature) dirty.push_back(&document);
    }
    return dirty;
}

void ofxOceanodeTimelineManager::clearMorphDocuments() {
    morphDocuments.clear();
    morphDocumentKeys.clear();
}

bool ofxOceanodeTimelineManager::isMorphDocument(const ofxOceanodeTimelineCanvas* timelines) const {
    if(timelines == nullptr) return false;
    for(const auto& entry : morphDocuments) if(entry.second.timelines.get() == timelines) return true;
    return false;
}

void ofxOceanodeTimelineManager::dropMorphDocument(const std::string& folder) {
    if(folder.empty()) return;
    morphDocuments.erase(libraryKey(folder));
}

uint64_t ofxOceanodeTimelineManager::morphDocumentSignature(const MorphDocument& document) const {
    uint64_t hash = 1469598103934665603ull;
    auto add = [&](uint64_t word) { hash = (hash ^ word) * 1099511628211ull; };
    if(!document.timelines) return hash;
    add(document.timelines->timelines.size());
    for(const auto& timeline : document.timelines->timelines) add(sequenceSignature(*timeline));
    return hash;
}

bool ofxOceanodeTimelineManager::morphSourceDirty(const ofxOceanodeTimelineSequence& host, const std::string& sourceId,
                                                  bool exact) {
    auto* document = morphDocumentOf(morphSourceFolder(host, sourceId));
    if(document == nullptr) return false;
    // (Asked every frame by the editor: looked at a few times a second.)
    const float now = ofGetElapsedTimef();
    if(exact || document->seenAt < 0.0f || now - document->seenAt > 0.25f || now < document->seenAt) {
        document->seenSignature = morphDocumentSignature(*document);
        document->seenAt = now;
    }
    return document->seenSignature != document->savedSignature;
}

bool ofxOceanodeTimelineManager::writeMorphDocument(MorphDocument& document, std::string& error) const {
    if(!document.timelines) { error = "This source's timelines are not loaded."; return false; }
    if(!ofDirectory::doesDirectoryExist(document.folder)) {
        error = "The source's folder is gone: " + document.folder;
        return false;
    }
    const std::string file = ofFilePath::join(document.folder, document.macroFile ? kSequenceFile : "timeline.json");
    // The file as it is, in today's format: only its timelines are replaced
    // (a preset's timeline.json keeps its view, tempo and the rest).
    ofJson json = ofJson::object();
    if(ofFile::doesFileExist(file)) {
        json = upgradeTimelineDocument(ofLoadJson(file), document.macroFile);
        if(!json.is_object()) json = ofJson::object();
    }
    json["timelines"] = ofJson::array();
    for(const auto& timeline : document.timelines->timelines) {
        // As a macro saves its own: without what they drive outside the source.
        const bool reachesOut = std::any_of(timeline->tracks.begin(), timeline->tracks.end(), [](const auto& track) {
            return std::any_of(track.bindings.begin(), track.bindings.end(), [](const auto& binding) {
                return ofxOceanodeTimelineOutside::isOutside(binding.parameterPath);
            });
        });
        if(!reachesOut) { json["timelines"].push_back(sequenceToJson(*timeline)); continue; }
        ofxOceanodeTimelineSequence inside = *timeline;
        stripOutsideTargets(inside);
        json["timelines"].push_back(sequenceToJson(inside));
    }
    json["nextTimelineNumber"] = document.timelines->nextTimelineNumber;
    json["version"] = kPresetVersion;
    // A source keeps its Wave clips' audio in its own folder.
    ofxOceanodeTimelineSamples::embedWavePaths(json["timelines"], ofxOceanodeTimelineSamples::saveRoot(document.folder));
    if(!ofSavePrettyJson(file, json)) {
        error = "Could not write " + file;
        return false;
    }
    document.savedSignature = document.seenSignature = morphDocumentSignature(document);
    document.seenAt = ofGetElapsedTimef();
    return true;
}

bool ofxOceanodeTimelineManager::saveMorphSource(const ofxOceanodeTimelineSequence& host, const std::string& sourceId,
                                                 std::string& error) {
    error.clear();
    // Its patch too, when it was opened on the graph playing it alone and
    // changed there (its timelines are written with it: see saveMacroSequence).
    if(morphSourcePatchDirty(host, sourceId, true)) return saveMorphSourcePatch(host, sourceId, error);
    auto* document = morphDocumentOf(morphSourceFolder(host, sourceId));
    if(document == nullptr) {
        error = "This source's timelines are not loaded: it is read when one of its clips first plays.";
        return false;
    }
    return writeMorphDocument(*document, error);
}

ofxOceanodeTimelineCanvas* ofxOceanodeTimelineManager::getMacroTimelines(ofxOceanodeContainer& macroContainer) {
    pruneMacroSequences();
    for(const auto& entry : macroSequences)
        if(entry.address == &macroContainer) return entry.timelines.get();
    if(container == nullptr) return nullptr;
    auto* macro = owningMacro(*container, macroContainer);
    if(macro == nullptr) return nullptr;
    MacroSequenceEntry entry;
    entry.container = macro->getContainer();
    entry.address = &macroContainer;
    entry.libraryFolder = macro->isLocal() ? std::string() : libraryKey(macro->getCurrentMacroPath());
    // Another copy of the same library macro already has them.
    if(!entry.libraryFolder.empty())
        for(const auto& other : macroSequences)
            if(other.libraryFolder == entry.libraryFolder) entry.timelines = other.timelines;
    if(!entry.timelines) {
        entry.timelines = std::make_shared<ofxOceanodeTimelineCanvas>();
        entry.timelines->base = &macroContainer;
    }
    macroSequences.push_back(entry);
    return entry.timelines.get();
}

std::string ofxOceanodeTimelineManager::getMacroSequenceLabel(ofxOceanodeContainer& macroContainer) const {
    if(container != nullptr)
        if(auto* macro = owningMacro(*container, macroContainer)) {
            const auto title = macro->getNodeTitleSuffix();
            if(!title.empty()) return title;
        }
    const auto canvas = macroContainer.getCanvasID();
    const auto last = canvas.rfind(" / ");
    return last == std::string::npos ? canvas : canvas.substr(last + 3);
}

bool ofxOceanodeTimelineManager::macroIsGlobal(ofxOceanodeContainer& macroContainer) const {
    if(container == nullptr) return false;
    auto* macro = owningMacro(*container, macroContainer);
    return macro != nullptr && !macro->isLocal();
}

bool ofxOceanodeTimelineManager::macroCanvasAlive(const ofxOceanodeContainer& canvas) const {
    return container != nullptr && owningMacro(*container, canvas) != nullptr;
}

bool ofxOceanodeTimelineManager::saveGlobalMacro(ofxOceanodeContainer& macroContainer) {
    if(container == nullptr) return false;
    auto* macro = owningMacro(*container, macroContainer);
    return macro != nullptr && !macro->isLocal() && macro->saveGlobalDefinition();
}

void ofxOceanodeTimelineManager::prepareMacroSequence(const std::string& folder) {
    if(container == nullptr || folder.empty()) return;
    // A track's source: the document loadMacroSequence would make on its
    // first load, made now (every later graph of that source plays it).
    const std::string key = libraryKey(folder);
    for(const auto& sourceFolder : morphSourceFolders())
        if(libraryKey(sourceFolder) == key) {
            MacroMixerProfile::Scope profile("timelines: read and parse a source's document");
            ensureMorphDocument(folder);
            return;
        }
    // Any other folder (a Macro inside the source) is read by each load:
    // only the disk is asked now.
    MacroMixerProfile::Scope profile("timelines: read a nested Macro's file");
    std::string file = ofFilePath::join(folder, kSequenceFile);
    if(!ofFile::doesFileExist(file)) file = ofFilePath::join(folder, "timeline.json");
    if(ofFile::doesFileExist(file)) ofBufferFromFile(file);
}

void ofxOceanodeTimelineManager::loadMacroSequence(ofxOceanodeContainer& macroContainer, const std::string& folder) {
    if(container == nullptr) return;
    // (Timed for the MacroMixer's profile when a source loads or morphs.)
    std::optional<MacroMixerProfile::Scope> part;
    part.emplace("timelines: find the Macro");
    auto* macro = owningMacroListed(*container, macroContainer);
    if(macro == nullptr) return; // not a macro's container
    part.emplace("timelines: let go of the Macro's previous ones");
    pruneMacroSequences();
    const std::string canvas = macroContainer.getCanvasID();
    const std::string library = macro->isLocal() ? std::string() : libraryKey(folder);
    // The canvases above this macro, nearest first, with how far up each is:
    // they keep what its timelines drive outside it.
    std::vector<std::pair<ofxOceanodeTimelineCanvas*, size_t>> keepers;
    {
        const auto levels = ofxOceanodeTimelineOutside::canvasLevels(canvas);
        for(size_t above = levels.size(); above-- > 0;) {
            auto* keeper = above == 0 ? &rootTimelines
                : findCanvasTimelines(ofxOceanodeTimelineOutside::joinLevels(levels, 0, above));
            if(keeper != nullptr) keepers.emplace_back(keeper, levels.size() - above);
        }
        // Timelines of this macro about to be replaced: what they drive
        // outside it, as it is now, stays with those canvases (under the
        // definition they were loaded as), for when it comes back.
        const bool reloads = std::any_of(macroSequences.begin(), macroSequences.end(),
            [&](const auto& entry) { return entry.address == &macroContainer; });
        if(reloads)
            for(const auto& keeper : keepers) {
                const std::string keeperCanvas = ofxOceanodeTimelineOutside::joinLevels(levels, 0, levels.size() - keeper.second);
                keeper.first->outsideTargets = outsideTargetsJson(keeperCanvas, *keeper.first);
            }
    }
    // This container's previous sequence (a reload, or a switch between local
    // and library): what it played stops and rewinds, and what it drove is no
    // longer marked as timelined, before the loaded one takes its place.
    const auto previous = std::find_if(macroSequences.begin(), macroSequences.end(),
        [&](const auto& entry) { return entry.address == &macroContainer; });
    if(previous != macroSequences.end()) {
        std::vector<TimelineRef> refs;
        for(const auto& timeline : previous->timelines->timelines) refs.push_back({canvas, timeline->timelineId});
        for(const auto& ref : refs) {
            // A timeline of the same id in the loaded sequence keeps this
            // one's engine, which holds this one's content until its next
            // update: rewound below, it would write this one's start (a
            // Global Track's first keyframe) over the values of now, and
            // what the loaded timeline does not drive would stay there.
            for(auto& player : players)
                if(player->ref.canvas == ref.canvas && player->ref.timeline == ref.timeline) player->awaitingSync = true;
            // Its own transport only: the global one is not the macro's to stop.
            if(auto transport = transportFor(ref); transport != nullptr && transport->isDerived()) {
                transport->cancelPendingActions();
                transport->stop();
            }
            const auto* sequence = timelineFor(ref);
            if(sequence == nullptr) continue;
            for(const auto& track : sequence->tracks)
                for(const auto& binding : track.bindings)
                    if(auto* parameter = container->findTimelineParameter(absolutePathIn(canvas, binding.parameterPath)))
                        parameter->setTimelined(false);
        }
        macroSequences.erase(previous);
    }
    MacroSequenceEntry entry;
    entry.container = macro->getContainer();
    entry.address = &macroContainer;
    entry.libraryFolder = library;
    // A library definition already in memory is shared as it is (with any edits not yet saved).
    if(!library.empty())
        for(const auto& other : macroSequences)
            if(other.libraryFolder == library) entry.timelines = other.timelines;
    // A source of a Macro Morphing Track: every graph built from its folder
    // plays the timelines read the first time, with the edits made since
    // (its source document), not the folder's again.
    MorphDocument* document = nullptr;
    if(!entry.timelines && library.empty()) {
        const std::string key = libraryKey(folder);
        for(const auto& sourceFolder : morphSourceFolders())
            if(libraryKey(sourceFolder) == key) { document = &morphDocuments[key]; break; }
        if(document != nullptr && document->timelines) {
            entry.timelines = document->timelines;
            entry.timelines->base = &macroContainer;
            for(auto& timeline : entry.timelines->timelines) timeline->base = &macroContainer;
        }
    }
    if(!entry.timelines) {
        part.emplace("timelines: read and parse the file");
        entry.timelines = std::make_shared<ofxOceanodeTimelineCanvas>();
        entry.timelines->base = &macroContainer;
        // A macro's own timelines (sequence.json), or, for a preset folder
        // loaded as a Macro (a MacroMixer's source), the preset's own
        // timelines (timeline.json): its root canvas's become this macro's.
        std::string file = ofFilePath::join(folder, kSequenceFile);
        const bool macroFile = ofFile::doesFileExist(file);
        if(!macroFile) file = ofFilePath::join(folder, "timeline.json");
        if(ofFile::doesFileExist(file)) {
            ofJson json = ofLoadJson(file);
            ofxOceanodeTimelineSamples::rebaseWavePaths(json, folder);
            canvasFromJson(*entry.timelines, upgradeTimelineDocument(std::move(json), macroFile));
        }
        for(auto& timeline : entry.timelines->timelines) timeline->loadStamp = ofxOceanodeTimelineSequence::nextLoadStamp();
        if(document != nullptr) {
            document->timelines = entry.timelines;
            document->folder = folder;
            document->macroFile = macroFile;
            document->savedSignature = morphDocumentSignature(*document);
            document->seenAt = -1.0f;
        }
    }
    part.emplace("timelines: what they drive outside the Macro, play on load");
    macroSequences.push_back(entry);
    // What these timelines drive outside the macro, from the canvases above
    // it. (While a whole project loads those still hold the one before:
    // each gives its own again once it has loaded, see restoreOutsideTargets.)
    {
        const auto levels = ofxOceanodeTimelineOutside::canvasLevels(canvas);
        bool adopted = false;
        for(const auto& keeper : keepers) {
            if(keeper.first == entry.timelines.get()) continue;
            adopted = adoptOutsideTargets(entry, *keeper.first, keeper.second,
                ofxOceanodeTimelineOutside::joinLevels(levels, levels.size() - keeper.second, levels.size())) || adopted;
        }
        if(adopted) invalidateSchedule();
    }
    // What the timelines of the macros inside this one drive on its canvas
    // is kept here (those macros loaded before it).
    restoreOutsideTargets(canvas, *entry.timelines);
    // Older project files kept which timelines played free, and whose clips
    // a macro's nodes followed, apart from the macro: now in its timelines'
    // own settings.
    for(auto& timeline : entry.timelines->timelines) {
        if(legacyFreeTimelines.count({canvas, timeline->timelineId}) > 0) timeline->play.free = true;
        if(legacyClipFollowTimelines.count({canvas, timeline->timelineId}) > 0) setNodesFollowClips({canvas, timeline->timelineId}, true);
    }
    // Its timelines that play on their own and are set to play on load start
    // (while the macro is active).
    for(const auto& timeline : entry.timelines->timelines) playOnLoadPending.insert({canvas, timeline->timelineId});
    invalidateEvaluationIndexes();
}

bool ofxOceanodeTimelineManager::macrosActive(Player& player) const {
    if(container == nullptr || player.ref.canvas.empty()) return true; // refs are normalized: "" is the root
    auto canvas = player.canvas.lock();
    if(canvas == nullptr) return true;
    // Found again only when a canvas holding one of them changed its nodes.
    bool stale = player.macros.empty();
    for(const auto& link : player.macros) {
        std::shared_ptr<ofxOceanodeContainer> held = link.heldByRoot ? nullptr : link.holder.lock();
        const ofxOceanodeContainer* holder = link.heldByRoot ? container : held.get();
        if(holder == nullptr || holder->getNodesRevision() != link.revision) { stale = true; break; }
    }
    if(stale) {
        player.macros.clear();
        std::function<bool(ofxOceanodeContainer&, const std::shared_ptr<ofxOceanodeContainer>&)> find =
            [&](ofxOceanodeContainer& from, const std::shared_ptr<ofxOceanodeContainer>& fromShared) {
                for(auto* node : from.getAllModules()) {
                    auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel());
                    if(macro == nullptr || !macro->getContainer()) continue;
                    player.macros.push_back({macro, fromShared, fromShared == nullptr, from.getNodesRevision()});
                    if(macro->getContainer() == canvas || find(*macro->getContainer(), macro->getContainer())) return true;
                    player.macros.pop_back();
                }
                // A timeline guest (a MacroMixer's graph) is no macro: only the
                // Macros inside it count.
                for(const auto& guest : from.getTimelineGuests())
                    if(find(*guest, guest)) return true;
                return false;
            };
        if(!find(*container, nullptr)) return true; // not under a macro after all
    }
    for(const auto& link : player.macros)
        if(!link.macro->isActive()) return false;
    return true;
}

bool ofxOceanodeTimelineManager::saveMacroSequence(const ofxOceanodeContainer& macroContainer, const std::string& folder) const {
    pruneMacroSequences();
    const auto found = std::find_if(macroSequences.begin(), macroSequences.end(),
        [&](const auto& entry) { return entry.address == &macroContainer; });
    // A Macro Morphing Track's source saved from its graph: its timelines go
    // where they were read from (a preset's timeline.json, which the preset
    // opened on its own reads), not into a sequence.json beside it.
    if(found != macroSequences.end())
        for(auto& document : morphDocuments)
            if(document.second.timelines == found->timelines) {
                std::string error;
                if(writeMorphDocument(document.second, error)) return true;
                ofLogError("ofxOceanodeTimeline") << "Saving a source's timelines: " << error;
                return false;
            }
    const std::string file = ofFilePath::join(folder, kSequenceFile);
    // What the macros inside this one drive on its canvas is saved here.
    const ofJson outside = found == macroSequences.end() ? ofJson::array()
        : outsideTargetsJson(macroContainer.getCanvasID(), *found->timelines);
    // No timeline: no file, so a removed one does not come back.
    if(found == macroSequences.end() || (found->timelines->timelines.empty() && outside.empty())) {
        if(ofFile::doesFileExist(file)) ofFile::removeFile(file);
        return true;
    }
    // Its timelines without what they drive outside the macro: that is
    // saved by the canvas the parameter lives in, so the macro stays the
    // same wherever it is used.
    ofJson json;
    json["timelines"] = ofJson::array();
    for(const auto& timeline : found->timelines->timelines) {
        const bool reachesOut = std::any_of(timeline->tracks.begin(), timeline->tracks.end(), [](const auto& track) {
            return std::any_of(track.bindings.begin(), track.bindings.end(), [](const auto& binding) {
                return ofxOceanodeTimelineOutside::isOutside(binding.parameterPath);
            });
        });
        if(!reachesOut) { json["timelines"].push_back(sequenceToJson(*timeline)); continue; }
        ofxOceanodeTimelineSequence inside = *timeline;
        stripOutsideTargets(inside);
        json["timelines"].push_back(sequenceToJson(inside));
    }
    json["nextTimelineNumber"] = found->timelines->nextTimelineNumber;
    if(!outside.empty()) json["outsideTargets"] = outside;
    json["version"] = kPresetVersion;
    // Wave clips' audio goes with the macro: in the open preset's samples
    // folder for a macro inside it, in a global macro's own folder otherwise.
    // (Nothing is copied on a copy, cut, encapsulate or undo save.)
    ofxOceanodeTimelineSamples::embedWavePaths(json["timelines"],
        ofxOceanodeTimelineSamples::saveRoot(folder, ofxOceanodeShared::getCurrentPresetPath()));
    return ofSavePrettyJson(file, json);
}


namespace {
// The macro container with this canvas id, searched from `from` down (a
// timeline guest's canvas, a MacroMixer's graph, nests under its host's).
ofxOceanodeContainer* containerWithCanvas(ofxOceanodeContainer& from, const std::string& canvasID) {
    auto within = [&](ofxOceanodeContainer& inner) -> ofxOceanodeContainer* {
        if(inner.getCanvasID() == canvasID) return &inner;
        if(canvasID.rfind(inner.getCanvasID() + " / ", 0) == 0) return containerWithCanvas(inner, canvasID);
        return nullptr;
    };
    for(auto* node : from.getAllModules()) {
        auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel());
        if(macro == nullptr || !macro->getContainer()) continue;
        if(auto* found = within(*macro->getContainer())) return found;
    }
    for(const auto& guest : from.getTimelineGuests())
        if(auto* found = within(*guest)) return found;
    return nullptr;
}

bool isRootCanvas(const std::string& canvasID) { return canvasID.empty() || canvasID == "Canvas" || canvasID == "0"; }
} // namespace

ofxOceanodeContainer* ofxOceanodeTimelineManager::findMacroContainer(const ofxOceanodeTimelineSequence& sequence,
                                                                     const ofxOceanodeTimelineTrack& track) const {
    if(container == nullptr || !track.isMacroTrack()) return nullptr;
    const auto* base = sequence.base != nullptr ? sequence.base : container;
    if(track.macroCanvas == ".") return const_cast<ofxOceanodeContainer*>(base); // another timeline of its own canvas
    const std::string canvas = isRootCanvas(base->getCanvasID()) ? track.macroCanvas
                                                                 : base->getCanvasID() + " / " + track.macroCanvas;
    return containerWithCanvas(*container, canvas);
}

ofxOceanodeAbstractParameter* ofxOceanodeTimelineManager::macroNodeParameter(const ofxOceanodeContainer& macroContainer,
                                                                           const std::string& name) const {
    if(container == nullptr) return nullptr;
    auto* macro = owningMacro(*container, macroContainer);
    if(macro == nullptr || !macro->getParameterGroup().contains(name)) return nullptr;
    return dynamic_cast<ofxOceanodeAbstractParameter*>(&macro->getParameterGroup().get(name));
}

namespace {
// An absolute path (or canvas id) as seen from inside the canvas `base`:
// empty when it is not inside it.
std::string relativeTo(const std::string& base, const std::string& path) {
    if(isRootCanvas(base)) return path;
    if(path.rfind(base + "::", 0) == 0) return path.substr(base.size() + 2);
    if(path.rfind(base + " / ", 0) == 0) return path.substr(base.size() + 3);
    return std::string();
}
} // namespace

int ofxOceanodeTimelineManager::retargetAllParameterPaths(const std::map<std::string, std::string>& oldToNew) {
    int changed = 0;
    // (Nodes moved, not parameters re-pointed: channel tracks follow their
    // node. Their paths are the root's, absolute.)
    followChannelNodes = true;
    for(auto& timeline : rootTimelines.timelines) changed += retargetParameterPaths(*timeline, oldToNew);
    followChannelNodes = false;
    pruneMacroSequences();
    // A macro canvas's timelines hold paths relative to their macro.
    for(const auto& entry : macroSequences) {
        const std::string base = entry.address->getCanvasID();
        std::map<std::string, std::string> relative;
        for(const auto& [from, to] : oldToNew) {
            const auto relativeFrom = relativeTo(base, from), relativeNew = relativeTo(base, to);
            if(!relativeFrom.empty() && !relativeNew.empty()) relative[relativeFrom] = relativeNew;
        }
        if(!relative.empty())
            for(auto& timeline : entry.timelines->timelines) changed += retargetParameterPaths(*timeline, relative);
        // What they drive outside the macro, by its path from the root.
        for(auto& timeline : entry.timelines->timelines) for(auto& track : timeline->tracks) for(auto& binding : track.bindings) {
            if(!ofxOceanodeTimelineOutside::isOutside(binding.parameterPath)) continue;
            const auto moved = oldToNew.find(absolutePathIn(base, binding.parameterPath));
            if(moved == oldToNew.end() || moved->second.empty() || moved->second == moved->first) continue;
            binding.parameterPath = ofxOceanodeTimelineOutside::relativePath(base, moved->second);
            binding.missingTarget = false;
            changed++;
        }
    }
    return changed;
}

void ofxOceanodeTimelineManager::collectBoundParameters(std::unordered_set<ofxOceanodeAbstractParameter*>& result) const {
    if(container == nullptr) return;
    auto collect = [&](const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeContainer& base) {
        for(const auto& track : sequence.tracks)
            for(const auto& binding : track.bindings)
                if(auto* parameter = findTarget(base, binding.parameterPath)) result.insert(parameter);
    };
    for(const auto& timeline : rootTimelines.timelines) collect(*timeline, *container);
    pruneMacroSequences();
    for(const auto& entry : macroSequences)
        for(const auto& timeline : entry.timelines->timelines) collect(*timeline, *entry.address);
}

void ofxOceanodeTimelineManager::collectGlobalDrivenParameters(std::unordered_set<ofxOceanodeAbstractParameter*>& result) const {
    if(container == nullptr) return;
    // As rebuildGlobalChannels chooses its channels.
    auto collect = [&](const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeContainer& base) {
        for(const auto& track : sequence.tracks) {
            if(!track.isGlobalTrack) continue;
            for(const auto& clip : track.clips) {
                if(clip.globalKeyframes.size() < 2) continue;
                std::map<std::string, const std::string*> first;
                std::set<std::string> differing;
                for(const auto& keyframe : clip.globalKeyframes) {
                    if(!keyframe.values) continue;
                    for(const auto& value : *keyframe.values) {
                        const auto found = first.emplace(value.first, &value.second);
                        if(!found.second && *found.first->second != value.second) differing.insert(value.first);
                    }
                }
                for(const auto& path : differing)
                    if(auto* parameter = findTarget(base, path))
                        if(globalControlOf(*parameter).control) result.insert(parameter);
            }
        }
    };
    for(const auto& timeline : rootTimelines.timelines) collect(*timeline, *container);
    pruneMacroSequences();
    for(const auto& entry : macroSequences)
        for(const auto& timeline : entry.timelines->timelines) collect(*timeline, *entry.address);
}

void ofxOceanodeTimelineManager::removeBindingsOf(ofxOceanodeAbstractParameter& parameter) {
    // Every timeline: by the path each one saves for the parameter.
    auto remove = [&](ofxOceanodeTimelineSequence& sequence) {
        const auto resolver = resolverFor(sequence);
        std::string path = resolver.pathOf(parameter);
        if(path.empty()) path = resolver.outsidePathOf(parameter); // driven from inside a macro below it
        if(path.empty()) return;
        std::vector<std::pair<std::string, std::string>> bindings;
        for(const auto& track : sequence.tracks)
            for(const auto& binding : track.bindings)
                if(binding.parameterPath == path) bindings.emplace_back(track.id, binding.id);
        for(const auto& binding : bindings) removeBinding(sequence, binding.first, binding.second);
    };
    for(auto& timeline : rootTimelines.timelines) remove(*timeline);
    pruneMacroSequences();
    for(const auto& entry : macroSequences)
        for(auto& timeline : entry.timelines->timelines) remove(*timeline);
}



ofxOceanodeTimelineSequence* ofxOceanodeTimelineManager::encapsulationTarget(ofxOceanodeContainer& macroContainer, bool& made) {
    made = false;
    auto* list = getMacroTimelines(macroContainer);
    if(list == nullptr) return nullptr;
    if(list->timelines.empty()) made = !createTimeline(macroContainer.getCanvasID(), getMacroSequenceLabel(macroContainer)).empty();
    return list->timelines.empty() ? nullptr : list->timelines.front().get();
}

ofJson ofxOceanodeTimelineManager::moveTracksIntoMacro(ofxOceanodeTimelineSequence& source, ofxOceanodeTimelineSequence& target,
                                                       ofxOceanodeContainer& macroContainer, const std::string& relativeCanvas,
                                                       const std::set<std::string>* onlyIds, const std::string& macroTrackId) {
    const std::string& macro = relativeCanvas;
    auto inside = [&](const std::string& path) {
        return path.rfind(macro + "::", 0) == 0 || path.rfind(macro + " / ", 0) == 0;
    };
    auto strip = [&](const std::string& path) {
        return path.rfind(macro + "::", 0) == 0 ? path.substr(macro.size() + 2) : path.substr(macro.size() + 3);
    };
    // Tracks driving only what is inside the macro (a macro track: a macro inside it).
    std::vector<size_t> moving;
    for(size_t i = 0; i < source.tracks.size(); ++i) {
        const auto& track = source.tracks[i];
        if(track.isFolder || track.isWaveTrack) continue;
        if(onlyIds != nullptr && onlyIds->count(track.id) == 0) continue;
        const bool movable = track.isMacroTrack()
            ? track.macroCanvas.rfind(macro + " / ", 0) == 0
            : !track.bindings.empty() && std::all_of(track.bindings.begin(), track.bindings.end(),
                                                     [&](const auto& binding) { return inside(binding.parameterPath); });
        if(movable) moving.push_back(i);
    }
    ofJson record = {{"macroCanvas", macro}};
    if(moving.empty()) return record;

    // As they were here, for undo; and where the first one was.
    ofxOceanodeTimelineSequence moved;
    double end = 0.0;
    for(const auto index : moving) {
        moved.tracks.push_back(source.tracks[index]);
        for(const auto& clip : source.tracks[index].clips) end = std::max(end, clip.startBeat + clip.durationBeats);
    }
    record["tracks"] = sequenceToJson(moved);
    record["indices"] = moving;
    const std::string firstParent = source.tracks[moving.front()].parentId;
    size_t firstIndex = 0;
    for(size_t i = 0; i < moving.front(); ++i)
        if(source.tracks[i].parentId == firstParent && std::find(moving.begin(), moving.end(), i) == moving.end()) ++firstIndex;

    // Into the macro's timeline, its paths relative to the macro.
    for(auto track : moved.tracks) {
        if(target.findTrack(track.id) != nullptr) continue; // already there (a redo of a restored macro)
        for(auto& binding : track.bindings) binding.parameterPath = strip(binding.parameterPath);
        if(track.isMacroTrack()) track.macroCanvas = strip(track.macroCanvas);
        for(auto& clip : track.clips)
            for(auto& lane : clip.lanes) {
                std::decay_t<decltype(lane.targetProbability)> relative;
                for(const auto& [path, chance] : lane.targetProbability) relative[inside(path) ? strip(path) : path] = chance;
                lane.targetProbability = std::move(relative);
            }
        track.parentId.clear();
        target.tracks.push_back(std::move(track));
    }
    // Out of here, with their clips' group memberships.
    std::set<std::string> movedIds;
    for(const auto& track : moved.tracks) movedIds.insert(track.id);
    for(auto it = moving.rbegin(); it != moving.rend(); ++it) source.tracks.erase(source.tracks.begin() + static_cast<std::ptrdiff_t>(*it));
    for(auto& group : source.clipGroups)
        group.members.erase(std::remove_if(group.members.begin(), group.members.end(),
            [&](const auto& member) { return movedIds.count(member.first) > 0; }), group.members.end());
    source.clipGroups.erase(std::remove_if(source.clipGroups.begin(), source.clipGroups.end(),
        [](const auto& group) { return group.members.size() < 2; }), source.clipGroups.end());
    source.normalizeFolders();

    // A macro track in their place: one clip playing the macro's timeline as they played.
    TimelineRef targetRef;
    std::string trackId;
    if(refOf(target, targetRef)) trackId = createTimelineTrack(source, targetRef);
    if(auto* track = getTrack(source, trackId); track != nullptr && !macroTrackId.empty() && source.findTrack(macroTrackId) == nullptr) {
        track->id = macroTrackId;
        trackId = macroTrackId;
    }
    if(!trackId.empty()) {
        createMacroClip(source, trackId, 0.0, end > 0.0 ? end : getBeatsPerBar());
        moveTrack(source, trackId, firstParent, firstIndex);
    }
    record["macroTrack"] = trackId;
    // Their history no longer matches either timeline.
    sequenceHistories.erase(&source);
    sequenceHistories.erase(&target);
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return record;
}

ofJson ofxOceanodeTimelineManager::encapsulateParameters(ofxOceanodeContainer& canvas, ofxOceanodeContainer& macroContainer,
                                                         const std::map<std::string, std::string>& oldToNew, bool moveIntoMacro) {
    lastEncapsulatedPaths = oldToNew;
    retargetAllParameterPaths(oldToNew);
    if(!moveIntoMacro) return ofJson();
    // From every timeline of the canvas, into the macro's first timeline
    // (made for it when it has none).
    auto* sources = canvasTimelines(canvasIdOf(canvas));
    const auto relative = relativeTo(canvas.getCanvasID(), macroContainer.getCanvasID());
    if(sources == nullptr || relative.empty()) return ofJson();
    bool made = false;
    auto* target = encapsulationTarget(macroContainer, made);
    TimelineRef targetRef;
    if(target == nullptr || !refOf(*target, targetRef)) return ofJson();
    ofJson record = {{"macroCanvas", relative}, {"macroTimeline", targetRef.timeline}, {"madeTimeline", made},
                     {"moves", ofJson::array()}};
    const auto timelines = sources->timelines; // the list is stable while moving
    for(const auto& source : timelines) {
        auto move = moveTracksIntoMacro(*source, *target, macroContainer, relative, nullptr, std::string());
        if(!move.contains("tracks")) continue; // nothing of this timeline went in
        move["sourceTimeline"] = source->timelineId;
        record["moves"].push_back(std::move(move));
    }
    if(record["moves"].empty() && made) {
        removeTimeline(targetRef);
        record["madeTimeline"] = false;
    }
    return record;
}

void ofxOceanodeTimelineManager::replayParameterMove(ofxOceanodeContainer& canvas, ofxOceanodeContainer* macroContainer,
                                                     const std::map<std::string, std::string>& oldToNew,
                                                     const ofJson& record, bool backwards) {
    const bool movedTracks = record.is_object() && record.contains("moves") && record["moves"].is_array();
    auto* sources = movedTracks ? canvasTimelines(canvasIdOf(canvas)) : nullptr;
    if(!backwards) {
        retargetAllParameterPaths(oldToNew);
        if(sources == nullptr || macroContainer == nullptr) return;
        bool made = false;
        auto* target = encapsulationTarget(*macroContainer, made);
        if(target == nullptr) return;
        for(const auto& move : record["moves"]) {
            auto* source = sources->find(move.value("sourceTimeline", std::string()));
            if(source == nullptr) continue;
            std::set<std::string> ids;
            for(const auto& track : move["tracks"].value("tracks", ofJson::array())) ids.insert(track.value("id", std::string()));
            moveTracksIntoMacro(*source, *target, *macroContainer, move.value("macroCanvas", std::string()), &ids,
                                move.value("macroTrack", std::string()));
        }
        return;
    }
    if(sources != nullptr) {
        for(const auto& move : record["moves"]) {
            auto* source = sources->find(move.value("sourceTimeline", std::string()));
            if(source == nullptr) continue;
            // The macro track goes; the tracks come back where they were.
            const auto macroTrack = move.value("macroTrack", std::string());
            if(!macroTrack.empty()) removeTrack(*source, macroTrack);
            ofxOceanodeTimelineSequence restored;
            sequenceFromJson(restored, move["tracks"]);
            const auto indices = move.value("indices", std::vector<size_t>());
            for(size_t i = 0; i < restored.tracks.size(); ++i) {
                if(source->findTrack(restored.tracks[i].id) != nullptr) continue;
                const size_t at = std::min(i < indices.size() ? indices[i] : source->tracks.size(), source->tracks.size());
                source->tracks.insert(source->tracks.begin() + static_cast<std::ptrdiff_t>(at), std::move(restored.tracks[i]));
            }
            source->normalizeFolders();
            sequenceHistories.erase(source);
        }
        // A timeline made for the macro by the move, left with nothing: gone again.
        if(macroContainer != nullptr && record.value("madeTimeline", false)) {
            const TimelineRef targetRef{macroContainer->getCanvasID(), record.value("macroTimeline", std::string())};
            if(const auto* target = findTimeline(targetRef); target != nullptr && target->tracks.empty()) removeTimeline(targetRef);
        }
    }
    std::map<std::string, std::string> newToOld;
    for(const auto& [from, to] : oldToNew) newToOld[to] = from;
    retargetAllParameterPaths(newToOld);
    invalidateEvaluationIndexes();
    invalidateSchedule();
}

// ---- The automation of copied nodes ----

namespace {
constexpr const char* kClipboardFile = "clipboardTimelines.json";
}

std::string ofxOceanodeTimelineManager::clipboardPresetIdentity() {
    const std::string path = ofxOceanodeShared::getCurrentPresetPath();
    if(!path.empty()) return "preset:" + path;
    // Never saved: the same one for as long as the application runs.
    static const std::string run = "unsaved:" + ofToString(ofGetSystemTimeMicros()) + "-" + ofToString(ofRandom(1e9f), 0);
    return run;
}

void ofxOceanodeTimelineManager::saveClipboardAutomation(ofxOceanodeContainer& canvas, const std::vector<ofxOceanodeNode*>& nodes,
                                                         const std::string& folder) {
    if(container == nullptr || nodes.empty()) return;
    const std::string copied = canvasIdOf(canvas);
    // What was copied, as paths relative to the canvas start: a node's
    // parameters, and everything inside a macro.
    std::vector<std::string> nodePrefixes, macroPrefixes;
    for(auto* node : nodes) {
        if(node == nullptr) continue;
        nodePrefixes.push_back(node->getParameters().getEscapedName() + "/");
        auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel());
        if(macro == nullptr || !macro->getContainer()) continue;
        const std::string inner = relativeTo(copied, macro->getContainer()->getCanvasID());
        if(!inner.empty()) macroPrefixes.push_back(inner);
    }
    auto isCopied = [&](const std::string& path) {
        if(path.empty()) return false;
        for(const auto& prefix : nodePrefixes) if(path.rfind(prefix, 0) == 0) return true;
        for(const auto& prefix : macroPrefixes)
            if(path.rfind(prefix + "::", 0) == 0 || path.rfind(prefix + " / ", 0) == 0) return true;
        return false;
    };
    // The canvas's timelines and those of every canvas around it, from the root down.
    std::vector<std::string> canvases{std::string()};
    for(size_t at = copied.find(" / "); !copied.empty(); at = copied.find(" / ", at + 3)) {
        canvases.push_back(at == std::string::npos ? copied : copied.substr(0, at));
        if(at == std::string::npos) break;
    }
    ofJson timelines = ofJson::array();
    for(const auto& owner : canvases) {
        // The copied canvas as that timeline's paths name it ("": its own).
        const std::string within = owner == copied ? std::string() : relativeTo(owner, copied);
        auto toCopied = [&](const std::string& path) {
            const std::string relative = within.empty() ? path : relativeTo(within, path);
            return isCopied(relative) ? relative : std::string();
        };
        for(const auto& ref : timelinesOfCanvas(owner)) {
            const auto* source = findTimeline(ref);
            if(source == nullptr) continue;
            // A wave, Global or macro track drives no copied parameter by a binding.
            auto drives = [&](const ofxOceanodeTimelineTrack& track) {
                if(track.isFolder || track.isWaveTrack || track.isGlobalTrack || track.isMarkerTrack || track.isMacroTrack()) return false;
                return std::any_of(track.bindings.begin(), track.bindings.end(),
                                   [&](const auto& binding) { return !toCopied(binding.parameterPath).empty(); });
            };
            // (Copies are made every time nodes are: nothing is, of a timeline that drives none.)
            if(std::none_of(source->tracks.begin(), source->tracks.end(), drives)) continue;
            auto kept = *source;
            kept.tracks.clear();
            for(const auto& original : source->tracks) {
                if(!drives(original)) continue;
                auto track = original;
                // A binding to anything else is left without a path: it is dropped on paste.
                for(auto& binding : track.bindings) binding.parameterPath = toCopied(binding.parameterPath);
                for(auto& clip : track.clips)
                    for(auto& lane : clip.lanes) {
                        std::decay_t<decltype(lane.targetProbability)> relative;
                        for(const auto& [path, chance] : lane.targetProbability)
                            if(const auto moved = toCopied(path); !moved.empty()) relative[moved] = chance;
                        lane.targetProbability = std::move(relative);
                    }
                track.parentId.clear(); // its folder stays behind
                kept.tracks.push_back(std::move(track));
            }
            if(kept.tracks.empty()) continue;
            for(auto& group : kept.clipGroups)
                group.members.erase(std::remove_if(group.members.begin(), group.members.end(),
                    [&](const auto& member) { return kept.findTrack(member.first) == nullptr; }), group.members.end());
            kept.clipGroups.erase(std::remove_if(kept.clipGroups.begin(), kept.clipGroups.end(),
                [](const auto& group) { return group.members.size() < 2; }), kept.clipGroups.end());
            kept.normalizeFolders();
            timelines.push_back({{"name", timelineName(ref)}, {"sequence", sequenceToJson(kept)}});
        }
    }
    if(timelines.empty()) return; // nothing drives them: no file, no question on paste
    ofSavePrettyJson(ofFilePath::join(folder, kClipboardFile),
                     {{"version", kPresetVersion}, {"preset", clipboardPresetIdentity()}, {"timelines", timelines}});
}

void ofxOceanodeTimelineManager::offerClipboardAutomation(ofxOceanodeContainer& canvas, const std::string& folder,
                                                          const std::map<std::string, std::string>& oldToNew) {
    const std::string file = ofFilePath::join(folder, kClipboardFile);
    if(container == nullptr || !ofFile::doesFileExist(file)) return;
    const ofJson document = ofLoadJson(file);
    if(!document.is_object() || !document.contains("timelines") || !document["timelines"].is_array()) return;
    if(document.value("version", kPresetVersion) > kPresetVersion) return; // written by a newer version
    // Pasted where it was copied: its timelines are here already.
    if(document.value("preset", std::string()) == clipboardPresetIdentity()) return;
    ClipboardPasteRequest request;
    request.canvas = canvasIdOf(canvas);
    for(const auto& [from, to] : oldToNew) {
        const std::string relative = relativeTo(request.canvas, to);
        if(!relative.empty()) request.paths[from] = relative;
    }
    request.timelines = ofJson::array();
    for(const auto& entry : document["timelines"]) {
        if(!entry.is_object() || !entry.contains("sequence")) continue;
        // Its tracks that drive something pasted (a node may have failed to).
        int tracks = 0;
        for(const auto& track : entry["sequence"].value("tracks", ofJson::array())) {
            bool drives = false;
            for(const auto& binding : track.value("bindings", ofJson::array()))
                drives = drives || request.paths.count(binding.value("parameterPath", std::string())) > 0;
            tracks += drives ? 1 : 0;
        }
        if(tracks == 0) continue;
        request.tracks += tracks;
        request.names.push_back(entry.value("name", std::string("Timeline")));
        request.timelines.push_back(entry);
    }
    if(request.timelines.empty()) return;
    pendingClipboardPaste = std::move(request);
    clipboardPasteRequested = true;
}

std::vector<ofxOceanodeTimelineManager::TimelineRef>
ofxOceanodeTimelineManager::pasteClipboardAutomation(const ClipboardPasteRequest& request) {
    std::vector<TimelineRef> made;
    if(container == nullptr || canvasContainer(request.canvas) == nullptr || !request.timelines.is_array()) return made;
    for(const auto& entry : request.timelines) {
        const std::string name = entry.value("name", std::string());
        const auto ref = addTimeline(request.canvas, name);
        auto* sequence = ref.timeline.empty() ? nullptr : timelineFor(ref);
        if(sequence == nullptr) continue;
        const std::string given = sequence->play.name;
        sequenceFromJson(*sequence, entry["sequence"]); // keeps its new id and its canvas
        sequence->play.name = given;
        sequence->play.nodesFollowClips = false; // one per canvas: not this one's to take
        // What did not come along: bindings to nodes that were not pasted,
        // then the tracks left driving nothing.
        std::vector<std::pair<std::string, std::string>> gone;
        for(const auto& track : sequence->tracks)
            for(const auto& binding : track.bindings)
                if(request.paths.count(binding.parameterPath) == 0) gone.emplace_back(track.id, binding.id);
        for(const auto& [trackId, bindingId] : gone) removeBinding(*sequence, trackId, bindingId);
        std::vector<std::string> empty;
        for(const auto& track : sequence->tracks) if(track.bindings.empty()) empty.push_back(track.id);
        for(const auto& trackId : empty) removeTrack(*sequence, trackId);
        // Onto the pasted nodes.
        retargetParameterPaths(*sequence, request.paths);
        for(auto& track : sequence->tracks) {
            for(auto& binding : track.bindings) binding.missingTarget = false;
            for(auto& clip : track.clips)
                for(auto& lane : clip.lanes) {
                    std::decay_t<decltype(lane.targetProbability)> moved;
                    for(const auto& [path, chance] : lane.targetProbability)
                        if(const auto to = request.paths.find(path); to != request.paths.end()) moved[to->second] = chance;
                    lane.targetProbability = std::move(moved);
                }
        }
        // The root's timelines flag what they drive here (a macro's: its engine).
        if(request.canvas.empty())
            for(const auto& track : sequence->tracks)
                for(const auto& binding : track.bindings) refreshTimelineFlag(binding.parameterPath);
        sequence->loadStamp = ofxOceanodeTimelineSequence::nextLoadStamp(); // the editor fits it like a loaded one
        sequenceHistories.erase(sequence);
        made.push_back(ref);
    }
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return made;
}

// ---- Copied tracks and clips ----

namespace {
// Every binding a lane drives or plays a note role on.
std::vector<std::string*> laneBindingSlots(ofxOceanodeTimelineLane& lane) {
    std::vector<std::string*> slots;
    for(auto& id : lane.bindingIds) slots.push_back(&id);
    for(auto& id : lane.hiddenBindingIds) slots.push_back(&id);
    for(auto* role : {&lane.pianoPitchBindingId, &lane.pianoGateBindingId, &lane.pianoVelocityBindingId,
                      &lane.drumDurationBindingId, &lane.drumFilterBindingId, &lane.drumStutterBindingId})
        slots.push_back(role);
    return slots;
}
std::string normalizedCanvas(const std::string& canvas) {
    return ofxOceanodeTimelineManager::normalizedRef({canvas, std::string()}).canvas;
}
} // namespace

int ofxOceanodeTimelineManager::copyTracks(const ofxOceanodeTimelineSequence& sequence,
                                           const std::vector<std::string>& trackIds) {
    TrackClipboard clipboard;
    clipboard.kind = TrackClipboard::Kind::Tracks;
    clipboard.pattern = sequence.pattern;
    TimelineRef ref;
    if(refOf(sequence, ref)) { clipboard.canvas = normalizedCanvas(ref.canvas); clipboard.timeline = ref.timeline; }
    const std::set<std::string> chosen(trackIds.begin(), trackIds.end());
    // A track chosen, or inside a folder chosen.
    auto included = [&](const ofxOceanodeTimelineTrack& track) {
        for(const auto* at = &track; at != nullptr; at = at->parentId.empty() ? nullptr : sequence.findTrack(at->parentId))
            if(chosen.count(at->id) > 0) return true;
        return false;
    };
    std::set<std::string> kept;
    for(const auto& track : sequence.tracks) {
        if(track.isMorphTrack || !included(track)) continue;
        clipboard.tracks.push_back(track);
        kept.insert(track.id);
    }
    if(clipboard.tracks.empty()) return 0;
    for(auto& track : clipboard.tracks)
        for(auto& binding : track.bindings) { binding.hasLiveOverride = false; binding.liveOverrideValue.clear(); }
    for(const auto& group : sequence.clipGroups) {
        auto members = group.members;
        members.erase(std::remove_if(members.begin(), members.end(),
            [&](const auto& member) { return kept.count(member.first) == 0; }), members.end());
        if(members.size() > 1) clipboard.groups.push_back({group.id, members});
    }
    clipboard.count = static_cast<int>(std::count_if(clipboard.tracks.begin(), clipboard.tracks.end(),
                                                     [](const auto& track) { return !track.isFolder; }));
    if(clipboard.count == 0) clipboard.count = static_cast<int>(clipboard.tracks.size());
    copied = std::move(clipboard);
    copiedGlobalKeys.clear(); // one thing copied at a time: Cmd+V pastes the latest
    return static_cast<int>(copied.tracks.size());
}

int ofxOceanodeTimelineManager::copyClips(const ofxOceanodeTimelineSequence& sequence,
                                          const std::vector<std::pair<std::string, std::string>>& clips) {
    TrackClipboard clipboard;
    clipboard.kind = TrackClipboard::Kind::Clips;
    clipboard.pattern = sequence.pattern;
    TimelineRef ref;
    if(refOf(sequence, ref)) { clipboard.canvas = normalizedCanvas(ref.canvas); clipboard.timeline = ref.timeline; }
    const std::set<std::pair<std::string, std::string>> chosen(clips.begin(), clips.end());
    double first = std::numeric_limits<double>::max();
    for(const auto& track : sequence.tracks) {
        if(track.isMorphTrack || track.isFolder) continue;
        ofxOceanodeTimelineTrack portable = track;
        portable.clips.clear();
        portable.patternClips.clear(); // (only the copied clips)
        for(const auto& clip : track.clips)
            if(chosen.count({track.id, clip.id}) > 0) portable.clips.push_back(clip);
        if(portable.clips.empty()) continue;
        // Only the targets the copied clips use.
        std::set<std::string> used;
        for(auto& clip : portable.clips) {
            clip.isStateCapture = false; // never a capture's destination where it lands
            first = std::min(first, clip.startBeat);
            for(auto& lane : clip.lanes) {
                for(auto* slot : laneBindingSlots(lane)) if(!slot->empty()) used.insert(*slot);
                used.insert(lane.expressionIds.begin(), lane.expressionIds.end()); // per-note handles
            }
        }
        portable.bindings.erase(std::remove_if(portable.bindings.begin(), portable.bindings.end(),
            [&](const auto& binding) { return used.count(binding.id) == 0; }), portable.bindings.end());
        for(auto& binding : portable.bindings) { binding.hasLiveOverride = false; binding.liveOverrideValue.clear(); }
        for(auto& group : portable.noteGroups)
            for(auto* role : {&group.pitchBindingId, &group.gateBindingId, &group.velocityBindingId,
                              &group.durationBindingId, &group.filterBindingId, &group.stutterBindingId})
                if(used.count(*role) == 0) role->clear();
        portable.noteGroups.erase(std::remove_if(portable.noteGroups.begin(), portable.noteGroups.end(),
            [](const auto& group) { return group.members().empty(); }), portable.noteGroups.end());
        portable.parentId.clear();
        clipboard.count += static_cast<int>(portable.clips.size());
        clipboard.tracks.push_back(std::move(portable));
    }
    if(clipboard.tracks.empty()) return 0;
    clipboard.firstBeat = first;
    for(const auto& group : sequence.clipGroups) {
        auto members = group.members;
        members.erase(std::remove_if(members.begin(), members.end(),
            [&](const auto& member) { return chosen.count(member) == 0; }), members.end());
        if(members.size() > 1) clipboard.groups.push_back({group.id, members});
    }
    copied = std::move(clipboard);
    copiedGlobalKeys.clear(); // one thing copied at a time: Cmd+V pastes the latest
    return copied.count;
}

void ofxOceanodeTimelineManager::rebaseCopiedTrack(ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineSequence& sequence,
                                                   const std::string& canvas) const {
    const std::string to = normalizedCanvas(canvas);
    auto rebase = [&](const std::string& path) {
        if(path.empty() || to == copied.canvas) return path;
        return ofxOceanodeTimelineOutside::relativePath(to, ofxOceanodeTimelineOutside::absolutePath(copied.canvas, path));
    };
    const auto resolver = resolverFor(sequence);
    for(auto& binding : track.bindings) {
        binding.parameterPath = rebase(binding.parameterPath);
        binding.missingTarget = container != nullptr && resolver.find(binding.parameterPath) == nullptr;
    }
    for(auto& clip : track.clips)
        for(auto& lane : clip.lanes) {
            std::decay_t<decltype(lane.targetProbability)> moved;
            for(const auto& [path, chance] : lane.targetProbability) moved[rebase(path)] = chance;
            lane.targetProbability = std::move(moved);
        }
}

bool ofxOceanodeTimelineManager::copiedTrackFits(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineSequence& sequence,
                                                 const TimelineRef& ref) {
    if(track.isMorphTrack) return false;
    // Markers: one Marker Track per timeline.
    if(track.isMarkerTrack) return markerTrackOf(sequence) == nullptr;
    const bool sameCanvas = normalizedCanvas(ref.canvas) == copied.canvas;
    // Keyframes of the whole patch: its own canvas's, one track per timeline.
    if(track.isGlobalTrack) return sameCanvas && globalTrackOf(sequence) == nullptr;
    if(track.isMacroTrack()) {
        // What it plays is named from the copied canvas.
        if(!sameCanvas) return false;
        if(track.macroCanvas == ".") {
            // Another timeline of this canvas: never this one, nor one that plays it.
            if(track.macroTimeline.empty() || ref.timeline.empty()) return false;
            const TimelineRef played{ref.canvas, track.macroTimeline};
            if(played.timeline == ref.timeline || timelineReaches(played, ref)) return false;
        }
    }
    return true;
}

std::vector<std::string> ofxOceanodeTimelineManager::pasteTracks(ofxOceanodeTimelineSequence& sequence,
    const std::string& afterTrackId, std::string* skipped) {
    std::vector<std::string> made;
    if(copied.kind != TrackClipboard::Kind::Tracks) return made;
    TimelineRef ref;
    if(!refOf(sequence, ref)) ref = {copied.canvas, std::string()};
    const auto clipboard = copied; // pasting may run while the clipboard is replaced
    std::string parent;
    std::string previous; // the track the next one goes after
    if(const auto* after = getTrack(sequence, afterTrackId)) {
        parent = after->parentId;
        previous = after->id;
    }
    std::map<std::string, std::string> tracks;
    std::map<std::pair<std::string, std::string>, std::pair<std::string, std::string>> clips;
    std::set<std::string> dropped;
    std::vector<std::string> left;
    for(const auto& source : clipboard.tracks) {
        // A folder left out takes its contents with it.
        if(!source.parentId.empty() && dropped.count(source.parentId) > 0) { dropped.insert(source.id); continue; }
        if(!copiedTrackFits(source, sequence, ref)) { dropped.insert(source.id); left.push_back(source.name); continue; }
        auto track = source;
        rebaseCopiedTrack(track, sequence, ref.canvas);
        // Its clips are the copied pattern's: each pattern's go to the same
        // pattern here, the one this timeline is on into its clips.
        const bool realigned = clipboard.pattern != sequence.pattern;
        if(realigned) {
            if(!track.clips.empty()) track.patternClips[clipboard.pattern] = std::move(track.clips);
            track.clips.clear();
            if(const auto found = track.patternClips.find(sequence.pattern); found != track.patternClips.end()) {
                track.clips = std::move(found->second);
                track.patternClips.erase(found);
            }
        }
        const auto folder = tracks.find(source.parentId);
        track.parentId = folder != tracks.end() ? folder->second : parent;
        size_t index = sequence.tracks.size();
        if(const auto* before = previous.empty() ? nullptr : getTrack(sequence, previous))
            index = static_cast<size_t>(before - sequence.tracks.data()) + 1;
        const auto id = insertTrackCopy(sequence, std::move(track), source.name, index);
        if(id.empty()) { dropped.insert(source.id); left.push_back(source.name); continue; }
        tracks[source.id] = id;
        // (The copied groups are the copied pattern's clips': only on that pattern.)
        const auto& pasted = getTrack(sequence, id)->clips;
        for(size_t i = 0; !realigned && i < source.clips.size() && i < pasted.size(); ++i)
            clips[{source.id, source.clips[i].id}] = {id, pasted[i].id};
        previous = id;
        made.push_back(id);
    }
    for(const auto& group : clipboard.groups) {
        std::vector<std::pair<std::string, std::string>> members;
        for(const auto& member : group.members)
            if(const auto found = clips.find(member); found != clips.end()) members.push_back(found->second);
        if(members.size() > 1) groupClips(sequence, members);
    }
    for(const auto& id : made)
        if(const auto* track = getTrack(sequence, id))
            for(const auto& binding : track->bindings) refreshTimelineFlag(sequence, binding.parameterPath);
    if(skipped != nullptr) {
        skipped->clear();
        for(const auto& name : left) *skipped += (skipped->empty() ? "" : ", ") + name;
    }
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return made;
}

bool ofxOceanodeTimelineManager::clipboardFromOtherPattern(const ofxOceanodeTimelineSequence& sequence) const {
    TimelineRef ref;
    return copied.kind == TrackClipboard::Kind::Clips && copied.pattern != sequence.pattern && !copied.timeline.empty() &&
           refOf(sequence, ref) && normalizedCanvas(ref.canvas) == copied.canvas && ref.timeline == copied.timeline;
}

std::vector<std::pair<std::string, std::string>> ofxOceanodeTimelineManager::pasteClips(ofxOceanodeTimelineSequence& sequence,
    const std::string& trackId, double startBeat, std::string* skipped, bool ontoOwnTracks) {
    std::vector<std::pair<std::string, std::string>> made;
    if(copied.kind != TrackClipboard::Kind::Clips || !std::isfinite(startBeat)) return made;
    TimelineRef ref;
    if(!refOf(sequence, ref)) ref = {copied.canvas, std::string()};
    const auto clipboard = copied;
    const double shift = std::max(0.0, startBeat) - clipboard.firstBeat;
    const bool sameCanvas = normalizedCanvas(ref.canvas) == clipboard.canvas;
    const bool sameTimeline = sameCanvas && !clipboard.timeline.empty() && ref.timeline == clipboard.timeline;
    std::map<std::pair<std::string, std::string>, std::pair<std::string, std::string>> clips;
    std::vector<std::string> left;
    for(const auto& source : clipboard.tracks) {
        // Onto its own track: the track it was copied from, when this
        // timeline still has it (another pattern of the same timeline).
        std::string target = trackId;
        if(ontoOwnTracks && sameTimeline && getTrack(sequence, source.id) != nullptr) target = source.id;
        auto track = source;
        rebaseCopiedTrack(track, sequence, ref.canvas);
        for(auto& clip : track.clips) clip.startBeat = std::max(0.0, clip.startBeat + shift);
        if(target.empty()) {
            // Onto a track of their own, as the copied one was.
            if(!copiedTrackFits(source, sequence, ref)) { left.push_back(source.name); continue; }
            const auto id = insertTrackCopy(sequence, std::move(track), source.name, sequence.tracks.size());
            if(id.empty()) { left.push_back(source.name); continue; }
            const auto& pasted = getTrack(sequence, id)->clips;
            for(size_t i = 0; i < source.clips.size() && i < pasted.size(); ++i) {
                clips[{source.id, source.clips[i].id}] = {id, pasted[i].id};
                made.emplace_back(id, pasted[i].id);
            }
            continue;
        }
        auto* destination = getTrack(sequence, target);
        if(destination == nullptr || destination->isFolder) return made;
        // Audio onto audio, keyframes onto keyframes, a macro's passes onto
        // a track playing the same one; automation onto automation.
        const bool fits = !destination->isMorphTrack && !destination->isMarkerTrack && !track.isMarkerTrack &&
            destination->isWaveTrack == track.isWaveTrack && destination->isGlobalTrack == track.isGlobalTrack &&
            destination->isMacroTrack() == track.isMacroTrack() &&
            (!track.isGlobalTrack || sameCanvas) &&
            (!track.isMacroTrack() || (sameCanvas && destination->macroCanvas == track.macroCanvas &&
                                       destination->macroTimeline == track.macroTimeline));
        if(!fits) { left.push_back(source.name); continue; }
        // The copied targets on the destination: the binding it has for the
        // same parameter, or a copy of the copied one.
        std::map<std::string, std::string> bindings;
        std::set<std::string> added;
        for(const auto& binding : track.bindings) {
            destination = getTrack(sequence, target);
            std::string id;
            for(const auto& existing : destination->bindings)
                if(existing.parameterPath == binding.parameterPath) { id = existing.id; break; }
            if(id.empty()) {
                auto copy = binding;
                copy.id = sequence.makeUniqueBindingId();
                ++sequence.nextBindingNumber;
                id = copy.id;
                destination->bindings.push_back(std::move(copy));
                added.insert(id);
            }
            bindings[binding.id] = id;
        }
        destination = getTrack(sequence, target);
        auto mapped = [&](const std::string& id) {
            const auto found = bindings.find(id);
            return found == bindings.end() ? std::string() : found->second;
        };
        // A note group the destination does not play yet comes along.
        for(const auto& group : track.noteGroups) {
            auto copy = group;
            bool fresh = true;
            for(auto* role : {&copy.pitchBindingId, &copy.gateBindingId, &copy.velocityBindingId,
                              &copy.durationBindingId, &copy.filterBindingId, &copy.stutterBindingId}) {
                *role = mapped(*role);
                if(!role->empty() && (added.count(*role) == 0 || findNoteGroupForBinding(*destination, *role) != nullptr)) fresh = false;
            }
            if(!fresh || copy.members().empty()) continue;
            size_t number = 1;
            do { copy.id = "timeline_notes_" + ofToString(number++); }
            while(getNoteGroup(sequence, target, copy.id) != nullptr);
            destination->noteGroups.push_back(std::move(copy));
        }
        for(auto& clip : track.clips) {
            for(auto& lane : clip.lanes) {
                lane.remapExpression(mapped);
                for(auto* slot : laneBindingSlots(lane)) *slot = mapped(*slot);
                for(auto* list : {&lane.bindingIds, &lane.hiddenBindingIds}) {
                    std::vector<std::string> unique;
                    for(const auto& id : *list)
                        if(!id.empty() && std::find(unique.begin(), unique.end(), id) == unique.end()) unique.push_back(id);
                    *list = std::move(unique);
                }
            }
            const std::string sourceClipId = clip.id;
            const std::string id = createClip(sequence, target, clip.name, clip.startBeat, clip.durationBeats);
            auto* pasted = getClip(sequence, target, id);
            if(pasted == nullptr) { left.push_back(clip.name); continue; }
            auto copy = clip;
            copy.id = id;
            copy.name = pasted->name;
            copy.startBeat = pasted->startBeat;
            // Lanes one at a time: makeUniqueLaneId() only avoids ids already in the timeline.
            auto lanes = std::move(copy.lanes);
            copy.lanes.clear();
            *pasted = std::move(copy);
            for(auto& lane : lanes) {
                lane.id = sequence.makeUniqueLaneId();
                ++sequence.nextLaneNumber;
                ofxOceanodeTimelineSyncLfoControlIds(lane);
                if(auto* landed = getClip(sequence, target, id)) landed->lanes.push_back(std::move(lane));
            }
            clips[{source.id, sourceClipId}] = {target, id};
            made.emplace_back(target, id);
        }
        for(const auto& id : added)
            if(const auto* binding = getBinding(sequence, target, id)) refreshTimelineFlag(sequence, binding->parameterPath);
    }
    for(const auto& group : clipboard.groups) {
        std::vector<std::pair<std::string, std::string>> members;
        for(const auto& member : group.members)
            if(const auto found = clips.find(member); found != clips.end()) members.push_back(found->second);
        if(members.size() > 1) groupClips(sequence, members);
    }
    if(trackId.empty())
        for(const auto& [track, clip] : made)
            if(const auto* pasted = getTrack(sequence, track))
                for(const auto& binding : pasted->bindings) refreshTimelineFlag(sequence, binding.parameterPath);
    if(skipped != nullptr) {
        skipped->clear();
        for(const auto& name : left) *skipped += (skipped->empty() ? "" : ", ") + name;
    }
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return made;
}

// ---- Timelines by reference ----

ofxOceanodeContainer* ofxOceanodeTimelineManager::canvasContainer(const std::string& canvas) const {
    if(container == nullptr) return nullptr;
    if(isRootCanvas(canvas) || canvas == container->getCanvasID()) return container;
    // A canvas with a timeline is known already: no walk of the graph.
    for(const auto& entry : sequenceEntries())
        if(entry.address != nullptr && !entry.container.expired() && entry.address->getCanvasID() == canvas)
            return entry.container.lock().get();
    return containerWithCanvas(*container, canvas);
}

std::vector<std::string> ofxOceanodeTimelineManager::allCanvases() const {
    std::vector<std::string> canvases{std::string()};
    if(container == nullptr) return canvases;
    std::function<void(ofxOceanodeContainer&)> walk = [&](ofxOceanodeContainer& from) {
        for(auto* node : from.getAllModules()) {
            auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel());
            if(macro == nullptr || !macro->getContainer()) continue;
            canvases.push_back(macro->getContainer()->getCanvasID());
            walk(*macro->getContainer());
        }
        // A MacroMixer's graphs: the Macros inside them have canvases, the
        // graph host itself has no timeline of its own.
        for(const auto& guest : from.getTimelineGuests()) walk(*guest);
    };
    walk(*container);
    // A macro's canvas after the one it is in.
    std::sort(canvases.begin() + 1, canvases.end());
    canvases.erase(std::unique(canvases.begin() + 1, canvases.end()), canvases.end());
    return canvases;
}

// Here rather than with the rest of the Global Track: walking nodes and
// macros needs the core's node headers, which this file already takes.
namespace {
// The Macro whose canvas `matches`, among `canvas` and the macros in it (and
// a MacroMixer's graphs, whose own Macro is not known here).
bool findGlobalOwner(ofxOceanodeContainer& canvas, ofxOceanodeNodeMacro* owner,
                      const std::function<bool(ofxOceanodeContainer&)>& matches,
                      ofxOceanodeNodeMacro*& result, size_t depth = 0) {
    if(depth >= 64) return false;
    if(matches(canvas)) { result = owner; return true; }
    for(auto* node : canvas.getAllModules()) {
        if(node == nullptr) continue;
        if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel()))
            if(auto inner = macro->getContainer())
                if(findGlobalOwner(*inner, macro, matches, result, depth + 1)) return true;
    }
    for(const auto& guest : canvas.getTimelineGuests())
        if(guest != nullptr && findGlobalOwner(*guest, nullptr, matches, result, depth + 1)) return true;
    return false;
}
}

void ofxOceanodeTimelineManager::captureGlobalValues(ofxOceanodeContainer& base,
                                                      const std::unordered_set<ofxOceanodeAbstractParameter*>& bound,
                                                      std::map<std::string, std::string>& values) const {
    std::function<void(ofxOceanodeContainer&, ofxOceanodeNodeMacro*)> collect = [&](ofxOceanodeContainer& canvas, ofxOceanodeNodeMacro* owner) {
        for(auto* node : canvas.getAllModules()) {
            if(node == nullptr) continue;
            auto& model = node->getNodeModel();
            if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model)) {
                // A Macro's pins mirror the routers inside it: those are stored.
                if(auto inner = macro->getContainer()) collect(*inner, macro);
                continue;
            }
            for(auto& abstract : node->getParameters()) {
                auto* parameter = dynamic_cast<ofxOceanodeAbstractParameter*>(abstract.get());
                if(parameter == nullptr || !ofxOceanodeNode::canSnapshotParameter(*parameter)) continue;
                if(bound.count(parameter) > 0 || !ofxOceanodeMorph::isControl(model, *parameter, owner)) continue;
                // (As base's timelines name it: see ofxOceanodeTimelineResolver::pathOf.)
                const std::string path = ofxOceanodeTimelineAliases::toSaved(base.getCanvasID(),
                                                                                  base.getTimelineParameterPath(*parameter, base));
                if(path.empty()) continue;
                values[path] = ofxOceanodeTimelineDetail::parameterValueForAutomation(*parameter);
            }
        }
    };
    // The Macro `base` is the canvas of, when it is one.
    ofxOceanodeNodeMacro* owner = nullptr;
    if(container != nullptr)
        findGlobalOwner(*container, nullptr, [&](ofxOceanodeContainer& canvas) { return &canvas == &base; }, owner);
    collect(base, owner);
}

ofxOceanodeTimelineManager::GlobalControl ofxOceanodeTimelineManager::globalControlOf(ofxOceanodeAbstractParameter& parameter) const {
    GlobalControl result;
    auto* model = parameter.getNodeModel();
    if(model == nullptr || container == nullptr) return result;
    if(dynamic_cast<ofxOceanodeNodeMacro*>(model) != nullptr) { result.control = false; return result; }
    ofxOceanodeNodeMacro* owner = nullptr;
    findGlobalOwner(*container, nullptr, [&](ofxOceanodeContainer& canvas) {
        for(auto* node : canvas.getAllModules())
            if(node != nullptr && &node->getNodeModel() == model) return true;
        return false;
    }, owner);
    result.control = ofxOceanodeMorph::isControl(*model, parameter, owner);
    if(result.control) {
        const auto motion = ofxOceanodeMorph::motionOf(*model, parameter);
        result.discrete = motion.discrete;
        result.logarithmic = motion.logarithmic;
    }
    return result;
}

std::vector<float> ofxOceanodeTimelineManager::blendGlobalNumbers(const std::vector<float>& from, const std::vector<float>& to,
                                                                   float t, bool integers, bool logarithmic) {
    if(!integers) return ofxOceanodeMorph::blend(from, to, t, logarithmic);
    auto whole = [](const std::vector<float>& values) {
        std::vector<int> result(values.size());
        for(size_t i = 0; i < values.size(); ++i) result[i] = static_cast<int>(std::lround(values[i]));
        return result;
    };
    const auto blended = ofxOceanodeMorph::blend(whole(from), whole(to), t);
    return std::vector<float>(blended.begin(), blended.end());
}


// ---- Targets outside a macro ----

// (The paths themselves, ofxOceanodeTimelineOutside, are with the resolver in
// ofxOceanodeTimeline.cpp.)

std::vector<ofxOceanodeContainer*> ofxOceanodeTimelineManager::targetCanvases(const ofxOceanodeTimelineSequence& sequence) const {
    std::vector<ofxOceanodeContainer*> result;
    if(container == nullptr) return result;
    auto* base = sequence.base != nullptr ? sequence.base : container;
    result.push_back(base);
    if(base == container) return result;
    const auto levels = ofxOceanodeTimelineOutside::canvasLevels(base->getCanvasID());
    for(size_t above = levels.size(); above-- > 0;) {
        auto* canvas = above == 0 ? container
            : containerWithCanvas(*container, ofxOceanodeTimelineOutside::joinLevels(levels, 0, above));
        if(canvas != nullptr && canvas != base) result.push_back(canvas);
    }
    return result;
}

namespace {
// Which definition a macro's timelines belong to: none for a local macro, a
// library Macro's folder by its last two names (the same on every machine).
std::string definitionKey(const std::string& libraryFolder) {
    if(libraryFolder.empty()) return std::string();
    std::filesystem::path folder(libraryFolder);
    if(!folder.has_filename()) folder = folder.parent_path(); // a trailing slash
    const std::string name = folder.filename().string();
    const std::string bank = folder.parent_path().filename().string();
    return bank.empty() ? name : bank + "/" + name;
}

// A text member (empty when missing or not text: a hand-edited file).
std::string textOf(const ofJson& json, const char* key) {
    const auto found = json.find(key);
    return found != json.end() && found->is_string() ? found->get<std::string>() : std::string();
}

const std::array<const char*, 6> kOutsideRoles{{"pitch", "gate", "velocity", "duration", "filter", "stutter"}};
template<typename Lane>
auto roleSlots(Lane& lane) {
    return std::array<decltype(&lane.pianoPitchBindingId), 6>{{&lane.pianoPitchBindingId, &lane.pianoGateBindingId,
        &lane.pianoVelocityBindingId, &lane.drumDurationBindingId, &lane.drumFilterBindingId, &lane.drumStutterBindingId}};
}
} // namespace

ofJson ofxOceanodeTimelineManager::outsideTargetsJson(const std::string& canvas, const ofxOceanodeTimelineCanvas& own) const {
    ofJson result = ofJson::array();
    if(container == nullptr) return result;
    pruneMacroSequences();
    using namespace ofxOceanodeTimelineOutside;
    const auto here = canvasLevels(canvas);
    // (Copies of a library Macro share their timelines: listed once.)
    std::set<std::pair<const ofxOceanodeTimelineCanvas*, size_t>> listed;
    for(const auto& entry : macroSequences) {
        const auto below = canvasLevels(entry.address->getCanvasID());
        if(below.size() <= here.size() || !std::equal(here.begin(), here.end(), below.begin())) continue;
        const size_t depth = below.size() - here.size();
        if(!listed.emplace(entry.timelines.get(), depth).second) continue;
        const std::string macro = joinLevels(below, here.size(), below.size());
        const std::string definition = definitionKey(entry.libraryFolder);
        for(const auto& timeline : entry.timelines->timelines) for(const auto& track : timeline->tracks) {
            for(const auto& binding : track.bindings) {
                // Only those whose parameter lives in this canvas (or a macro in it).
                if(ofxOceanodeTimelineOutside::levels(binding.parameterPath) != depth) continue;
                ofJson link;
                link["macro"] = macro;
                if(!definition.empty()) link["definition"] = definition;
                link["timeline"] = timeline->timelineId;
                link["track"] = track.id;
                link["binding"] = bindingToJson(binding);
                link["binding"]["parameterPath"] = binding.parameterPath.substr(depth * 3); // as this canvas has it
                link["lanes"] = ofJson::array();
                for(const auto& clip : track.clips) for(const auto& lane : clip.lanes) {
                    ofJson roles = ofJson::array();
                    const auto slots = roleSlots(lane);
                    for(size_t i = 0; i < slots.size(); ++i) if(*slots[i] == binding.id) roles.push_back(kOutsideRoles[i]);
                    if(roles.empty() && std::find(lane.bindingIds.begin(), lane.bindingIds.end(), binding.id) == lane.bindingIds.end()) {
                        // (A lane that took it off its Targets list.)
                        if(std::find(lane.hiddenBindingIds.begin(), lane.hiddenBindingIds.end(), binding.id) != lane.hiddenBindingIds.end())
                            link["hiddenIn"].push_back(ofJson{{"clip", clip.id}, {"lane", lane.id}});
                        continue;
                    }
                    ofJson use{{"clip", clip.id}, {"lane", lane.id}};
                    if(!roles.empty()) use["roles"] = roles;
                    const auto chance = lane.targetProbability.find(binding.parameterPath);
                    if(chance != lane.targetProbability.end()) use["probability"] = chance->second;
                    link["lanes"].push_back(std::move(use));
                }
                result.push_back(std::move(link));
            }
        }
    }
    // Those kept for a macro that holds another definition now wait for it
    // (a macro that is gone takes its own with it).
    const std::string prefix = here.empty() ? std::string() : joinLevels(here, 0, here.size()) + " / ";
    for(const auto& link : own.outsideTargets) {
        if(!link.is_object()) continue;
        const std::string macro = textOf(link, "macro");
        if(macro.empty()) continue;
        const auto holder = std::find_if(macroSequences.begin(), macroSequences.end(), [&](const auto& entry) {
            return entry.address->getCanvasID() == prefix + macro;
        });
        if(holder != macroSequences.end() && definitionKey(holder->libraryFolder) != textOf(link, "definition"))
            result.push_back(link);
    }
    return result;
}

void ofxOceanodeTimelineManager::restoreOutsideTargets(const std::string& canvas, const ofxOceanodeTimelineCanvas& keeper) {
    if(container == nullptr) return;
    pruneMacroSequences();
    using namespace ofxOceanodeTimelineOutside;
    const auto here = canvasLevels(canvas);
    // How far below this canvas a macro is (0: not below it).
    auto depthOf = [&](const MacroSequenceEntry& entry, std::string* macro = nullptr) -> size_t {
        const auto below = canvasLevels(entry.address->getCanvasID());
        if(below.size() <= here.size() || !std::equal(here.begin(), here.end(), below.begin()) ||
           entry.timelines.get() == &keeper) return 0;
        if(macro != nullptr) *macro = joinLevels(below, here.size(), below.size());
        return below.size() - here.size();
    };
    bool changed = false;
    // Those they had from this canvas go first (a library Macro's timelines
    // can stay in memory from one project to the next), every macro's before
    // any is given its own: copies of a library Macro share their timelines.
    for(const auto& entry : macroSequences)
        if(const size_t depth = depthOf(entry))
            for(auto& timeline : entry.timelines->timelines) changed = stripOutsideTargets(*timeline, depth) || changed;
    for(const auto& entry : macroSequences) {
        std::string macro;
        if(const size_t depth = depthOf(entry, &macro)) changed = adoptOutsideTargets(entry, keeper, depth, macro) || changed;
    }
    if(changed) { invalidateEvaluationIndexes(); invalidateSchedule(); }
}

bool ofxOceanodeTimelineManager::adoptOutsideTargets(const MacroSequenceEntry& entry, const ofxOceanodeTimelineCanvas& keeper,
                                                     size_t depth, const std::string& macro) {
    if(container == nullptr || entry.address == nullptr || !entry.timelines || keeper.outsideTargets.empty()) return false;
    const std::string definition = definitionKey(entry.libraryFolder);
    std::string up;
    for(size_t i = 0; i < depth; ++i) up += "../";
    bool adopted = false;
    for(const auto& link : keeper.outsideTargets) {
        if(!link.is_object() || textOf(link, "macro") != macro || textOf(link, "definition") != definition) continue;
        const auto saved = link.find("binding");
        if(saved == link.end() || !saved->is_object()) continue;
        auto* sequence = entry.timelines->find(textOf(link, "timeline"));
        // (A track removed from the macro since: nothing left to drive it.)
        auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, textOf(link, "track"));
        const std::string local = textOf(*saved, "parameterPath");
        if(track == nullptr || local.empty()) continue;
        const std::string path = up + local;
        std::string id;
        for(const auto& existing : track->bindings) if(existing.parameterPath == path) id = existing.id;
        if(id.empty()) {
            ofxOceanodeTimelineParameterBinding binding;
            try { bindingFromJson(*saved, binding); } catch(const std::exception&) { continue; }
            binding.parameterPath = path;
            // Its saved id, unless the macro uses it by now.
            binding.id = textOf(*saved, "id");
            bool taken = binding.id.empty();
            for(const auto& other : sequence->tracks)
                for(const auto& existing : other.bindings) taken = taken || existing.id == binding.id;
            if(taken) { binding.id = sequence->makeUniqueBindingId(); ++sequence->nextBindingNumber; }
            id = binding.id;
            track->bindings.push_back(std::move(binding));
        }
        adopted = true;
        const auto uses = link.find("lanes");
        if(uses == link.end() || !uses->is_array()) continue;
        for(const auto& use : *uses) {
            if(!use.is_object()) continue;
            auto* lane = getLane(*sequence, track->id, textOf(use, "clip"), textOf(use, "lane"));
            if(lane == nullptr) continue; // removed from the macro: the target stays on its track
            if(std::find(lane->bindingIds.begin(), lane->bindingIds.end(), id) == lane->bindingIds.end())
                lane->bindingIds.push_back(id);
            const auto roles = use.find("roles");
            if(roles != use.end() && roles->is_array()) {
                const auto slots = roleSlots(*lane);
                for(const auto& role : *roles)
                    for(size_t i = 0; i < slots.size(); ++i)
                        if(role.is_string() && role.get<std::string>() == kOutsideRoles[i] && slots[i]->empty()) *slots[i] = id;
            }
            const auto chance = use.find("probability");
            if(chance != use.end() && chance->is_number()) lane->targetProbability[path] = chance->get<float>();
        }
        // The lanes that took it off their Targets list.
        const auto hidden = link.find("hiddenIn");
        if(hidden == link.end() || !hidden->is_array()) continue;
        for(const auto& use : *hidden) {
            if(!use.is_object()) continue;
            auto* lane = getLane(*sequence, track->id, textOf(use, "clip"), textOf(use, "lane"));
            if(lane == nullptr) continue;
            auto has = [&](const std::vector<std::string>& ids) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
            if(!has(lane->bindingIds) && !has(lane->hiddenBindingIds)) lane->hiddenBindingIds.push_back(id);
        }
    }
    return adopted;
}

bool ofxOceanodeTimelineManager::stripOutsideTargets(ofxOceanodeTimelineSequence& sequence, size_t levels) {
    auto leaves = [levels](const std::string& path) {
        const size_t up = ofxOceanodeTimelineOutside::levels(path);
        return up > 0 && (levels == 0 || up == levels);
    };
    bool changed = false;
    for(auto& track : sequence.tracks) {
        std::set<std::string> gone;
        for(const auto& binding : track.bindings) if(leaves(binding.parameterPath)) gone.insert(binding.id);
        if(gone.empty()) continue;
        changed = true;
        for(auto& clip : track.clips) for(auto& lane : clip.lanes) {
            lane.bindingIds.erase(std::remove_if(lane.bindingIds.begin(), lane.bindingIds.end(),
                [&](const std::string& id) { return gone.count(id) > 0; }), lane.bindingIds.end());
            lane.hiddenBindingIds.erase(std::remove_if(lane.hiddenBindingIds.begin(), lane.hiddenBindingIds.end(),
                [&](const std::string& id) { return gone.count(id) > 0; }), lane.hiddenBindingIds.end());
            for(auto* slot : roleSlots(lane)) if(gone.count(*slot) > 0) slot->clear();
            for(auto chance = lane.targetProbability.begin(); chance != lane.targetProbability.end();)
                chance = leaves(chance->first) ? lane.targetProbability.erase(chance) : std::next(chance);
        }
        for(auto& group : track.noteGroups)
            for(auto* slot : {&group.pitchBindingId, &group.gateBindingId, &group.velocityBindingId,
                              &group.durationBindingId, &group.filterBindingId, &group.stutterBindingId})
                if(gone.count(*slot) > 0) slot->clear();
        track.bindings.erase(std::remove_if(track.bindings.begin(), track.bindings.end(),
            [&](const auto& binding) { return leaves(binding.parameterPath); }), track.bindings.end());
    }
    return changed;
}

// ---- Channel tracks (ofxOceanodeTimelineAudioGraph.h) ----
// Here, with the other code that walks the real patch: the regression
// fixture compiles the model without it.

namespace {
// Each channel mixer's strip count now, for what an action added.
std::map<ofxOceanodeNodeModel*, int> mixerStrips(const ofxOceanodeTimelineManager& manager) {
    std::map<ofxOceanodeNodeModel*, int> counts;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) return counts;
    for(const auto& entry : manager.allTimelineSequences())
        for(const auto& track : entry.second->tracks)
            if(auto* node = manager.channelNode(track))
                if(auto* mixer = manager.channelMixerOf(*node)) counts[mixer] = provider->stripCount(*mixer);
    return counts;
}

// The strips each mixer has more than in `before`: added by an action, there
// after it (undo takes them out again).
std::vector<ofxOceanodeTimelineManager::StripOpRecord> appendedStripsOf(const std::map<ofxOceanodeNodeModel*, int>& before,
                                                                       const std::map<ofxOceanodeNodeModel*, int>& after) {
    std::vector<ofxOceanodeTimelineManager::StripOpRecord> ops;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) return ops;
    for(const auto& [mixer, now] : after) {
        const auto was = before.find(mixer);
        if(was == before.end() || mixer->getHostContainer() == nullptr) continue;
        for(int index = was->second; index < now; ++index) {
            ofxOceanodeTimelineManager::StripOpRecord op;
            op.canvas = mixer->getHostContainer()->getCanvasID();
            op.mixer = mixer->getParameterGroup().getEscapedName();
            op.index = index;
            op.present = true;
            provider->stripState(*mixer, index, op.state);
            ops.push_back(std::move(op));
        }
    }
    return ops;
}
}

void ofxOceanodeTimelineManager::requestChannel(const TimelineRef& ref, const std::string& model, const std::string& name,
                                                const ofColor& color, double clipStart) {
    pendingChannels.push_back({normalizedRef(ref), model, name, color, clipStart});
}

void ofxOceanodeTimelineManager::serviceChannelRequests() {
    forgetChannelMemo();   // (and again after the patch work below)
    // A timeline just loaded: what its file implies, settled outside history.
    if(settleAfterLoad) {
        settleAfterLoad = false;
        const bool replaying = replayingTimelineEdit;
        replayingTimelineEdit = true;
        for(auto& [ref, sequence] : allTimelineSequences()) {
            reharmonize(*sequence, true);
            refreshPianoTools(*sequence);
        }
        replayingTimelineEdit = replaying;
    }
    serviceLiveInput();
    serviceFxTracks();
    applyHarmonyFollowers();
    for(auto& [ref, sequence] : allTimelineSequences())
        if(reharmonize(*sequence, false) > 0) {
            // (Into the step of the edit that moved the harmony or the notes,
            // when that one is closed already.)
            const bool open = timelineEditOpen(*sequence);
            beginTimelineEdit(*sequence);
            reharmonize(*sequence, true);
            if(!open) foldTimelineEdit(*sequence);
        }
    // (Then the tools: an arp from the harmony follows chords moved by it.)
    for(auto& [ref, sequence] : allTimelineSequences()) refreshPianoTools(*sequence);
    serviceMacroControlEdits();
    if(!pendingAdoptions.empty()) {
        auto adoptions = std::move(pendingAdoptions);
        pendingAdoptions.clear();
        for(const auto& request : adoptions) {
            std::string error;
            auto* node = nodeAt(request.canvas, request.node);
            if(node == nullptr) { channelErrors.push_back("Add as Channel: the node is gone."); continue; }
            if(adoptChannel(request.ref, *node, error, request.route).empty())
                channelErrors.push_back("Add as Channel: " + (error.empty() ? std::string("it could not be adopted.") : error));
        }
    }
    serviceTrackRequests();
    forgetChannelMemo();   // (tracks deleted or duplicated with their graphs)
    serviceMixerTracks();
    forgetChannelMemo();   // (buses and returns added or taken out)
    serviceSongControls();
    serviceChanceControls();
    syncMixerTracks();
    if(pendingChannels.empty() && pendingStripLooks.empty() && pendingEffectEdits.empty() &&
       pendingWaveChannels.empty() && pendingChannelWidth == 0) return;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(const int width = std::exchange(pendingChannelWidth, 0); width > 0 && provider != nullptr) {
        // Each graph once (tracks of several timelines may share one).
        std::set<ofxOceanodeNodeModel*> done;
        for(const auto& entry : allTimelineSequences())
            for(const auto& track : entry.second->tracks)
                if(auto* node = channelNode(track); node != nullptr && done.insert(node).second)
                    provider->setChannelWidth(*node, width);
    }
    auto waves = std::move(pendingWaveChannels);
    pendingWaveChannels.clear();
    for(const auto& [ref, trackId] : waves) {
        auto* sequence = timelineFor(ref);
        auto* canvas = canvasContainer(ref.canvas);
        auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, trackId);
        if(provider == nullptr || canvas == nullptr || track == nullptr || !track->isWaveTrack || track->isChannelTrack()) continue;
        std::string error;
        const uint64_t canvasBefore = canvasSerial();
        const auto stripsBefore = mixerStrips(*this);
        auto* node = provider->createWaveChannel(*canvas, timeSourceId(ref) + "|" + trackId, track->name, track->color,
                                                 projectChannels, error);
        if(node == nullptr) {
            if(!error.empty()) channelErrors.push_back(error);
            continue;
        }
        beginTimelineEdit(*sequence);   // closed and recorded by the editor, with the click that made the track
        track = getTrack(*sequence, trackId);
        auto* host = node->getHostContainer();
        if(track != nullptr && host != nullptr) {
            track->channelSource = node->getParameterGroup().getEscapedName();
            track->channelCanvas = host->getCanvasID();
        }
        linkChannelAction(*sequence, canvasBefore, appendedStripsOf(stripsBefore, mixerStrips(*this)));
    }
    auto edits = std::move(pendingEffectEdits);
    pendingEffectEdits.clear();
    for(const auto& edit : edits) {
        ofxOceanodeTimelineTrack named;
        named.channelCanvas = edit.canvas;
        named.channelSource = edit.node;
        auto* node = provider != nullptr ? channelNode(named) : nullptr;
        if(node == nullptr) { channelErrors.push_back("Its node is gone."); continue; }
        std::string error;
        bool done = false;
        // One undo step with the timelines that play from its canvas.
        const uint64_t canvasBefore = canvasSerial();
        const ofxOceanodeContainer* editedHost = node->getHostContainer();
        if(edit.replace) {
            // The new node's parameter paths, for what pointed at the old one's.
            std::map<std::string, std::string> paths;
            const std::string oldName = node->getParameterGroup().getEscapedName();
            const std::string oldLabel = [&] {
                std::string label = node->nodeName();
                if(label.rfind("SC ", 0) == 0) label = label.substr(3);
                if(!label.empty() && label.back() == '*') label.pop_back();
                return label;
            }();
            // As wide as the strip it plays into (a 4-channel synth into a
            // 2-channel strip keeps only its first two: a centred pan is heard
            // on one side), else the project's width.
            int width = projectChannels;
            if(auto* mixer = provider->channelMixer(*node); mixer != nullptr && mixer->getParameterGroup().contains("N Chan")) {
                // (The group holds Oceanode's wrapper, whose type() is its
                // ofParameter's: read it through the wrapper, never cast it
                // to an ofParameter, which read garbage as the width.)
                auto* parameter = dynamic_cast<ofxOceanodeAbstractParameter*>(&mixer->getParameterGroup().get("N Chan"));
                if(parameter != nullptr && parameter->valueType() == typeid(int).name())
                    width = std::clamp(parameter->cast<int>().getParameter().get(), 1, 64);
            }
            auto* fresh = provider->replaceNode(*node, edit.model, width,
                [&](ofxOceanodeAbstractParameter& from, ofxOceanodeAbstractParameter& to) {
                    paths[container->getTimelineParameterPath(from)] = container->getTimelineParameterPath(to);
                }, error);
            done = fresh != nullptr;
            if(done) {
                const std::string freshName = fresh->getParameterGroup().getEscapedName();
                // Only the timelines it touches: the track that plays it, and
                // automation of its parameters (a Global Track's keyframes too).
                auto touches = [&](const ofxOceanodeTimelineSequence& sequence) {
                    for(const auto& track : sequence.tracks) {
                        if(track.channelCanvas == edit.canvas && track.channelSource == oldName) return true;
                        for(const auto& binding : track.bindings) if(paths.count(binding.parameterPath) > 0) return true;
                        for(const auto& clip : track.clips) for(const auto& keyframe : clip.globalKeyframes) {
                            if(!keyframe.values) continue;
                            for(const auto& entry : *keyframe.values) if(paths.count(entry.first) > 0) return true;
                        }
                    }
                    return false;
                };
                for(auto& [ref, sequence] : allTimelineSequences()) {
                    if(!touches(*sequence)) continue;
                    beginTimelineEdit(*sequence);   // (closed and recorded by the editor, with the click)
                    if(!paths.empty()) retargetParameterPaths(*sequence, paths);
                    for(auto& track : sequence->tracks) {
                        if(track.channelCanvas != edit.canvas || track.channelSource != oldName) continue;
                        track.channelSource = freshName;
                        if(track.name == oldLabel && !edit.label.empty()) {
                            renameTrack(*sequence, track.id, edit.label);
                            if(auto* renamed = getTrack(*sequence, track.id)) syncChannelStrip(*renamed);
                        }
                    }
                }
            }
        } else if(edit.move) {
            ofxOceanodeTimelineTrack afterNamed;
            afterNamed.channelCanvas = edit.canvas;
            afterNamed.channelSource = edit.model;
            auto* after = channelNode(afterNamed);
            done = after != nullptr && provider->moveEffect(*node, *after, error);
            if(after == nullptr) error = "The node to put it after is gone.";
        } else {
            done = edit.remove ? provider->removeEffect(*node, error)
                               : provider->insertEffect(*node, edit.model, error) != nullptr;
        }
        if(!done) {
            ofLogWarning("ofxOceanodeTimeline") << "Effect: " << error;
            channelErrors.push_back(error);
        }
        linkChannelActionFor(editedHost, canvasBefore);
    }
    auto looks = std::move(pendingStripLooks);
    pendingStripLooks.clear();
    for(const auto& look : looks) {
        ofxOceanodeTimelineTrack named;
        named.channelCanvas = look.canvas;
        named.channelSource = look.source;
        if(auto* node = provider != nullptr ? channelNode(named) : nullptr) provider->setChannelStrip(*node, look.name, look.color);
    }
    if(pendingChannels.empty()) return;
    auto requests = std::move(pendingChannels);
    pendingChannels.clear();
    for(auto& request : requests) {
        CreatedChannel result;
        result.ref = request.ref;
        uint64_t canvasBefore = 0;
        std::map<ofxOceanodeNodeModel*, int> stripsBefore;
        auto* sequence = timelineFor(request.ref);
        auto* canvas = canvasContainer(request.ref.canvas);
        if(provider == nullptr) {
            result.error = "No audio addon builds channels in this app.";
        } else if(sequence == nullptr || canvas == nullptr) {
            result.error = "The timeline is gone.";
        } else if(auto* node = (canvasBefore = canvasSerial(), stripsBefore = mixerStrips(*this),
                                provider->createChannel(*canvas, request.model, request.name, request.color,
                                                        projectChannels, result.error))) {
            ofxOceanodeTimelineInstrument instrument;
            if(!node->getTimelineInstrument(instrument)) {
                result.error = "\"" + request.name + "\" was made, but takes no notes.";
            } else {
                // One step of the timeline's history: the editor closes it
                // (as it closes the click that asked for it) and records it.
                beginTimelineEdit(*sequence);
                result.trackId = createInstrumentTrack(*sequence, request.name, instrument, request.clipStart,
                                                       beatsPerBarOf(*sequence), &result.clipId, &result.laneId);
                if(auto* track = getTrack(*sequence, result.trackId)) {
                    track->color = request.color;
                    // (The notes may go through a node first: the channel is the synth's.)
                    auto* sound = provider->soundSource(*node);
                    if(sound == nullptr) sound = node;
                    track->channelSource = sound->getParameterGroup().getEscapedName();
                    auto* host = sound->getHostContainer();
                    track->channelCanvas = host != nullptr ? host->getCanvasID() : std::string();
                } else {
                    result.error = "\"" + request.name + "\" was made, but its track could not be.";
                }
                // Undo takes the patch away with the track.
                linkChannelAction(*sequence, canvasBefore, appendedStripsOf(stripsBefore, mixerStrips(*this)));
            }
        } else if(result.error.empty()) {
            result.error = "\"" + request.name + "\" could not be made.";
        }
        if(!result.error.empty()) ofLogWarning("ofxOceanodeTimeline") << "Channel: " << result.error;
        createdChannels.push_back(std::move(result));
    }
}

bool ofxOceanodeTimelineManager::hasChannelTracks() const {
    for(const auto& entry : allTimelineSequences())
        for(const auto& track : entry.second->tracks)
            if(track.isChannelTrack()) return true;
    return false;
}

// What the channel tracks resolve to (a node by canvas and name, its mixer
// and strip by following the patch), kept for the frame: the header, the
// Track graph, the selection and the mixer sync ask for the same ones many
// times a frame. Forgotten at a new frame, when the canvas history moves (a
// node made, cabled or deleted), and after the timeline's own patch work.
void ofxOceanodeTimelineManager::freshChannelMemo() const {
    const uint64_t frame = ofGetFrameNum();
    // (Any recorded canvas edit, an undo or redo of one, or a node made or
    // deleted on the root canvas: what was found may be gone.)
    const uint64_t revision = container == nullptr ? 0
        : container->getCanvasHistoryRevision() * 1000003ULL + container->getCanvasHistorySerial() * 7919ULL + container->getNodesRevision();
    if(channelMemo.frame == frame && channelMemo.revision == revision) return;
    channelMemo.frame = frame;
    channelMemo.revision = revision;
    channelMemo.nodes.clear();
    channelMemo.links.clear();
}

ofxOceanodeNodeModel* ofxOceanodeTimelineManager::channelNode(const ofxOceanodeTimelineTrack& track) const {
    if(!track.isChannelTrack() || container == nullptr) return nullptr;
    freshChannelMemo();
    const std::string key = track.channelCanvas + "\x1f" + track.channelSource;
    if(const auto memo = channelMemo.nodes.find(key); memo != channelMemo.nodes.end()) return memo->second;
    ofxOceanodeNodeModel* node = nullptr;
    auto* canvas = container->getContainerForCanvasID(track.channelCanvas);
    // (A canvas id it no longer finds gives the root back: not the channel's.)
    const bool rootId = track.channelCanvas.empty() || track.channelCanvas == "Canvas" || track.channelCanvas == "0" ||
                        track.channelCanvas == container->getCanvasID();
    if(canvas != nullptr && (canvas != container || rootId)) {
        const auto& nodes = canvas->getParameterGroupNodesMap();
        const auto found = nodes.find(track.channelSource);
        if(found != nodes.end() && found->second != nullptr) node = &found->second->getNodeModel();
    }
    channelMemo.nodes[key] = node;
    return node;
}

const std::pair<ofxOceanodeNodeModel*, int>& ofxOceanodeTimelineManager::channelLink(ofxOceanodeNodeModel& node) const {
    freshChannelMemo();
    auto found = channelMemo.links.find(&node);
    if(found != channelMemo.links.end()) return found->second;
    std::pair<ofxOceanodeNodeModel*, int> link{nullptr, -1};
    if(auto* provider = ofxOceanodeTimelineAudioGraph::provider()) {
        link.first = provider->channelMixer(node);
        link.second = link.first == nullptr ? -1 : provider->channelStrip(node);
    }
    return channelMemo.links.emplace(&node, link).first->second;
}

void ofxOceanodeTimelineManager::requestWaveChannel(const TimelineRef& ref, const std::string& trackId) {
    if(ofxOceanodeTimelineAudioGraph::provider() == nullptr || trackId.empty()) return;
    pendingWaveChannels.emplace_back(normalizedRef(ref), trackId);
}

void ofxOceanodeTimelineManager::requestInsertEffect(ofxOceanodeNodeModel& after, const std::string& model) {
    auto* host = after.getHostContainer();
    if(host == nullptr) return;
    pendingEffectEdits.push_back({host->getCanvasID(), after.getParameterGroup().getEscapedName(), model, false});
}

void ofxOceanodeTimelineManager::requestMoveEffect(ofxOceanodeNodeModel& effect, ofxOceanodeNodeModel& after) {
    auto* host = effect.getHostContainer();
    if(host == nullptr || after.getHostContainer() != host || &effect == &after) return;
    EffectEdit edit{host->getCanvasID(), effect.getParameterGroup().getEscapedName(),
                    after.getParameterGroup().getEscapedName(), false, true};
    pendingEffectEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestReplaceNode(ofxOceanodeNodeModel& node, const std::string& model, const std::string& label) {
    auto* host = node.getHostContainer();
    if(host == nullptr || model.empty()) return;
    EffectEdit edit{host->getCanvasID(), node.getParameterGroup().getEscapedName(), model, false, false, true, label};
    pendingEffectEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestRemoveEffect(ofxOceanodeNodeModel& effect) {
    auto* host = effect.getHostContainer();
    if(host == nullptr) return;
    pendingEffectEdits.push_back({host->getCanvasID(), effect.getParameterGroup().getEscapedName(), std::string(), true});
}

void ofxOceanodeTimelineManager::syncChannelStrip(const ofxOceanodeTimelineTrack& track) {
    if(!track.isChannelTrack() || ofxOceanodeTimelineAudioGraph::provider() == nullptr) return;
    // (A colour picker dragged sends one a frame: the latest wins.)
    for(auto& look : pendingStripLooks)
        if(look.canvas == track.channelCanvas && look.source == track.channelSource) {
            look.name = track.name;
            look.color = track.color;
            return;
        }
    pendingStripLooks.push_back({track.channelCanvas, track.channelSource, track.name, track.color});
}

// ---- Macro controls (docs/daw-channels-plan.md, "Macro controls") ----

namespace {
// The kinds of value a macro control takes: what the track graph's pads turn.
bool controlType(const std::string& type) {
    return type == typeid(float).name() || type == typeid(int).name() || type == typeid(bool).name() ||
           type == typeid(std::vector<float>).name() || type == typeid(std::vector<int>).name();
}
// Letters only, lower case: "Pitch[]" and "N Chan" read as "pitch", "nchan".
std::string letters(const std::string& name) {
    std::string out;
    for(char c : name) if(std::isalpha(static_cast<unsigned char>(c))) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
ofxOceanodeAbstractParameter* routerValueOf(abstractRouter& router) {
    auto& group = router.getParameterGroup();
    for(const char* name : {"Value", "Val"})
        if(group.contains(name)) return dynamic_cast<ofxOceanodeAbstractParameter*>(&group.get(name));
    return nullptr;
}
ofxOceanodeAbstractParameter* pinOf(ofxOceanodeNodeMacro& macro, const std::string& name) {
    for(auto& entry : macro.getParameterGroup())
        if(entry->getName() == name)
            if(auto* parameter = dynamic_cast<ofxOceanodeAbstractParameter*>(entry.get())) return parameter;
    return nullptr;
}
// `router` takes `parameter`'s range, then its value (a value set first would
// be clamped to the router's default 0..1).
void copyIntoRouter(abstractRouter& target, ofxOceanodeAbstractParameter& parameter) {
    const std::string type = parameter.valueType();
    auto copy = [&](auto* typed, auto& source) {
        if(typed == nullptr) return;
        typed->getMin().set(source.getMin());
        typed->getMax().set(source.getMax());
        typed->getValue().set(source.get());
    };
    if(type == typeid(float).name()) copy(dynamic_cast<::router<float>*>(&target), parameter.cast<float>().getParameter());
    else if(type == typeid(std::vector<float>).name())
        copy(dynamic_cast<::router<std::vector<float>>*>(&target), parameter.cast<std::vector<float>>().getParameter());
    else if(type == typeid(std::vector<int>).name())
        copy(dynamic_cast<::router<std::vector<int>>*>(&target), parameter.cast<std::vector<int>>().getParameter());
    else if(type == typeid(bool).name()) {
        if(auto* typed = dynamic_cast<::router<bool>*>(&target)) typed->getValue().set(parameter.cast<bool>().getParameter().get());
    } else if(type == typeid(int).name()) {
        auto& source = parameter.cast<int>().getParameter();
        if(auto* list = dynamic_cast<::routerDropdown*>(&target)) list->getValue().set(source.get());
        else copy(dynamic_cast<::router<int>*>(&target), source);
    }
}
}

bool ofxOceanodeTimelineManager::reservedControlName(const std::string& name) {
    static const std::set<std::string> reserved = {
        "pitch", "pitches", "pitchin", "note", "notes", "midinote", "gate", "gates", "gatein",
        "velocity", "velocities", "vel", "velocityin", "nchan", "nch", "channels", "numchannels", "out", "in"};
    const std::string plain = letters(name);
    return plain.empty() || reserved.count(plain) > 0;
}

std::string ofxOceanodeTimelineManager::trackMacroLibraryPath(const std::string& name) {
    std::string folder = ofTrim(name);
    ofStringReplace(folder, " ", "_");
    return ofToDataPath("Macros/AUDIO/" + folder, true);
}

ofxOceanodeNodeMacro* ofxOceanodeTimelineManager::macroAround(const ofxOceanodeContainer* canvas) const {
    if(canvas == nullptr || container == nullptr || canvas == container) return nullptr;
    // A macro's canvas id is its parent's, " / ", then its own: look only there.
    const std::string id = canvas->getCanvasID();
    const auto cut = id.rfind(" / ");
    ofxOceanodeContainer* parent = cut == std::string::npos ? container : container->getContainerForCanvasID(id.substr(0, cut));
    if(parent != nullptr)
        for(auto* node : parent->getAllModules())
            if(auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&node->getNodeModel()))
                if(macro->getContainer().get() == canvas) return macro;
    // (A canvas id that doesn't follow the rule: search the whole patch.)
    return owningMacro(*container, *canvas);
}

ofxOceanodeNodeMacro* ofxOceanodeTimelineManager::trackMacro(const ofxOceanodeTimelineTrack& track) const {
    auto* source = channelNode(track);
    auto* host = source == nullptr ? nullptr : source->getHostContainer();
    if(host == nullptr || host == container) return nullptr;
    // Beside its mixer: loose in the Song.
    if(auto* provider = ofxOceanodeTimelineAudioGraph::provider())
        if(auto* mixer = channelMixerOf(*source); mixer != nullptr && mixer->getHostContainer() == host) return nullptr;
    // A canvas other channels play from too is shared (the Song), not the track's.
    for(const auto& entry : allTimelineSequences())
        for(const auto& other : entry.second->tracks) {
            if(!other.isChannelTrack() || (other.channelCanvas == track.channelCanvas && other.channelSource == track.channelSource)) continue;
            if(auto* node = channelNode(other); node != nullptr && node->getHostContainer() == host) return nullptr;
        }
    return macroAround(host);
}

std::vector<ofxOceanodeTimelineManager::MacroControl> ofxOceanodeTimelineManager::macroControls(ofxOceanodeNodeMacro& macro) const {
    std::vector<MacroControl> controls;
    auto inside = macro.getContainer();
    if(inside == nullptr) return controls;
    std::map<std::string, MacroControl> byName;
    for(auto* node : inside->getAllModules()) {
        auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel());
        auto* value = router == nullptr ? nullptr : routerValueOf(*router);
        if(value == nullptr || !controlType(value->valueType())) continue;
        const std::string name = router->getNameParam().get();
        // Fed from inside: an output, not a control.
        if(value->hasInConnection() || reservedControlName(name)) continue;
        MacroControl control;
        control.router = router;
        control.pin = pinOf(macro, name);
        if(control.pin == nullptr) continue;
        for(auto* cable : value->getOutConnections()) control.drives.push_back(&cable->getSinkParameter());
        // (A control of the notes' node beside the macro: its pin is cabled out.)
        for(auto* cable : control.pin->getOutConnections()) control.drives.push_back(&cable->getSinkParameter());
        byName[name] = control;
    }
    // In the macro's router order, then any it doesn't list.
    for(const auto& name : macro.getRouterSortOrder()) {
        const auto found = byName.find(name);
        if(found == byName.end()) continue;
        controls.push_back(found->second);
        byName.erase(found);
    }
    for(auto& entry : byName) controls.push_back(entry.second);
    return controls;
}

void ofxOceanodeTimelineManager::requestMacroControl(const TimelineRef& ref, const std::string& trackId,
                                                     ofxOceanodeAbstractParameter& parameter) {
    if(container == nullptr) return;
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Add;
    edit.ref = normalizedRef(ref);
    edit.trackId = trackId;
    edit.path = container->getTimelineParameterPath(parameter);
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestRenameMacroControl(ofxOceanodeAbstractParameter& pin, const std::string& name) {
    if(container == nullptr) return;
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Rename;
    edit.path = container->getTimelineParameterPath(pin);
    edit.text = ofTrim(name);
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestRemoveMacroControl(ofxOceanodeAbstractParameter& pin) {
    if(container == nullptr) return;
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Remove;
    edit.path = container->getTimelineParameterPath(pin);
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestSaveTrackMacro(const TimelineRef& ref, const std::string& trackId,
                                                       const std::string& name, bool overwrite) {
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Save;
    edit.ref = normalizedRef(ref);
    edit.trackId = trackId;
    edit.text = ofTrim(name);
    edit.overwrite = overwrite;
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::requestWrapTrack(const TimelineRef& ref, const std::string& trackId) {
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Wrap;
    edit.ref = normalizedRef(ref);
    edit.trackId = trackId;
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::retargetEditedPaths(const std::map<std::string, std::string>& oldToNew) {
    if(oldToNew.empty()) return;
    for(auto& [ref, sequence] : allTimelineSequences()) {
        bool touches = false;
        for(const auto& track : sequence->tracks) {
            for(const auto& binding : track.bindings) if(oldToNew.count(binding.parameterPath) > 0) touches = true;
            for(const auto& clip : track.clips) for(const auto& keyframe : clip.globalKeyframes) {
                if(!keyframe.values) continue;
                for(const auto& entry : *keyframe.values) if(oldToNew.count(entry.first) > 0) touches = true;
            }
        }
        if(!touches) continue;
        beginTimelineEdit(*sequence);   // (closed and recorded by the editor, with the click)
        retargetParameterPaths(*sequence, oldToNew);
    }
}

ofxOceanodeNodeMacro* ofxOceanodeTimelineManager::wrapTrackGraph(const ofxOceanodeTimelineTrack& track, std::string& error) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    auto* source = channelNode(track);
    auto* host = source == nullptr ? nullptr : source->getHostContainer();
    auto* mixer = source == nullptr || provider == nullptr ? nullptr : provider->channelMixer(*source);
    if(host == nullptr || mixer == nullptr || mixer->getHostContainer() != host) {
        error = "\"" + track.name + "\": its graph is not in a macro of its own and its sound reaches no mixer beside it. "
                "Make its macro on the canvas (select its nodes, Encapsulate).";
        return nullptr;
    }
    std::vector<ofxOceanodeNode*> nodes;
    const auto& byName = host->getParameterGroupNodesMap();
    for(auto* model : provider->channelChain(*source)) {
        if(model == nullptr || model->getHostContainer() != host) continue;
        const auto found = byName.find(model->getParameterGroup().getEscapedName());
        if(found != byName.end() && found->second != nullptr) nodes.push_back(found->second);
    }
    if(nodes.empty()) {
        error = "\"" + track.name + "\": nothing of its graph to put in a macro.";
        return nullptr;
    }
    lastEncapsulatedPaths.clear();
    auto* made = host->encapsulateNodes(nodes, track.name, false);
    auto* macro = made == nullptr ? nullptr : dynamic_cast<ofxOceanodeNodeMacro*>(&made->getNodeModel());
    if(macro == nullptr) { error = "\"" + track.name + "\": its graph could not be put in a macro."; return nullptr; }
    // The routers encapsulation made for what came in (the notes' cables):
    // as wide as what they feed (a router starts at 0..1: a pitch would be
    // clamped), and a gate kept out of the macro's snapshots (one must
    // never recall a held gate), as a new channel's are.
    if(auto inside = macro->getContainer())
        for(auto* node : inside->getAllModules()) {
            auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel());
            auto* value = router == nullptr ? nullptr : routerValueOf(*router);
            if(value == nullptr || value->getOutConnections().empty()) continue;
            auto& sink = value->getOutConnections().front()->getSinkParameter();
            if(sink.valueType() != value->valueType()) continue;
            if(value->valueType() == typeid(std::vector<float>).name()) {
                if(auto* typed = dynamic_cast<::router<std::vector<float>>*>(router)) {
                    auto& range = sink.cast<std::vector<float>>().getParameter();
                    typed->getMin().set(range.getMin());
                    typed->getMax().set(range.getMax());
                }
            } else if(value->valueType() == typeid(float).name()) {
                if(auto* typed = dynamic_cast<::router<float>*>(router)) {
                    auto& range = sink.cast<float>().getParameter();
                    typed->getMin().set(range.getMin());
                    typed->getMax().set(range.getMax());
                }
            }
            const std::string plain = letters(router->getNameParam().get());
            if(plain == "gate" || plain == "gates" || plain == "pitch" || plain == "velocity")
                router->getSnapshotExcludeParam().set(true);
        }
    return macro;
}

void ofxOceanodeTimelineManager::serviceMacroControlEdits() {
    if(pendingMacroControlEdits.empty() || container == nullptr) return;
    auto edits = std::move(pendingMacroControlEdits);
    pendingMacroControlEdits.clear();
    auto fail = [&](const std::string& why) {
        ofLogWarning("ofxOceanodeTimeline") << "Macro control: " << why;
        channelErrors.push_back(why);
    };
    for(auto& edit : edits) {
        using Kind = MacroControlEdit::Kind;
        const uint64_t canvasBefore = canvasSerial();
        if(edit.kind == Kind::Chance) {
            auto* sequence = timelineFor(edit.ref);
            const auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, edit.trackId);
            if(track == nullptr || !track->isChannelTrack() || channelNode(*track) == nullptr) {
                fail("That track is gone, or doesn't play a graph of its own.");
                continue;
            }
            const std::string trackName = track->name;
            auto* macro = trackMacro(*track);
            bool wrapped = false;
            if(macro == nullptr) {
                wrapped = true;
                std::string error;
                macro = wrapTrackGraph(*track, error);
                if(macro == nullptr) { fail(error); continue; }
            }
            auto graph = macro->getContainer();
            if(graph == nullptr) { fail("\"" + trackName + "\" has no macro canvas."); continue; }
            namespace chance = ofxOceanodeTimelineChanceControls;
            if(!wrapped) graph->beginCanvasEdit();
            // In a column left of the graph, under the routers already there.
            float left = 0.0f, below = 330.0f;
            bool anyNode = false;
            for(auto* node : graph->getAllModules())
                if(dynamic_cast<abstractRouter*>(&node->getNodeModel()) == nullptr) {
                    left = anyNode ? std::min(left, node->getNodeGui().getPosition().x) : node->getNodeGui().getPosition().x;
                    anyNode = true;
                }
            for(auto* node : graph->getAllModules())
                if(dynamic_cast<abstractRouter*>(&node->getNodeModel()) != nullptr && node->getNodeGui().getPosition().x < left - 100.0f)
                    below = std::max(below, node->getNodeGui().getPosition().y + 70.0f);
            int made = 0;
            for(const char* name : {chance::kChance, chance::kLevelChance, chance::kRelation, chance::kClipChance}) {
                if(pinOf(*macro, name) != nullptr) continue;
                auto* routerNode = graph->createNodeFromName("Router f");
                auto* made_router = routerNode == nullptr ? nullptr : dynamic_cast<::router<float>*>(&routerNode->getNodeModel());
                if(made_router == nullptr) {
                    if(routerNode != nullptr) routerNode->deleteSelf();
                    fail("No \"Router f\" in this app.");
                    break;
                }
                routerNode->getNodeGui().setPosition(glm::vec2(left - 260.0f, below));
                below += 110.0f;
                made_router->getNameParam().set(name);
                made_router->getMin().set(0.0f);
                made_router->getMax().set(1.0f);
                made_router->getValue().set(1.0f);
                ++made;
            }
            if(!wrapped) graph->endCanvasEdit();
            if(made > 0) {
                chanceControlsGeneration = 0;   // (found at the next update)
                forgetChannelMemo();
                linkChannelAction(*sequence, canvasBefore);
            }
            continue;
        }
        if(edit.kind == Kind::Add || edit.kind == Kind::Save || edit.kind == Kind::Wrap) {
            auto* sequence = timelineFor(edit.ref);
            const auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, edit.trackId);
            if(track == nullptr || !track->isChannelTrack() || channelNode(*track) == nullptr) {
                fail("That track is gone, or doesn't play a graph of its own.");
                continue;
            }
            const std::string trackName = track->name;
            auto* parameter = edit.kind == Kind::Add ? container->findTimelineParameter(edit.path) : nullptr;
            if(edit.kind == Kind::Add) {
                if(parameter == nullptr || parameter->getNodeModel() == nullptr) { fail("That parameter is gone."); continue; }
                if(!controlType(parameter->valueType())) { fail("\"" + parameter->getName() + "\" can't be a macro control."); continue; }
                if(parameter->hasInConnection()) {
                    fail("\"" + parameter->getName() + "\" is already set by a cable.");
                    continue;
                }
            }
            // Its macro; a graph still loose in the Song gets one first.
            auto* macro = trackMacro(*track);
            bool wrapped = false;
            if(macro == nullptr) {
                wrapped = true;
                std::string error;
                macro = wrapTrackGraph(*track, error);
                if(macro == nullptr) { fail(error); continue; }
                if(edit.kind == Kind::Add) {
                    const auto moved = lastEncapsulatedPaths.find(edit.path);
                    parameter = moved == lastEncapsulatedPaths.end() ? nullptr : container->findTimelineParameter(moved->second);
                    if(parameter == nullptr) { fail("\"" + trackName + "\": its graph went into a macro, but the parameter was lost."); continue; }
                }
            }
            auto graph = macro->getContainer();
            if(graph == nullptr) { fail("\"" + trackName + "\" has no macro canvas."); continue; }

            if(edit.kind == Kind::Wrap) {
                // An instrument the timeline plays directly, now inside the
                // macro: its notes through a node beside it, and the track's
                // note targets with them.
                auto* provider = ofxOceanodeTimelineAudioGraph::provider();
                ofxOceanodeNodeModel* played = nullptr;
                if(!track->noteGroups.empty())
                    for(const auto& binding : track->bindings)
                        if(binding.id == track->noteGroups.front().gateBindingId && !binding.parameterPath.empty())
                            if(auto* gate = container->findTimelineParameter(binding.parameterPath)) played = gate->getNodeModel();
                ofxOceanodeTimelineInstrument before, after;
                if(provider != nullptr && played != nullptr && played->getHostContainer() == graph.get() && played->getTimelineInstrument(before)) {
                    auto pathOf = [&](ofxOceanodeAbstractParameter* parameter) {
                        return parameter == nullptr ? std::string() : container->getTimelineParameterPath(*parameter);
                    };
                    const std::string oldPaths[] = {pathOf(before.pitch), pathOf(before.gate), pathOf(before.velocity)};
                    std::string error;
                    auto* notes = provider->feedNotesThroughNode(*played, error);
                    if(notes != nullptr && notes->getTimelineInstrument(after)) {
                        const std::string newPaths[] = {pathOf(after.pitch), pathOf(after.gate), pathOf(after.velocity)};
                        std::map<std::string, std::string> moved;
                        for(int role = 0; role < 3; ++role)
                            if(!oldPaths[role].empty() && !newPaths[role].empty()) moved[oldPaths[role]] = newPaths[role];
                        retargetEditedPaths(moved);
                    } else if(!error.empty()) fail("\"" + trackName + "\": " + error);
                }
                forgetChannelMemo();
                linkChannelAction(*sequence, canvasBefore);
                continue;
            }

            if(edit.kind == Kind::Save) {
                if(edit.text.empty()) { fail("Enter a name to save the track as."); continue; }
                const std::string path = trackMacroLibraryPath(edit.text);
                if(!edit.overwrite && ofDirectory::doesDirectoryExist(path)) {
                    fail("\"" + edit.text + "\" is already in the Macro library: choose another name.");
                    continue;
                }
                if(!macro->saveGlobalDefinitionAs(path)) { fail("\"" + trackName + "\" could not be saved as \"" + edit.text + "\"."); continue; }
                // A channel preset: its strip's settings beside it, which a
                // track made from it takes (+ Track > Instrument > Macros).
                {
                    const std::string presetFile = ofFilePath::join(path, "timeline_channel.json");
                    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
                    auto* node = provider == nullptr ? nullptr : channelNode(*track);
                    auto* mixer = node == nullptr ? nullptr : provider->channelMixer(*node);
                    const int strip = node == nullptr ? -1 : provider->channelStrip(*node);
                    ofJson state;
                    if(mixer != nullptr && strip >= 0 && provider->stripState(*mixer, strip, state) && state.is_object())
                        ofSavePrettyJson(presetFile, ofJson{{"strip", state}});
                    else if(ofFile::doesFileExist(presetFile, false)) ofFile::removeFile(presetFile, false);   // (an old one, overwritten: not this track's)
                }
                continue;
            }

            // In the macro, or on the node feeding it the notes (a Timeline
            // Piano Roll beside it): then the control's pin is cabled out to it.
            bool outward = false;
            if(parameter->getNodeModel()->getHostContainer() != graph.get()) {
                ofxOceanodeNodeModel* played = nullptr;
                if(!track->noteGroups.empty())
                    for(const auto& binding : track->bindings)
                        if(binding.id == track->noteGroups.front().gateBindingId && !binding.parameterPath.empty())
                            if(auto* gate = container->findTimelineParameter(binding.parameterPath)) played = gate->getNodeModel();
                outward = played != nullptr && parameter->getNodeModel() == played &&
                          played->getHostContainer() == macro->getHostContainer();
                if(!outward) {
                    fail("\"" + parameter->getName() + "\" is not in this track's macro.");
                    continue;
                }
            }
            // Its router: a list keeps its labels through a Dropdown router.
            const bool list = parameter->valueType() == typeid(int).name() && !parameter->getDropdownOptions().empty();
            const std::string routerModel = list ? std::string("Router Dropdown")
                                                 : "Router " + container->getTypesRegistry()->getTypeNameFromTypeDescription(parameter->valueType());
            // Its name: the parameter's, or with its node's in front when that is
            // taken or means something else here ("Filter Cutoff").
            auto taken = [&](const std::string& name) {
                if(reservedControlName(name) || pinOf(*macro, name) != nullptr) return true;
                for(auto* node : graph->getAllModules())
                    if(auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel()))
                        if(router->getNameParam().get() == name) return true;
                return false;
            };
            std::string name = parameter->getName();
            if(taken(name)) {
                // (Its type, as the pads show it: "Analog", not "SC Analog* 2".)
                std::string node = parameter->getNodeModel()->nodeName();
                if(node.rfind("SC ", 0) == 0) node = node.substr(3);
                if(!node.empty() && node.back() == '*') node.pop_back();
                name = node + " " + parameter->getName();
            }
            for(int n = 2; taken(name); ++n) name = parameter->getName() + " " + std::to_string(n);

            // In a canvas edit of the macro; but in a macro the wrap just made,
            // none: its content then belongs to the wrap's step (undoing the
            // wrap deletes the macro and its history; redo makes it again as
            // it was, router included).
            if(!wrapped) graph->beginCanvasEdit();
            auto* routerNode = graph->createNodeFromName(routerModel);
            auto* router = routerNode == nullptr ? nullptr : dynamic_cast<abstractRouter*>(&routerNode->getNodeModel());
            auto* value = router == nullptr ? nullptr : routerValueOf(*router);
            if(value == nullptr) {
                if(routerNode != nullptr) routerNode->deleteSelf();
                if(!wrapped) graph->endCanvasEdit();
                fail("No \"" + routerModel + "\" in this app.");
                continue;
            }
            // In a column left of the graph, under the routers already there.
            float left = 0.0f, below = 330.0f;
            bool anyNode = false;
            for(auto* node : graph->getAllModules())
                if(dynamic_cast<abstractRouter*>(&node->getNodeModel()) == nullptr) {
                    left = anyNode ? std::min(left, node->getNodeGui().getPosition().x) : node->getNodeGui().getPosition().x;
                    anyNode = true;
                }
            for(auto* node : graph->getAllModules())
                if(node != routerNode && dynamic_cast<abstractRouter*>(&node->getNodeModel()) != nullptr &&
                   node->getNodeGui().getPosition().x < left - 100.0f)
                    below = std::max(below, node->getNodeGui().getPosition().y + 70.0f);
            routerNode->getNodeGui().setPosition(glm::vec2(left - 260.0f, below));
            router->getNameParam().set(name);
            // A list keeps its labels (the router can't read them through its pin).
            if(list && router->getParameterGroup().contains("Options"))
                router->getParameter<std::vector<std::string>>("Options").set(parameter->getDropdownOptions());
            copyIntoRouter(*router, *parameter);
            bool cabled = false;
            ofxOceanodeAbstractParameter* pin = nullptr;
            if(!outward) {
                cabled = graph->createConnection(*value, *parameter) != nullptr;
                pin = cabled ? pinOf(*macro, router->getNameParam().get()) : nullptr;
                if(!cabled) routerNode->deleteSelf();
                if(!wrapped) graph->endCanvasEdit();
            } else {
                // The router's edit first, then the cable's outside: undone the
                // other way round (the cable needs the pin).
                pin = pinOf(*macro, router->getNameParam().get());
                if(pin == nullptr) routerNode->deleteSelf();
                if(!wrapped) graph->endCanvasEdit();
                if(auto* outer = macro->getHostContainer(); outer != nullptr && pin != nullptr) {
                    outer->beginCanvasEdit();
                    cabled = outer->createConnection(*pin, *parameter) != nullptr;
                    outer->endCanvasEdit();
                }
                if(!cabled && pin != nullptr) {
                    if(!wrapped) graph->beginCanvasEdit();
                    routerNode->deleteSelf();
                    if(!wrapped) graph->endCanvasEdit();
                    pin = nullptr;
                }
            }
            if(pin == nullptr) { fail("\"" + parameter->getName() + "\" could not be cabled to a macro control."); continue; }
            // Its automation moves to the control (from where it is now: inside
            // the macro, when the graph was just wrapped).
            retargetEditedPaths({{container->getTimelineParameterPath(*parameter), container->getTimelineParameterPath(*pin)}});
            linkChannelAction(*sequence, canvasBefore);
            continue;
        }

        // Rename or remove: by its pin.
        auto* pin = container->findTimelineParameter(edit.path);
        auto* macro = pin == nullptr ? nullptr : dynamic_cast<ofxOceanodeNodeMacro*>(pin->getNodeModel());
        MacroControl control;
        if(macro != nullptr)
            for(const auto& candidate : macroControls(*macro)) if(candidate.pin == pin) control = candidate;
        if(control.router == nullptr) { fail("That macro control is gone."); continue; }
        if(edit.kind == Kind::Rename) {
            if(edit.text == pin->getName()) continue;
            if(pin->hasOutConnections()) {
                fail("\"" + pin->getName() + "\" keeps its parameter's name: a saved track macro cables it to the Piano Roll again by that name.");
                continue;
            }
            bool clash = reservedControlName(edit.text) || pinOf(*macro, edit.text) != nullptr;
            if(auto inside = macro->getContainer())
                for(auto* node : inside->getAllModules())
                    if(auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel()))
                        if(router->getNameParam().get() == edit.text) clash = true;
            if(clash) { fail("\"" + edit.text + "\" is taken, or names the notes, the channels or the audio."); continue; }
            const std::string oldName = control.router->getNameParam().get();
            control.router->getNameParam().set(edit.text);
            if(auto* renamed = pinOf(*macro, control.router->getNameParam().get()))
                retargetEditedPaths({{edit.path, container->getTimelineParameterPath(*renamed)}});
            // Undone with the timelines that play from it (a router's name is
            // no canvas edit).
            if(auto inside = macro->getContainer()) {
                const std::string canvasId = inside->getCanvasID();
                const std::string newName = control.router->getNameParam().get();
                for(auto& [ref, sequence] : allTimelineSequences())
                    for(const auto& track : sequence->tracks)
                        if(auto* node = channelNode(track); node != nullptr && node->getHostContainer() == inside.get()) {
                            beginTimelineEdit(*sequence);
                            if(auto& pending = sequenceHistories[sequence].pending)
                                pending->routerRenames.push_back({canvasId, oldName, newName});
                            break;
                        }
            }
            continue;
        }
        // Remove: what it drove keeps its value, and its automation when it
        // drove one parameter.
        std::map<std::string, std::string> back;
        if(control.drives.size() == 1) back[edit.path] = container->getTimelineParameterPath(*control.drives.front());
        auto inside = macro->getContainer();
        ofxOceanodeNode* routerNode = nullptr;
        if(inside != nullptr)
            for(auto* node : inside->getAllModules()) if(&node->getNodeModel() == control.router) routerNode = node;
        if(routerNode == nullptr) { fail("That macro control is gone."); continue; }
        // (A cable taken away gives its sink back the value it had before the
        // cable: each keeps the one it has now instead.)
        std::vector<std::function<void()>> keep;
        for(auto* driven : control.drives) {
            const std::string type = driven->valueType();
            if(type == typeid(float).name()) {
                auto& p = driven->cast<float>().getParameter(); const auto v = p.get(); keep.push_back([&p, v] { p.set(v); });
            } else if(type == typeid(int).name()) {
                auto& p = driven->cast<int>().getParameter(); const auto v = p.get(); keep.push_back([&p, v] { p.set(v); });
            } else if(type == typeid(bool).name()) {
                auto& p = driven->cast<bool>().getParameter(); const auto v = p.get(); keep.push_back([&p, v] { p.set(v); });
            } else if(type == typeid(std::vector<float>).name()) {
                auto& p = driven->cast<std::vector<float>>().getParameter(); const auto v = p.get(); keep.push_back([&p, v] { p.set(v); });
            } else if(type == typeid(std::vector<int>).name()) {
                auto& p = driven->cast<std::vector<int>>().getParameter(); const auto v = p.get(); keep.push_back([&p, v] { p.set(v); });
            }
        }
        // A pin cabled out: the cable's removal is an edit of the canvas
        // outside, recorded before the router's (undone after it: the cable
        // needs the pin back first).
        auto* outer = pin->hasOutConnections() ? macro->getHostContainer() : nullptr;
        if(outer != nullptr) outer->beginCanvasEdit();
        inside->beginCanvasEdit();
        if(outer != nullptr) {
            for(auto* cable : std::vector<ofxOceanodeAbstractConnection*>(pin->getOutConnections())) cable->deleteSelf();
            outer->endCanvasEdit();
        }
        routerNode->deleteSelf();
        inside->endCanvasEdit();
        for(auto& restore : keep) restore();
        retargetEditedPaths(back);
        linkChannelActionFor(inside.get(), canvasBefore);
    }
}

// ---- Combined undo of channel actions; Delete and Duplicate track ----

uint64_t ofxOceanodeTimelineManager::canvasSerial() const {
    return container == nullptr ? 0 : container->getCanvasHistorySerial();
}

ofxOceanodeNodeModel* ofxOceanodeTimelineManager::nodeAt(const std::string& canvas, const std::string& name) const {
    auto* host = container == nullptr ? nullptr : container->getContainerForCanvasID(canvas);
    if(host == nullptr) return nullptr;
    const auto& nodes = host->getParameterGroupNodesMap();
    const auto found = nodes.find(name);
    return found == nodes.end() || found->second == nullptr ? nullptr : &found->second->getNodeModel();
}

void ofxOceanodeTimelineManager::linkChannelAction(ofxOceanodeTimelineSequence& sequence, uint64_t canvasBefore,
                                                   const std::vector<SequenceSnapshot::StripOp>& strips) {
    if(replayingTimelineEdit) return;
    const uint64_t now = canvasSerial();
    if(now <= canvasBefore && strips.empty()) return;
    beginTimelineEdit(sequence);   // (closed and recorded by the editor, with the click)
    auto& history = sequenceHistories[&sequence];
    if(!history.pending) return;
    auto& pending = *history.pending;
    if(now > canvasBefore) {
        if(pending.canvasTo == 0) pending.canvasFrom = canvasBefore;
        pending.canvasTo = std::max(pending.canvasTo, now);
    }
    pending.stripOps.insert(pending.stripOps.end(), strips.begin(), strips.end());
}

void ofxOceanodeTimelineManager::linkChannelActionFor(const ofxOceanodeContainer* host, uint64_t canvasBefore) {
    if(host == nullptr || canvasSerial() <= canvasBefore) return;
    for(auto& [ref, sequence] : allTimelineSequences())
        for(const auto& track : sequence->tracks)
            if(auto* node = channelNode(track); node != nullptr && node->getHostContainer() == host) {
                linkChannelAction(*sequence, canvasBefore);
                break;
            }
}

bool ofxOceanodeTimelineManager::stepLinkedPatch(const SequenceSnapshot& entry, bool undo) {
    if(container == nullptr || (entry.canvasTo == 0 && entry.stripOps.empty() && entry.routerRenames.empty())) return true;
    // Macro controls renamed: their routers take the name back (or again).
    auto renames = entry.routerRenames;
    if(undo) std::reverse(renames.begin(), renames.end());
    for(const auto& rename : renames) {
        auto* inside = container->getContainerForCanvasID(rename[0]);
        if(inside == nullptr) continue;
        const std::string& from = undo ? rename[2] : rename[1];
        const std::string& to = undo ? rename[1] : rename[2];
        for(auto* node : inside->getAllModules())
            if(auto* router = dynamic_cast<abstractRouter*>(&node->getNodeModel()); router != nullptr && router->getNameParam().get() == from) {
                router->getNameParam().set(to);
                break;
            }
    }
    if(entry.canvasTo == 0 && entry.stripOps.empty()) return true;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    // Its canvas edits must be the next ones to step, else the patch moved on.
    const auto inRange = [&](uint64_t serial) { return serial > entry.canvasFrom && serial <= entry.canvasTo; };
    if(entry.canvasTo > 0) {
        const uint64_t next = undo ? container->nextCanvasUndoSerial() : container->nextCanvasRedoSerial();
        if(!inRange(next)) {
            ofLogNotice("ofxOceanodeTimeline") << "Undo: the patch changed since this step; only the timeline steps.";
            return false;
        }
    }
    auto strip = [&](const SequenceSnapshot::StripOp& op, bool insert) {
        auto* mixer = provider == nullptr ? nullptr : nodeAt(op.canvas, op.mixer);
        if(mixer == nullptr) return;
        // (A bus or a return: always the last one.)
        if(op.kind != 0) {
            if(insert) provider->appendMixerStrip(*mixer, op.kind, op.state);
            // Only while it is still the last one: another added since (by
            // another timeline, or in the mixer's window) is not this step's.
            else if(op.index < 0 || op.index == provider->mixerStripCount(*mixer, op.kind) - 1)
                provider->removeLastMixerStrip(*mixer, op.kind);
            else ofLogNotice("ofxOceanodeTimeline") << "Undo: a bus or return was added after this one; it stays in the mixer.";
            return;
        }
        if(insert) provider->insertStrip(*mixer, op.index, op.state);
        else provider->removeStrip(*mixer, op.index);
    };
    // A strip the canvas edits cable into is there before they step; one
    // they leave unused goes after. Undo walks the action backwards.
    const auto& ops = entry.stripOps;
    if(undo) {
        for(auto it = ops.rbegin(); it != ops.rend(); ++it) if(!it->present) strip(*it, true);
    } else {
        for(const auto& op : ops) if(op.present) strip(op, true);
    }
    if(entry.canvasTo > 0)
        for(int guard = 0; guard < 64; ++guard) {
            const uint64_t next = undo ? container->nextCanvasUndoSerial() : container->nextCanvasRedoSerial();
            if(!inRange(next)) break;
            if(!(undo ? container->undoCanvasEdit() : container->redoCanvasEdit())) break;
        }
    if(undo) {
        for(auto it = ops.rbegin(); it != ops.rend(); ++it) if(it->present) strip(*it, false);
    } else {
        for(const auto& op : ops) if(!op.present) strip(op, false);
    }
    forgetChannelMemo();   // (strips moved: what the frame found is stale)
    return true;
}

void ofxOceanodeTimelineManager::requestDeleteChannelTrack(const TimelineRef& ref, const std::string& trackId) {
    pendingTrackRequests.push_back({normalizedRef(ref), trackId, false});
}

void ofxOceanodeTimelineManager::requestDuplicateChannelTrack(const TimelineRef& ref, const std::string& trackId) {
    pendingTrackRequests.push_back({normalizedRef(ref), trackId, true});
}

void ofxOceanodeTimelineManager::serviceTrackRequests() {
    if(pendingTrackRequests.empty() || container == nullptr) return;
    auto requests = std::move(pendingTrackRequests);
    pendingTrackRequests.clear();
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    for(const auto& request : requests) {
        auto* sequence = timelineFor(request.ref);
        auto* track = sequence == nullptr ? nullptr : getTrack(*sequence, request.trackId);
        if(track == nullptr) continue;
        auto* source = provider == nullptr ? nullptr : channelNode(*track);
        auto* mixer = source == nullptr ? nullptr : provider->channelMixer(*source);
        auto* mixerHost = mixer == nullptr ? nullptr : mixer->getHostContainer();
        const uint64_t before = canvasSerial();
        if(!request.duplicate && track->isMixerTrack()) {
            // A return track: its return goes too when it is the last one
            // (the strips' sends point at returns by place).
            std::vector<SequenceSnapshot::StripOp> strips;
            auto* shown = provider == nullptr ? nullptr : mixerOf(*track);
            const int kind = mixerKind(*track);
            if(shown != nullptr && kind == 2) {
                if(mixerIndexOf(*track) == provider->mixerStripCount(*shown, 2) - 1) {
                    SequenceSnapshot::StripOp op;
                    op.canvas = track->mixerCanvas;
                    op.mixer = track->mixerNode;
                    op.kind = 2;
                    op.index = mixerIndexOf(*track);
                    op.present = false;
                    provider->mixerStripState(*shown, 2, mixerIndexOf(*track), op.state);
                    if(provider->removeLastMixerStrip(*shown, 2)) strips.push_back(std::move(op));
                } else channelErrors.push_back("\"" + track->name + "\": its return stays in the mixer (only the last return can go).");
            }
            beginTimelineEdit(*sequence);
            removeTrack(*sequence, request.trackId);
            linkChannelAction(*sequence, before, strips);
            continue;
        }
        if(!request.duplicate) {
            // Delete: its graph, then its strip, then the track.
            std::vector<SequenceSnapshot::StripOp> strips;
            std::string error;
            if(source != nullptr && mixer != nullptr && mixerHost != nullptr) {
                const int index = provider->channelStrip(*source);
                SequenceSnapshot::StripOp op;
                op.canvas = mixerHost->getCanvasID();
                op.mixer = mixer->getParameterGroup().getEscapedName();
                op.index = index;
                op.present = false;
                provider->stripState(*mixer, index, op.state);
                if(provider->removeChannel(*source, error)) {
                    if(index >= 0 && provider->removeStrip(*mixer, index)) strips.push_back(std::move(op));
                } else channelErrors.push_back(error);
            } else if(source != nullptr || track->isChannelTrack()) {
                channelErrors.push_back("\"" + track->name + "\": its graph reaches no mixer, so only the track was deleted.");
            }
            beginTimelineEdit(*sequence);
            removeTrack(*sequence, request.trackId);
            linkChannelAction(*sequence, before, strips);
            continue;
        }
        // Duplicate: the track first (its name), then its graph.
        beginTimelineEdit(*sequence);
        const std::string copyId = duplicateTrack(*sequence, request.trackId);
        auto* copy = copyId.empty() ? nullptr : getTrack(*sequence, copyId);
        if(copy == nullptr) continue;
        if(source == nullptr || mixer == nullptr) {
            channelErrors.push_back("\"" + copy->name + "\" plays the same nodes: its graph reaches no mixer to copy.");
            continue;
        }
        const auto countsBefore = mixerStrips(*this);
        std::vector<std::pair<ofxOceanodeNodeModel*, ofxOceanodeNodeModel*>> copies;
        std::string error;
        auto* fresh = provider->duplicateChannel(*source, copy->name, copy->color, copies, error);
        copy = getTrack(*sequence, copyId);
        if(fresh == nullptr || copy == nullptr) {
            if(!error.empty()) channelErrors.push_back(error);
            linkChannelAction(*sequence, before);
            continue;
        }
        // The copy's paths: each copied node's (and inside a copied macro, its canvas's).
        auto prefix = [](const std::string& canvas) {
            return canvas.empty() || canvas == "Canvas" || canvas == "0" ? std::string() : canvas + "::";
        };
        std::vector<std::pair<std::string, std::string>> moves;   // old prefix -> new prefix
        for(const auto& [old, made] : copies) {
            auto* oldHost = old->getHostContainer();
            auto* newHost = made->getHostContainer();
            if(oldHost == nullptr || newHost == nullptr) continue;
            moves.emplace_back(prefix(oldHost->getCanvasID()) + old->getParameterGroup().getEscapedName() + "/",
                               prefix(newHost->getCanvasID()) + made->getParameterGroup().getEscapedName() + "/");
            auto* oldMacro = dynamic_cast<ofxOceanodeNodeMacro*>(old);
            auto* newMacro = dynamic_cast<ofxOceanodeNodeMacro*>(made);
            if(oldMacro != nullptr && newMacro != nullptr && oldMacro->getContainer() && newMacro->getContainer()) {
                const std::string from = oldMacro->getContainer()->getCanvasID(), to = newMacro->getContainer()->getCanvasID();
                moves.emplace_back(from + "::", to + "::");
                moves.emplace_back(from + " / ", to + " / ");
            }
        }
        auto moved = [&](const std::string& path) {
            for(const auto& [from, to] : moves)
                if(path.compare(0, from.size(), from) == 0) return to + path.substr(from.size());
            return path;
        };
        for(auto& binding : copy->bindings) binding.parameterPath = moved(binding.parameterPath);
        for(auto& clip : copy->clips)
            for(auto& lane : clip.lanes) {
                std::decay_t<decltype(lane.targetProbability)> renamed;
                for(const auto& [path, chance] : lane.targetProbability) renamed[moved(path)] = chance;
                lane.targetProbability = std::move(renamed);
            }
        copy->channelSource = fresh->getParameterGroup().getEscapedName();
        copy->channelCanvas = fresh->getHostContainer() != nullptr ? fresh->getHostContainer()->getCanvasID() : std::string();
        invalidateEvaluationIndexes();
        invalidateSchedule();
        // A strip it added: taken out again by undo.
        const auto strips = appendedStripsOf(countsBefore, mixerStrips(*this));
        linkChannelAction(*sequence, before, strips);
        CreatedChannel created;
        created.ref = request.ref;
        created.trackId = copyId;
        createdChannels.push_back(std::move(created));
    }
}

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

// ---- Mixer tracks: returns, groups, the master ----

ofxOceanodeNodeModel* ofxOceanodeTimelineManager::mixerOf(const ofxOceanodeTimelineTrack& track) const {
    if(!track.isMixerTrack()) return nullptr;
    return nodeAt(track.mixerCanvas, track.mixerNode);
}

std::vector<std::pair<int, std::string>> ofxOceanodeTimelineManager::returnsFor(const ofxOceanodeTimelineTrack& track) const {
    std::vector<std::pair<int, std::string>> returns;
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    auto* source = provider == nullptr ? nullptr : channelNode(track);
    auto* mixer = source == nullptr ? nullptr : channelMixerOf(*source);
    if(mixer == nullptr) return returns;
    const int count = provider->mixerStripCount(*mixer, 2);
    for(int index = 0; index < count; ++index) {
        std::string name = "Aux " + std::to_string(index + 1);
        for(const auto& entry : allTimelineSequences())
            for(const auto& other : entry.second->tracks)
                if(other.mixerRole == "return" && mixerIndexOf(other) == index && mixerOf(other) == mixer) name = other.name;
        returns.emplace_back(index, name);
    }
    return returns;
}

bool ofxOceanodeTimelineManager::isChanceControlName(const std::string& name) {
    namespace chance = ofxOceanodeTimelineChanceControls;
    return name == chance::kChance || name == chance::kLevelChance || name == chance::kRelation || name == chance::kClipChance;
}

void ofxOceanodeTimelineManager::requestChanceControls(const TimelineRef& ref, const std::string& trackId) {
    if(container == nullptr) return;
    MacroControlEdit edit;
    edit.kind = MacroControlEdit::Kind::Chance;
    edit.ref = normalizedRef(ref);
    edit.trackId = trackId;
    pendingMacroControlEdits.push_back(std::move(edit));
}

void ofxOceanodeTimelineManager::serviceChanceControls() {
    namespace chance = ofxOceanodeTimelineChanceControls;
    if(container == nullptr || primary != nullptr) return;   // (the primary publishes; its engines read)
    // Which pins: found again when the patch changes, or the channel tracks.
    const auto sequences = allTimelineSequences();
    uint64_t signature = 1469598103934665603ULL;
    auto mix = [&signature](const std::string& text) { for(unsigned char c : text) { signature ^= c; signature *= 1099511628211ULL; } signature ^= 0xff; signature *= 1099511628211ULL; };
    for(const auto& entry : sequences)
        for(const auto& track : entry.second->tracks)
            if(track.isChannelTrack()) { mix(track.id); mix(track.channelCanvas); mix(track.channelSource); }
    const uint64_t generation = nodeGraphGeneration();
    if(generation != chanceControlsGeneration || signature != chanceControlsSignature || ofGetFrameNum() % 120 == 0) {
        chanceControlsGeneration = generation;
        chanceControlsSignature = signature;
        chanceControlPaths.clear();
        for(const auto& entry : sequences)
            for(const auto& track : entry.second->tracks) {
                if(!track.isChannelTrack()) continue;
                auto* macro = trackMacro(track);
                if(macro == nullptr) continue;
                ChanceControlPaths paths;
                auto pathOf = [&](const char* name) {
                    auto* pin = pinOf(*macro, name);
                    return pin == nullptr || pin->valueType() != typeid(float).name() ? std::string() : container->getTimelineParameterPath(*pin);
                };
                paths.chance = pathOf(chance::kChance);
                paths.level = pathOf(chance::kLevelChance);
                paths.relation = pathOf(chance::kRelation);
                paths.clip = pathOf(chance::kClipChance);
                if(paths.chance.empty() && paths.level.empty() && paths.relation.empty() && paths.clip.empty()) continue;
                paths.key = chance::trackKey(track.channelCanvas, track.channelSource);
                paths.trackId = track.id;
                paths.sequence = entry.second;
                chanceControlPaths.push_back(std::move(paths));
            }
    }
    std::unordered_map<std::string, chance::Values> tracks;
    std::unordered_map<std::string, float> valueLanes, noteLanes, clipChances;
    for(const auto& paths : chanceControlPaths) {
        auto read = [&](const std::string& path) {
            auto* parameter = path.empty() ? nullptr : findParameterCached(path);
            return parameter == nullptr || parameter->valueType() != typeid(float).name() ? 1.0f : chance::unit(parameter->cast<float>().getParameter().get());
        };
        chance::Values values;
        values.chance = read(paths.chance);
        values.level = read(paths.level);
        values.relation = read(paths.relation);
        values.clip = read(paths.clip);
        if(values.neutral()) continue;
        tracks[paths.key] = values;
        if(values.level >= 1.0f && values.clip >= 1.0f) continue;
        // Its lanes: the level lanes by their own chance, the rolls by their generator's shape.
        const ofxOceanodeTimelineTrack* track = nullptr;
        for(const auto& entry : sequences)
            if(entry.second == paths.sequence) track = getTrack(*entry.second, paths.trackId);
        if(track == nullptr) continue;
        auto add = [&](const std::vector<ofxOceanodeTimelineClip>& clips) {
            for(const auto& clip : clips) {
                if(values.clip < 1.0f) clipChances[clip.id] = values.clip;
                if(values.level >= 1.0f) continue;
                for(const auto& lane : clip.lanes) {
                    if(lane.type == ofxOceanodeTimelineLaneType::PianoRoll) noteLanes[lane.id] = values.level;
                    else if(lane.type != ofxOceanodeTimelineLaneType::DrumGrid) valueLanes[lane.id] = values.level;
                }
            }
        };
        add(track->clips);
        for(const auto& stored : track->patternClips) add(stored.second);
    }
    if(chance::publish(std::move(tracks), std::move(valueLanes), std::move(noteLanes), std::move(clipChances))) {
        playback.clearRolls();
        playback.chanceSerial = chance::serial();
        invalidateSchedule();
    }
}

void ofxOceanodeTimelineManager::serviceSongControls() {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) {
        switchedOffTracks.clear();
        return;
    }
    // Each canvas with timelines: its Song's controls, and the timelines on
    // it in order (the first with channel tracks is the Song's: its tempo).
    std::map<std::string, std::vector<std::pair<TimelineRef, ofxOceanodeTimelineSequence*>>> byCanvas;
    for(const auto& entry : allTimelineSequences()) byCanvas[entry.first.canvas].push_back(entry);
    std::set<std::string> off;
    std::set<std::string> songs, patternSongs;
    for(const auto& [canvasId, timelines] : byCanvas) {
        auto* canvas = canvasContainer(canvasId);
        if(canvas == nullptr) continue;
        const auto controls = provider->songControls(*canvas);
        if(controls.bpm == nullptr && controls.trackSwitch == nullptr && controls.pattern == nullptr) continue;
        // Track Switch: index i is the i-th channel track of these timelines,
        // in track order (folders, buses, returns and plain tracks not counted).
        if(controls.trackSwitch != nullptr && controls.trackSwitch->valueType() == typeid(std::vector<int>).name()) {
            const auto& switches = controls.trackSwitch->cast<std::vector<int>>().getParameter().get();
            size_t index = 0;
            for(const auto& [ref, sequence] : timelines)
                for(const auto& track : sequence->tracks) {
                    if(!track.isChannelTrack()) continue;
                    if(index < switches.size() && switches[index] == 0) off.insert(channelKey(track));
                    ++index;
                }
        }
        // Pattern: the pattern of the Song's timeline (the first with channel
        // tracks), shown from 1. A change of the control switches it; a switch
        // elsewhere (the toolbar, an undo) is shown on it.
        if(controls.pattern != nullptr && controls.pattern->valueType() == typeid(int).name()) {
            ofxOceanodeTimelineSequence* songSequence = nullptr;
            for(const auto& [ref, sequence] : timelines)
                if(std::any_of(sequence->tracks.begin(), sequence->tracks.end(), [](const auto& t) { return t.isChannelTrack(); })) {
                    songSequence = sequence;
                    break;
                }
            if(songSequence == nullptr) songSequence = timelines.front().second;
            auto& control = controls.pattern->cast<int>().getParameter();
            patternSongs.insert(canvasId);
            auto show = [&]() {
                control.set(std::clamp(songSequence->pattern + 1, control.getMin(), control.getMax()));
                songPatternSeen[canvasId] = {control.get(), songSequence->pattern};
            };
            const auto seen = songPatternSeen.find(canvasId);
            if(seen == songPatternSeen.end()) show();   // first sight: the timeline's pattern stands
            else if(control.get() != seen->second.control) {
                setPattern(*songSequence, control.get() - 1);
                songPatternSeen[canvasId] = {control.get(), songSequence->pattern};
            } else if(songSequence->pattern != seen->second.pattern) show();
        }
        if(controls.bpm == nullptr || controls.bpm->valueType() != typeid(float).name()) continue;
        // BPM: the tempo of the Song's timeline.
        const TimelineRef* songRef = nullptr;
        for(const auto& [ref, sequence] : timelines)
            if(std::any_of(sequence->tracks.begin(), sequence->tracks.end(), [](const auto& t) { return t.isChannelTrack(); })) {
                songRef = &ref;
                break;
            }
        if(songRef == nullptr) songRef = &timelines.front().first;
        auto* sequence = timelineFor(*songRef);
        if(sequence == nullptr) continue;
        // Where its tempo is set, and whether it is set by hand at all (not a
        // dependent timeline's host, a BPM lane, an external clock or a ratio
        // of the clock's): then the control only shows it.
        const auto source = clockSourceOf(*songRef);
        auto* root = ofxOceanodeShared::getRootContainer();
        float tempo = 0.0f;
        bool settable = false;
        if(source == ClockSource::Free) {
            const auto& play = sequence->play;
            const auto transport = transportFor(*songRef);
            tempo = transport != nullptr ? transport->getState().bpm : play.bpm;
            settable = !play.bpmAutomationEnabled && !play.followClockTempo;
            if(settable) tempo = play.bpm;
        } else if(source == ClockSource::Global && root != nullptr) {
            const auto transport = root->getTransport();
            tempo = root->getTransportState().bpm;
            settable = !(transport != nullptr && transport->hasExternalClock()) && !isBpmAutomationEnabled();
        } else {
            const auto transport = transportFor(*songRef);
            tempo = transport != nullptr ? transport->getState().bpm : 0.0f;
        }
        auto& bpm = controls.bpm->cast<float>().getParameter();
        songs.insert(canvasId);
        auto seen = songTempoSeen.find(canvasId);
        auto showTempo = [&]() {
            if(tempo > 0.0f) bpm.set(ofClamp(tempo, bpm.getMin(), bpm.getMax()));
            songTempoSeen[canvasId] = {bpm.get(), tempo};
        };
        // First sight (a project loaded, a Song made): the tempo stands.
        if(seen == songTempoSeen.end()) { showTempo(); continue; }
        constexpr float kSame = 1.0e-3f;
        if(std::abs(bpm.get() - seen->second.control) > kSame) {
            // The control moved (a cable, a hand on the pin): the tempo follows.
            const float wanted = ofClamp(bpm.get(), 1.0f, 999.0f);
            if(!settable) { showTempo(); continue; }
            if(source == ClockSource::Free) {
                auto settings = sequence->play;
                settings.bpm = wanted;
                setPlaySettings(*songRef, settings);
            } else if(root != nullptr) {
                // (Not retimed: a control may glide, every frame a new tempo.)
                root->setBpm(wanted, false);
            }
            seen->second = {bpm.get(), wanted};
        } else if(tempo > 0.0f && std::abs(tempo - seen->second.tempo) > kSame) {
            // The tempo moved elsewhere (the toolbar, a tap, a lane): shown.
            showTempo();
        }
    }
    // Songs gone: seen afresh when they come back.
    for(auto it = songTempoSeen.begin(); it != songTempoSeen.end();)
        it = songs.count(it->first) > 0 ? std::next(it) : songTempoSeen.erase(it);
    for(auto it = songPatternSeen.begin(); it != songPatternSeen.end();)
        it = patternSongs.count(it->first) > 0 ? std::next(it) : songPatternSeen.erase(it);
    switchedOffTracks = std::move(off);
}

void ofxOceanodeTimelineManager::requestMixerTrack(const TimelineRef& ref, const std::string& role) {
    pendingMixerTracks.push_back({normalizedRef(ref), role, std::string(), true});
}

void ofxOceanodeTimelineManager::requestGroupFolder(const TimelineRef& ref, const std::string& folderId, bool group) {
    pendingMixerTracks.push_back({normalizedRef(ref), "group", folderId, group});
}

void ofxOceanodeTimelineManager::serviceMixerTracks() {
    if(pendingMixerTracks.empty()) return;
    auto requests = std::move(pendingMixerTracks);
    pendingMixerTracks.clear();
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    for(const auto& request : requests) {
        auto* sequence = timelineFor(request.ref);
        auto* canvas = canvasContainer(request.ref.canvas);
        if(provider == nullptr || sequence == nullptr || canvas == nullptr) continue;
        const uint64_t before = canvasSerial();
        auto* mixer = provider->songMixer(*canvas, true, projectChannels);
        auto* host = mixer == nullptr ? nullptr : mixer->getHostContainer();
        if(mixer == nullptr || host == nullptr) { channelErrors.push_back("The Song's mixer could not be made."); continue; }
        auto point = [&](ofxOceanodeTimelineTrack& track, const std::string& role, int index) {
            track.mixerRole = role;
            track.mixerIndex = index;
            track.mixerCanvas = host->getCanvasID();
            track.mixerNode = mixer->getParameterGroup().getEscapedName();
            mixerIndexMoves.erase(mixerMoveKey(track));   // (a strip made now is where it says)
        };
        std::vector<SequenceSnapshot::StripOp> strips;
        auto added = [&](int kind, int index) {
            SequenceSnapshot::StripOp op;
            op.canvas = host->getCanvasID();
            op.mixer = mixer->getParameterGroup().getEscapedName();
            op.kind = kind;
            op.index = index;
            op.present = true;
            provider->mixerStripState(*mixer, kind, index, op.state);
            strips.push_back(std::move(op));
        };
        if(!request.folderId.empty()) {
            auto* folder = getTrack(*sequence, request.folderId);
            if(folder == nullptr || !folder->isFolder) continue;
            beginTimelineEdit(*sequence);
            if(request.group && !folder->isMixerTrack()) {
                const int index = provider->addMixerStrip(*mixer, 1, folder->name, folder->color);
                if(index < 0) { channelErrors.push_back("The mixer has no room for another group."); continue; }
                added(1, index);
                point(*getTrack(*sequence, request.folderId), "group", index);
            } else if(!request.group && folder->mixerRole == "group") {
                // Its bus goes when it is the last; its tracks play into the master again.
                if(mixerIndexOf(*folder) == provider->mixerStripCount(*mixer, 1) - 1) {
                    SequenceSnapshot::StripOp op;
                    op.canvas = host->getCanvasID();
                    op.mixer = mixer->getParameterGroup().getEscapedName();
                    op.kind = 1;
                    op.index = mixerIndexOf(*folder);
                    op.present = false;
                    provider->mixerStripState(*mixer, 1, mixerIndexOf(*folder), op.state);
                    // (Its tracks first back to the master: no strip points past the last bus.)
                    mixerSyncFrame = 0;
                    folder->mixerRole.clear();
                    syncMixerTracks();
                    if(provider->removeLastMixerStrip(*mixer, 1)) strips.push_back(std::move(op));
                } else channelErrors.push_back("\"" + folder->name + "\": its bus stays in the mixer (only the last bus can go); "
                                               "its tracks play into the master again.");
                auto* again = getTrack(*sequence, request.folderId);
                again->mixerRole.clear();
                again->mixerIndex = -1;
                again->mixerCanvas.clear();
                again->mixerNode.clear();
            }
            linkChannelAction(*sequence, before, strips);
            mixerSyncFrame = 0;
            continue;
        }
        if(request.role == "master") {
            for(const auto& track : sequence->tracks)
                if(track.mixerRole == "master") { mixer = nullptr; break; }
            if(mixer == nullptr) continue;   // one per timeline
            beginTimelineEdit(*sequence);
            const auto id = createTrack(*sequence, "Master");
            if(auto* track = getTrack(*sequence, id)) {
                point(*track, "master", 0);
                track->color = ofColor(200, 200, 205);
            }
            linkChannelAction(*sequence, before);
            CreatedChannel created; created.ref = request.ref; created.trackId = id;
            createdChannels.push_back(std::move(created));
            continue;
        }
        if(request.role == "return") {
            const int count = provider->mixerStripCount(*mixer, 2);
            const std::string name = "Reverb" + (count > 0 ? " " + std::to_string(count + 1) : std::string());
            const ofColor color(90, 170, 220);
            const int index = provider->addMixerStrip(*mixer, 2, name, color);
            if(index < 0) { channelErrors.push_back("The mixer has no room for another return (4 at most)."); continue; }
            added(2, index);
            beginTimelineEdit(*sequence);
            const auto id = createTrack(*sequence, name);
            if(auto* track = getTrack(*sequence, id)) {
                point(*track, "return", index);
                track->color = color;
            }
            linkChannelAction(*sequence, before, strips);
            CreatedChannel created; created.ref = request.ref; created.trackId = id;
            createdChannels.push_back(std::move(created));
        }
    }
}

int ofxOceanodeTimelineManager::mixerStripByName(ofxOceanodeNodeModel& mixer, int kind, int index, const std::string& name,
                                                 const std::string& previous) const {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr || name.empty()) return -1;
    auto nameAt = [&](int at) {
        ofJson state;
        return provider->mixerStripState(mixer, kind, at, state) && state.is_object() && state.contains("name") && state["name"].is_string()
            ? state["name"].get<std::string>() : std::string();
    };
    const int count = provider->mixerStripCount(mixer, kind);
    if(index >= 0 && index < count) {
        const std::string here = nameAt(index);
        // Its name, or the one it had (the track renamed: the strip follows).
        if(here == name || (!previous.empty() && here == previous)) return index;
    }
    // Elsewhere, when it is the only one so named (else: left as it is).
    int found = -1;
    for(int at = 0; at < count; ++at)
        if(nameAt(at) == name) {
            if(found >= 0) return -1;
            found = at;
        }
    return found;
}

void ofxOceanodeTimelineManager::syncMixerTracks() {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr || container == nullptr) return;
    // At once when a track changes (order, folder, mute, solo, name, colour:
    // a cheap signature), else every 15th update (each channel's strip is
    // found by following the patch).
    {
        // (A number, not a string built each frame: its name and colour too.)
        uint64_t hash = 1469598103934665603ULL;
        auto mix = [&hash](const std::string& text) { for(unsigned char ch : text) { hash ^= ch; hash *= 1099511628211ULL; } hash ^= 0xff; hash *= 1099511628211ULL; };
        for(const auto& entry : allTimelineSequences())
            for(const auto& track : entry.second->tracks)
                if(track.isChannelTrack() || track.isMixerTrack()) {
                    mix(track.id);
                    mix(track.parentId);
                    mix(track.name);
                    hash ^= static_cast<uint64_t>(track.color.getHex()) * 8 + (track.muted ? 1 : 0) + (track.solo ? 2 : 0) +
                            (isTrackSwitchedOff(track) ? 4 : 0);
                    hash *= 1099511628211ULL;
                }
        const std::string signature = std::to_string(hash);
        if(signature != mixerSyncSignature) { mixerSyncSignature = signature; mixerSyncFrame = 0; }
    }
    if(mixerSyncFrame > 0) { --mixerSyncFrame; return; }
    mixerSyncFrame = 14;
    std::map<ofxOceanodeNodeModel*, std::vector<int>> stripOrders;   // each mixer's strips, in track order
    for(const auto& [ref, sequence] : allTimelineSequences()) {
        for(const auto& track : sequence->tracks) {
            // A mixer track's strip takes its name, colour, mute and solo.
            if(track.isMixerTrack()) {
                auto* mixer = mixerOf(track);
                const int kind = mixerKind(track);
                if(mixer == nullptr || kind < 0) continue;
                if(kind == 1 || kind == 2) {
                    // Found again by its name when buses or returns were added
                    // or removed in the mixer's window (its index moved).
                    const int at = mixerIndexOf(track);
                    const std::string sentLook = mixerLooksSent[track.mixerCanvas + "|" + track.mixerNode + "|" + std::to_string(kind) + "|" +
                                                                std::to_string(at)];
                    const std::string previous = sentLook.substr(0, sentLook.rfind('|') == std::string::npos ? 0 : sentLook.rfind('|'));
                    const int found = mixerStripByName(*mixer, kind, at, track.name, previous);
                    // (Kept apart from the track's saved index: rewriting it
                    // outside an edit would break the undo of earlier steps.)
                    if(found >= 0 && found != at) {
                        const std::string moveKey = mixerMoveKey(track);
                        if(found == track.mixerIndex) mixerIndexMoves.erase(moveKey); else mixerIndexMoves[moveKey] = found;
                        mixerSyncSignature.clear();   // (its channels' routes again, next update: they read the new place)
                    }
                    const int index = mixerIndexOf(track);
                    const std::string key = track.mixerCanvas + "|" + track.mixerNode + "|" + std::to_string(kind) + "|" + std::to_string(index);
                    const std::string look = track.name + "|" + std::to_string(track.color.getHex());
                    if(mixerLooksSent[key] != look && provider->setMixerStripLook(*mixer, kind, index, track.name, track.color))
                        mixerLooksSent[key] = look;
                    // Only when the track's own state changes: a mute set in the mixer stays.
                    const std::string state = std::string(track.muted ? "M" : "-") + (track.solo ? "S" : "-");
                    auto& sent = mixerLooksSent[key + "|state"];
                    if(sent != state) {
                        provider->setStripControl(*mixer, kind, index, "Mute", track.muted ? 1.0f : 0.0f);
                        provider->setStripControl(*mixer, kind, index, "Solo", track.solo ? 1.0f : 0.0f);
                        sent = state;
                    }
                }
                continue;
            }
            if(!track.isChannelTrack()) continue;
            // A channel track plays into its nearest group folder's bus, else the master.
            auto* source = channelNode(track);
            auto* mixer = source == nullptr ? nullptr : channelMixerOf(*source);
            if(mixer == nullptr) continue;
            const int strip = channelStripOf(*source);
            if(strip < 0) continue;
            int output = 0;
            for(std::string parent = track.parentId; !parent.empty();) {
                const auto* folder = sequence->findTrack(parent);
                if(folder == nullptr) break;
                if(folder->mixerRole == "group" && mixerOf(*folder) == mixer) { output = mixerIndexOf(*folder) + 1; break; }
                parent = folder->parentId;
            }
            // Only when the grouping changes (a route set in the mixer by hand stays).
            const std::string outputKey = track.channelCanvas + "|" + track.channelSource + "|output";
            const std::string wanted = std::to_string(output);
            auto& sent = mixerLooksSent[outputKey];
            if(sent != wanted) {
                if(provider->stripOutput(*mixer, strip) != output) provider->setStripOutput(*mixer, strip, output);
                sent = wanted;
            }
            // Its mute and solo are its strip's (only when the track's change:
            // set in the mixer by hand, they stay). Switched off by its Song's
            // Track Switch, it is muted there too (its tail cut, as M does).
            const bool muted = track.muted || isTrackSwitchedOff(track);
            const std::string state = std::string(muted ? "M" : "-") + (track.solo ? "S" : "-");
            auto& sentState = mixerLooksSent[track.channelCanvas + "|" + track.channelSource + "|state"];
            if(sentState != state) {
                provider->setStripControl(*mixer, 0, strip, "Mute", muted ? 1.0f : 0.0f);
                provider->setStripControl(*mixer, 0, strip, "Solo", track.solo ? 1.0f : 0.0f);
                sentState = state;
            }
            stripOrders[mixer].push_back(strip);
        }
    }
    // The mixers' windows show their strips in the tracks' order.
    for(const auto& [mixer, order] : stripOrders) {
        std::string text;
        for(int strip : order) text += std::to_string(strip) + ",";
        auto& sent = mixerLooksSent["order|" + std::to_string(reinterpret_cast<uintptr_t>(mixer))];
        if(sent != text) { provider->setStripDisplayOrder(*mixer, order); sent = text; }
    }
}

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

// ---- Channel tracks from tracks and nodes made by hand ----

namespace {
// The node whose sound a played node makes (a Piano Roll's synth), when it
// reaches a mixer strip; nullptr when not.
ofxOceanodeNodeModel* soundReachingMixer(ofxOceanodeNodeModel& played) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) return nullptr;
    auto* sound = provider->soundSource(played);
    if(sound == nullptr) sound = &played;
    return provider->channelMixer(*sound) != nullptr && provider->channelStrip(*sound) >= 0 ? sound : nullptr;
}
}

bool ofxOceanodeTimelineManager::canAdoptChannel(ofxOceanodeNodeModel& node) const {
    return soundReachingMixer(node) != nullptr;
}

void ofxOceanodeTimelineManager::requestAdoptChannel(const TimelineRef& ref, ofxOceanodeNodeModel& node, bool route) {
    auto* host = node.getHostContainer();
    if(host == nullptr) return;
    pendingAdoptions.push_back({normalizedRef(ref), host->getCanvasID(), node.getParameterGroup().getEscapedName(), route});
}

bool ofxOceanodeTimelineManager::canRouteChannel(ofxOceanodeNodeModel& node) const {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    ofxOceanodeTimelineInstrument instrument;
    if(provider == nullptr || !node.getTimelineInstrument(instrument) || soundReachingMixer(node) != nullptr) return false;
    auto* sound = provider->soundSource(node);
    if(sound == nullptr) sound = &node;
    return sound->getHostContainer() != nullptr;
}

std::string ofxOceanodeTimelineManager::adoptChannel(const TimelineRef& ref, ofxOceanodeNodeModel& node, std::string& error, bool route) {
    auto* sequence = timelineFor(ref);
    ofxOceanodeTimelineInstrument instrument;
    if(sequence == nullptr) { error = "The timeline is gone."; return {}; }
    if(!node.getTimelineInstrument(instrument)) { error = "It takes no notes."; return {}; }
    auto* sound = soundReachingMixer(node);
    const uint64_t canvasBefore = canvasSerial();
    const auto stripsBefore = mixerStrips(*this);
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(sound == nullptr && route && provider != nullptr) {
        auto* source = provider->soundSource(node);
        if(source == nullptr) source = &node;
        beginTimelineEdit(*sequence);
        if(!provider->routeToMixer(*source, node.getParameterGroup().getName(), ofColor(160), projectChannels, error)) return {};
        sound = soundReachingMixer(node);
    }
    if(sound == nullptr) {
        if(error.empty()) error = "Its sound reaches no mixer strip: patch it into a Mixer Pro first.";
        return {};
    }
    beginTimelineEdit(*sequence);
    const std::string trackId = createInstrumentTrack(*sequence, node.getParameterGroup().getName(), instrument, 0.0,
                                                      beatsPerBarOf(*sequence));
    auto* track = trackId.empty() ? nullptr : getTrack(*sequence, trackId);
    if(track == nullptr) { error = "Its track could not be made."; return {}; }
    track->channelSource = sound->getParameterGroup().getEscapedName();
    track->channelCanvas = sound->getHostContainer() != nullptr ? sound->getHostContainer()->getCanvasID() : std::string();
    syncChannelStrip(*track);
    linkChannelAction(*sequence, canvasBefore, appendedStripsOf(stripsBefore, mixerStrips(*this)));   // (the routing: the same step)
    return trackId;
}

bool ofxOceanodeTimelineManager::setChannelTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, bool channel,
                                                 std::string& error) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) { error = "The track is gone."; return false; }
    if(!channel) {
        if(!track->isChannelTrack()) return true;
        beginTimelineEdit(sequence);
        track = getTrack(sequence, trackId);
        track->channelSource.clear();
        track->channelCanvas.clear();
        return true;
    }
    if(track->isChannelTrack()) return true;
    // Its instrument: the node its notes' gate (or pitch) drives.
    ofxOceanodeNodeModel* played = nullptr;
    if(!track->noteGroups.empty() && container != nullptr)
        for(const auto* id : {&track->noteGroups.front().gateBindingId, &track->noteGroups.front().pitchBindingId})
            for(const auto& binding : track->bindings)
                if(played == nullptr && binding.id == *id && !binding.parameterPath.empty())
                    if(auto* parameter = container->findTimelineParameter(binding.parameterPath)) played = parameter->getNodeModel();
    if(played == nullptr) { error = "It plays no instrument."; return false; }
    auto* sound = soundReachingMixer(*played);
    if(sound == nullptr) { error = "Its instrument's sound reaches no mixer strip: patch it into a Mixer Pro first."; return false; }
    beginTimelineEdit(sequence);
    track = getTrack(sequence, trackId);
    track->channelSource = sound->getParameterGroup().getEscapedName();
    track->channelCanvas = sound->getHostContainer() != nullptr ? sound->getHostContainer()->getCanvasID() : std::string();
    syncChannelStrip(*track);
    return true;
}

std::string ofxOceanodeTimelineManager::syncStripSelection(ofxOceanodeTimelineSequence& sequence, const std::string& selected,
                                                          bool highlight) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider == nullptr) return {};
    // The mixers its channel tracks play into (by their sound node: cheap).
    std::set<ofxOceanodeNodeModel*> mixers;
    ofxOceanodeNodeModel* selectedMixer = nullptr;
    int selectedStrip = -1;
    for(const auto& track : sequence.tracks) {
        auto* node = channelNode(track);
        auto* mixer = node == nullptr ? nullptr : channelMixerOf(*node);
        if(mixer == nullptr) continue;
        mixers.insert(mixer);
        if(track.id == selected) { selectedMixer = mixer; selectedStrip = channelStripOf(*node); }
    }
    std::string clicked;
    for(auto* mixer : mixers) {
        if(highlight) {
            const int strip = mixer == selectedMixer ? selectedStrip : -1;
            auto& sent = highlightedStrips[mixer];
            if(sent != strip + 1) { provider->setHighlightedStrip(*mixer, strip); sent = strip + 1; }
        }
        const int taken = provider->takeClickedStrip(*mixer);
        if(taken < 0 || !clicked.empty()) continue;
        for(const auto& track : sequence.tracks)
            if(auto* node = channelNode(track); node != nullptr && channelMixerOf(*node) == mixer &&
               channelStripOf(*node) == taken) { clicked = track.id; break; }
    }
    return clicked;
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

// Mute Tracks: beside the channel lookups they resolve their targets with.
#include "Timeline/ofxOceanodeTimelineMuteTracks.inl"
// FX Tracks: the same, and the nodes they make.
#include "Timeline/ofxOceanodeTimelineFxTracks.inl"
