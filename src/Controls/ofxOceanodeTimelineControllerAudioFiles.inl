//
//  ofxOceanodeTimelineControllerAudioFiles.inl
//  ofxOceanodeTimeline
//
//  Audio and MIDI files dropped on the timeline or picked in the sample
//  browser: the drop preview, conversion, Wave clips made from files, and
//  splitting clips.
//  Part of ofxOceanodeTimelineController.cpp (it uses that file's includes and
//  helpers), included from it. Not compiled on its own.
//

namespace {
// Read only RIFF metadata for hover feedback; never scan/decode the samples.
double droppedWaveDurationSeconds(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    auto u32 = [&]() {
        unsigned char bytes[4] = {};
        file.read(reinterpret_cast<char*>(bytes), 4);
        return uint32_t(bytes[0]) | uint32_t(bytes[1]) << 8 |
               uint32_t(bytes[2]) << 16 | uint32_t(bytes[3]) << 24;
    };
    char riff[4] = {}, wave[4] = {};
    file.read(riff, 4); u32(); file.read(wave, 4);
    if(!file || std::memcmp(riff, "RIFF", 4) || std::memcmp(wave, "WAVE", 4)) return 0.0;
    uint32_t sampleRate = 0;
    unsigned channels = 0, bits = 0;
    while(file) {
        char chunk[4] = {};
        file.read(chunk, 4);
        const auto size = u32();
        if(!file) break;
        const auto next = file.tellg() + std::streamoff(size) + std::streamoff(size & 1u);
        if(std::memcmp(chunk, "fmt ", 4) == 0 && size >= 16) {
            const auto formatAndChannels = u32();
            channels = formatAndChannels >> 16;
            sampleRate = u32();
            u32();
            bits = u32() >> 16;
        } else if(std::memcmp(chunk, "data", 4) == 0) {
            if(!sampleRate || !channels || channels > 16 ||
               (bits != 8 && bits != 16 && bits != 24 && bits != 32 && bits != 64)) return 0.0;
            return double(size / (channels * (bits / 8))) / sampleRate;
        }
        file.seekg(next);
    }
    return 0.0;
}
}

namespace {
// A Standard MIDI File by its name (.mid / .midi, any case).
bool isDroppedMidiFile(const std::string& path) {
    const std::string extension = asciiLower(ofFilePath::getFileExt(path));
    return extension == "mid" || extension == "midi";
}
// The length of the piano roll clip a dropped MIDI file makes: whole bars,
// one at least (what setPianoLaneNotes grows a one-bar clip to).
double droppedMidiClipBeats(const ofxOceanodeTimelineMidiFile::Contents& file, double beatsPerBar) {
    const double bar = std::max(1.0 / 24.0, beatsPerBar);
    double end = file.lengthBeats;
    for(const auto& note : file.notes) end = std::max(end, note.startBeat + note.durationBeats);
    return std::max(1.0, std::ceil(end / bar - 1e-6)) * bar;
}
}

void ofxOceanodeTimelineController::updateAudioDropPreview(
    const std::vector<std::string>& files, float x, float y) {
    if(files != audioDropPreviewPaths) {
        audioDropPreviewPaths = files;
        audioDropPreviewFiles.clear();
        for(const auto& path : files) {
            if(isDroppedMidiFile(path)) {
                // (Read once per drag: these files are small.)
                ofxOceanodeTimelineMidiFile::Contents file;
                if(container != nullptr && ofxOceanodeTimelineMidiFile::load(path, file) && !file.notes.empty()) {
                    AudioDropPreviewFile preview;
                    preview.path = path;
                    preview.midi = true;
                    preview.midiBeats = droppedMidiClipBeats(file, container->getTimelineManager().getBeatsPerBar());
                    audioDropPreviewFiles.push_back(preview);
                }
                continue;
            }
            if(!ofxOceanodeTimelineAudioConvert::placeable(path)) continue;
            // (AIFF, MP3...: its length without converting it; it is made WAV on the drop.)
            const double seconds = ofxOceanodeTimelineAudioConvert::isWav(path) ? droppedWaveDurationSeconds(path)
                                                                               : ofxOceanodeTimelineAudioConvert::durationSeconds(path);
            if(seconds > 0.0) audioDropPreviewFiles.push_back({path, seconds});
        }
    }
    audioDropPreviewX = x;
    audioDropPreviewY = y;
    audioDropPreviewActive = !audioDropPreviewFiles.empty();
}

void ofxOceanodeTimelineController::updateNativeAudioDropPreview() {
#ifdef TARGET_GLFW_WINDOW
    if(nativeFileDropWindow == nullptr) return;
    auto* window = static_cast<GLFWwindow*>(nativeFileDropWindow);
    const auto found = nativeDropWindows.find(window);
    if(found == nativeDropWindows.end() || !found->second.previewActive) {
        audioDropPreviewActive = false;
        return;
    }
    double x, y;
    int left, top;
    glfwGetCursorPos(window, &x, &y);
    glfwGetWindowPos(window, &left, &top);
    const bool desktop = ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable;
    updateAudioDropPreview(found->second.previewFiles,
        x + (desktop ? left : 0), y + (desktop ? top : 0));
#endif
}

