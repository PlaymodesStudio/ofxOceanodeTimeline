#!/usr/bin/env python3
"""The toolbar's edit lock, on the production controller with headless ImGui.

Locked: dragging a clip, Delete and split on a selection made before, clicks
on a clip and on a track pad, and presses across an open clip editor change
nothing. Unlocked, the same drag moves the clip. Locking writes its file.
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
int main() {
    // The lock's file is the data folder's: here, a scratch folder.
    const auto scratch=std::filesystem::temp_directory_path()/"oceanodeTimelineEditLock";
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
    const auto t=model.createTrack("Phrases");
    const auto c=model.createClip(t,"Intro",4,4);
    const auto lane=model.createLane(t,c,"Sweep",ofxOceanodeTimelineLaneType::Curve);
    (void)lane;
    ImGui::CreateContext(); auto& io=ImGui::GetIO();
    io.IniFilename=nullptr; io.DisplaySize=ImVec2(1280,1000); io.DeltaTime=1.f/60;
    unsigned char* atlas; int aw,ah; io.Fonts->GetTexDataAsRGBA32(&atlas,&aw,&ah);
    model.getViewState().trackHeight=80.0f;
    assert(!ofxOceanodeTimelineManager::isEditLocked()); // no file yet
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
    auto key=[&](ImGuiKey k) { io.AddKeyEvent(k,true); frame(); io.AddKeyEvent(k,false); frame(); };
    frame(); frame();
    assert(ui.clipScreenRects.size()==1);
    auto clipCentre=[&] {
        const auto r=ui.clipScreenRects.front();
        return ImVec2((r.x1+r.x2)*0.5f,(r.y1+r.y2)*0.5f);
    };
    auto drag=[&](float dx) {
        const ImVec2 from=clipCentre(), to(from.x+dx,from.y);
        settle();
        frame(from,false); frame(from,true);
        frame(ImVec2(from.x+dx*0.5f,from.y),true); frame(to,true); frame(to,false); frame();
    };
    const double start=model.getClip(t,c)->startBeat;

    // Locked with a selection made before: nothing moves, nothing is deleted.
    ui.selectedClips={{t,c}};
    ofxOceanodeTimelineManager::setEditLocked(true);
    assert(ofxOceanodeTimelineManager::isEditLocked());
    assert(std::filesystem::exists(scratch/"timelineLock.json"));
    const auto locked=model.toJson();
    frame(); frame();
    drag(120.0f);
    assert(ui.clipDragMode==ofxOceanodeTimelineController::ClipDragMode::None);
    assert(model.getClip(t,c)!=nullptr && model.getClip(t,c)->startBeat==start);
    ui.selectedClips={{t,c}};
    key(ImGuiKey_Delete); key(ImGuiKey_Backspace); key(ImGuiKey_S);
    assert(model.getClip(t,c)!=nullptr && model.getTrack(t)->clips.size()==1);
    // A click on the clip selects nothing; one on its track's pad neither.
    ui.selectedClips.clear();
    { const ImVec2 at=clipCentre(); settle(); frame(at,false); frame(at,true); frame(at,false); }
    assert(ui.selectedClips.empty());
    {
        assert(!ui.clipDropRows.empty());
        const auto& row=ui.clipDropRows.front();
        const ImVec2 pad(ui.fileDropBounds.x-180,(row.top+row.bottom)*0.5f);
        settle(); frame(pad,false); frame(pad,true); frame(pad,false);
        assert(ui.selectedTracks.empty());
    }
    assert(model.toJson()==locked);
    // The input the tracks area was denied is ImGui's again after the frame.
    { const ImVec2 at=clipCentre(); frame(at,true); assert(io.MouseDown[0] && io.MousePos.x==at.x); frame(at,false); }
    assert(model.toJson()==locked);

    // Unlocked: the same drag moves the clip.
    ofxOceanodeTimelineManager::setEditLocked(false);
    frame(); frame();
    drag(120.0f);
    assert(model.getClip(t,c)!=nullptr && model.getClip(t,c)->startBeat>start);

    // With the clip's editor open (its panels are windows of their own):
    // locked, presses and drags across it leave its curve as it was.
    { const ImVec2 at=clipCentre(); settle(); frame(at,false); frame(at,true); frame(at,false); frame(at,true); frame(at,false); frame(); }
    assert(ui.editorState.clipEditorOpen && !ui.editorScreenSpans.empty());
    ofxOceanodeTimelineManager::setEditLocked(true);
    const auto lockedOpen=model.toJson();
    frame(); frame();
    const auto span=ui.editorScreenSpans.front();
    for(const float x : {120.0f, 500.0f, 900.0f})
        for(const float along : {0.25f, 0.5f, 0.75f}) {
            const ImVec2 at(x,span.first+(span.second-span.first)*along), to(at.x+60.0f,at.y-15.0f);
            settle(); frame(at,false); frame(at,true); frame(to,true); frame(to,false);
            frame(at,true); frame(at,false); frame(at,true); frame(at,false); // and a double-click
        }
    key(ImGuiKey_Delete);
    assert(ui.editorState.clipEditorOpen);
    assert(model.toJson()==lockedOpen);
    ofxOceanodeTimelineManager::setEditLocked(false);

    ImGui::DestroyContext();
    std::filesystem::current_path(std::filesystem::temp_directory_path());
    std::filesystem::remove_all(scratch);
    std::cout<<"Edit lock passed: locked drag, Delete, split, clip and pad clicks change nothing; input restored; unlocked drag moves the clip.\n";
}
'''

if __name__ == '__main__':
    sources = [str(p) for p in (native.ADDON / 'src').rglob('*.cpp')]
    sources += ['src/Managers/ofxOceanodeScheduling.cpp', 'src/Controls/ofxOceanodeBaseController.cpp']
    includes = [native.ADDON / 'src', *sorted({p.parent for p in (native.ADDON / 'src').rglob('*.h')})]
    native.fixture.main(extra_sources=sources, extra_includes=includes)
