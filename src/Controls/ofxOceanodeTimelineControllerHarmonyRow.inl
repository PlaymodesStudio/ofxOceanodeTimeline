//
//  ofxOceanodeTimelineControllerHarmonyRow.inl
//  ofxOceanodeTimeline
//
//  The Harmony track's row: its chords, keys and menus.
//  Part of ofxOceanodeTimelineControllerTimelines.cpp (it uses that file's includes and
//  helpers), included from it. Not compiled on its own.
//

// ---- The Harmony track ----

struct ofxOceanodeTimelineController::HarmonyLoadMenu {
    std::vector<ofxOceanodeTimelineHarmonyTheory::ProgressionSource> sources;
    std::map<size_t, std::string> previews;   // each entry's chords as text, read when first hovered
    std::string message;                      // what the last load wrote
};

namespace {
// A chord's colour, by its function in the key: the tonic, dominants,
// the subdominants, others; borrowed or secondary; a scale.
ImU32 harmonyChordFill(const harmonybox::Chord& c, const harmonybox::Key& k, bool scale) {
    const int degree = harmonybox::pc(c.root - k.tonic);
    ImU32 fill = IM_COL32(60, 80, 110, 255);
    if(degree == 0) fill = IM_COL32(60, 110, 80, 255);
    else if(c.isDominant() || degree == 7) fill = IM_COL32(120, 70, 60, 255);
    else if(degree == 5 || degree == 2) fill = IM_COL32(95, 85, 125, 255);
    if(!k.contains(c.root)) fill = IM_COL32(110, 90, 50, 255);   // borrowed or secondary
    if(scale) fill = IM_COL32(40, 100, 112, 255);                // a scale
    return fill;
}
}


std::string ofxOceanodeTimelineController::harmonyHearTarget(ofxOceanodeTimelineManager& timeline,
                                                             const ofxOceanodeTimelineSequence& sequence) const {
    auto instrument = [&](const std::string& id) {
        const auto* t = id.empty() ? nullptr : timeline.getTrack(sequence, id);
        return t != nullptr && !t->noteGroups.empty();
    };
    if(instrument(sequence.harmony.auditionTrack)) return sequence.harmony.auditionTrack;
    if(instrument(harmonyPressTrack)) return harmonyPressTrack;
    if(selectedTracks.size() == 1 && instrument(*selectedTracks.begin())) return *selectedTracks.begin();
    for(const auto& t : sequence.tracks)
        for(const auto& clip : t.clips) for(const auto& lane : clip.lanes)
            if(!t.noteGroups.empty() && lane.type == ofxOceanodeTimelineLaneType::PianoRoll && lane.pianoHarmony > 0) return t.id;
    for(const auto& t : sequence.tracks) if(!t.noteGroups.empty()) return t.id;
    return {};
}

void ofxOceanodeTimelineController::beginClipDragChords(ofxOceanodeTimelineManager& timeline) {
    clipDragChords = {};
    auto& harmony = scope(timeline).harmony;
    if(!harmony.shown || harmonySelectionOf != &harmony || harmonySelection.empty() || harmonyDrag.index >= 0) return;
    for(size_t i = 0; i < harmony.chords.size(); ++i) {
        const auto& c = harmony.chords[i];
        if(std::none_of(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - c.beat) < 1e-6; })) continue;
        if(clipDragChords.originals.empty() || c.beat < clipDragChords.earliest) clipDragChords.earliest = c.beat;
        clipDragChords.members.push_back(static_cast<int>(i));
        clipDragChords.originals.push_back(c);
    }
    if(clipDragChords.members.empty()) return;
    clipDragChords.of = &harmony;
    clipDragChords.base = harmony.chords;
}

void ofxOceanodeTimelineController::moveClipDragChords(ofxOceanodeTimelineManager& timeline, double deltaBeats) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    auto& harmony = scope(timeline).harmony;
    if(clipDragChords.of != &harmony) return;   // (none along, or the shown timeline changed mid-drag)
    // Written over the chords as they were at the press, each frame (as a
    // chord group drag does): what they cover of the others goes; still selected.
    const auto placed = theory::movedChords(clipDragChords.originals, deltaBeats);
    harmony.chords = clipDragChords.base;
    theory::placeChords(harmony, clipDragChords.members, placed);
    harmonySelection.clear();
    for(const auto& c : placed) harmonySelection.push_back(c.beat);
}

void ofxOceanodeTimelineController::scaleClipDragChords(ofxOceanodeTimelineManager& timeline, double anchor, double scale) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    auto& harmony = scope(timeline).harmony;
    if(clipDragChords.of != &harmony || scale <= 0.0) return;
    // From their places at the press, each frame (never accumulated); a
    // chord keeps 1/24 beat (or its own length, when shorter), none before 0.
    auto placed = clipDragChords.originals;
    for(auto& c : placed) {
        c.beat = std::max(0.0, anchor + (c.beat - anchor) * scale);
        c.length = std::max(c.length * scale, std::min(c.length, 1.0 / 24.0));
    }
    harmony.chords = clipDragChords.base;
    theory::placeChords(harmony, clipDragChords.members, placed);
    harmonySelection.clear();
    for(const auto& c : placed) harmonySelection.push_back(c.beat);
}