ofxOceanodeTimelineController::AudioDropTarget ofxOceanodeTimelineController::audioDropTargetAt(
    ofxOceanodeTimelineManager& timeline, float x, float y) {
    AudioDropTarget target;
    target.beat = std::max(0.0, snapBeat(pixelsToBeat(timeline, x - fileDropOriginX, fileDropBpm, fileDropEndBeat)));
    target.top = fileDropBounds.y;
    target.height = kWaveTrackMinHeight;
    const auto& sequence = scope(timeline);
    // The row under the mouse, else the last one above it.
    const ClipDropRow* above = nullptr;
    for(const auto& row : clipDropRows) {
        const auto* track = timeline.getTrack(sequence, row.trackId);
        if(track == nullptr) continue;
        if(track->isWaveTrack && y >= row.top && y < row.bottom) {
            target.trackId = row.trackId;
            target.afterTrackId = row.trackId; // (MIDI files: their new tracks go under it)
            target.top = row.top;
            target.height = row.bottom - row.top;
            return target;
        }
        // An instrument's row: MIDI files become clips of its note routing
        // group (the row's own; a folded track's first).
        if(y >= row.top && y < row.bottom && !track->noteGroups.empty()) {
            const auto* group = row.bindingId.empty() ? &track->noteGroups.front()
                : ofxOceanodeTimelineManager::findNoteGroupForBinding(*track, row.bindingId);
            if(group != nullptr) {
                target.noteTrackId = row.trackId;
                target.noteGroupId = group->id;
                target.noteTop = row.top;
                target.noteHeight = row.bottom - row.top;
            }
        }
        if(row.top <= y && (above == nullptr || row.top >= above->top)) above = &row;
    }
    if(above == nullptr) {
        // Above every row: new tracks come first.
        for(const auto& row : clipDropRows) target.top = std::min(target.top, row.top);
        return target;
    }
    // Under that track and everything inside it (a folder's tracks).
    target.afterTrackId = above->trackId;
    const auto* track = sequence.findTrack(above->trackId);
    const size_t first = track != nullptr ? static_cast<size_t>(track - sequence.tracks.data()) : 0;
    const size_t last = track != nullptr ? sequence.subtreeEnd(first) : 0;
    target.top = above->bottom;
    for(const auto& row : clipDropRows)
        for(size_t i = first; i < last; ++i)
            if(sequence.tracks[i].id == row.trackId) target.top = std::max(target.top, row.bottom);
    return target;
}

void ofxOceanodeTimelineController::drawAudioDropPreview(ofxOceanodeTimelineManager& timeline) {
    if(!audioDropPreviewActive || !fileDropBounds.inside(audioDropPreviewX, audioDropPreviewY)) {
        audioDropTarget.frame = -1; // nothing outlined
        return;
    }
    audioDropTarget = audioDropTargetAt(timeline, audioDropPreviewX, audioDropPreviewY);
    audioDropTarget.frame = ImGui::GetFrameCount();
    const double beat = audioDropTarget.beat;
    // Where each file goes: a Wave file onto the Wave track under the mouse,
    // a MIDI file onto the instrument row under it, else a new track each.
    auto onRow = [&](const AudioDropPreviewFile& file) {
        return file.midi ? !audioDropTarget.noteTrackId.empty() : !audioDropTarget.trackId.empty();
    };
    const bool newTrack = std::any_of(audioDropPreviewFiles.begin(), audioDropPreviewFiles.end(),
                                      [&](const auto& file) { return !onRow(file); });
    const float height = kWaveTrackMinHeight;
    // (New tracks of MIDI files dragged over a Wave track open under it.)
    float top = audioDropTarget.trackId.empty() ? audioDropTarget.top : audioDropTarget.top + audioDropTarget.height;
    auto* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(ImVec2(fileDropBounds.x, fileDropBounds.y),
                    ImVec2(fileDropBounds.getRight(), fileDropBounds.getBottom()), true);
    if(newTrack) {
        // The line the new tracks open at; their outlines stay in view under it.
        const float line = std::max(fileDropBounds.y + 1.0f, std::min(top, fileDropBounds.getBottom() - 1.0f));
        dl->AddLine(ImVec2(fileDropBounds.x, line), ImVec2(fileDropBounds.getRight(), line), IM_COL32(100, 210, 255, 200), 2.0f);
        top = std::max(fileDropBounds.y, std::min(top, fileDropBounds.getBottom() - height));
    }
    const float left = fileDropOriginX + beatToPixels(timeline, beat, fileDropBpm);
    for(const auto& file : audioDropPreviewFiles) {
        // The exact content duration createWaveClipFromFile gives the clip (at
        // the patch's tempo); a MIDI file's own beats, in whole bars.
        const double durationBeats = file.midi ? file.midiBeats : std::max(1.0 / kPPQ, file.durationSeconds *
            std::max(1.0f, container != nullptr ? container->getTransportState().bpm : fileDropBpm) / 60.0);
        const bool row = onRow(file);
        const float rowTop = !row ? top : file.midi ? audioDropTarget.noteTop : audioDropTarget.top;
        const float rowHeight = !row ? height : file.midi ? audioDropTarget.noteHeight : audioDropTarget.height;
        const float right = fileDropOriginX + beatToPixels(timeline, beat + durationBeats, fileDropBpm);
        const ImVec2 min(left, rowTop + 2), max(right, rowTop + rowHeight - 2);
        dl->AddRectFilled(min, max, IM_COL32(100, 210, 255, 28), 3.0f);
        dl->AddRect(min, max, IM_COL32(100, 210, 255, 240), 3.0f, 0, 2.0f);
        const auto label = (row ? "" : file.midi ? "+ Track: " : "+ Wave Track: ") + ofFilePath::getFileName(file.path) +
            (file.midi ? "  (" + ofToString(file.midiBeats, 2) + " beats)" : "  (" + ofToString(file.durationSeconds, 2) + " s)");
        dl->PushClipRect(min, max, true);
        dl->AddText(ImVec2(left + 6, rowTop + 7), IM_COL32(190, 235, 255, 255), label.c_str());
        dl->PopClipRect();
        if(!row) top += height;
    }
    dl->PopClipRect();
}

