#!/usr/bin/env python3
"""Verify the piano roll's note tools (ofxOceanodeTimelinePianoTools): drawn in their tab, what a tool is lent.

With ofxOceanodeSuperCollider beside this addon, its Arpeggiator (the tool
this hook was made for) runs here too: kept in the lane, the arpeggio of its
chords rewritten when a setting changes, saved and loaded with the lane.
Headless ImGui, as editor_regression.
"""
import editor_regression as editors
import timeline_regression as fixture
from of_environment import of_root

SC = fixture.ADDON.parent / "ofxOceanodeSuperCollider/src"
ARPEGGIATOR = SC / "ui/scPianoRollArpeggiator.h"

PREAMBLE = editors.CASES.split('int main()')[0]
if ARPEGGIATOR.is_file():
    # (before the preamble's last include: the fixture goes in after that one)
    at = PREAMBLE.index('#include "Nodes/ofxOceanodeNodeModel.h"')
    PREAMBLE = (PREAMBLE[:at] + '#define OFXOCEANODESC_HAS_TIMELINE 1\n#define HAS_ARPEGGIATOR 1\n'
                '#include "ui/scPianoRollArpeggiator.h"\n' + PREAMBLE[at:])

CASES = PREAMBLE + r'''
int main() {
    ofSeedRandom();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1200, 900);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels; int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    ofxOceanodeContainer owner;
    TestTimeline model(&owner);
    const auto trackId = model.createTrack("Tools");
    const auto clipId = model.createClip(trackId, "Chords", 0, 8);
    const auto laneId = model.createLane(trackId, clipId, "Roll", ofxOceanodeTimelineLaneType::PianoRoll);
    const auto otherId = model.createLane(trackId, clipId, "Other roll", ofxOceanodeTimelineLaneType::PianoRoll);
    ofxOceanodeTimelineLaneEditors editors;
    auto& piano = static_cast<ofxOceanodeTimelinePianoRollEditor&>(editors.forType(ofxOceanodeTimelineLaneType::PianoRoll));
    auto frame = [&](const std::string& lane, bool focused, ImVec2 mouse = ImVec2(1150, 880), bool down = false, bool tab = false) {
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(600, 400));
        ImGui::Begin("Editors", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBringToFrontOnFocus);
        const ofxOceanodeTimelineEditorView view(model, 120.0f, 8.0, true, 0.25);
        std::string focusedLane = focused ? lane : "another-lane";
        ofxOceanodeTimelineLaneEditorContext context{model, owner, model.editSequence(), *model.getTrack(trackId),
                                                    *model.getClip(trackId, clipId), *model.getLane(trackId, clipId, lane), view,
                                                    focusedLane, focused, {}};
        piano.drawToolWindows(context);   // (the shell: before anything of the lane, shown or not)
        if(tab && piano.extraTabLabel() != nullptr) piano.drawExtraTab(context);
        auto* dl = ImGui::GetWindowDrawList();
        dl->PushClipRect(ImVec2(170, 100), ImVec2(590, 370), true);
        piano.drawCanvas(context, {ImVec2(0, 100), ImVec2(590, 370), ImVec2(230, 100), 230, 230, 590, false, 1.5});
        dl->PopClipRect();
        ImGui::End();
        ImGui::Render();
    };
    auto* lane = model.getLane(trackId, clipId, laneId);
    lane->pianoNotes = {{0, 2, 60, 0.8f, 1}, {0, 2, 64, 0.8f, 1}, {0, 2, 67, 0.8f, 1}};

    // No tool, no tab.
    assert(ofxOceanodeTimelinePianoTools().empty() && piano.extraTabLabel() == nullptr);
    int draws = 0;
    bool write = false;
    ofxOceanodeTimelineLane* lent = nullptr;
    std::set<int> lentSelection;
    double lentBeats = 0;
    ofxOceanodeTimelineRegisterPianoTool({"Echo", "Ech", "Repeats the selection", [&](ofxOceanodeTimelinePianoToolContext& context) {
        ++draws;
        lent = &context.lane;
        lentSelection = context.selection;
        lentBeats = context.contentBeats;
        if(!write) return;
        context.lane.pianoNotes.push_back({4, 1, 72, 0.5f, 1});
        context.selection = {static_cast<int>(context.lane.pianoNotes.size()) - 1};
    }});
    // One tool: the tab takes its label, and draws it (nothing is drawn while the tab is not).
    assert(std::string(piano.extraTabLabel()) == "Ech");
    frame(laneId, true);
    assert(draws == 0);
    // In its tab, the tool is lent the lane, its selection (stale indices dropped) and the content's length.
    piano.pianoSelectionLaneId = laneId;
    piano.pianoSelectedNoteIndices = {0, 2, 99};
    frame(laneId, true, ImVec2(1150, 880), false, true);
    assert(draws == 1 && lent == lane && lentSelection == std::set<int>({0, 2}) && lentBeats == 8);
    // What it writes is in the roll; notes came, so no index from before is kept.
    write = true;
    frame(laneId, true, ImVec2(1150, 880), false, true);
    write = false;
    assert(lane->pianoNotes.size() == 4 && lane->pianoNotes.back().pitch == 72);
    // Another lane's tab: that lane, without this one's selection.
    frame(otherId, true, ImVec2(1150, 880), false, true);
    assert(draws == 3 && lent == model.getLane(trackId, clipId, otherId) && lentSelection.empty());
    // Registering a name again replaces the tool; a second tool makes the tab "Tools".
    ofxOceanodeTimelineRegisterPianoTool({"Echo", "E2", "", nullptr});
    assert(ofxOceanodeTimelinePianoTools().size() == 1 && std::string(piano.extraTabLabel()) == "E2");
    frame(otherId, true, ImVec2(1150, 880), false, true);   // (a tool without contents: nothing drawn)
    ofxOceanodeTimelineRegisterPianoTool({"Other", "Oth", "", nullptr});
    assert(std::string(piano.extraTabLabel()) == "Tools");
    frame(laneId, true, ImVec2(1150, 880), false, true);
    ofxOceanodeTimelinePianoTools().clear();

#ifdef HAS_ARPEGGIATOR
    // ofxOceanodeSuperCollider's Arpeggiator, kept in the lane: three notes
    // held 2 beats (and a bass note) become 16ths, up.
    namespace arp = scPianoRollArpeggiator;
    auto same = [](const std::vector<ofxOceanodeTimelinePianoNote>& a, const std::vector<ofxOceanodeTimelinePianoNote>& b) {
        if(a.size() != b.size()) return false;
        for(size_t i = 0; i < a.size(); ++i)
            if(a[i].startBeat != b[i].startBeat || a[i].durationBeats != b[i].durationBeats || a[i].pitch != b[i].pitch ||
               a[i].velocity != b[i].velocity) return false;
        return true;
    };
    arp::registerTool();
    assert(std::string(piano.extraTabLabel()) == "Arp");
    lane->beatsPerStep = 0.25;
    lane->pianoLowPitch = 36;   // (a note outside the roll's range is left out of the arpeggio)
    lane->pianoHighPitch = 84;
    lane->pianoNotes = {{0, 2, 64, 0.8f, 1}, {0, 2, 60, 0.8f, 1}, {0, 2, 67, 0.8f, 1}, {6, 1, 50, 0.8f, 1}};
    const auto chords = lane->pianoNotes;
    auto tab = [&]() { frame(laneId, true, ImVec2(1150, 880), false, true); };
    tab();
    assert(same(lane->pianoNotes, chords) && lane->pianoToolState.is_null());   // nothing is written before it is asked
    // On (as "Arpeggiate this roll" does): the chords and settings in the lane, its notes their arpeggio.
    {
        arp::State st;
        st.chords = lane->pianoNotes;
        st.on = true;
        arp::render(st, *lane);
        arp::store(*lane, st);
    }
    auto pitchesAt = [&](double beat) {
        std::vector<int> out;
        for(const auto& note : lane->pianoNotes) if(std::abs(note.startBeat - beat) < 1e-9) out.push_back(note.pitch);
        std::sort(out.begin(), out.end());
        return out;
    };
    // The chord's 8 steps, then the lone low note's 4 (a chord of one note, beats 6 to 7).
    assert(lane->pianoNotes.size() == 12 && pitchesAt(6) == std::vector<int>({50}) && pitchesAt(6.75) == std::vector<int>({50}));
    assert(pitchesAt(0) == std::vector<int>({60}) && pitchesAt(0.25) == std::vector<int>({64}) && pitchesAt(0.5) == std::vector<int>({67}));
    const auto first = lane->pianoNotes;
    // The tab draws it and changes nothing while nothing changed.
    tab();
    assert(same(lane->pianoNotes, first) && arp::load(*lane).on && same(arp::load(*lane).chords, chords));
    // The lane's grid as the rate: rewritten at once.
    lane->beatsPerStep = 0.5;
    tab();
    assert(lane->pianoNotes.size() == 6 && pitchesAt(0.5) == std::vector<int>({64}));   // 4 + 2 eighths
    // A setting changed (as a control does): rewritten from the chords.
    {
        auto st = arp::load(*lane);
        st.settings.order = arpbox::ROLL_DOWN;
        arp::store(*lane, st);
    }
    tab();
    assert(pitchesAt(0) == std::vector<int>({67}) && pitchesAt(0.5) == std::vector<int>({64}) && pitchesAt(1.0) == std::vector<int>({60}));
    const auto down = lane->pianoNotes;
    // Saved and loaded with the lane: the same arpeggio, the same chords.
    {
        const auto saved = model.toJson();
        model.fromJson(saved);
        lane = model.getLane(trackId, clipId, laneId);
        assert(lane != nullptr && same(lane->pianoNotes, down) && arp::load(*lane).on && same(arp::load(*lane).chords, chords) &&
               arp::load(*lane).settings.order == arpbox::ROLL_DOWN);
        // A file from before: no tool state, ordinary notes.
        auto older = saved;
        for(auto& track : older["tracks"]) for(auto& clip : track["clips"]) for(auto& l : clip["lanes"]) l.erase("pianoToolState");
        model.fromJson(older);
        lane = model.getLane(trackId, clipId, laneId);
        assert(lane != nullptr && same(lane->pianoNotes, down) && lane->pianoToolState.is_null());
        model.fromJson(saved);
        lane = model.getLane(trackId, clipId, laneId);
    }
    // A note edited by hand is not rewritten until a control changes.
    lane->pianoNotes[1].pitch = 61;
    tab();
    assert(lane->pianoNotes[1].pitch == 61);
    // Off puts the chords back; Bake keeps the notes.
    {
        auto st = arp::load(*lane);
        lane->pianoNotes = st.chords;
        arp::forget(*lane);
        assert(same(lane->pianoNotes, chords) && lane->pianoToolState.is_null());
    }
#else
    std::cout << "ofxOceanodeSuperCollider not found: its Arpeggiator was not run\n";
#endif
    ImGui::DestroyContext();
    return 0;
}
'''

if __name__ == "__main__":
    imgui = of_root() / "addons/ofxImGui/libs/imgui/src"
    folder = fixture.ADDON / "src/Controls/Editors"
    sources = sorted(path for path in folder.glob("*.cpp") if path.name != "ofxOceanodeTimelineEditorView.cpp")
    sources += [imgui / name for name in ("imgui.cpp", "imgui_draw.cpp", "imgui_tables.cpp", "imgui_widgets.cpp")]
    fixture.main(cases=CASES, extra_sources=sources,
                 extra_includes=[imgui, of_root() / "addons/ofxImGui/src", of_root() / "addons/ofxOceanode/src/Nodes"] +
                                ([SC] if ARPEGGIATOR.is_file() else []))
