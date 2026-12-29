#!/usr/bin/env python3
"""Selecting clips and tracks as other editors do, on the production
controller with headless ImGui.

A click selects a clip alone; Shift+click selects the range from it (on one
row, the clips between; across rows, those of the rows between that overlap
the beats between); Cmd/Ctrl+click puts one clip in or out of the selection
(a Cmd/Ctrl drag still copies); a click on one of several selected clips,
released without a drag, selects it alone. Shift+click on track pads selects
the tracks between. Escape selects nothing; Cmd/Ctrl+D copies the selected
clips right after the span they cover and selects the copies.
"""
import attachment_regression as native

native.fixture.CASES = r'''
#include "ofxOceanodeTimeline.h"
#define private public
#include "Controls/ofxOceanodeTimelineController.h"
#undef private
#include "imgui_internal.h"
#include <cstdlib>
#include <filesystem>
// Cmd as a macOS backend sends it (ImGui reads it as its Ctrl there; a
// physical Ctrl, Super after the swap, would make a click a right-click).
#ifdef __APPLE__
static const ImGuiKey kCmd = ImGuiMod_Super;
#else
static const ImGuiKey kCmd = ImGuiMod_Ctrl;
#endif
using Key = std::pair<std::string, std::string>;
using Keys = std::set<Key>;
int main() {
    const auto scratch=std::filesystem::temp_directory_path()/"oceanodeTimelineSelection";
    std::filesystem::remove_all(scratch); std::filesystem::create_directories(scratch);
    std::filesystem::current_path(scratch);
    ofDisableDataPath(); ofSeedRandom();
    auto window=std::make_shared<ofAppNoWindow>(); ofGetMainLoop()->setCurrentWindow(window);
    auto registry=std::make_shared<ofxOceanodeNodeRegistry>();
    auto types=std::make_shared<ofxOceanodeTypesRegistry>();
    auto owner=std::make_shared<ofxOceanodeContainer>(registry,types);
    owner->setCanvasID("Canvas");
    auto& model=ofxOceanodeTimeline::attach(*owner);
    model.setEditTarget(model.addTimeline("", "Timeline 1"));
    // Row A: clips at beats 0, 4, 8, 12 (2 long). Row B: at 2, 6, 14. Row C: at 4.
    const auto a=model.createTrack("A"), b=model.createTrack("B"), c=model.createTrack("C");
    std::vector<std::string> as, bs, cs;
    for(double beat : {0.0, 4.0, 8.0, 12.0}) as.push_back(model.createClip(a,"A",beat,2));
    for(double beat : {2.0, 6.0, 14.0}) bs.push_back(model.createClip(b,"B",beat,2));
    cs.push_back(model.createClip(c,"C",4.0,2));
    for(const auto& [track, clips] : {std::make_pair(a,as), std::make_pair(b,bs), std::make_pair(c,cs)})
        for(const auto& clip : clips) model.createLane(track,clip,"Sweep",ofxOceanodeTimelineLaneType::Curve);
    ImGui::CreateContext(); auto& io=ImGui::GetIO();
    io.IniFilename=nullptr; io.DisplaySize=ImVec2(1280,1000); io.DeltaTime=1.f/60;
    unsigned char* atlas; int aw,ah; io.Fonts->GetTexDataAsRGBA32(&atlas,&aw,&ah);
    model.getViewState().trackHeight=60.0f;
    ofxOceanodeTimelineController ui(owner);
    auto frame=[&](ImVec2 mouse=ImVec2(-100,-100),bool down=false) {
        ui.editorState.openTrackIds.clear();
        io.AddMousePosEvent(mouse.x,mouse.y); io.AddMouseButtonEvent(0,down);
        ImGui::NewFrame();
        ui.drawBeforeWindows();
        ImGui::SetNextWindowPos(ImVec2(0,0)); ImGui::SetNextWindowSize(ImVec2(1250,980));
        ImGui::Begin("Timeline",nullptr,ImGuiWindowFlags_NoDecoration);
        ui.draw(); ImGui::End(); ImGui::Render();
    };
    auto settle=[&]{ for(int i=0;i<25;++i) frame(); }; // apart from the press before: not a double-click
    auto mods=[&](ImGuiKey mod, bool down) { io.AddKeyEvent(mod,down); };
    auto key=[&](ImGuiKey k) { io.AddKeyEvent(k,true); frame(); io.AddKeyEvent(k,false); frame(); };
    frame(); frame();
    auto centre=[&](const std::string& track, const std::string& clip) {
        for(const auto& r : ui.clipScreenRects)
            if(r.trackId==track && r.clipId==clip) return ImVec2((r.x1+r.x2)*0.5f,(r.y1+r.y2)*0.5f);
        std::cerr<<"FAIL: clip not drawn\n"; std::exit(1);
    };
    auto click=[&](const std::string& track, const std::string& clip, ImGuiKey mod=ImGuiKey_None) {
        const ImVec2 at=centre(track,clip);
        settle();
        if(mod!=ImGuiKey_None) mods(mod,true);
        frame(at,false); frame(at,true); frame(at,false); frame();
        if(mod!=ImGuiKey_None) { mods(mod,false); frame(); }
    };
    auto expect=[&](const Keys& wanted, const char* what) {
        if(ui.selectedClips!=wanted) {
            std::cerr<<"FAIL: "<<what<<": "<<ui.selectedClips.size()<<" selected, wanted "<<wanted.size()<<"\n";
            std::exit(1);
        }
    };
    const size_t aClips=model.getTrack(a)->clips.size();

    // A click: that clip alone. Shift+click on the same row: those between.
    click(a,as[0]);
    expect({{a,as[0]}}, "a click selects the clip alone");
    click(a,as[3],ImGuiMod_Shift);
    expect({{a,as[0]},{a,as[1]},{a,as[2]},{a,as[3]}}, "Shift+click selects the clips between on the row");
    assert(model.getTrack(a)->clips.size()==aClips);

    // Cmd/Ctrl+click: one out, then in again; nothing is copied.
    click(a,as[1],kCmd);
    expect({{a,as[0]},{a,as[2]},{a,as[3]}}, "Cmd+click takes a clip out");
    click(a,as[1],kCmd);
    expect({{a,as[0]},{a,as[1]},{a,as[2]},{a,as[3]}}, "Cmd+click puts it back");
    assert(model.getTrack(a)->clips.size()==aClips);

    // A click on one of several selected, without a drag: it alone.
    click(a,as[2]);
    expect({{a,as[2]}}, "a click on one of several selects it alone");

    // Across rows: from A's clip at 4 to C's at 4 (beats 4-6), every row
    // between: B's clip at 2-4 only touches the span, B's 6-8 neither.
    click(a,as[1]);
    click(c,cs[0],ImGuiMod_Shift);
    expect({{a,as[1]},{c,cs[0]}}, "Shift+click across rows: the rows between, over the beats between");
    // From A at 0 to B at 6 (beats 0-8): A's 0, 4 and B's 2, 6.
    click(a,as[0]);
    click(b,bs[1],ImGuiMod_Shift);
    expect({{a,as[0]},{a,as[1]},{b,bs[0]},{b,bs[1]}}, "Shift+click across rows: the rectangle");

    // Escape: nothing selected.
    frame(); key(ImGuiKey_Escape);
    expect({}, "Escape clears the selection");

    // A Cmd/Ctrl drag still copies the clip.
    {
        const ImVec2 from=centre(b,bs[0]), to(from.x+80.0f,from.y);
        settle(); mods(kCmd,true);
        frame(from,false); frame(from,true); frame(ImVec2(from.x+40.0f,from.y),true); frame(to,true); frame(to,false); frame();
        mods(kCmd,false); frame();
        if(model.getTrack(b)->clips.size()!=4) {
            std::cerr<<"FAIL: Cmd drag: "<<model.getTrack(b)->clips.size()<<" clips on B; from "<<from.x<<","<<from.y
                     <<" mode "<<int(ui.clipDragMode)<<" selected "<<ui.selectedClips.size()<<"\n";
            for(const auto& r : ui.clipScreenRects) std::cerr<<"  rect "<<r.trackId<<" "<<r.x1<<"-"<<r.x2<<" "<<r.y1<<"-"<<r.y2<<"\n";
            for(const auto& row : ui.clipDropRows) std::cerr<<"  row "<<row.trackId<<" "<<row.top<<"-"<<row.bottom<<"\n";
            std::exit(1);
        }
    }

    // Cmd/Ctrl+D: A's clips at 0 and 4 (beats 0-6) again at 6 and 10; the copies selected.
    click(a,as[0]);
    click(a,as[1],kCmd);
    expect({{a,as[0]},{a,as[1]}}, "two clips before Cmd+D");
    settle();
    mods(kCmd,true); key(ImGuiKey_D); mods(kCmd,false); frame();
    assert(model.getTrack(a)->clips.size()==aClips+2);
    assert(ui.selectedClips.size()==2);
    std::vector<double> starts;
    for(const auto& [track, clip] : ui.selectedClips) { assert(track==a); starts.push_back(model.getClip(a,clip)->startBeat); }
    std::sort(starts.begin(),starts.end());
    if(std::abs(starts[0]-6.0)>1e-9 || std::abs(starts[1]-10.0)>1e-9) {
        std::cerr<<"FAIL: Cmd+D copies at "<<starts[0]<<", "<<starts[1]<<", wanted 6, 10\n"; std::exit(1);
    }
    // One undo step takes both copies away.
    settle();
    mods(kCmd,true); key(ImGuiKey_Z); mods(kCmd,false); frame();
    if(model.getTrack(a)->clips.size()!=aClips) {
        std::cerr<<"FAIL: undo after Cmd+D leaves "<<model.getTrack(a)->clips.size()<<" clips, wanted "<<aClips<<"\n"; std::exit(1);
    }

    // Track pads: a click, then Shift+click two rows down: the three tracks.
    {
        auto padOf=[&](const std::string& track) {
            for(const auto& row : ui.clipDropRows)
                if(row.trackId==track) return ImVec2(ui.fileDropBounds.x-180,(row.top+row.bottom)*0.5f);
            std::cerr<<"FAIL: no row\n"; std::exit(1);
        };
        auto pad=[&](const std::string& track, ImGuiKey mod) {
            const ImVec2 at=padOf(track);
            settle(); if(mod!=ImGuiKey_None) mods(mod,true);
            frame(at,false); frame(at,true); frame(at,false); frame();
            if(mod!=ImGuiKey_None) { mods(mod,false); frame(); }
        };
        pad(a,ImGuiKey_None);
        assert(ui.selectedTracks==std::set<std::string>({a}));
        pad(c,ImGuiMod_Shift);
        assert(ui.selectedTracks==std::set<std::string>({a,b,c}));
        pad(b,kCmd);
        assert(ui.selectedTracks==std::set<std::string>({a,c}));
        frame(); key(ImGuiKey_Escape);
        assert(ui.selectedTracks.empty());
    }

    ImGui::DestroyContext();
    std::filesystem::current_path(std::filesystem::temp_directory_path());
    std::filesystem::remove_all(scratch);
    std::cout<<"Selection gestures passed: click, Shift range (row and rectangle), Cmd toggle, Cmd drag copy, Escape, Cmd+D (one undo step), track pad ranges.\n";
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