void ofxOceanodeTimelineController::queueAudioDrop(const std::vector<std::string>& files, float x, float y) {
    audioDropPreviewActive = false;
    if(container == nullptr || ImGui::GetCurrentContext() == nullptr) return;
    // What was outlined is what is dropped: the position the system reports
    // with the drop need not be the one the last outline was drawn for. With
    // no outline just before (no hover feedback on this platform), the drop's own.
    const bool outlined = audioDropTarget.frame >= ImGui::GetFrameCount() - 1;
    if(lastTimelineDrawFrame < ImGui::GetFrameCount() - 1 || (!outlined && !fileDropBounds.inside(x, y))) return;
    AudioFileDrop drop;
    for(const auto& path : files) {
        if(ofxOceanodeTimelineAudioConvert::placeable(path) || isDroppedMidiFile(path)) drop.files.push_back(path);
    }
    if(drop.files.empty()) return;
    auto& timeline = container->getTimelineManager();
    const AudioDropTarget target = outlined ? audioDropTarget : audioDropTargetAt(timeline, x, y);
    audioDropTarget.frame = -1;
    drop.beat = target.beat;
    drop.trackId = target.trackId;
    drop.afterTrackId = target.afterTrackId;
    drop.noteTrackId = target.noteTrackId;
    drop.noteGroupId = target.noteGroupId;
    // Import on the next draw, outside all track/clip iteration (AIFF, MP3...
    // once they are WAV: the drop keeps its place meanwhile).
    const auto dropped = drop.files;
    convertThen(dropped, [this, drop](ofxOceanodeTimelineManager&, const std::vector<std::string>& wavs) {
        auto converted = drop;
        converted.files = wavs;
        if(!converted.files.empty()) pendingAudioDrops.push_back(std::move(converted));
    });
}

void ofxOceanodeTimelineController::convertThen(const std::vector<std::string>& files,
        std::function<void(ofxOceanodeTimelineManager&, const std::vector<std::string>&)> resume) {
    AudioConversion conversion;
    conversion.files = files;
    conversion.resume = std::move(resume);
    for(const auto& path : files) {
        // (MIDI files and WAVs pass as they are.)
        if(ofxOceanodeTimelineAudioConvert::isWav(path) || !ofxOceanodeTimelineAudioConvert::convertible(path)) {
            conversion.jobs.push_back(nullptr);
            continue;
        }
        conversion.jobs.push_back(ofxOceanodeTimelineAudioConvert::start(path));
    }
    // (Done at once, nothing to convert or converted before: the next edit pass takes it.)
    audioConversions.push_back(std::move(conversion));
}

void ofxOceanodeTimelineController::serviceAudioConversions(ofxOceanodeTimelineManager& timeline) {
    if(audioConversions.empty()) return;
    std::vector<AudioConversion> ready;
    for(auto it = audioConversions.begin(); it != audioConversions.end();) {
        const bool done = std::all_of(it->jobs.begin(), it->jobs.end(), [](const std::shared_ptr<void>& job) {
            return job == nullptr || static_cast<ofxOceanodeTimelineAudioConvert::Job*>(job.get())->done.load(std::memory_order_acquire);
        });
        if(done) { ready.push_back(std::move(*it)); it = audioConversions.erase(it); }
        else ++it;
    }
    for(auto& conversion : ready) {
        std::vector<std::string> files;
        for(size_t i = 0; i < conversion.files.size(); ++i) {
            const auto* job = static_cast<ofxOceanodeTimelineAudioConvert::Job*>(conversion.jobs[i].get());
            if(job == nullptr) files.push_back(conversion.files[i]);
            else if(job->error.empty()) files.push_back(job->path);
            // (A failed one is logged by the converter.)
        }
        if(conversion.resume) conversion.resume(timeline, files);
    }
}