void ofxOceanodeTimelineController::drawHarmonyRow(ofxOceanodeTimelineManager& timeline, const ofxOceanodeTimelineEditorView& view,
                                                   float contentWidth, double playheadBeat, bool playing) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    auto& sequence = scope(timeline);
    auto& harmony = sequence.harmony;
    const float scale = ImGui::GetFontSize() / 13.0f;
    const float keyHeight = ImGui::GetFrameHeight() * 0.85f, chordHeight = ImGui::GetFrameHeight() * 1.7f;
    // Unfolded: a strip under the chords, its knobs on the left and a
    // keyboard of what each chord plays on the right.
    // (Read once: a click on the arrow shows from the next frame.)
    bool& unfoldedView = timeline.getViewState().harmonyUnfolded;
    const bool unfolded = unfoldedView;
    const float stripHeight = unfolded ? ImGui::GetFrameHeight() * 1.6f + 2.0f * scale : 0.0f;
    const float height = keyHeight + chordHeight + 6.0f * scale + stripHeight;
    ImGui::Dummy(ImVec2(contentWidth, height));
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) harmonyRowClicked = true;
    const float zoneLeft = min.x + ofxOceanodeTimelineLaneEditorUi::kLabelWidth;
    const float scrollX = timeline.getViewState().scrollX;
    const double bar = std::max(1.0 / 24.0, timeline.beatsPerBarOf(sequence));
    auto xOf = [&](double beat) { return zoneLeft - scrollX + view.beatToPixels(beat); };
    auto beatOf = [&](float x) { return std::max(0.0, view.pixelsToBeat(x - (zoneLeft - scrollX))); };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(min, max, IM_COL32(26, 26, 30, 255));
    dl->AddRectFilled(min, ImVec2(zoneLeft, max.y), IM_COL32(150, 110, 60, 70));
    dl->AddLine(ImVec2(zoneLeft - 1.0f, min.y), ImVec2(zoneLeft - 1.0f, max.y), IM_COL32(220, 170, 90, 190));
    const float keyTop = min.y + 2.0f * scale, chordTop = keyTop + keyHeight + 2.0f * scale;
    const float stripTop = chordTop + chordHeight + 2.0f * scale;
    auto edit = [&]() { timeline.beginTimelineEdit(sequence); };   // (closed by the editor's gesture)
    // Where a chord written now goes: the playhead's bar (while playing, the next bar).
    const double writeBeat = std::max(0.0, playing ? (std::floor(playheadBeat / bar + 1e-9) + 1.0) * bar
                                                   : std::floor(playheadBeat / bar + 1e-9) * bar);

    // ---- The left column: title, follow, type, palette ----
    ImGui::PushClipRect(min, ImVec2(zoneLeft, max.y), true);
    ImGui::SetCursorScreenPos(ImVec2(min.x + 3.0f, keyTop));
    if(ofxOceanodeTimelineEditorUi::foldButton("##harmonyFold", unfolded)) unfoldedView = !unfolded;   // (a view: no undo)
    if(ImGui::IsItemHovered()) ImGui::SetTooltip(unfolded ? "Fold: hide Transpose, Shift, Inversion, Negative and the keyboards"
                                                                  : "Unfold: Transpose, Shift, Inversion, Negative, and a keyboard under each chord");
    ImGui::SameLine(0.0f, 3.0f * scale);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted((harmony.transformed() && !unfolded) || harmony.variation.on() ? "Harmony*" : "Harmony");
    ImGui::SameLine();
    if(ImGui::SmallButton("Type##harmonyType")) {
        harmonyTypeBeat = writeBeat;
        openHarmonyType = true;
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Type chords from the playhead's bar: \"Dm7 G7 | Cmaj7\" (bars split by |,\none chord a bar without), or numerals in the key: \"ii7 V7 | I\"");
    ImGui::SameLine();
    if(ImGui::SmallButton("Gen##harmonyGenerate")) ImGui::OpenPopup("##harmonyGenerateMenu");
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Generate a progression (HarmonyBox's styles) from the playhead's bar");
    if(ImGui::BeginPopup("##harmonyGenerateMenu")) {
        auto& g = harmonyGenerate;
        if(!theory::generator()) {
            ImGui::TextDisabled("Needs HarmonyBox's generator (ofxOceanodeSuperCollider).");
        } else {
            const auto& styles = harmonybox::styleNames();
            g.style = std::clamp(g.style, 0, static_cast<int>(styles.size()) - 1);
            ImGui::SetNextItemWidth(160.0f * scale);
            if(ImGui::BeginCombo("Style", styles[g.style].c_str())) {
                for(int i = 0; i < static_cast<int>(styles.size()); ++i) if(ImGui::Selectable(styles[i].c_str(), i == g.style)) g.style = i;
                ImGui::EndCombo();
            }
            ImGui::SetNextItemWidth(160.0f * scale); ImGui::SliderInt("Steps", &g.bars, 1, 16);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How many chords");
            // How long each lasts, in bars (or a beat).
            static const char* stepNames[] = {"1 beat", "1/2 bar", "1 bar", "2 bars", "4 bars", "8 bars"};
            constexpr int stepCount = sizeof(stepNames) / sizeof(stepNames[0]);
            g.stepIndex = std::clamp(g.stepIndex, 0, stepCount - 1);
            const double stepBeats = g.stepIndex == 0 ? 1.0 : g.stepIndex == 1 ? bar * 0.5 : bar * std::pow(2.0, g.stepIndex - 2);
            ImGui::SetNextItemWidth(160.0f * scale);
            ImGui::Combo("Step", &g.stepIndex, stepNames, stepCount);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How long each chord lasts");
            ImGui::SetNextItemWidth(160.0f * scale); ImGui::SliderFloat("Color", &g.color, 0.0f, 1.0f);
            ImGui::SetNextItemWidth(160.0f * scale); ImGui::SliderFloat("Extensions", &g.extensions, 0.0f, 1.0f);
            ImGui::SetNextItemWidth(160.0f * scale); ImGui::SliderFloat("Tension", &g.tension, 0.0f, 1.0f);
            ImGui::SetNextItemWidth(160.0f * scale); ImGui::InputInt("Seed", &g.seed);
            const auto key = theory::keyAt(harmony, writeBeat);
            ImGui::TextDisabled("In %s, from beat %.0f: %d chords of %s (%g bars).", theory::keyName(key).c_str(), writeBeat,
                                g.bars, stepNames[g.stepIndex], std::round(stepBeats * g.bars / bar * 100.0) / 100.0);
            auto write = [&]() {
                theory::GenerateRequest request;
                request.style = g.style; request.key = key.tonic; request.mode = key.mode; request.count = g.bars;
                request.color = g.color; request.extensions = g.extensions; request.tension = g.tension;
                request.seed = static_cast<uint64_t>(std::max(1, g.seed));
                const auto chords = theory::generator()(request);
                if(chords.empty()) return;
                edit();
                for(size_t i = 0; i < chords.size(); ++i)
                    theory::putChord(harmony, theory::fromChord(chords[i], writeBeat + stepBeats * static_cast<double>(i), stepBeats));
            };
            if(ImGui::Button("Write")) write();
            ImGui::SameLine();
            if(ImGui::Button("Another")) { ++g.seed; write(); }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("The next seed: another progression, over the same bars");
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if(ImGui::SmallButton("Follow##harmonyFollow")) ImGui::OpenPopup("##harmonyFollowMenu");
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Global Pitch nodes that follow the harmony (%d)", static_cast<int>(harmony.followers.size()));
    if(ImGui::BeginPopup("##harmonyFollowMenu")) {
        ImGui::TextDisabled("They take:");
        static const char* modes[3] = {"The key's scale", "The chord's scale", "The chord's tones"};
        for(int m = 0; m < 3; ++m)
            if(ImGui::RadioButton(modes[m], harmony.follow == m)) { edit(); harmony.follow = m; }
        ImGui::Separator();
        const auto nodes = timeline.globalPitchNodes();
        if(nodes.empty()) ImGui::TextDisabled("No Global Pitch node in the patch.");
        for(const auto& [key, name] : nodes) {
            const auto found = std::find(harmony.followers.begin(), harmony.followers.end(), key);
            bool following = found != harmony.followers.end();
            if(ImGui::Checkbox((name + "##" + key).c_str(), &following)) {
                edit();
                if(following) harmony.followers.push_back(key);
                else harmony.followers.erase(std::find(harmony.followers.begin(), harmony.followers.end(), key));
            }
        }
        ImGui::TextDisabled("While following, its Scale Root and Scale change with the\nchords at the playhead (set by hand, they hold until the next change).");
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if(ImGui::SmallButton("Hear##harmonyHear")) ImGui::OpenPopup("##harmonyHearMenu");
    if(ImGui::IsItemHovered()) {
        const auto* heard = timeline.getTrack(sequence, harmonyHearTarget(timeline, sequence));
        ImGui::SetTooltip("The instrument a clicked chord plays on: %s%s", heard != nullptr ? heard->name.c_str() : "none",
                          harmony.auditionTrack.empty() ? " (automatic)" : "");
    }
    if(ImGui::BeginPopup("##harmonyHearMenu")) {
        ImGui::TextDisabled("Clicked chords play on:");
        if(ImGui::RadioButton("The selected instrument track", harmony.auditionTrack.empty())) { edit(); harmony.auditionTrack.clear(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The one selected when you click (else the first instrument track)");
        ImGui::Separator();
        bool any = false;
        for(const auto& t : sequence.tracks) {
            if(t.noteGroups.empty()) continue;
            any = true;
            if(ImGui::RadioButton((t.name + "##hear" + t.id).c_str(), harmony.auditionTrack == t.id)) { edit(); harmony.auditionTrack = t.id; }
        }
        if(!any) ImGui::TextDisabled("No instrument track in this timeline.");
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    {
        const bool varOn = harmony.variation.on();
        if(varOn) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(170, 120, 60, 255));
        if(ImGui::SmallButton("Var##harmonyVariation")) ImGui::OpenPopup("##harmonyVarMenu");
        if(varOn) ImGui::PopStyleColor();
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Variation: random transpose, random inversion and a transposition sequencer over the chords as they play\n"
                              "(written or drawn by a Markov region). And the seed of every draw (%s).",
                              harmony.seed > 0 ? ("seed " + std::to_string(harmony.seed)).c_str() : "live: anew each pass");
    }
    if(ImGui::BeginPopup("##harmonyVarMenu")) {
        auto& v = harmony.variation;
        // Every N chords, bars or loop passes (bars kept as beats).
        auto every = [&](const char* id, int& unit, double& value) {
            static const char* units[3] = {"chords", "bars", "passes"};
            ImGui::TextUnformatted("every");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(56.0f * scale);
            float shown = unit == 1 ? static_cast<float>(value / bar) : static_cast<float>(value);
            if(ImGui::DragFloat((std::string("##every") + id).c_str(), &shown, 0.05f, unit == 1 ? 0.25f : 1.0f, 64.0f,
                                unit == 1 ? "%g" : "%.0f", ImGuiSliderFlags_AlwaysClamp)) {
                edit();
                value = unit == 1 ? std::max(1.0 / 24.0, static_cast<double>(shown) * bar) : std::max(1.0, std::round(static_cast<double>(shown)));
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80.0f * scale);
            int u = unit;
            if(ImGui::Combo((std::string("##unit") + id).c_str(), &u, units, 3) && u != unit) {
                edit();
                // (The same span in the new unit where it reads: bars <-> beats.)
                value = u == 1 ? std::max(1.0, std::round(value)) * bar : std::max(1.0, std::round(unit == 1 ? value / bar : value));
                unit = u;
            }
        };
        auto percent = [&](const char* id, float& chance) {
            ImGui::SetNextItemWidth(90.0f * scale);
            float p = chance * 100.0f;
            if(ImGui::SliderFloat(id, &p, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) { edit(); chance = p / 100.0f; }
        };
        auto integer = [&](const char* id, int& value, int lo, int hi, const char* format) {
            ImGui::SetNextItemWidth(70.0f * scale);
            int x = value;
            if(ImGui::DragInt(id, &x, 0.1f, lo, hi, format, ImGuiSliderFlags_AlwaysClamp) && x != value) { edit(); value = x; }
        };
        // The seed of every draw (here and in Markov regions).
        ImGui::TextDisabled("Seed of every draw (Variation, Markov regions):");
        integer("##harmonySeed", harmony.seed, 0, 99999, harmony.seed > 0 ? "seed %d" : "live");
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("0 (live): drawn anew each loop pass and on a seek.\nAbove 0: the same draws every pass (what counts in passes still moves on).");
        ImGui::SameLine();
        if(ImGui::SmallButton("Another##harmonySeed")) { edit(); harmony.seed = harmony.seed + 1; }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The next seed: other draws, the same every pass");
        ImGui::SameLine();
        if(ImGui::SmallButton("Live##harmonySeed") && harmony.seed != 0) { edit(); harmony.seed = 0; }
        ImGui::Separator();
        ImGui::TextUnformatted("Random transpose");
        percent("chance##varTr", v.transposeChance);
        ImGui::SameLine(); integer("##varTrRange", v.transposeRange, 0, 24, "+-%d");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("How far: up to this many semitones (or steps along the key) up or down");
        ImGui::SameLine(); integer("##varTrQuant", v.transposeQuantize, 1, 12, "by %d");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("In steps of this many (5 or 7: by fourths or fifths)");
        if(bool along = v.transposeDiatonic; ImGui::Checkbox("Along the key##varTr", &along)) { edit(); v.transposeDiatonic = along; }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Steps along the key's scale (I becomes ii); off: semitones, and the keys move with the chords");
        ImGui::SameLine(); every("Tr", v.transposeUnit, v.transposeEvery);
        {
            static const char* directions[3] = {"up or down", "up only", "down only"};
            ImGui::SetNextItemWidth(100.0f * scale);
            int direction = std::clamp(v.transposeDirection, 0, 2);
            if(ImGui::Combo("##varTrDirection", &direction, directions, 3) && direction != v.transposeDirection) { edit(); v.transposeDirection = direction; }
            ImGui::SameLine();
            if(bool accumulate = v.transposeAccumulate; ImGui::Checkbox("Accumulate##varTr", &accumulate)) { edit(); v.transposeAccumulate = accumulate; }
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("Each move adds to where the moves before it left the harmony, instead of going one move away and back\n"
                                  "(by 7, up only, with a chance: the key wanders round the circle of fifths). It starts over with each loop pass.");
        }
        ImGui::Separator();
        ImGui::TextUnformatted("Random mode");
        {
            // The modes it draws from, on the key's tonic (none: off).
            std::string shown;
            for(int m : v.modes) shown += (shown.empty() ? "" : ", ") + harmonybox::modeNames()[static_cast<size_t>(std::clamp(m, 0, harmonybox::NUM_MODES - 1))];
            if(shown.empty()) shown = "off: pick modes";
            if(shown.size() > 36) shown = std::to_string(v.modes.size()) + " modes";
            if(ImGui::SmallButton((shown + "##varModes").c_str())) ImGui::OpenPopup("##varModesMenu");
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("Each period the key's mode is drawn from these, on the same tonic, and the chords move with it degree by degree\n"
                                  "(I stays I: C major's Em becomes C phrygian's Eb). What follows the chord's scale or tones follows.");
            if(ImGui::BeginPopup("##varModesMenu")) {
                for(int m = 0; m < harmonybox::NUM_MODES; ++m) {
                    const auto found = std::find(v.modes.begin(), v.modes.end(), m);
                    bool in = found != v.modes.end();
                    if(!ImGui::Checkbox(harmonybox::modeNames()[static_cast<size_t>(m)].c_str(), &in)) continue;
                    edit();
                    if(in) { v.modes.push_back(m); std::sort(v.modes.begin(), v.modes.end()); }
                    else v.modes.erase(std::find(v.modes.begin(), v.modes.end(), m));
                }
                ImGui::EndPopup();
            }
            ImGui::SameLine(); every("Mode", v.modeUnit, v.modeEvery);
        }
        ImGui::Separator();
        ImGui::TextUnformatted("Random inversion");
        percent("chance##varInv", v.inversionChance);
        ImGui::SameLine(); integer("##varInvRange", v.inversionRange, 0, 3, "up to %d");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Which chord tone the bass may be: 1 the third, 2 the fifth, 3 the seventh (chords with no slash bass)");
        ImGui::SameLine(); every("Inv", v.inversionUnit, v.inversionEvery);
        ImGui::Separator();
        ImGui::TextUnformatted("Transposition sequencer");
        {
            std::string text;
            for(int x : v.sequence) text += (text.empty() ? "" : " ") + std::to_string(x);
            char buffer[128];
            std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
            ImGui::SetNextItemWidth(160.0f * scale);
            if(ImGui::InputTextWithHint("##varSequence", "5   or   0 5 7 -2", buffer, sizeof(buffer))) {
                std::vector<int> steps;
                std::stringstream in(buffer);
                std::string word;
                while(in >> word) {
                    char* end = nullptr;
                    const long x = std::strtol(word.c_str(), &end, 10);
                    if(end != word.c_str()) steps.push_back(static_cast<int>(std::clamp(x, -24L, 24L)));
                }
                if(steps != v.sequence) { edit(); v.sequence = steps; }
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Intervals added one at a time, each period, cycling (5: up a fourth every period)");
        }
        ImGui::SameLine(); integer("##varSeqMod", v.sequenceModulo, 0, 48, v.sequenceModulo > 0 ? "wrap %d" : "no wrap");
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The sum wraps at this (12: back round the octave); 0: it keeps growing");
        if(bool along = v.sequenceDiatonic; ImGui::Checkbox("Along the key##varSeq", &along)) { edit(); v.sequenceDiatonic = along; }
        ImGui::SameLine(); every("Seq", v.sequenceUnit, v.sequenceEvery);
        ImGui::Separator();
        if(ImGui::SmallButton("Reset##harmonyVariation") && !v.defaults()) { edit(); v = {}; }
        ImGui::SameLine();
        ImGui::TextDisabled(v.on() ? "On: the row shows the pass playing." : "Off.");
        ImGui::TextDisabled("Followers hear it: Global Pitch, Follow lanes (re-pitched each pass), the Harmony node.\n"
                            "A lane an Arp writes follows the reference draw (pass 0).");
        ImGui::EndPopup();
    }
    // The palette: the key's chords at the playhead, written for a bar at the playhead's bar.
    ImGui::SetCursorScreenPos(ImVec2(min.x + 5.0f, chordTop + 2.0f * scale));
    const auto key = theory::keyAt(harmony, writeBeat);
    const auto palette = theory::diatonicChords(key, harmonySevenths);
    for(size_t i = 0; i < palette.size(); ++i) {
        if(i > 0) ImGui::SameLine(0.0f, 2.0f * scale);
        const std::string numeral = harmonybox::roman(palette[i], key);
        if(ImGui::SmallButton((numeral + "##palette" + std::to_string(i)).c_str())) {
            edit();
            theory::putChord(harmony, theory::fromChord(palette[i], writeBeat, bar));
        }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("%s: a bar of it at %s", palette[i].name(key.flats()).c_str(),
                              playing ? "the next bar" : "the playhead's bar");
    }
    ImGui::SameLine(0.0f, 4.0f * scale);
    if(ImGui::SmallButton(harmonySevenths ? "7##paletteSize" : "3##paletteSize")) harmonySevenths = !harmonySevenths;
    if(ImGui::IsItemHovered()) ImGui::SetTooltip(harmonySevenths ? "Sevenths (click for triads)" : "Triads (click for sevenths)");
    ImGui::SetCursorScreenPos(ImVec2(min.x + 5.0f, chordTop + 2.0f * scale + ImGui::GetFontSize() + 3.0f * scale));
    // (Read once: the click flips it between the push and the pop.)
    const bool mapShown = chordMapOpen;
    if(mapShown) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(170, 120, 60, 255));
    if(ImGui::SmallButton("Map##harmonyChordMap")) chordMapOpen = !chordMapOpen;
    if(mapShown) ImGui::PopStyleColor();
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("The chord map: the chords near one, to find a progression by ear.\n"
                                                 "Click a chord to hear it, double-click to write it, right-click to go there.");
    ImGui::SameLine(0.0f, 4.0f * scale);
    if(ImGui::SmallButton("Load##harmonyLoad")) {
        if(harmonyLoad == nullptr) harmonyLoad = std::make_shared<HarmonyLoadMenu>();
        harmonyLoad->sources = theory::progressionSources() ? theory::progressionSources()() : std::vector<theory::ProgressionSource>{};
        harmonyLoad->previews.clear();
        ImGui::OpenPopup("##harmonyLoadMenu");
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Load a saved progression (ChordBox's snapshots, banks and presets) at %s",
                                                 playing ? "the next bar" : "the playhead's bar");
    if(harmonyLoad != nullptr && ImGui::BeginPopup("##harmonyLoadMenu")) {
        auto& menu = *harmonyLoad;
        if(!theory::progressionSources()) ImGui::TextDisabled("Needs ChordBox (ofxOceanodeSuperCollider).");
        else if(menu.sources.empty()) ImGui::TextDisabled("No ChordBox snapshots, banks or presets saved (data/nodeSnapshots/ChordBox).");
        if(!menu.message.empty()) { ImGui::TextDisabled("%s", menu.message.c_str()); ImGui::Separator(); }
        // Its entries by group, a submenu each.
        std::vector<std::string> groups;
        for(const auto& source : menu.sources)
            if(std::find(groups.begin(), groups.end(), source.group) == groups.end()) groups.push_back(source.group);
        bool done = false;
        for(const auto& group : groups) {
            if(done || !ImGui::BeginMenu(group.c_str())) continue;
            for(size_t i = 0; i < menu.sources.size() && !done; ++i) {
                auto& source = menu.sources[i];
                if(source.group != group) continue;
                const bool picked = ImGui::MenuItem((source.name + "##harmonyLoad" + std::to_string(i)).c_str());
                if(ImGui::IsItemHovered()) {
                    // What it would write (read once).
                    auto found = menu.previews.find(i);
                    if(found == menu.previews.end()) {
                        std::vector<theory::ProgressionItem> items;
                        harmonybox::Key key;
                        std::string note, text;
                        if(!source.load || !source.load(items, key, note)) text = "Unreadable.";
                        else {
                            text = theory::keyName(key) + ": ";
                            for(size_t k = 0; k < items.size(); ++k) {
                                if(k > 0) text += k % 8 == 0 ? "\n" : "  ";
                                text += items[k].chord.name(harmonybox::spellFlats(items[k].chord, key));
                                if(items[k].beats > 1e-6 && std::abs(items[k].beats - bar) > 1e-6) text += " (" + ofToString(items[k].beats, 2) + ")";
                            }
                            if(items.empty()) text += "no chords.";
                            if(!note.empty()) text += "\n" + note;
                        }
                        found = menu.previews.emplace(i, text).first;
                    }
                    ImGui::SetTooltip("%s\n\nLengths in beats where not a bar. Click: write it at bar %d.", found->second.c_str(),
                                      static_cast<int>(std::floor(writeBeat / bar + 1e-9)) + 1);
                }
                if(!picked) continue;
                done = true;
                std::vector<theory::ProgressionItem> items;
                harmonybox::Key key;
                std::string note;
                if(!source.load || !source.load(items, key, note) || items.empty()) {
                    menu.message = "Nothing read from " + source.name + ".";
                    continue;
                }
                edit();
                // (The key only when the track has none, as ChordBox's own To Harmony track.)
                const auto written = theory::writeProgression(harmony, items, key, writeBeat, bar, false);
                harmonySelection = written;
                harmonySelectionOf = &harmony;
                harmonySelAnchorBeat = written.empty() ? -1.0 : written.front();
                menu.message = "Last: " + std::to_string(items.size()) + " chords of " + source.name + " at bar " +
                               std::to_string(static_cast<int>(std::floor(writeBeat / bar + 1e-9)) + 1) + (note.empty() ? "." : ". " + note);
            }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    // ---- Unfolded: how it sounds, live (the chords stay as written) ----
    if(unfolded) {
        ImGui::SetCursorScreenPos(ImVec2(min.x + 5.0f, stripTop + (stripHeight - ImGui::GetFrameHeight()) * 0.5f));
        // (Named inside the field: the column can be narrow.)
        auto knob = [&](const char* id, int& value, int lo, int hi, const char* format, const char* tip) {
            ImGui::SetNextItemWidth(48.0f * scale);
            int v = value;
            if(ImGui::DragInt(id, &v, 0.08f, lo, hi, format, ImGuiSliderFlags_AlwaysClamp) && v != value) { edit(); value = v; }
            if(ImGui::IsItemClicked(ImGuiMouseButton_Right) && value != 0) { edit(); value = 0; }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nDrag, or double-click to type; right-click: 0.", tip);
            ImGui::SameLine(0.0f, 4.0f * scale);
        };
        knob("##harmonyTranspose", harmony.transpose, -12, 12, "Tr %+d",
             "Transpose: semitones, chords and keys. Everything that follows the harmony moves with it\n"
             "(Global Pitch followers take the moved key and chords; their own Transpose stays yours).");
        knob("##harmonyShift", harmony.degreeShift, -7, 7, "Sh %+d",
             "Shift: each chord's notes move along the key's scale (+1: I becomes ii, V becomes vi).\n"
             "Borrowed notes stay as far off the scale as they were; keys stay.");
        knob("##harmonyInversion", harmony.inversion, 0, 3, "Inv %d",
             "Inversion: which chord tone is the bass (0 the root, 1 the third...), in chords with no slash bass.\n"
             "Heard in what voices the chord: the Harmony node's notes and bass, Fill (pad and bass), Hear, the chord brush.\n"
             "Not in a scale-snapping follower (Global Pitch), nor in a lane following as bass (it takes the root).");
        const bool negative = harmony.negative;
        if(negative) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(170, 120, 60, 255));
        if(ImGui::SmallButton("Neg##harmonyNegative")) { edit(); harmony.negative = !harmony.negative; }
        if(negative) ImGui::PopStyleColor();
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Negative harmony (as Global Pitch's): each chord mirrored around its key's axis,\n"
                              "between the tonic's minor and major third. In C: C becomes Cm, G7 becomes Dm7b5, F becomes Gm.");
        // The chord-change glide (beats; off: the followers keep their own).
        ImGui::SameLine(0.0f, 4.0f * scale);
        ImGui::SetNextItemWidth(52.0f * scale);
        float glide = std::max(0.0f, harmony.glide);
        const bool glideOn = harmony.glide >= 0.0f;
        if(!glideOn) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.55f);
        if(ImGui::DragFloat("##harmonyGlide", &glide, 0.01f, 0.0f, 16.0f, glideOn ? "Gl %.2g" : "Gl off", ImGuiSliderFlags_AlwaysClamp) &&
           (glide != harmony.glide)) { edit(); harmony.glide = glide; }
        if(!glideOn) ImGui::PopStyleVar();
        if(ImGui::IsItemClicked(ImGuiMouseButton_Right) && glideOn) { edit(); harmony.glide = -1.0f; }
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("Glide: beats a chord or key change takes to slide the notes its Global Pitch followers hold\n"
                              "(set as their Shift Glide, in seconds at this timeline's tempo).\n"
                              "Drag, or double-click to type; right-click: off (the followers keep their own glide).");
    }
    ImGui::PopClipRect();
    // The harmony as it sounds (what the blocks name and the keyboards show):
    // chord i of it is how chord i sounds. (After the column: its edits are in.)
    // (Drawn for the pass playing now: Markov regions and Variation move with it.)
    theory::Data heardScratch;
    const auto heardRoll = theory::rollOf(timeline.playContextOf(scopeRef()));
    const auto& heard = theory::soundingAt(harmony, heardScratch, heardRoll);

    // ---- The timeline side: keys, then chords ----
    ImGui::PushClipRect(ImVec2(zoneLeft, min.y), max, true);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool hoverZone = ImGui::IsWindowHovered() && mouse.x >= zoneLeft && mouse.x < max.x && mouse.y >= min.y && mouse.y < max.y &&
                           !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    // A position as a musician reads it: "bar 3", "bar 3 beat 2.5".
    auto barLabel = [&](double beat) {
        const int barIndex = static_cast<int>(std::floor(beat / bar + 1e-9));
        const double inBar = beat - barIndex * bar;
        char text[48];
        if(inBar < 1e-6) std::snprintf(text, sizeof(text), "bar %d", barIndex + 1);
        else std::snprintf(text, sizeof(text), "bar %d beat %g", barIndex + 1, std::round((inBar + 1.0) * 100.0) / 100.0);
        return std::string(text);
    };
    // Keys: each to the next; before the first, C major (greyed: none set).
    const double firstKey = heard.keys.empty() ? std::max(view.endBeat, bar) : heard.keys.front().beat;
    if(firstKey > 1e-6) {
        const float x0 = xOf(0.0), x1 = xOf(firstKey);
        dl->AddRectFilled(ImVec2(x0, keyTop), ImVec2(x1 - 1.0f, keyTop + keyHeight), IM_COL32(50, 47, 42, 255), 2.0f);
        dl->AddText(ImVec2(x0 + 4.0f, keyTop + 1.0f), IM_COL32(150, 140, 120, 200), "C major (no key set)");
    }
    for(size_t i = 0; i < heard.keys.size(); ++i) {
        const double from = heard.keys[i].beat;
        const double to = i + 1 < heard.keys.size() ? heard.keys[i + 1].beat : std::max(view.endBeat, from + bar);
        const float x0 = xOf(from), x1 = xOf(to);
        dl->AddRectFilled(ImVec2(x0, keyTop), ImVec2(x1 - 1.0f, keyTop + keyHeight), IM_COL32(70, 60, 45, 255), 2.0f);
        harmonybox::Key k; k.tonic = heard.keys[i].tonic; k.mode = heard.keys[i].mode;
        // A key with a notes scale of its own is named by it (the tracks play in it); the mode still reads the chords.
        const std::string keyText = heard.keys[i].scale.empty() ? theory::keyName(k)
            : harmonybox::pcName(k.tonic, k.flats()) + " " + theory::scaleName(heard.keys[i].scale) + "  (chords: " + harmonybox::modeNames()[std::clamp(k.mode, 0, harmonybox::NUM_MODES - 1)] + ")";
        dl->AddText(ImVec2(x0 + 4.0f, keyTop + 1.0f), IM_COL32(235, 210, 160, 255), keyText.c_str());
    }
    const bool overKeys = hoverZone && mouse.y < keyTop + keyHeight;
    if(overKeys && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        harmonyKeyBeat = view.snapBeat(beatOf(mouse.x));
        // The key block under the mouse (its start), -1: before the first key.
        harmonyKeyBlockBeat = -1.0;
        for(const auto& k : harmony.keys) if(k.beat <= beatOf(mouse.x) + 1e-9) harmonyKeyBlockBeat = k.beat;
        ImGui::OpenPopup("##harmonyKeyMenu");
    }
    if(overKeys && !ImGui::IsAnyItemActive()) ImGui::SetTooltip("Right-click: change this key (its chords move with the tonic), or a new key from here");
    if(ImGui::BeginPopup("##harmonyKeyMenu")) {
        // carry: this key's chords move with its tonic (the song is heard in
        // the new key); the second tonic menu only renames the key.
        auto keyMenus = [&](double at, const char* id, bool carry) {
            const auto here = theory::keyAt(harmony, at);
            auto tonicMenu = [&](const char* label, bool moving, const char* tip) {
                const bool open = ImGui::BeginMenu((std::string(label) + "##" + id).c_str());
                if(!open && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
                if(!open) return;
                for(int t = 0; t < 12; ++t)
                    if(ImGui::MenuItem(harmonybox::pcName(t, here.flats()).c_str(), nullptr, here.tonic == t)) {
                        edit();
                        if(moving) theory::moveKey(harmony, at, t);
                        else theory::putKey(harmony, at, t, here.mode);
                    }
                ImGui::EndMenu();
            };
            if(carry) {
                tonicMenu("Tonic", true, "This key's chords move with it: the song is heard in the new key");
                tonicMenu("Tonic, chords stay", false, "Only the key's name changes (the numerals, the palette, the scale between chords)");
            } else {
                tonicMenu("Tonic", false, "The chords from here stay as written, read in the new key");
            }
            if(ImGui::BeginMenu((std::string("Mode##") + id).c_str())) {
                for(int m = 0; m < harmonybox::NUM_MODES; ++m)
                    if(ImGui::MenuItem(harmonybox::modeNames()[m].c_str(), nullptr, here.mode == m)) {
                        edit(); theory::putKey(harmony, at, here.tonic, m);
                    }
                ImGui::EndMenu();
            }
            // The scale the tracks read their notes in, when it is not the mode's: chromatic, or any scale of the list
            // (with the Pitchclass bank's, the ones SC Pitch reads).
            const auto* ownScale = theory::keyScaleAt(harmony, at);
            const bool scaleMenu = ImGui::BeginMenu((std::string(ownScale == nullptr ? "Notes scale: the mode's" : "Notes scale: " + theory::scaleName(*ownScale)) + "###notesScale" + id).c_str());
            if(!scaleMenu && ImGui::IsItemHovered())
                ImGui::SetTooltip("The scale the tracks that follow the Harmony track take their notes from in this key,\n"
                                  "between chords and under them. The mode's: the key's own (bent to each chord).\n"
                                  "Chromatic keeps every note free while the chords still play; any other scale of the list can be chosen.");
            if(scaleMenu) {
                if(ImGui::MenuItem("The mode's", nullptr, ownScale == nullptr)) { edit(); theory::putKeyScale(harmony, at, {}); }
                ImGui::Separator();
                for(const auto& type : theory::scaleTypes())
                    if(ImGui::MenuItem(type.name, nullptr, ownScale != nullptr && *ownScale == type.steps)) { edit(); theory::putKeyScale(harmony, at, type.steps); }
                ImGui::EndMenu();
            }
        };
        // This key (the block under the mouse): changed where it starts.
        const double block = harmonyKeyBlockBeat < 0.0 ? 0.0 : harmonyKeyBlockBeat;
        const auto* blockScale = theory::keyScaleAt(harmony, block);
        ImGui::TextDisabled("This key (%s%s, from %s)", theory::keyName(theory::keyAt(harmony, block)).c_str(),
                            blockScale == nullptr ? "" : (", notes in " + theory::scaleName(*blockScale)).c_str(), barLabel(block).c_str());
        keyMenus(block, "this", true);
        if(ImGui::MenuItem("Remove this key", nullptr, false, harmonyKeyBlockBeat > 1e-6)) {
            edit();
            harmony.keys.erase(std::remove_if(harmony.keys.begin(), harmony.keys.end(),
                                              [&](const auto& k) { return std::abs(k.beat - harmonyKeyBlockBeat) < 1e-6; }), harmony.keys.end());
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(harmonyKeyBlockBeat > 1e-6 ? "The key before it goes on in its place" : "The first key stays (change it instead)");
        // Or a new key from the click (on the grid).
        if(std::abs(harmonyKeyBeat - block) > 1e-6) {
            ImGui::Separator();
            ImGui::TextDisabled("A new key from %s", barLabel(harmonyKeyBeat).c_str());
            keyMenus(harmonyKeyBeat, "new", false);
        }
        ImGui::EndPopup();
    }

    // The selected chords (by their start beats) as indices this frame, on
    // this timeline's Harmony track only. (A group drag re-selects them where
    // it puts them each frame; one chord dragged keeps its old beat until
    // the release.)
    if(harmonySelectionOf != &harmony) { harmonySelection.clear(); harmonySelectionOf = &harmony; }
    // The arrangement's keys (read before this row): Cmd+A, Cmd+C, Cmd+V.
    // Delete/Backspace removes the selected chords, with the clips' guards.
    const bool keysHere = harmonyDrag.index < 0 && !harmonyMarqueePending;
    if(std::exchange(harmonySelectAllRequested, false) && keysHere) {
        harmonySelection.clear();
        for(const auto& c : harmony.chords) harmonySelection.push_back(c.beat);
    }
    if(std::exchange(harmonyCopyRequested, false) && keysHere) {
        harmonyClipboard.clear();
        for(const auto& c : harmony.chords)
            if(std::any_of(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - c.beat) < 1e-6; }))
                harmonyClipboard.push_back(c);
    }
    if(std::exchange(harmonyPasteRequested, false) && keysHere && !harmonyClipboard.empty() && !timeline.isEditLocked()) {
        // At the playhead (on the grid), their spacing kept, written over
        // what they cover; then they are the selection.
        double first = harmonyClipboard.front().beat;
        for(const auto& c : harmonyClipboard) first = std::min(first, c.beat);
        const auto placed = theory::movedChords(harmonyClipboard, view.snapBeat(std::max(0.0, playheadBeat)) - first);
        edit();
        for(const auto& c : placed) theory::putChord(harmony, c);
        harmonySelection.clear();
        for(const auto& c : placed) harmonySelection.push_back(c.beat);
    }
    if(keysHere && !harmonySelection.empty() && !timeline.isEditLocked() &&
       ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
       !lastClickInEditor && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
       (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false))) {
        const auto picked = [&](const theory::ChordData& c) {
            return std::any_of(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - c.beat) < 1e-6; });
        };
        if(std::any_of(harmony.chords.begin(), harmony.chords.end(), picked)) {
            edit();
            harmony.chords.erase(std::remove_if(harmony.chords.begin(), harmony.chords.end(), picked), harmony.chords.end());
        }
        harmonySelection.clear();
    }
    std::vector<int> selected;
    if(harmonyDrag.index < 0 || harmonyDrag.group) {
        std::vector<double> kept;
        for(const double b : harmonySelection)
            for(size_t i = 0; i < harmony.chords.size(); ++i)
                if(std::abs(harmony.chords[i].beat - b) < 1e-6 && std::find(selected.begin(), selected.end(), static_cast<int>(i)) == selected.end()) {
                    selected.push_back(static_cast<int>(i));
                    kept.push_back(harmony.chords[i].beat);
                    break;
                }
        harmonySelection = std::move(kept);
        std::sort(selected.begin(), selected.end());
    }
    auto isSelected = [&](int i) { return std::find(selected.begin(), selected.end(), i) != selected.end(); };
    // Chords: blocks with the symbol and, small, the numeral in the key.
    int hovered = -1, hoveredEdge = 0;
    const float edgeGrab = 5.0f * scale;
    for(size_t i = 0; i < harmony.chords.size(); ++i) {
        // A Markov region: its chords as drawn for this pass, inside it.
        if(harmony.chords[i].isMarkov()) {
            const auto& region = harmony.chords[i];
            const float x0 = xOf(region.beat), x1 = xOf(region.beat + region.length);
            if(x1 < zoneLeft || x0 > max.x) continue;
            const bool picked = isSelected(static_cast<int>(i));
            const bool dragged = !harmonyDrag.group && harmonyDrag.index == static_cast<int>(i);
            dl->AddRectFilled(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight), IM_COL32(78, 58, 112, 255), 3.0f);
            dl->AddRectFilled(ImVec2(x0 + 1.0f, chordTop + chordHeight - 3.0f * scale), ImVec2(x1 - 1.0f, chordTop + chordHeight),
                              IM_COL32(190, 140, 255, 230), 2.0f);
            if(picked) dl->AddRectFilled(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight), IM_COL32(255, 255, 255, 28), 3.0f);
            dl->AddRect(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight),
                        picked || dragged ? IM_COL32(255, 255, 255, 220) : IM_COL32(190, 140, 255, 160), 3.0f, 0, picked ? 2.0f * scale : 1.0f);
            dl->PushClipRect(ImVec2(x0, chordTop), ImVec2(x1 - 2.0f, chordTop + chordHeight), true);
            bool any = false;
            for(const auto& drawn : heard.chords) {
                if(drawn.drawnFrom != static_cast<int>(i) || drawn.length <= 1e-9) continue;
                any = true;
                const float sx0 = xOf(drawn.beat);
                if(drawn.beat > region.beat + 1e-6)
                    dl->AddLine(ImVec2(sx0, chordTop + 3.0f * scale), ImVec2(sx0, chordTop + chordHeight - 4.0f * scale), IM_COL32(190, 140, 255, 140));
                const auto dk = theory::keyAt(heard, drawn.beat);
                dl->AddText(ImVec2(sx0 + 4.0f, chordTop + 2.0f), IM_COL32(245, 240, 255, 255), theory::symbol(drawn, dk).c_str());
                dl->AddText(ImVec2(sx0 + 4.0f, chordTop + chordHeight * 0.5f + 1.0f), IM_COL32(205, 190, 230, 200), theory::roman(drawn, dk).c_str());
            }
            if(!any) dl->AddText(ImVec2(x0 + 5.0f, chordTop + 2.0f), IM_COL32(230, 200, 255, 220), "Markov (no state reads)");
            dl->PopClipRect();
            if(hoverZone && mouse.y >= chordTop && mouse.x >= x0 && mouse.x < x1) {
                hovered = static_cast<int>(i);
                hoveredEdge = mouse.x < x0 + edgeGrab ? 1 : mouse.x > x1 - edgeGrab ? 2 : 0;
            }
            continue;
        }
        // (Named, coloured and shown as it sounds; edited as written.)
        const auto& chord = i < heard.chords.size() ? heard.chords[i] : harmony.chords[i];
        const float x0 = xOf(chord.beat), x1 = xOf(chord.beat + chord.length);
        if(x1 < zoneLeft || x0 > max.x) continue;   // (off screen: not drawn, not hovered)
        const auto k = theory::keyAt(heard, chord.beat);
        const auto c = theory::toChord(chord);
        const ImU32 fill = harmonyChordFill(c, k, chord.scale);
        const bool dragged = !harmonyDrag.group && harmonyDrag.index == static_cast<int>(i);
        const bool picked = isSelected(static_cast<int>(i));
        dl->AddRectFilled(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight), fill, 3.0f);
        if(picked) dl->AddRectFilled(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight), IM_COL32(255, 255, 255, 28), 3.0f);
        if(dragged || picked)
            dl->AddRect(ImVec2(x0 + 1.0f, chordTop), ImVec2(x1 - 1.0f, chordTop + chordHeight), IM_COL32(255, 255, 255, picked ? 235 : 200), 3.0f, 0,
                        picked ? 2.0f * scale : 1.0f);
        dl->PushClipRect(ImVec2(x0, chordTop), ImVec2(x1 - 2.0f, chordTop + chordHeight), true);
        dl->AddText(ImVec2(x0 + 5.0f, chordTop + 2.0f), IM_COL32(245, 245, 245, 255), theory::symbol(chord, k).c_str());
        dl->AddText(ImVec2(x0 + 5.0f, chordTop + chordHeight * 0.5f + 1.0f), IM_COL32(200, 200, 210, 200),
                    (chord.scale ? "scale  " + theory::roman(chord, k) : theory::roman(chord, k)).c_str());
        // A scale's steps, small ticks along its bottom edge (one per pitch class).
        if(chord.scale && x1 - x0 > 30.0f * scale) {
            const float tick = std::min(4.0f * scale, (x1 - x0 - 10.0f) / 12.0f);
            for(int v : theory::scaleSteps(chord))
                dl->AddRectFilled(ImVec2(x0 + 5.0f + v * tick, chordTop + chordHeight - 3.0f * scale),
                                  ImVec2(x0 + 4.0f + (v + 1) * tick, chordTop + chordHeight - 1.0f), IM_COL32(170, 230, 235, 220));
        }
        dl->PopClipRect();
        // Unfolded: an octave from C under it, its notes lit (the bass brighter).
        if(unfolded) {
            const float kbLeft = x0 + 4.0f, kbTop = stripTop + 2.0f * scale, kbBottom = stripTop + stripHeight - 2.0f * scale;
            const float kbWidth = std::min(x1 - x0 - 8.0f, 7.0f * 13.0f * scale);
            if(kbWidth >= 7.0f * 4.0f) {
                uint16_t lit = 0;
                if(chord.scale) for(int v : theory::scaleSteps(chord)) lit |= static_cast<uint16_t>(1u << harmonybox::pc(chord.root + v));
                else lit = c.mask();
                const int bassPc = chord.scale ? harmonybox::pc(chord.root) : c.bassPc();
                const ImU32 on = chord.scale ? IM_COL32(120, 215, 225, 255) : IM_COL32(240, 190, 90, 255);
                const ImU32 onBass = IM_COL32(255, 120, 70, 255);
                const float white = kbWidth / 7.0f;
                static const int whites[7] = {0, 2, 4, 5, 7, 9, 11};
                for(int w = 0; w < 7; ++w) {
                    const int p = whites[w];
                    const bool isOn = (lit >> p) & 1;
                    const ImVec2 a(kbLeft + w * white, kbTop), b(kbLeft + (w + 1) * white - 1.0f, kbBottom);
                    dl->AddRectFilled(a, b, !isOn ? IM_COL32(215, 215, 210, 255) : p == bassPc ? onBass : on, 1.0f);
                }
                // Black keys over the whites, after C, D, F, G and A.
                static const int blacks[5][2] = {{1, 1}, {3, 2}, {6, 4}, {8, 5}, {10, 6}};
                const float blackWidth = white * 0.6f, blackBottom = kbTop + (kbBottom - kbTop) * 0.6f;
                for(const auto& bk : blacks) {
                    const int p = bk[0];
                    const bool isOn = (lit >> p) & 1;
                    const float cx = kbLeft + bk[1] * white - 0.5f;
                    dl->AddRectFilled(ImVec2(cx - blackWidth * 0.5f, kbTop), ImVec2(cx + blackWidth * 0.5f, blackBottom),
                                      !isOn ? IM_COL32(30, 30, 34, 255) : p == bassPc ? onBass : on, 1.0f);
                }
            }
        }
        if(hoverZone && mouse.y >= chordTop && mouse.x >= x0 && mouse.x < x1) {
            hovered = static_cast<int>(i);
            hoveredEdge = mouse.x < x0 + edgeGrab ? 1 : mouse.x > x1 - edgeGrab ? 2 : 0;
        }
    }
    const bool overChords = hoverZone && mouse.y >= chordTop;
    if(hovered >= 0 && harmonyDrag.index < 0 && !ImGui::IsAnyItemActive() && harmony.chords[hovered].isMarkov()) {
        if(hoveredEdge != 0) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        ImGui::SetTooltip("A Markov region: its chords are drawn from its steps as it plays (%s).\n"
                          "Shown here as this pass draws them. Drag to move, its edges to resize.\n"
                          "Double-click or right-click > Edit: its steps and their jumps. Right-click > Write it out: these chords, as written ones.",
                          harmony.seed > 0 ? "seed set: the same every pass" : "live: anew each pass");
    } else if(hovered >= 0 && harmonyDrag.index < 0 && !ImGui::IsAnyItemActive()) {
        if(hoveredEdge != 0) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        ImGui::SetTooltip("Click to hear it (on the Hear track, else the selected instrument track). Drag to move, its edges to resize.\n"
                          "Shift/Cmd+click: add to or take from the selection; drag over empty space: select a span; Cmd+A: all.\n"
                          "Selected: drag one to move them all, the outer edges to stretch them all.\n"
                          "Cmd+drag: a copy (of the selection, else of this one). Delete: the selected. Cmd+C, Cmd+V: copy, paste at the playhead.\n"
                          "Wheel: root by a fifth; Shift+wheel: quality (a scale: the next scale).\n"
                          "Right-click: change, make it a scale, substitute, delete.\nDouble-click empty space: type chords or scales from there.%s",
                          harmony.transformed() && hovered < static_cast<int>(harmony.chords.size())
                              ? ("\n\nWritten " + theory::symbol(harmony.chords[hovered], theory::keyAt(harmony, harmony.chords[hovered].beat)) +
                                 "; it sounds as named here (the unfolded Harmony row's Tr, Sh, Inv, Neg).").c_str() : "");
    }
    // Hear a chord or scale (as a chord), on the Hear target, else the
    // instrument track selected when the click began (a click here clears
    // the selection before it ends), else the first whose rolls show the
    // harmony, else the first instrument track.
    auto hear = [&](const theory::ChordData& chord) {
        if(chord.isMarkov()) return;   // (its chords change: nothing to hear as one)
        const std::string target = harmonyHearTarget(timeline, sequence);
        if(target.empty()) return;
        theory::Data alone;
        // (As it sounds.)
        alone.chords = {harmony.transformed() ? theory::soundingChord(chord, theory::keyAt(harmony, chord.beat), harmony) : chord};
        timeline.audition(scopeRef(), target, theory::chordStack(alone, chord.beat, 60));
    };
    // Press a chord: Shift adds every chord from the last one clicked to it;
    // Cmd on an edge toggles it in the selection; else a drag,
    // of the whole selection when it is part of one (on a body, or the
    // selection's outer edges: an inner edge resizes just that chord).
    if(hovered >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const auto& io = ImGui::GetIO();
        const auto& chord = harmony.chords[hovered];
        harmonyPressTrack = selectedTracks.size() == 1 ? *selectedTracks.begin() : std::string();
        // (On macOS ImGui reads Cmd as Ctrl.)
        const bool command = io.KeyCtrl || io.KeySuper;
        const bool anchored = std::any_of(harmony.chords.begin(), harmony.chords.end(),
                                          [&](const auto& c) { return std::abs(c.beat - harmonySelAnchorBeat) < 1e-6; });
        if(io.KeyShift && anchored) {
            const double low = std::min(harmonySelAnchorBeat, chord.beat), high = std::max(harmonySelAnchorBeat, chord.beat);
            for(const auto& c : harmony.chords)
                if(c.beat >= low - 1e-6 && c.beat <= high + 1e-6 &&
                   std::none_of(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - c.beat) < 1e-6; }))
                    harmonySelection.push_back(c.beat);
        } else if(io.KeyShift || (command && hoveredEdge != 0)) {
            const auto found = std::find_if(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - chord.beat) < 1e-6; });
            if(found != harmonySelection.end()) harmonySelection.erase(found);
            else harmonySelection.push_back(chord.beat);
            harmonySelAnchorBeat = chord.beat;
        } else if(command) {
            // Cmd on a body, as on a clip: drag out a copy of the selection
            // (else of this chord). Toggled on a release that did not move.
            harmonyDrag = {hovered, 0, beatOf(mouse.x), chord.beat, chord.length};
            harmonyDrag.group = harmonyDrag.duplicate = true;
            harmonyDrag.members = isSelected(hovered) ? selected : std::vector<int>{hovered};
            harmonyDrag.base = harmony.chords;
            for(int m : harmonyDrag.members) harmonyDrag.originals.push_back(harmony.chords[m]);
        } else {
            harmonySelAnchorBeat = chord.beat;
            harmonyDrag = {hovered, hoveredEdge, beatOf(mouse.x), chord.beat, chord.length};
            const bool outer = hoveredEdge == 0 || (!selected.empty() && ((hoveredEdge == 1 && hovered == selected.front()) ||
                                                                          (hoveredEdge == 2 && hovered == selected.back())));
            if(isSelected(hovered) && selected.size() > 1 && outer) {
                harmonyDrag.group = true;
                harmonyDrag.members = selected;
                harmonyDrag.base = harmony.chords;
                for(int m : selected) harmonyDrag.originals.push_back(harmony.chords[m]);
            } else if(!isSelected(hovered)) harmonySelection = {chord.beat};
        }
    }
    if(harmonyDrag.index >= 0 && harmonyDrag.group) {
        // The selection together: moved (one shift for all), or stretched
        // around its other outer edge; written over the chords as they were
        // at the press (what it covers of the others goes), still selected.
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if(ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
                if(!harmonyDrag.moved) edit();   // (the click's gesture: one undo step)
                harmonyDrag.moved = true;
                const double delta = beatOf(mouse.x) - harmonyDrag.grabBeat;
                std::vector<theory::ChordData> placed;
                if(harmonyDrag.mode == 0) {
                    placed = theory::movedChords(harmonyDrag.originals, view.snapBeat(harmonyDrag.beat + delta) - harmonyDrag.beat);
                } else {
                    const double grabbed = harmonyDrag.mode == 1 ? harmonyDrag.beat : harmonyDrag.beat + harmonyDrag.length;
                    placed = theory::stretchedChords(harmonyDrag.originals, harmonyDrag.mode == 1, view.snapBeat(grabbed + delta),
                                                     std::max(1.0 / 24.0, view.editIncrement()));
                }
                harmony.chords = harmonyDrag.base;
                if(harmonyDrag.duplicate) {
                    // The copies over the chords as they were (the originals stay where not covered).
                    auto sorted = placed;
                    std::sort(sorted.begin(), sorted.end(), [](const auto& x, const auto& y) { return x.beat < y.beat; });
                    for(const auto& c : sorted) theory::putChord(harmony, c);
                } else theory::placeChords(harmony, harmonyDrag.members, placed);
                harmonySelection.clear();
                for(const auto& c : placed) harmonySelection.push_back(c.beat);
            }
        } else {
            if(harmonyDrag.duplicate && !harmonyDrag.moved) {
                // Cmd+click: this chord in or out of the selection.
                const auto found = std::find_if(harmonySelection.begin(), harmonySelection.end(),
                                                [&](double b) { return std::abs(b - harmonyDrag.beat) < 1e-6; });
                if(found != harmonySelection.end()) harmonySelection.erase(found);
                else harmonySelection.push_back(harmonyDrag.beat);
                harmonySelAnchorBeat = harmonyDrag.beat;
            } else
            // A click on one of them (not moved): that one alone, heard.
            if(!harmonyDrag.moved && harmonyDrag.index < static_cast<int>(harmony.chords.size())) {
                harmonySelection = {harmony.chords[harmonyDrag.index].beat};
                hear(harmony.chords[harmonyDrag.index]);
            }
            harmonyDrag = {};
        }
    } else if(harmonyDrag.index >= 0) {
        // One chord: move or resize, on the grid.
        if(harmonyDrag.index < static_cast<int>(harmony.chords.size()) && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // Nothing moves until the mouse does (a click only plays it).
            if(ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
                auto& chord = harmony.chords[harmonyDrag.index];
                const double delta = beatOf(mouse.x) - harmonyDrag.grabBeat;
                // (Never longer than it was for a grid coarser than it.)
                const double minimum = std::min(harmonyDrag.length, std::max(1.0 / 24.0, view.editIncrement()));
                if(harmonyDrag.mode == 0) chord.beat = std::max(0.0, view.snapBeat(harmonyDrag.beat + delta));
                else if(harmonyDrag.mode == 2)
                    chord.length = std::max(minimum, view.snapBeat(harmonyDrag.beat + harmonyDrag.length + delta) - chord.beat);
                else {
                    const double end = harmonyDrag.beat + harmonyDrag.length;
                    chord.beat = std::clamp(view.snapBeat(harmonyDrag.beat + delta), 0.0, std::max(0.0, end - minimum));
                    chord.length = std::max(minimum, end - chord.beat);
                }
            }
        } else {
            // Released: it takes its place (what it covers of the others goes).
            if(harmonyDrag.index < static_cast<int>(harmony.chords.size())) {
                const auto moved = harmony.chords[harmonyDrag.index];
                // A click (not moved): hear it.
                if(std::abs(moved.beat - harmonyDrag.beat) < 1e-9 && std::abs(moved.length - harmonyDrag.length) < 1e-9) hear(moved);
                harmony.chords.erase(harmony.chords.begin() + harmonyDrag.index);
                theory::putChord(harmony, moved);
                // Still selected where it went (in a selection, the rest stay with it).
                const auto found = std::find_if(harmonySelection.begin(), harmonySelection.end(),
                                                [&](double b) { return std::abs(b - harmonyDrag.beat) < 1e-6; });
                if(found != harmonySelection.end()) *found = moved.beat;
                else harmonySelection = {moved.beat};
            }
            harmonyDrag = {};
        }
    }
    // Drag over empty chord space: a box that selects the chords it spans
    // (Shift/Cmd adds to the selection); a plain click there drops it.
    if(overChords && hovered < 0 && harmonyDrag.index < 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const auto& io = ImGui::GetIO();
        harmonyMarqueePending = true;
        harmonyMarqueeActive = false;
        harmonyMarqueeStartX = mouse.x;
        harmonyMarqueeAdditive = io.KeyShift || io.KeySuper || io.KeyCtrl;
    }
    if(harmonyMarqueePending) {
        const float bx0 = std::min(harmonyMarqueeStartX, mouse.x), bx1 = std::max(harmonyMarqueeStartX, mouse.x);
        const double b0 = beatOf(bx0), b1 = beatOf(bx1);
        auto spanned = [&](const theory::ChordData& c) { return c.beat < b1 - 1e-9 && c.beat + c.length > b0 + 1e-9; };
        if(ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if(!harmonyMarqueeActive && std::abs(mouse.x - harmonyMarqueeStartX) >= std::max(4.0f, ImGui::GetIO().MouseDragThreshold))
                harmonyMarqueeActive = true;
            if(harmonyMarqueeActive) {
                for(const auto& c : harmony.chords)
                    if(spanned(c))
                        dl->AddRectFilled(ImVec2(xOf(c.beat) + 1.0f, chordTop), ImVec2(xOf(c.beat + c.length) - 1.0f, chordTop + chordHeight),
                                          IM_COL32(255, 255, 255, 60), 3.0f);
                dl->AddRectFilled(ImVec2(bx0, chordTop), ImVec2(bx1, chordTop + chordHeight), IM_COL32(120, 170, 255, 40));
                dl->AddRect(ImVec2(bx0, chordTop), ImVec2(bx1, chordTop + chordHeight), IM_COL32(150, 190, 255, 200));
            }
        } else {
            if(!harmonyMarqueeAdditive) harmonySelection.clear();
            if(harmonyMarqueeActive)
                for(const auto& c : harmony.chords)
                    if(spanned(c) && std::none_of(harmonySelection.begin(), harmonySelection.end(), [&](double b) { return std::abs(b - c.beat) < 1e-6; }))
                        harmonySelection.push_back(c.beat);
            harmonyMarqueePending = harmonyMarqueeActive = false;
        }
    }
    // A plain click elsewhere in the timeline (not on this row) drops the
    // selection; not one on a selected clip, which drags the chords with it.
    // (clipScreenRects: the clips as last frame drew them; refilled after this row.)
    const bool onSelectedClip = std::any_of(clipScreenRects.begin(), clipScreenRects.end(), [&](const auto& rect) {
        return mouse.x >= rect.x1 && mouse.x <= rect.x2 && mouse.y >= rect.y1 && mouse.y <= rect.y2 &&
               selectedClips.count({rect.trackId, rect.clipId}) > 0;
    });
    if(!harmonySelection.empty() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::GetIO().KeyShift &&
       !ImGui::GetIO().KeySuper && !ImGui::GetIO().KeyCtrl && !onSelectedClip && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
       !(mouse.x >= min.x && mouse.x < max.x && mouse.y >= min.y && mouse.y < max.y))
        harmonySelection.clear();
    // Wheel: the root by a fifth; with Shift, the quality. (The view's wheel
    // leaves it alone while the mouse is over a region; macOS turns
    // Shift+wheel into a horizontal one.)
    if(hovered >= 0) harmonyWheelFrame = ImGui::GetFrameCount();
    if(hovered >= 0 && ImGui::GetIO().KeyShift && std::abs(ImGui::GetIO().MouseWheel) < 0.001f)
        ImGui::GetIO().MouseWheel = ImGui::GetIO().MouseWheelH;
    if(hovered >= 0 && !harmony.chords[hovered].isMarkov() && std::abs(ImGui::GetIO().MouseWheel) > 0.001f) {
        static const char* qualities[] = {"", "m", "7", "maj7", "m7", "sus4", "sus2", "dim", "m7b5", "add9", "m9", "9"};
        constexpr int count = sizeof(qualities) / sizeof(qualities[0]);
        edit();
        auto& chord = harmony.chords[hovered];
        auto c = theory::toChord(chord);
        const int step = ImGui::GetIO().MouseWheel > 0.0f ? 1 : -1;
        if(chord.scale) {
            // A scale: its root by a fifth, or (Shift) the next scale of the list.
            auto steps = theory::scaleSteps(chord);
            int root = chord.root;
            if(ImGui::GetIO().KeyShift) {
                const auto& types = theory::scaleTypes();
                const int n = static_cast<int>(types.size());
                int at = -1;
                for(int t = 0; t < n; ++t) if(types[t].steps == steps) at = t;
                steps = types[((at + step) % n + n) % n].steps;
            } else root += 7 * step;
            chord = theory::fromScale(root, steps, chord.beat, chord.length);
            ImGui::GetIO().MouseWheel = 0.0f;
        } else if(ImGui::GetIO().KeyShift) {
            int at = 0;
            for(int q = 0; q < count; ++q) if(c.quality == qualities[q]) at = q;
            c = harmonybox::makeChord(c.root, qualities[((at + step) % count + count) % count], c.bass);
        } else {
            c = harmonybox::fromIntervals(c.root + 7 * step, c.iv, -1);
        }
        if(!chord.scale) chord = theory::fromChord(c, chord.beat, chord.length);
        ImGui::GetIO().MouseWheel = 0.0f;   // (the view doesn't scroll as well)
        ImGui::GetIO().MouseWheelH = 0.0f;
    }
    // Pick a region from lists: its root, a chord quality or a scale, and a
    // chord's bass. True when changed (`region` keeps its beat and length).
    auto pickRegion = [&](theory::ChordData& region, const harmonybox::Key& k) {
        bool changed = false;
        const bool flats = k.flats();
        ImGui::SetNextItemWidth(64.0f * scale);
        if(ImGui::BeginCombo("##pickRoot", harmonybox::pcName(harmonybox::pc(region.root), flats).c_str())) {
            for(int r = 0; r < 12; ++r) {
                const int pitch = harmonybox::pc(k.tonic + r);   // from the key's tonic up
                const std::string label = harmonybox::pcName(pitch, flats) + (k.contains(pitch) ? "" : "  (outside the key)");
                if(ImGui::Selectable(label.c_str(), harmonybox::pc(region.root) == pitch)) {
                    if(region.scale) region = theory::fromScale(pitch, theory::scaleSteps(region), region.beat, region.length);
                    else region = theory::fromChord(harmonybox::fromIntervals(pitch, region.intervals, region.bass), region.beat, region.length);
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        const std::string kindLabel = region.scale ? theory::scaleName(theory::scaleSteps(region))
                                                   : (region.quality.empty() ? std::string("major") : region.quality);
        ImGui::SetNextItemWidth(150.0f * scale);
        if(ImGui::BeginCombo("##pickKind", kindLabel.c_str(), ImGuiComboFlags_HeightLarge)) {
            ImGui::TextDisabled("Chords");
            std::vector<std::string> seen;
            for(const auto& q : harmonybox::qualities()) {
                if(std::find(seen.begin(), seen.end(), q.name) != seen.end()) continue;
                seen.push_back(q.name);
                const std::string label = (q.name.empty() ? std::string("major") : q.name) + "##q" + q.name;
                if(ImGui::Selectable(label.c_str(), !region.scale && region.quality == q.name)) {
                    region = theory::fromChord(harmonybox::makeChord(region.root, q.name, region.scale ? -1 : region.bass), region.beat, region.length);
                    changed = true;
                }
            }
            ImGui::Separator();
            ImGui::TextDisabled("Scales");
            const auto steps = region.scale ? theory::scaleSteps(region) : std::vector<int>();
            for(const auto& type : theory::scaleTypes())
                if(ImGui::Selectable((std::string(type.name) + "##s").c_str(), region.scale && steps == type.steps)) {
                    region = theory::fromScale(region.root, type.steps, region.beat, region.length);
                    changed = true;
                }
            ImGui::EndCombo();
        }
        if(!region.scale) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(64.0f * scale);
            const std::string bassLabel = region.bass < 0 ? std::string("/ root") : "/ " + harmonybox::pcName(harmonybox::pc(region.bass), flats);
            if(ImGui::BeginCombo("##pickBass", bassLabel.c_str())) {
                if(ImGui::Selectable("its root", region.bass < 0)) { region.bass = -1; changed = true; }
                for(int r = 0; r < 12; ++r) {
                    const int pitch = harmonybox::pc(k.tonic + r);
                    if(pitch == harmonybox::pc(region.root)) continue;
                    if(ImGui::Selectable(("/ " + harmonybox::pcName(pitch, flats)).c_str(), region.bass == pitch)) {
                        region.bass = pitch;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its bass (a slash chord)");
        }
        // Its notes on an octave of keys: click one to add or take it away,
        // right-click one to make it the root. Heard as it changes.
        {
            std::set<int> pcs;
            pcs.insert(harmonybox::pc(region.root));
            for(int v : region.intervals) pcs.insert(harmonybox::pc(region.root + v));
            const float keyW = 15.0f * scale, keyH = 44.0f * scale, blackW = keyW * 0.62f, blackH = keyH * 0.6f;
            static const int whitePcs[7] = {0, 2, 4, 5, 7, 9, 11};
            static const int blackPcs[5] = {1, 3, 6, 8, 10};
            static const int blackAfter[5] = {0, 1, 3, 4, 5};   // the white key each black one sits after
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##pickKeys", ImVec2(keyW * 7.0f, keyH), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            const bool leftClick = ImGui::IsItemClicked(ImGuiMouseButton_Left), rightClick = ImGui::IsItemClicked(ImGuiMouseButton_Right);
            const bool keysHovered = ImGui::IsItemHovered();
            auto blackRect = [&](int i) {
                const float x = origin.x + keyW * static_cast<float>(blackAfter[i] + 1) - blackW * 0.5f;
                return std::make_pair(ImVec2(x, origin.y), ImVec2(x + blackW, origin.y + blackH));
            };
            // The key under the mouse (black ones over white), -1 none.
            int under = -1;
            if(keysHovered) {
                const ImVec2 m = ImGui::GetIO().MousePos;
                for(int i = 0; i < 5 && under < 0; ++i) {
                    const auto r = blackRect(i);
                    if(m.x >= r.first.x && m.x < r.second.x && m.y >= r.first.y && m.y < r.second.y) under = blackPcs[i];
                }
                if(under < 0) under = whitePcs[std::clamp(static_cast<int>((m.x - origin.x) / keyW), 0, 6)];
            }
            ImDrawList* kdl = ImGui::GetWindowDrawList();
            const int rootPc = harmonybox::pc(region.root), bassPc = region.scale || region.bass < 0 ? -1 : harmonybox::pc(region.bass);
            auto keyColor = [&](int p, bool black) {
                if(p == rootPc) return IM_COL32(255, 180, 70, 255);
                if(pcs.count(p)) return black ? IM_COL32(190, 120, 40, 255) : IM_COL32(240, 200, 130, 255);
                return black ? IM_COL32(30, 30, 34, 255) : IM_COL32(215, 215, 220, 255);
            };
            for(int i = 0; i < 7; ++i) {
                const ImVec2 a(origin.x + keyW * i, origin.y), b(origin.x + keyW * (i + 1) - 1.0f, origin.y + keyH);
                kdl->AddRectFilled(a, b, keyColor(whitePcs[i], false), 2.0f);
                if(under == whitePcs[i]) kdl->AddRect(a, b, IM_COL32(120, 170, 255, 255), 2.0f, 0, 1.5f);
            }
            for(int i = 0; i < 5; ++i) {
                const auto r = blackRect(i);
                kdl->AddRectFilled(r.first, r.second, keyColor(blackPcs[i], true), 2.0f);
                if(under == blackPcs[i]) kdl->AddRect(r.first, r.second, IM_COL32(120, 170, 255, 255), 2.0f, 0, 1.5f);
            }
            // The bass of a slash chord: a dot at the foot of its key.
            if(bassPc >= 0) {
                float cx = 0.0f, cy = origin.y + keyH - 6.0f * scale;
                for(int i = 0; i < 7; ++i) if(whitePcs[i] == bassPc) cx = origin.x + keyW * (i + 0.5f);
                for(int i = 0; i < 5; ++i) if(blackPcs[i] == bassPc) { const auto r = blackRect(i); cx = (r.first.x + r.second.x) * 0.5f; cy = r.second.y - 5.0f * scale; }
                kdl->AddCircleFilled(ImVec2(cx, cy), 2.5f * scale, IM_COL32(60, 110, 220, 255));
            }
            if(keysHovered)
                ImGui::SetTooltip("Click a key: add it or take it away. Right-click: make it the root.\n"
                                  "(The root, in orange, stays; a blue dot marks a slash bass.)");
            if(under >= 0 && (leftClick || rightClick)) {
                int root = rootPc;
                if(rightClick) { root = under; pcs.insert(under); }
                else if(under != rootPc) { if(!pcs.erase(under)) pcs.insert(under); }
                std::vector<int> steps;
                for(int p : pcs) steps.push_back(harmonybox::pc(p - root));
                std::sort(steps.begin(), steps.end());
                if(region.scale) region = theory::fromScale(root, steps, region.beat, region.length);
                else {
                    const int bass = region.bass < 0 || harmonybox::pc(region.bass) == root ? -1 : region.bass;
                    region = theory::fromChord(harmonybox::fromIntervals(root, steps, bass), region.beat, region.length);
                }
                changed = true;
                hear(region);
            }
        }
        return changed;
    };
    // A Markov region from chords (their span): its states those chords (as
    // numerals where they read back the same), any to any other; from one
    // chord, the key's chords on its seven degrees, a step each.
    auto makeMarkov = [&](std::vector<int> members) {
        members.erase(std::remove_if(members.begin(), members.end(), [&](int m) {
            return m < 0 || m >= static_cast<int>(harmony.chords.size()) || harmony.chords[m].isMarkov(); }), members.end());
        if(members.empty()) return;
        std::sort(members.begin(), members.end());
        double from = harmony.chords[members.front()].beat, to = from;
        for(int m : members) { from = std::min(from, harmony.chords[m].beat); to = std::max(to, harmony.chords[m].beat + harmony.chords[m].length); }
        const auto k = theory::keyAt(harmony, from);
        auto textOf = [&](const theory::ChordData& c) {
            if(c.scale) return theory::symbol(c, k);
            const std::string numeral = theory::roman(c, k);
            theory::ChordData back;
            if(theory::parseRegion(numeral, k, 0.0, 1.0, back) && !back.scale && back.root == c.root && back.intervals == c.intervals &&
               back.bass == c.bass) return numeral;
            return theory::symbol(c, k);
        };
        ofxOceanodeTimelineHarmonyMarkov m;
        if(members.size() == 1) {
            m.step = std::min(bar, to - from);
            for(const auto& c : theory::diatonicChords(k, harmonySevenths)) {
                ofxOceanodeTimelineHarmonyMarkovState st;
                st.text = harmonybox::roman(c, k);
                m.states.push_back(st);
            }
        } else {
            m.step = harmony.chords[members.front()].length;
            for(int i : members) {
                ofxOceanodeTimelineHarmonyMarkovState st;
                st.text = textOf(harmony.chords[i]);
                // (A numeral the key's choices list is picked; anything else is typed.)
                bool listed = false;
                for(const auto& group : theory::stepChoices(k)) listed |= std::find(group.second.begin(), group.second.end(), st.text) != group.second.end();
                st.typed = !listed;
                if(std::any_of(m.states.begin(), m.states.end(), [&](const auto& x) { return x.text == st.text; })) continue;
                m.states.push_back(st);
            }
        }
        const size_t n = m.states.size();
        for(size_t a = 0; a < n; ++a) {
            m.states[a].weights.assign(n, 1.0f);
            if(n > 1) m.states[a].weights[a] = 0.0f;
        }
        edit();
        theory::ChordData region;
        region.beat = from;
        region.length = to - from;
        region.root = k.tonic;
        region.markov = {m};
        for(auto it = members.rbegin(); it != members.rend(); ++it) harmony.chords.erase(harmony.chords.begin() + *it);
        theory::putChord(harmony, region);
        harmonySelection = {from};
    };
    // A Markov region's chords as this pass draws them, written in its place.
    auto writeOut = [&](int index) {
        if(index < 0 || index >= static_cast<int>(harmony.chords.size()) || !harmony.chords[index].isMarkov()) return;
        auto drawn = theory::drawRegion(harmony, static_cast<size_t>(index), heardRoll);
        edit();
        harmony.chords.erase(harmony.chords.begin() + index);
        for(auto c : drawn) { c.drawnFrom = -1; theory::putChord(harmony, c); }
    };
    // Double-click a Markov region: its editor.
    if(hovered >= 0 && harmony.chords[hovered].isMarkov() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        harmonyMarkovBeat = harmony.chords[hovered].beat;
        openHarmonyMarkov = true;
    }
    // Right-click a chord: change it, delete it.
    if(hovered >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        harmonyMenuIndex = hovered;
        std::snprintf(harmonyText, sizeof(harmonyText), "%s", theory::symbol(harmony.chords[hovered], theory::keyAt(harmony, harmony.chords[hovered].beat)).c_str());
        ImGui::OpenPopup("##harmonyChordMenu");
    }
    if(ImGui::BeginPopup("##harmonyChordMenu")) {
        if(harmonyMenuIndex >= 0 && harmonyMenuIndex < static_cast<int>(harmony.chords.size()) && harmony.chords[harmonyMenuIndex].isMarkov()) {
            const auto& region = harmony.chords[harmonyMenuIndex];
            ImGui::TextDisabled("Markov region (%d steps)", static_cast<int>(region.markov.front().states.size()));
            if(ImGui::MenuItem("Edit its steps...")) {
                harmonyMarkovBeat = region.beat;
                openHarmonyMarkov = true;
            }
            if(ImGui::MenuItem("Write it out")) { writeOut(harmonyMenuIndex); harmonyMenuIndex = -1; }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its chords as this pass draws them (shown in it), as written chords in its place");
            if(harmonyMenuIndex >= 0 && ImGui::MenuItem("Delete")) {
                edit();
                harmony.chords.erase(harmony.chords.begin() + harmonyMenuIndex);
                harmonyMenuIndex = -1;
            }
        } else if(harmonyMenuIndex >= 0 && harmonyMenuIndex < static_cast<int>(harmony.chords.size())) {
            auto& chord = harmony.chords[harmonyMenuIndex];
            {
                const auto k = theory::keyAt(harmony, chord.beat);
                auto picked = chord;
                ImGui::TextDisabled("Root, chord or scale, bass:");
                if(pickRegion(picked, k)) {
                    edit();
                    harmony.chords[harmonyMenuIndex] = picked;
                    std::snprintf(harmonyText, sizeof(harmonyText), "%s", theory::symbol(picked, k).c_str());
                }
            }
            ImGui::TextDisabled("Or type it (Dm7, ii7, C dorian, D [0 2 4 7 9]; Enter):");
            if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(200.0f * scale);
            if(ImGui::InputText("##harmonyChordText", harmonyText, sizeof(harmonyText), ImGuiInputTextFlags_EnterReturnsTrue)) {
                theory::ChordData region;
                if(theory::parseRegion(harmonyText, theory::keyAt(harmony, chord.beat), chord.beat, chord.length, region)) {
                    edit();
                    chord = region;
                    harmonyTypeError.clear();
                    ImGui::CloseCurrentPopup();
                } else harmonyTypeError = harmonyText;
            }
            if(ImGui::IsWindowAppearing()) harmonyTypeError.clear();
            if(!harmonyTypeError.empty())
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "\"%s\" is not a chord or a scale", harmonyTypeError.c_str());
            // A scale stack on its root: notes a number of the key's scale steps apart.
            if(!chord.scale && ImGui::BeginMenu(chord.isStack() ? "Scale stack (on)" : "Make it a scale stack")) {
                const auto k = theory::keyAt(harmony, chord.beat);
                int size = chord.isStack() ? chord.stackSize : 4, step = chord.isStack() ? chord.stackStep : 3;
                bool changed = false;
                ImGui::SetNextItemWidth(90.0f * scale);
                changed |= ImGui::SliderInt("notes##harmonyStackSize", &size, 2, 7);
                ImGui::SetNextItemWidth(90.0f * scale);
                changed |= ImGui::SliderInt("scale steps apart##harmonyStackStep", &step, 1, 6);
                if(!chord.isStack()) changed |= ImGui::MenuItem("Make it");
                if(changed) {
                    edit();
                    chord = theory::fromStack(k, chord.root, size, step, chord.beat, chord.length, chord.bass);
                }
                ImGui::TextDisabled("4 notes 3 steps apart: fourths. 5 notes 2 apart: a ninth chord.\nTyped: C:stack4x3, ii:stack5x2, iii:stack4x3/I");
                if(chord.isStack() && ImGui::MenuItem("Back to a plain chord")) { edit(); chord.stackSize = chord.stackStep = 0; }
                ImGui::EndMenu();
            }
            // A scale on its root instead (or back to a chord).
            if(ImGui::BeginMenu(chord.scale ? "Another scale" : "Make it a scale")) {
                const auto k = theory::keyAt(harmony, chord.beat);
                const auto steps = chord.scale ? theory::scaleSteps(chord) : std::vector<int>();
                if(!chord.scale) {
                    const auto c = theory::toChord(chord);
                    std::vector<int> own;
                    for(float d : harmonybox::chordScale(c, k)) own.push_back(static_cast<int>(d));
                    if(ImGui::MenuItem(("Its own scale (" + theory::scaleName(theory::scaleSteps(theory::fromScale(c.root, own, 0, 1))) + ")").c_str())) {
                        edit();
                        chord = theory::fromScale(c.root, own, chord.beat, chord.length);
                    }
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("The key's scale bent to the chord, as Snap and Follow as Scale take it now");
                    ImGui::Separator();
                }
                const std::string rootName = harmonybox::pcName(harmonybox::pc(chord.root), k.flats());
                for(const auto& type : theory::scaleTypes())
                    if(ImGui::MenuItem((rootName + " " + type.name).c_str(), nullptr, chord.scale && steps == type.steps)) {
                        edit();
                        chord = theory::fromScale(chord.root, type.steps, chord.beat, chord.length);
                    }
                ImGui::EndMenu();
            }
            if(chord.scale) {
                const auto c = theory::toChord(chord);
                const auto k = theory::keyAt(harmony, chord.beat);
                if(ImGui::MenuItem(("Back to a chord: " + c.name(k.flats())).c_str())) {
                    edit();
                    chord = theory::fromChord(c, chord.beat, chord.length);
                }
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its 1-3-5(-7), what a pad, the brush, the arp and Follow as Chord play of it");
            }
            if(ImGui::BeginMenu("Substitute", !chord.scale)) {
                const auto k = theory::keyAt(harmony, chord.beat);
                for(const auto& sub : theory::substitutes(chord)) {
                    // (Before it: in the first half of its time, so it must be two grid steps long.)
                    const bool fits = !sub.before || chord.length > 2.0 * view.editIncrement();
                    const bool picked = ImGui::MenuItem((sub.label + ": " + sub.chord.name(k.flats())).c_str(), nullptr, false, fits);
                    if(!fits && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("Too short to share with another chord: make it longer, or a finer grid");
                    if(!picked) continue;
                    edit();
                    if(sub.before && chord.length > 2.0 * view.editIncrement()) {
                        // The first half of its time to its secondary dominant.
                        const double half = view.snapBeat(chord.length * 0.5);
                        theory::putChord(harmony, theory::fromChord(sub.chord, chord.beat, std::max(view.editIncrement(), half)));
                    } else if(!sub.before) {
                        chord = theory::fromChord(sub.chord, chord.beat, chord.length);
                    }
                    harmonyMenuIndex = -1;
                    break;
                }
                ImGui::EndMenu();
            }
            if(harmonyMenuIndex >= 0) {
                std::vector<int> members = isSelected(harmonyMenuIndex) && selected.size() > 1 ? selected : std::vector<int>{harmonyMenuIndex};
                const std::string label = members.size() > 1 ? "Make a Markov region of the " + std::to_string(members.size()) + " selected"
                                                             : std::string("Make a Markov region here");
                if(ImGui::MenuItem(label.c_str())) {
                    makeMarkov(members);
                    harmonyMarkovBeat = harmony.chords.empty() ? -1.0 : harmonySelection.empty() ? -1.0 : harmonySelection.front();
                    openHarmonyMarkov = harmonyMarkovBeat >= 0.0;
                    harmonyMenuIndex = -1;
                }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip(members.size() > 1 ? "Their span, drawn as it plays: these chords as its steps, any to any other (edit the jumps)"
                                                         : "Its span, drawn as it plays: the key's seven chords as its steps, a bar each (edit them)");
            }
            if(harmonyMenuIndex >= 0 && ImGui::MenuItem("Delete")) {
                edit();
                harmony.chords.erase(harmony.chords.begin() + harmonyMenuIndex);
                harmonyMenuIndex = -1;
            }
        } else ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    // Double-click empty space: type chords from there.
    if(overChords && hovered < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        harmonyTypeBeat = view.snapBeat(beatOf(mouse.x));
        openHarmonyType = true;
    }
    if(std::exchange(openHarmonyType, false)) {
        harmonyText[0] = '\0';
        ImGui::OpenPopup("##harmonyTypeMenu");
    }
    if(ImGui::BeginPopup("##harmonyTypeMenu")) {
        ImGui::TextDisabled("Chords or scales from %s (Enter):", barLabel(harmonyTypeBeat).c_str());
        if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(320.0f * scale);
        if(ImGui::InputTextWithHint("##harmonyTyped", "Dm7 G7 | Cmaj7 Am7 |  or  ii7 V7 | I vi  or  C dorian | F lydian", harmonyText, sizeof(harmonyText),
                                    ImGuiInputTextFlags_EnterReturnsTrue)) {
            int unread = 0;
            std::vector<std::string> words;
            const auto typed = theory::typeChords(harmony, harmonyText, harmonyTypeBeat, bar, &unread, &words);
            if(!typed.empty()) {
                edit();
                for(const auto& chord : typed) theory::putChord(harmony, chord);
            }
            harmonyTypeError.clear();
            for(const auto& word : words) harmonyTypeError += (harmonyTypeError.empty() ? "" : ", ") + word;
            if(unread == 0) ImGui::CloseCurrentPopup();
        }
        if(ImGui::IsWindowAppearing()) harmonyTypeError.clear();
        if(!harmonyTypeError.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "Not read (the rest was written): %s", harmonyTypeError.c_str());
        ImGui::TextDisabled("Bars split by |; without, one chord a bar. A scale: a root and its name\n"
                            "(C dorian, ii:phrygian, D whole tone) or its steps (Eb [0 2 4 7 9]).");
        ImGui::Separator();
        // Or picked from lists, a bar at a time.
        {
            const auto k = theory::keyAt(harmony, harmonyTypeBeat);
            if(ImGui::IsWindowAppearing()) harmonyPick = theory::fromChord(harmonybox::makeChord(k.tonic, ""), 0.0, bar);
            ImGui::TextDisabled("Or pick one (a bar at %s):", barLabel(harmonyTypeBeat).c_str());
            pickRegion(harmonyPick, k);
            ImGui::SameLine();
            if(ImGui::Button("Insert")) {
                edit();
                auto region = harmonyPick;
                region.beat = harmonyTypeBeat;
                region.length = bar;
                theory::putChord(harmony, region);
                harmonyTypeBeat += bar;   // (the next one after it)
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Writes it for a bar, then moves on a bar: pick and Insert again for the next");
        }
        if(ImGui::BeginMenu("Progressions")) {
            for(const auto& [name, numerals] : theory::progressions())
                if(ImGui::MenuItem(name.c_str())) {
                    const auto typed = theory::typeChords(harmony, numerals, harmonyTypeBeat, bar);
                    edit();
                    for(const auto& chord : typed) theory::putChord(harmony, chord);
                    ImGui::CloseCurrentPopup();
                }
            ImGui::EndMenu();
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("A common progression in the key there, one chord a bar, from beat %.2f", harmonyTypeBeat);
        ImGui::EndPopup();
    }
    // ---- The Markov region editor: a card per step, each its chord or
    // scale and a multislider of how likely each step comes after it.
    if(std::exchange(openHarmonyMarkov, false)) ImGui::OpenPopup("##harmonyMarkovEditor");
    if(ImGui::BeginPopup("##harmonyMarkovEditor")) {
        int index = -1;
        for(size_t i = 0; i < harmony.chords.size(); ++i)
            if(harmony.chords[i].isMarkov() && std::abs(harmony.chords[i].beat - harmonyMarkovBeat) < 1e-6) index = static_cast<int>(i);
        if(index < 0) {
            ImGui::TextDisabled("That Markov region is gone.");
            if(ImGui::Button("Close")) ImGui::CloseCurrentPopup();
        } else {
            auto& region = harmony.chords[index];
            auto& m = region.markov.front();
            const auto k = theory::keyAt(harmony, region.beat);
            const int n = static_cast<int>(m.states.size());
            ImGui::Text("Markov region from %s, %g bars, in %s", barLabel(region.beat).c_str(),
                        std::round(region.length / bar * 100.0) / 100.0, theory::keyName(k).c_str());
            static const char* stepNames[] = {"1 beat", "1/2 bar", "1 bar", "2 bars", "4 bars"};
            auto stepBeats = [&](int i) { return i == 0 ? 1.0 : i == 1 ? bar * 0.5 : bar * std::pow(2.0, i - 2); };
            int current = -1;
            for(int i = 0; i < 5; ++i) if(std::abs(stepBeats(i) - m.step) < 1e-6) current = i;
            char custom[32];
            std::snprintf(custom, sizeof(custom), "%g beats", m.step);
            ImGui::SetNextItemWidth(90.0f * scale);
            if(ImGui::BeginCombo("Step##markov", current >= 0 ? stepNames[current] : custom)) {
                for(int i = 0; i < 5; ++i)
                    if(ImGui::Selectable(stepNames[i], i == current)) { edit(); m.step = stepBeats(i); }
                ImGui::EndCombo();
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("How long each step lasts (the region starts on step 1)");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(150.0f * scale);
            if(ImGui::BeginCombo("##markovPreset", "Set the jumps...")) {
                auto fill = [&](const std::function<float(int, int)>& weight) {
                    edit();
                    for(int a = 0; a < n; ++a) {
                        m.states[a].weights.assign(n, 0.0f);
                        for(int b = 0; b < n; ++b) m.states[a].weights[b] = std::clamp(weight(a, b), 0.0f, 1.0f);
                    }
                };
                if(ImGui::Selectable("Even: any to any other")) fill([&](int a, int b) { return n == 1 || a != b ? 1.0f : 0.0f; });
                if(ImGui::Selectable("In order: each to the next")) fill([&](int a, int b) { return b == (a + 1) % std::max(1, n) ? 1.0f : 0.0f; });
                if(ImGui::Selectable("Stay or go on")) fill([&](int a, int b) { return a == b || b == (a + 1) % std::max(1, n) ? 1.0f : 0.0f; });
                if(ImGui::Selectable("Functional: tonic, subdominant, dominant")) {
                    // Each step's function in the key (-1: none: even to all).
                    std::vector<int> function(n, -1);
                    for(int a = 0; a < n; ++a) {
                        theory::ChordData c;
                        if(!theory::stateChord(m.states[a].text, k, region.beat, 1.0, c)) continue;
                        const auto& steps = harmonybox::modeScale(k.mode);
                        for(int d = 0; d < 7; ++d)
                            if(harmonybox::pc(k.tonic + steps[d]) == harmonybox::pc(c.root))
                                function[a] = (d == 0 || d == 2 || d == 5) ? 0 : (d == 1 || d == 3) ? 1 : 2;
                    }
                    static const float pull[3][3] = {{0.15f, 0.7f, 0.35f}, {0.15f, 0.15f, 0.7f}, {1.0f, 0.1f, 0.1f}};
                    fill([&](int a, int b) {
                        if(function[a] < 0 || function[b] < 0) return 0.5f;
                        return pull[function[a]][function[b]];
                    });
                }
                ImGui::EndCombo();
            }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Every card's jumps at once");
            ImGui::SameLine();
            if(ImGui::SmallButton("+ Step")) {
                edit();
                for(auto& st : m.states) { st.weights.resize(n, 0.0f); st.weights.push_back(0.5f); }
                ofxOceanodeTimelineHarmonyMarkovState added;
                added.text = "I";
                added.weights.assign(n + 1, 0.5f);
                added.weights[n] = 0.0f;
                m.states.push_back(added);
            }
            ImGui::SameLine();
            if(ImGui::SmallButton("Write it out")) { writeOut(index); ImGui::CloseCurrentPopup(); }
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its chords as this pass draws them, as written chords in its place");
            // Drift and Smooth / Bold: how it changes from pass to pass, and how far it moves.
            {
                ImGui::SetNextItemWidth(150.0f * scale);
                float drift = m.drift * 100.0f;
                if(ImGui::SliderFloat("Drift##markov", &drift, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp) &&
                   std::abs(drift / 100.0f - m.drift) > 1e-6f) { edit(); m.drift = drift / 100.0f; }
                if(ImGui::IsItemClicked(ImGuiMouseButton_Right) && m.drift != 1.0f) { edit(); m.drift = 1.0f; }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Each loop pass, the chance a chord is drawn again; otherwise it plays what it played last pass.\n"
                                      "0%%: a loop of what it first drew; about 20%%: it changes slowly; 100%% (right-click): a new walk each pass.");
                ImGui::SameLine(0.0f, 24.0f * scale);
                ImGui::TextUnformatted("Smooth");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(130.0f * scale);
                float bold = m.boldness;
                if(ImGui::SliderFloat("##markovBold", &bold, -1.0f, 1.0f, std::abs(bold) < 0.005f ? "as weighted" : "%+.2f", ImGuiSliderFlags_AlwaysClamp) &&
                   std::abs(bold - m.boldness) > 1e-6f) { edit(); m.boldness = std::abs(bold) < 0.02f ? 0.0f : bold; }
                if(ImGui::IsItemClicked(ImGuiMouseButton_Right) && m.boldness != 0.0f) { edit(); m.boldness = 0.0f; }
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("Tilts the jumps: left, toward chords sharing notes with the one playing (C to Am, F to Dm);\n"
                                      "right, toward distant ones (C to Ab, C to F#m). Centre (right-click): the weights as set.");
                ImGui::SameLine();
                ImGui::TextUnformatted("Bold");
            }
            // The step playing now (its card lit), as this pass draws them.
            int playingStep = -1;
            {
                std::vector<int> steps;
                const auto drawnNow = theory::drawRegion(harmony, static_cast<size_t>(index), heardRoll, &steps);
                for(size_t d = 0; d < drawnNow.size(); ++d)
                    if(playheadBeat >= drawnNow[d].beat - 1e-9 && playheadBeat < drawnNow[d].beat + drawnNow[d].length - 1e-9) playingStep = steps[d];
            }
            // The cards, a few to a row.
            int removeAt = -1;
            const float sliderH = 64.0f * scale;
            const float barW = std::clamp(150.0f * scale / std::max(1, n), 9.0f * scale, 22.0f * scale);
            const float cardW = std::max(200.0f * scale, barW * n + 16.0f * scale);
            // As tall as the card with the most lines: its title, a row per chord in its
            // pool (and a field under each typed one), + alternative, the jumps.
            int lines = 0;
            for(const auto& st : m.states) {
                int own = 1 + (st.typed ? 1 : 0);
                for(const auto& alt : st.alternatives) own += 1 + (alt.typed ? 1 : 0);
                lines = std::max(lines, own);
            }
            const float rowH = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
            const float cardH = sliderH + rowH * static_cast<float>(lines + 2) + ImGui::GetTextLineHeight() + 30.0f * scale;
            const int perRow = std::max(1, std::min(n, static_cast<int>(std::floor(760.0f * scale / (cardW + 8.0f * scale)))));
            for(int r = 0; r < n; ++r) {
                auto& st = m.states[r];
                if(r % perRow != 0) ImGui::SameLine(0.0f, 8.0f * scale);
                ImGui::PushID(r);
                if(r == playingStep) ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(190, 140, 255, 255));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(44, 36, 60, 255));
                ImGui::BeginChild("##card", ImVec2(cardW, cardH), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
                ImGui::PopStyleColor();
                ImGui::Text("Step %d", r + 1);
                // The landing flag: the region's last chord is this step.
                ImGui::SameLine(cardW - (n > 1 ? 78.0f : 54.0f) * scale);
                const bool lands = m.landing == r;
                if(lands) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(47, 110, 82, 255));
                if(ImGui::SmallButton("Land##land")) { edit(); m.landing = lands ? -1 : r; }
                if(lands) ImGui::PopStyleColor();
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip(lands ? "The region ends on this step (click: off)" : "Land here: the region's last chord is always this step");
                if(n > 1) {
                    ImGui::SameLine();
                    if(ImGui::SmallButton("x")) removeAt = r;
                    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this step");
                }
                // What it plays: a pool of chords or scales, each one of the
                // key's choices or "User" (typed), each with its weight.
                const auto choices = theory::stepChoices(k);
                const int poolSize = 1 + static_cast<int>(st.alternatives.size());
                int removeChoice = -1;
                float poolSum = st.weight;
                for(const auto& alt : st.alternatives) poolSum += alt.weight;
                for(int c = 0; c < poolSize; ++c) {
                    std::string& text = c == 0 ? st.text : st.alternatives[c - 1].text;
                    bool& typed = c == 0 ? st.typed : st.alternatives[c - 1].typed;
                    float& weight = c == 0 ? st.weight : st.alternatives[c - 1].weight;
                    ImGui::PushID(2000 + c);
                    theory::ChordData probe;
                    const bool reads = theory::stateChord(text, k, region.beat, 1.0, probe);
                    const float weightW = 46.0f * scale, removeW = poolSize > 1 ? 20.0f * scale : 0.0f;
                    const float spacing = ImGui::GetStyle().ItemSpacing.x;
                    ImGui::SetNextItemWidth(std::max(40.0f * scale, cardW - 16.0f * scale - weightW - removeW - spacing * (poolSize > 1 ? 2.0f : 1.0f)));
                    const std::string shown = typed ? "User" : text;
                    if(!reads) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 120, 110, 255));
                    const bool open = ImGui::BeginCombo("##choice", shown.c_str(), ImGuiComboFlags_HeightLarge);
                    if(!reads) ImGui::PopStyleColor();
                    if(open) {
                        for(const auto& [group, texts] : choices) {
                            ImGui::TextDisabled("%s", group.c_str());
                            for(const auto& option : texts) {
                                theory::ChordData o;
                                const std::string label = option + "  " + (theory::stateChord(option, k, region.beat, 1.0, o) ? theory::symbol(o, k) : std::string());
                                if(ImGui::Selectable((label + "##" + option).c_str(), !typed && text == option)) { edit(); text = option; typed = false; }
                            }
                            ImGui::Separator();
                        }
                        if(ImGui::Selectable("User (type a chord, numeral or scale)", typed)) { edit(); typed = true; }
                        ImGui::EndCombo();
                    }
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s\nPick one of the key's chords or scales (numerals: they follow the key), or User to type one.",
                                          reads ? ("Plays " + theory::symbol(probe, k)).c_str() : "Not a chord or a scale");
                    // Its weight: a little bar, dragged sideways; its share of the pool written on it.
                    ImGui::SameLine();
                    const ImVec2 wOrigin = ImGui::GetCursorScreenPos();
                    const float wH = ImGui::GetFrameHeight();
                    ImGui::InvisibleButton("##weight", ImVec2(weightW, wH), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
                    if(ImGui::IsItemActivated()) edit();
                    if(ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
                        weight = std::clamp((ImGui::GetIO().MousePos.x - wOrigin.x) / weightW, 0.0f, 1.0f);
                    if(ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { edit(); weight = 0.0f; }
                    {
                        ImDrawList* wdl = ImGui::GetWindowDrawList();
                        wdl->AddRectFilled(wOrigin, ImVec2(wOrigin.x + weightW, wOrigin.y + wH), IM_COL32(26, 22, 34, 255), 2.0f);
                        if(weight > 0.0f) wdl->AddRectFilled(wOrigin, ImVec2(wOrigin.x + weightW * weight, wOrigin.y + wH), IM_COL32(200, 150, 80, 255), 2.0f);
                        const std::string share = poolSize == 1 ? std::string("100%")
                            : poolSum > 0.0f ? std::to_string(static_cast<int>(std::lround(100.0f * weight / poolSum))) + "%" : (c == 0 ? "100%" : "0%");
                        const ImVec2 ts = ImGui::CalcTextSize(share.c_str());
                        wdl->AddText(ImVec2(wOrigin.x + (weightW - ts.x) * 0.5f, wOrigin.y + (wH - ts.y) * 0.5f), IM_COL32(245, 240, 255, 255), share.c_str());
                    }
                    if(ImGui::IsItemHovered())
                        ImGui::SetTooltip(poolSize == 1 ? "Its weight among the chords this step may play: add an alternative to share it.\nDrag sideways; right-click: never."
                                                        : "How often this one plays when the step is drawn (its share of the pool).\nDrag sideways; right-click: never.");
                    if(poolSize > 1) {
                        ImGui::SameLine();
                        if(ImGui::SmallButton("x")) removeChoice = c;
                        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Take this one out of the step");
                    }
                    if(typed) {
                        char buffer[64];
                        std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
                        ImGui::SetNextItemWidth(cardW - 16.0f * scale);
                        if(!reads) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 120, 110, 255));
                        if(ImGui::InputTextWithHint("##text", "Cmaj7#11, bVII, D dorian", buffer, sizeof(buffer)) && text != buffer) { edit(); text = buffer; }
                        if(!reads) ImGui::PopStyleColor();
                        if(ImGui::IsItemHovered())
                            ImGui::SetTooltip("%s\nA chord, read as ChordBox reads it (Dm7, Cmaj7#11, Ebm(maj7), C/E: stays as written),\n"
                                              "a numeral in the key (ii7, bVII: follows the key), or a scale (C dorian, D hirajoshi, ii:phrygian).",
                                              reads ? ("Plays " + theory::symbol(probe, k)).c_str() : "Not a chord or a scale");
                    }
                    ImGui::PopID();
                }
                if(removeChoice >= 0) {
                    edit();
                    if(removeChoice == 0) {
                        // (Its first goes: the next one takes its place.)
                        const auto next = st.alternatives.front();
                        st.text = next.text; st.typed = next.typed; st.weight = next.weight;
                        st.alternatives.erase(st.alternatives.begin());
                    } else st.alternatives.erase(st.alternatives.begin() + (removeChoice - 1));
                }
                if(ImGui::SmallButton("+ alternative")) {
                    edit();
                    ofxOceanodeTimelineHarmonyMarkovChoice added;
                    // (The first of the key's chords not in the pool yet.)
                    added.text = choices.empty() || choices[0].second.empty() ? std::string("I") : choices[0].second[0];
                    if(!choices.empty())
                        for(const auto& option : choices[0].second) {
                            bool used = option == st.text;
                            for(const auto& alt : st.alternatives) used |= alt.text == option;
                            if(!used) { added.text = option; break; }
                        }
                    added.weight = 0.5f;
                    st.alternatives.push_back(added);
                }
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Another chord or scale this step may play instead: the jumps choose the step, its pool the colour");
                // Suggest: what could join the pool, from the first chord (picked one at a time).
                ImGui::SameLine();
                if(ImGui::SmallButton("Suggest")) ImGui::OpenPopup("##suggest");
                if(ImGui::IsItemHovered()) ImGui::SetTooltip("Chords that could stand in for %s: the same function in the key, or its substitutes", st.text.c_str());
                if(ImGui::BeginPopup("##suggest")) {
                    const auto suggestions = theory::suggestAlternatives(st, k);
                    if(suggestions.empty()) ImGui::TextDisabled("Nothing to suggest for %s.", st.text.c_str());
                    std::string lastGroup;
                    for(size_t g = 0; g < suggestions.size(); ++g) {
                        const auto& sug = suggestions[g];
                        if(sug.group != lastGroup) {
                            if(!lastGroup.empty()) ImGui::Separator();
                            ImGui::TextDisabled("%s", sug.group.c_str());
                            lastGroup = sug.group;
                        }
                        theory::ChordData c;
                        const std::string label = sug.text + "  " + (theory::stateChord(sug.text, k, region.beat, 1.0, c) ? theory::symbol(c, k) : std::string());
                        if(ImGui::Selectable((label + "##sug" + std::to_string(g)).c_str())) {
                            edit();
                            ofxOceanodeTimelineHarmonyMarkovChoice added;
                            added.text = sug.text;
                            added.typed = sug.typed;
                            added.weight = 0.5f;
                            st.alternatives.push_back(added);
                        }
                    }
                    ImGui::EndPopup();
                }
                // The jumps: a bar per step, its height how likely that step comes next.
                const ImVec2 origin = ImGui::GetCursorScreenPos();
                ImGui::InvisibleButton("##jumps", ImVec2(barW * n, sliderH), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
                const bool hoveredBars = ImGui::IsItemHovered();
                const ImVec2 mp = ImGui::GetIO().MousePos;
                const int under = std::clamp(static_cast<int>((mp.x - origin.x) / barW), 0, n - 1);
                if(ImGui::IsItemActivated()) edit();   // (the drag: one undo step)
                if(ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    if(static_cast<int>(st.weights.size()) < n) st.weights.resize(n, 0.0f);
                    st.weights[under] = std::clamp(1.0f - (mp.y - origin.y) / sliderH, 0.0f, 1.0f);
                }
                if(hoveredBars && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                    edit();
                    if(static_cast<int>(st.weights.size()) < n) st.weights.resize(n, 0.0f);
                    st.weights[under] = 0.0f;
                }
                float sum = 0.0f;
                for(int t = 0; t < n; ++t) sum += t < static_cast<int>(st.weights.size()) ? st.weights[t] : 0.0f;
                ImDrawList* cdl = ImGui::GetWindowDrawList();
                cdl->AddRectFilled(origin, ImVec2(origin.x + barW * n, origin.y + sliderH), IM_COL32(26, 22, 34, 255), 2.0f);
                for(int t = 0; t < n; ++t) {
                    const float w = t < static_cast<int>(st.weights.size()) ? st.weights[t] : 0.0f;
                    const float x0 = origin.x + barW * t + 1.0f, x1 = origin.x + barW * (t + 1) - 1.0f;
                    const ImU32 color = t == r ? IM_COL32(150, 150, 170, 255) : IM_COL32(190, 140, 255, 255);
                    if(w > 0.0f) cdl->AddRectFilled(ImVec2(x0, origin.y + sliderH * (1.0f - w)), ImVec2(x1, origin.y + sliderH), color, 1.0f);
                    if(hoveredBars && t == under) cdl->AddRect(ImVec2(x0, origin.y), ImVec2(x1, origin.y + sliderH), IM_COL32(255, 255, 255, 120), 1.0f);
                }
                // Step numbers under the bars (where they fit).
                if(barW >= ImGui::CalcTextSize("88").x)
                    for(int t = 0; t < n; ++t) {
                        const std::string label = std::to_string(t + 1);
                        const float tw = ImGui::CalcTextSize(label.c_str()).x;
                        cdl->AddText(ImVec2(origin.x + barW * (t + 0.5f) - tw * 0.5f, origin.y + sliderH + 1.0f), IM_COL32(170, 160, 190, 255), label.c_str());
                    }
                ImGui::Dummy(ImVec2(barW * n, ImGui::GetTextLineHeight()));
                if(hoveredBars) {
                    const float w = under < static_cast<int>(st.weights.size()) ? st.weights[under] : 0.0f;
                    ImGui::SetTooltip("Then step %d (%s): %s\nDrag up and down across the bars; right-click: never.%s", under + 1, m.states[under].text.c_str(),
                                      sum > 0.0f ? (std::to_string(static_cast<int>(std::lround(100.0f * w / sum))) + "%").c_str() : "none set: the next step",
                                      under == r ? "\n(This bar: it plays again.)" : "");
                }
                ImGui::EndChild();
                if(r == playingStep) ImGui::PopStyleColor();
                ImGui::PopID();
            }
            if(removeAt >= 0) {
                edit();
                m.states.erase(m.states.begin() + removeAt);
                for(auto& st : m.states) if(static_cast<int>(st.weights.size()) > removeAt) st.weights.erase(st.weights.begin() + removeAt);
                if(m.landing == removeAt) m.landing = -1;
                else if(m.landing > removeAt) --m.landing;
            }
            ImGui::TextDisabled("Each step plays for the step's length, then its bars draw the next (taller: likelier; grey: itself again,\n"
                                "which joins into one longer chord). Land on a card: the region ends there.\n"
                                "Seed: %s (the Var button). Transpose and inversion: Var, over every chord.",
                                harmony.seed > 0 ? std::to_string(harmony.seed).c_str() : "live, anew each pass");
        }
        ImGui::EndPopup();
    }
    // The playhead.
    const float px = xOf(playheadBeat);
    if(px >= zoneLeft) dl->AddLine(ImVec2(px, min.y), ImVec2(px, max.y), IM_COL32(255, 255, 255, 150));
    ImGui::PopClipRect();
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    // (Before what follows: lanes that follow move with a chord it writes, in the same undo step.)
    if(chordMapOpen) drawChordMap(timeline, writeBeat, bar);
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    // Following lanes move with a chord changed here, in the same undo step.
    if(timeline.reharmonize(sequence, false) > 0) {
        edit();
        timeline.reharmonize(sequence);
    }
    // ...and so does an arp that takes its chords from here.
    if(timeline.refreshPianoTools(sequence) > 0) edit();
}