// "+ Track > Wave track...": the sample browser provider's panel in a window of this
// Timeline window's own (each Timeline window opens its own).
void ofxOceanodeTimelineController::drawSampleBrowserWindow() {
    auto& provider = ofxOceanodeSampleBrowser::provider();
    if(!sampleBrowserOpen || !provider.draw) return;
    const std::string title = "Sample Browser###timelineSampleBrowser" + ofToString(windowId);
    ImGui::SetNextWindowSize(ImVec2(440, 560), ImGuiCond_FirstUseEver);
    bool open = true;
    if(ImGui::Begin(title.c_str(), &open)) {
        ImGui::TextDisabled("Double-click: a Wave track at the playhead. Or drag onto the tracks.");
        ofxOceanodeSampleBrowser::Host host;
        host.choose = [this](const std::string& path) {
            convertThen({path}, [this](ofxOceanodeTimelineManager&, const std::vector<std::string>& wavs) {
                pendingBrowserSamples.insert(pendingBrowserSamples.end(), wavs.begin(), wavs.end());
            });
        };
        provider.draw(host);
    }
    ImGui::End();
    if(!open) {
        sampleBrowserOpen = false;
        if(provider.hidden) provider.hidden();
    }
}

// A sample dragged from the browser (an ImGui drag, not the system's): the
// outline a file from the Finder gets, and on release over the tracks, the
// same drop. Called where the Finder's drag preview is updated.
void ofxOceanodeTimelineController::updateBrowserSampleDrag() {
    const ImGuiPayload* payload = ImGui::GetDragDropPayload();
    const bool dragging = payload != nullptr && payload->IsDataType(ofxOceanodeSampleBrowser::payloadType()) &&
                          payload->Data != nullptr && payload->DataSize > 1;
    if(!dragging) {
        if(browserSampleDragShown) audioDropPreviewActive = false;
        browserSampleDragShown = false;
        return;
    }
    const std::string path(static_cast<const char*>(payload->Data), payload->DataSize - 1);
    const ImVec2 mouse = ImGui::GetMousePos();
    // Over the tracks themselves, not over a window in front of them (the
    // browser's own window, most of all).
    const bool overTimeline = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows |
                                                     ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
                              fileDropBounds.inside(mouse.x, mouse.y);
    if(!overTimeline) {
        if(browserSampleDragShown) audioDropPreviewActive = false;
        browserSampleDragShown = false;
        return;
    }
    if(ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        queueAudioDrop({path}, mouse.x, mouse.y);
        browserSampleDragShown = false;
        return;
    }
    updateAudioDropPreview({path}, mouse.x, mouse.y);
    browserSampleDragShown = true;
}

// Samples picked in the browser this frame: a Wave track each, at the
// playhead, made as Wave track... makes one (after the selected track).
void ofxOceanodeTimelineController::serviceBrowserSamples(ofxOceanodeTimelineManager& timeline, double playheadBeat) {
    if(pendingBrowserSamples.empty()) return;
    auto samples = std::move(pendingBrowserSamples);
    pendingBrowserSamples.clear();
    if(shownSequence == nullptr || timeline.isEditLocked()) return;
    for(const auto& path : samples) {
        const auto trackId = timeline.createWaveTrack(scope(timeline), ofFilePath::getBaseName(path));
        if(trackId.empty()) continue;
        if(!createWaveClipFromFile(timeline, trackId, path, std::max(0.0, playheadBeat), timeline.beatsPerBarOf(scope(timeline)))) {
            timeline.removeTrack(scope(timeline), trackId);
            ofLogWarning("ofxOceanodeTimeline") << "Sample browser: could not read " << path;
            continue;
        }
        placeNewTrack(timeline, trackId);
        timeline.requestWaveChannel(scopeRef(), trackId);   // its own node and mixer strip
        auto* track = timeline.getTrack(scope(timeline), trackId);
        const auto& clip = track->clips.back();
        timeline.renameClip(scope(timeline), trackId, clip.id, ofFilePath::getBaseName(path));
        selectedClips.clear();
        selectedClips.insert({trackId, clip.id});
        selectedTracks = {trackId};
    }
}

void ofxOceanodeTimelineController::importDroppedAudio(ofxOceanodeTimelineManager& timeline) {
    if(pendingAudioDrops.empty()) return;
    auto drops = std::move(pendingAudioDrops);
    pendingAudioDrops.clear();
    if(shownSequence == nullptr) return; // no timeline shown: nowhere to drop
    if(timeline.isEditLocked()) return;  // locked: files dropped on it are ignored
    timeline.beginTimelineEdit(*shownSequence);
    for(const auto& drop : drops) {
        // Where the next new track goes: under the track the outline was drawn
        // under (among its folder's tracks), or first; each file under the last.
        std::string parentId;
        size_t index = 0;
        if(const auto* after = scope(timeline).findTrack(drop.afterTrackId)) {
            parentId = after->parentId;
            for(const auto& sibling : scope(timeline).tracks) {
                if(sibling.parentId == parentId) ++index;
                if(sibling.id == drop.afterTrackId) break;
            }
        }
        for(const auto& path : drop.files) {
            if(isDroppedMidiFile(path)) {
                // A piano roll clip with the file's notes: on the instrument
                // row it was dropped on, else on a new track named after it
                // (its Targets tab gives it something to play). Read first:
                // a file with no notes leaves nothing behind.
                ofxOceanodeTimelineMidiFile::Contents file;
                if(!ofxOceanodeTimelineMidiFile::load(path, file) || file.notes.empty()) continue;
                const std::string name = ofFilePath::getBaseName(path);
                auto& sequence = scope(timeline);
                // One bar, which the notes then make as long as the file.
                const double bar = timeline.beatsPerBarOf(scope(timeline));
                std::string trackId = drop.noteTrackId, clipId, laneId;
                if(!trackId.empty())
                    clipId = timeline.createNoteGroupClip(sequence, trackId, drop.noteGroupId, name, drop.beat, bar, &laneId);
                const bool newTrack = clipId.empty();
                if(newTrack) {
                    trackId = timeline.createTrack(sequence, name);
                    clipId = timeline.createClip(sequence, trackId, name, drop.beat, bar);
                    if(!clipId.empty())
                        laneId = timeline.createLane(sequence, trackId, clipId, "Notes", ofxOceanodeTimelineLaneType::PianoRoll);
                }
                if(laneId.empty() || !timeline.setPianoLaneNotes(sequence, trackId, clipId, laneId, std::move(file.notes), file.lengthBeats)) {
                    if(newTrack) timeline.removeTrack(sequence, trackId);
                    else if(!clipId.empty()) timeline.removeClip(sequence, trackId, clipId);
                    continue;
                }
                if(newTrack) timeline.moveTrack(sequence, trackId, parentId, index++);
                selectedClips.clear();
                selectedClips.insert({trackId, clipId});
                continue;
            }
            auto trackId = drop.trackId;
            const bool newTrack = trackId.empty();
            // On a clip that is already there (one file): replace its sample, or a new clip? Asked next.
            if(!newTrack && drop.files.size() == 1) {
                if(const auto* onto = scope(timeline).findTrack(trackId)) {
                    const auto under = std::find_if(onto->clips.begin(), onto->clips.end(), [&](const auto& clip) {
                        return !clip.waveFilePath.empty() && drop.beat >= clip.startBeat - 1e-6 && drop.beat < clip.startBeat + clip.durationBeats - 1e-6;
                    });
                    if(under != onto->clips.end()) {
                        waveDropQuestion = {trackId, under->id, path, drop.beat, true};
                        continue;
                    }
                }
            }
            if(newTrack) trackId = timeline.createWaveTrack(scope(timeline), ofFilePath::getBaseName(path));
            if(!createWaveClipFromFile(timeline, trackId, path, drop.beat, timeline.beatsPerBarOf(scope(timeline)))) {
                if(newTrack) timeline.removeTrack(scope(timeline), trackId);
                continue;
            }
            if(newTrack) {
                timeline.moveTrack(scope(timeline), trackId, parentId, index++);
                timeline.requestWaveChannel(scopeRef(), trackId);   // its own node and mixer strip
            }
            auto* track = timeline.getTrack(scope(timeline), trackId);
            const auto& clip = track->clips.back();
            timeline.renameClip(scope(timeline), trackId, clip.id, ofFilePath::getBaseName(path));
            selectedClips.clear();
            selectedClips.insert({trackId, clip.id});
        }
    }
    if(shownSequence != nullptr && timeline.endTimelineEdit(*shownSequence)) {
        undoOrder.push_back(shownSequence);
        redoOrder.clear();
    }
}

bool ofxOceanodeTimelineController::createWaveClipFromFile(ofxOceanodeTimelineManager& timeline,
                                                            const std::string& trackId,
                                                            const std::string& filePath,
                                                            double startBeat,
                                                            double durationBeats) {
    const auto* track = timeline.getTrack(scope(timeline), trackId);
    if(track == nullptr || !track->isWaveTrack || filePath.empty()) return false;

    const auto clipId = timeline.createClip(scope(timeline), trackId, "Clip", snapBeat(startBeat),
                                             std::max(1.0 / kPPQ, snapBeat(durationBeats)));
    if(clipId.empty()) return false;

    if(auto* clip = timeline.getClip(scope(timeline), trackId, clipId)) {
        clip->waveFilePath = filePath;
        clip->waveGain = 1.0f;
        clip->repeatContent = false; // (a new clip plays its file once; Repeat loops it)
        const bool loaded = timeline.reloadWaveform(scope(timeline), trackId, clipId);
        if(!loaded || clip->waveFileDurationMs <= 0.0) {
            timeline.removeClip(scope(timeline), trackId, clipId);
            return false;
        }
        if(container != nullptr) {
            const double bpm = std::max(1.0f, container->getTransportState().bpm);
            const double sourceBeats = std::max(1.0 / kPPQ,
                clip->waveFileDurationMs * bpm / 60000.0);
            // Audio clips are content-sized by the selected file. This also
            // gives the envelope lane a meaningful source range instead of
            // leaving every file at the one-bar placeholder length.
            clip->contentDurationBeats = sourceBeats;
            clip->durationBeats = sourceBeats;
            clip->repeatContent = false;
            clip->contentStretch = 1.0;
            clip->waveSourceStartBeat = 0.0;
            clip->waveFileDurationBeats = sourceBeats;
            clip->waveReverse = false;
        }
        return true;
    }
    timeline.removeClip(scope(timeline), trackId, clipId);
    return false;
}

void ofxOceanodeTimelineController::drawWaveDropQuestion(ofxOceanodeTimelineManager& timeline) {
    if(waveDropQuestion.path.empty()) return;
    const char* title = "Sample dropped on a clip##waveDropQuestion";
    if(waveDropQuestion.ask) { ImGui::OpenPopup(title); waveDropQuestion.ask = false; }
    const auto* track = shownSequence != nullptr ? scope(timeline).findTrack(waveDropQuestion.trackId) : nullptr;
    const auto* clip = track != nullptr ? timeline.getClip(scope(timeline), waveDropQuestion.trackId, waveDropQuestion.clipId) : nullptr;
    if(clip == nullptr || timeline.isEditLocked()) { waveDropQuestion = {}; return; }   // the clip went meanwhile
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if(!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if(!ImGui::IsPopupOpen(title)) waveDropQuestion = {};   // closed without an answer
        return;
    }
    const std::string name = ofFilePath::getFileName(waveDropQuestion.path);
    ImGui::Text("%s", name.c_str());
    ImGui::TextDisabled("dropped on the clip \"%s\" of %s", clip->name.c_str(), track->name.c_str());
    ImGui::Spacing();
    int answer = 0;   // 1 replace, 2 new clip, 3 cancel
    if(ImGui::Button("Replace its sample")) answer = 1;
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("The clip stays where it is, with its length, chance and fades; only the sound changes");
    ImGui::SameLine();
    if(ImGui::Button("New clip here")) answer = 2;
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("A new clip from where the file was dropped; the clip under it stays");
    ImGui::SameLine();
    if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) answer = 3;
    if(answer != 0) {
        const auto question = waveDropQuestion;
        waveDropQuestion = {};
        ImGui::CloseCurrentPopup();
        if(answer != 3) {
            timeline.beginTimelineEdit(*shownSequence);
            if(answer == 1) {
                if(replaceWaveClipFromFile(timeline, question.trackId, question.clipId, question.path)) {
                    selectedClips.clear();
                    selectedClips.insert({question.trackId, question.clipId});
                }
            } else if(createWaveClipFromFile(timeline, question.trackId, question.path, question.beat, timeline.beatsPerBarOf(scope(timeline)))) {
                if(auto* made = timeline.getTrack(scope(timeline), question.trackId); made != nullptr && !made->clips.empty()) {
                    const std::string clipId = made->clips.back().id;
                    timeline.renameClip(scope(timeline), question.trackId, clipId, ofFilePath::getBaseName(question.path));
                    selectedClips.clear();
                    selectedClips.insert({question.trackId, clipId});
                }
            }
            if(timeline.endTimelineEdit(*shownSequence)) {
                undoOrder.push_back(shownSequence);
                redoOrder.clear();
            }
        }
    }
    ImGui::EndPopup();
}

bool ofxOceanodeTimelineController::replaceWaveClipFromFile(ofxOceanodeTimelineManager& timeline,
                                                            const std::string& trackId,
                                                            const std::string& clipId,
                                                            const std::string& filePath) {
    auto* track = timeline.getTrack(scope(timeline), trackId);
    auto* clip = timeline.getClip(scope(timeline), trackId, clipId);
    if(track == nullptr || clip == nullptr || !track->isWaveTrack || filePath.empty()) return false;

    const double visibleDuration = std::max(1.0 / kPPQ, clip->durationBeats);
    clip->waveFilePath = filePath;
    clip->waveGain = std::max(0.0f, clip->waveGain);
    clip->waveNormalizeGain = 1.0f;  // measured on the old file
    if(!timeline.reloadWaveform(scope(timeline), trackId, clipId)) return false;

    const double bpm = container != nullptr
        ? std::max(1.0f, container->getTransportState().bpm) : 120.0;
    const double sourceBeats = std::max(1.0 / kPPQ,
        clip->waveFileDurationMs * bpm / 60000.0);
    clip->contentDurationBeats = sourceBeats;
    clip->durationBeats = visibleDuration;
    clip->repeatContent = false;
    clip->contentStretch = visibleDuration / sourceBeats;
    clip->waveSourceStartBeat = 0.0;
    clip->waveFileDurationBeats = sourceBeats;
    clip->waveReverse = false;
    return true;
}

void ofxOceanodeTimelineController::splitClipsAt(ofxOceanodeTimelineManager& timeline,
                                                 const std::string& trackId, const std::string& clipId, double beat) {
    // The clicked clip alone, or every selected clip when it is one of
    // several selected. A clip the beat is not inside is left whole (both
    // splits check it).
    std::vector<std::pair<std::string, std::string>> clips;
    if(selectedClips.size() > 1 && selectedClips.count({trackId, clipId}))
        clips.assign(selectedClips.begin(), selectedClips.end());
    else clips.push_back({trackId, clipId});
    for(const auto& [splitTrackId, splitClipId] : clips) {
        const auto* track = timeline.getTrack(scope(timeline), splitTrackId);
        if(track == nullptr) continue;
        if(track->isWaveTrack) splitWaveClipAtPlayhead(timeline, splitTrackId, splitClipId, beat);
        else timeline.splitClip(scope(timeline), splitTrackId, splitClipId, beat);
    }
}

bool ofxOceanodeTimelineController::splitWaveClipAtPlayhead(ofxOceanodeTimelineManager& timeline,
                                                            const std::string& trackId,
                                                            const std::string& clipId,
                                                            double playheadBeat) {
    const auto* track = timeline.getTrack(scope(timeline), trackId);
    const auto* originalClip = timeline.getClip(scope(timeline), trackId, clipId);
    if(track == nullptr || originalClip == nullptr || !track->isWaveTrack ||
       originalClip->waveFilePath.empty()) return false;

    const double epsilon = 1.0 / kPPQ * 0.25;
    const double clipStart = originalClip->startBeat;
    const double clipEnd = clipStart + std::max(1.0 / kPPQ, originalClip->durationBeats);
    if(playheadBeat <= clipStart + epsilon || playheadBeat >= clipEnd - epsilon) return false;

    const double localTimelineBeat = playheadBeat - clipStart;
    if(originalClip->repeatContent) {
        // A looping clip: both parts go on looping the same slice, the right
        // one from where the cut is in it.
        const ofxOceanodeTimelineClip looped = *originalClip;
        if(timeline.getGroupForClip(scope(timeline), trackId, clipId) != nullptr)
            timeline.ungroupClip(scope(timeline), trackId, clipId);
        const std::string rightId = timeline.createClip(scope(timeline), trackId, looped.name + " slice",
                                                        playheadBeat, clipEnd - playheadBeat);
        if(rightId.empty()) return false;
        auto* rightLoop = timeline.getClip(scope(timeline), trackId, rightId);
        if(rightLoop == nullptr) return false;
        const std::string rightName = rightLoop->name;
        *rightLoop = looped;
        rightLoop->id = rightId;
        rightLoop->name = rightName;
        rightLoop->lanes.clear();
        rightLoop->startBeat = playheadBeat;
        rightLoop->durationBeats = clipEnd - playheadBeat;
        const double slice = sourceDuration(looped);
        double offset = std::fmod(ofxOceanodeTimelineClipTime::contentOffset(looped) +
                                  localTimelineBeat / ofxOceanodeTimelineClipTime::stretch(looped), slice);
        if(!(offset > 0.0) || offset >= slice - 1e-9) offset = 0.0;
        rightLoop->contentOffsetBeats = offset;
        // Each fade stays at the end it was on.
        rightLoop->waveFadeInBeats = 0.0;
        rightLoop->waveFadeOutBeats = std::min(looped.waveFadeOutBeats, rightLoop->durationBeats);
        for(const auto& sourceLane : looped.lanes) {
            const std::string laneId = timeline.createLane(scope(timeline), trackId, rightId, sourceLane.name, sourceLane.type);
            if(laneId.empty()) continue;
            if(auto* lane = timeline.getLane(scope(timeline), trackId, rightId, laneId)) {
                *lane = sourceLane;
                lane->id = laneId;
            }
        }
        if(auto* leftLoop = timeline.getClip(scope(timeline), trackId, clipId)) {
            leftLoop->durationBeats = localTimelineBeat;
            leftLoop->waveFadeInBeats = std::min(looped.waveFadeInBeats, localTimelineBeat);
            leftLoop->waveFadeOutBeats = 0.0;
        }
        if(auto* sortedTrack = timeline.getTrack(scope(timeline), trackId)) {
            std::sort(sortedTrack->clips.begin(), sortedTrack->clips.end(),
                      [](const auto& a, const auto& b) {
                          if(std::abs(a.startBeat - b.startBeat) > 1e-9) return a.startBeat < b.startBeat;
                          return a.id < b.id;
                      });
        }
        selectedClips.clear();
        return true;
    }

    const ofxOceanodeTimelineClip original = *originalClip;
    const double sourceLength = std::max(1.0 / kPPQ, original.contentDurationBeats);
    const double sourceSplit = ofClamp(timelineToSourceBeat(original, playheadBeat),
                                       epsilon, sourceLength - epsilon);
    const double leftTimelineDuration = localTimelineBeat;
    const double rightTimelineDuration = clipEnd - playheadBeat;
    if(leftTimelineDuration <= epsilon || rightTimelineDuration <= epsilon) return false;

    // Curve points are stored in source-beat space. Add an interpolated cut
    // point to both halves so a volume envelope remains continuous at the
    // split, then shift the right half back to source beat zero.
    auto splitCurveLane = [&](ofxOceanodeTimelineLane& leftLane,
                              ofxOceanodeTimelineLane& rightLane) {
        if(leftLane.curvePoints.empty()) return;
        std::sort(leftLane.curvePoints.begin(), leftLane.curvePoints.end(),
                  [](const auto& a, const auto& b) { return a.beat < b.beat; });
        const auto points = leftLane.curvePoints;
        const auto tensions = leftLane.curveTensions;
        const float splitValue = valueAtBeat(points, tensions, leftLane.curveInterpolation,
                                             sourceSplit, points.front().value);
        std::vector<ofxOceanodeTimelineCurvePoint> leftPoints;
        std::vector<ofxOceanodeTimelineCurvePoint> rightPoints;
        for(const auto& point : points) {
            if(point.beat < sourceSplit - epsilon) leftPoints.push_back(point);
            if(point.beat > sourceSplit + epsilon)
                rightPoints.push_back({point.beat - sourceSplit, point.value});
        }
        leftPoints.push_back({sourceSplit, splitValue});
        rightPoints.insert(rightPoints.begin(), {0.0, splitValue});
        leftLane.curvePoints = std::move(leftPoints);
        rightLane.curvePoints = std::move(rightPoints);
        resetCurveTensions(leftLane);
        resetCurveTensions(rightLane);
    };

    auto splitLaneData = [&](ofxOceanodeTimelineLane& leftLane,
                             ofxOceanodeTimelineLane& rightLane) {
        if(leftLane.type == ofxOceanodeTimelineLaneType::Curve) {
            splitCurveLane(leftLane, rightLane);
            return;
        }
        // Wave clips currently expose only a Curve volume lane, but preserve
        // the source positions of any future auxiliary lane rather than
        // copying points at the wrong location into the right slice.
        for(auto& note : rightLane.pianoNotes) note.startBeat -= sourceSplit;
        for(auto& step : rightLane.step.steps) step.startBeat -= sourceSplit;
        for(auto& row : rightLane.multiValueRows)
            for(auto& region : row) region.startBeat -= sourceSplit;
        for(auto& row : rightLane.multiGateRows)
            for(auto& region : row) region.startBeat -= sourceSplit;
    };

    // Splitting intentionally dissolves a group: the two new clips are now
    // independent edit targets and should not drag an unrelated slice with
    // them.
    if(timeline.getGroupForClip(scope(timeline), trackId, clipId) != nullptr)
        timeline.ungroupClip(scope(timeline), trackId, clipId);

    const std::string rightClipId = timeline.createClip(scope(timeline), trackId, original.name + " slice",
                                                        playheadBeat, rightTimelineDuration);
    if(rightClipId.empty()) return false;

    auto* rightClip = timeline.getClip(scope(timeline), trackId, rightClipId);
    if(rightClip == nullptr) return false;
    rightClip->waveFilePath = original.waveFilePath;
    rightClip->waveGain = original.waveGain;
    rightClip->waveNormalizeGain = original.waveNormalizeGain;
    rightClip->wavePlaybackRate = original.wavePlaybackRate;
    // For forward playback the right slice begins after the cut. For reverse
    // playback the timeline starts at the high end of the source range, so
    // the left slice occupies the high range and the right slice the low one.
    rightClip->waveSourceStartBeat = original.waveReverse
        ? original.waveSourceStartBeat
        : original.waveSourceStartBeat + sourceSplit;
    rightClip->waveFileDurationBeats = original.waveFileDurationBeats;
    rightClip->waveReverse = original.waveReverse;
    rightClip->waveTimestretch = original.waveTimestretch;
    rightClip->waveNumChannels = original.waveNumChannels;
    rightClip->waveFileDurationMs = original.waveFileDurationMs;
    rightClip->waveformPeaks = original.waveformPeaks;
    rightClip->contentDurationBeats = sourceLength - sourceSplit;
    rightClip->contentStretch = original.contentStretch;
    rightClip->repeatContent = false;
    // The slice starts with the original's chance and then rolls on its own.
    rightClip->chance = original.chance;
    // Each fade stays at the end it was on.
    rightClip->waveFadeInBeats = 0.0;
    rightClip->waveFadeInTension = original.waveFadeInTension;
    rightClip->waveFadeOutTension = original.waveFadeOutTension;
    rightClip->waveCrossfadeCurve = original.waveCrossfadeCurve;
    rightClip->waveFadeOutBeats = std::min(original.waveFadeOutBeats, rightClip->durationBeats);

    std::vector<ofxOceanodeTimelineLane> leftLanes;
    leftLanes.reserve(original.lanes.size());
    for(const auto& sourceLane : original.lanes) {
        auto leftLane = sourceLane;
        auto rightLane = leftLane;
        splitLaneData(leftLane, rightLane);
        leftLanes.push_back(leftLane);
        const std::string newLaneId = timeline.createLane(scope(timeline), trackId, rightClipId,
                                                           leftLane.name, leftLane.type);
        if(newLaneId.empty()) continue;
        if(auto* createdLane = timeline.getLane(scope(timeline), trackId, rightClipId, newLaneId)) {
            *createdLane = std::move(rightLane);
            createdLane->id = newLaneId;
        }
    }

    if(auto* leftClip = timeline.getClip(scope(timeline), trackId, clipId)) {
        leftClip->durationBeats = leftTimelineDuration;
        leftClip->waveFadeInBeats = std::min(original.waveFadeInBeats, leftTimelineDuration);
        leftClip->waveFadeOutBeats = 0.0;
        leftClip->contentDurationBeats = sourceSplit;
        if(original.waveReverse)
            leftClip->waveSourceStartBeat = original.waveSourceStartBeat + sourceLength - sourceSplit;
        leftClip->repeatContent = false;
        leftClip->lanes = std::move(leftLanes);
    }

    if(auto* sortedTrack = timeline.getTrack(scope(timeline), trackId)) {
        std::sort(sortedTrack->clips.begin(), sortedTrack->clips.end(),
                  [](const auto& a, const auto& b) {
                      if(std::abs(a.startBeat - b.startBeat) > 1e-9) return a.startBeat < b.startBeat;
                      return a.id < b.id;
                  });
    }
    // A split creates two new edit targets, but should not leave either slice
    // selected. This prevents an immediate group/drag/delete action from
    // affecting both halves just because the split command was invoked.
    selectedClips.clear();
    return true;
}
