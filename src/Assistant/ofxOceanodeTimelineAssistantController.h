//
//  ofxOceanodeTimelineAssistantController.h
//  ofxOceanodeTimeline
//
//  The Composer panel (docs/assistant.md): the timeline's composition
//  assistant, phase 1 (read and explain; it changes nothing). A window of its
//  own, docked as a chat column to the right of the timeline the first time
//  it opens, listed in the Window menu as "Composer". Chat with Claude about the song on the timeline: the current
//  selection (tracks, clips, the bars they cover) goes with each request, the
//  reply streams in, Stop ends it, and every request shows what it cost.
//
//  The conversation's prefix (instructions, knowledge files, taste profile)
//  is read when a conversation starts and stays fixed for it: an edit to the
//  taste profile applies from the next conversation.
//
//  Key: anthropic_api_key.txt in the app's data folder (never logged, never
//  saved elsewhere). Header only; added by ofxOceanodeTimeline::setup.
//

#pragma once

#include "ofxOceanodeClipboard.h"
#include "ofxOceanodeBaseController.h"
#include "ofxOceanodeAnthropic.h"
#include "ofxOceanodeContainer.h"
#include "ofxOceanodeTimelineAssistantAgent.h"
#include "ofxOceanodeTimelineAssistantTools.h"
#include "ofxOceanodeTimelineAssistantEdits.h"
#include "ofxOceanodeTimelineAssistantSound.h"
#include "ofxOceanodeTimelineAssistantGraph.h"
#include "ofxOceanodeTimelineAssistantHear.h"
#include "ofxOceanodeTimelineAssistantConvert.h"
#include "ofxOceanodeTimelineAssistantPrompt.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <cstring>
#include <filesystem>
#include <fstream>

class ofxOceanodeTimelineAssistantController : public ofxOceanodeBaseController {
public:
    explicit ofxOceanodeTimelineAssistantController(std::shared_ptr<ofxOceanodeContainer> owner)
    : ofxOceanodeBaseController("Composer"), container(std::move(owner)) {}

    // The addon's assistant/ folder (knowledge files, the default taste
    // profile, the instructions), found from this header as the SC addon finds its own.
    static std::string addonFolder() { return ofxOceanodeTimelineAssistant::addonAssistantFolder(); }
    static std::string tasteProfilePath() { return ofToDataPath("assistant/taste_profile.md", true); }

    void update() override {
        if(container == nullptr) return;
        edits.tick();
        agent.update([this](const std::string& name, const nlohmann::json& input, bool& isError) {
            // The timeline the request began on (the user may focus another window meanwhile).
            auto context = liveContext();
            if(requestRefValid && context.manager != nullptr && context.manager->findTimeline(requestRef) != nullptr) context.ref = requestRef;
            // (A request that began with no timeline and made one goes on in it.)
            else if(!requestRefValid && context.sequence() != nullptr) { requestRef = context.ref; requestRefValid = true; }
            using namespace ofxOceanodeTimelineAssistant;
            // (A tool that finishes a frame later hands the loop a poll.)
            const Defer defer = [this](Poll poll) { agent.defer(std::move(poll)); };
            if(isHearTool(name)) return runHearTool(name, input, context, hear, defer, isError);
            if(isSourceTool(name)) return runSourceTool(name, input, defer, isError);
            if(isConvertTool(name)) {
                auto text = runConvertTool(name, input, context, edits, sound, isError);
                if(!isError && name != "survey_patch") agent.markChanged();
                return text;
            }
            if(!isEditTool(name) && !isSoundTool(name) && !isGraphTool(name)) return runTool(name, input, context, isError);
            auto text = isGraphTool(name) ? runGraphTool(name, input, context, edits, sound, defer, isError)
                      : isSoundTool(name) ? runSoundTool(name, input, context, edits, sound, isError)
                      : name == "undo_last_change" ? runUndoLastChange(input, context, edits, sound, isError)
                      : runEditTool(name, input, context, edits, isError);
            if(!isError) agent.markChanged();
            return text;
        });
    }

    // A window of its own: a chat column docked to the right of the timeline
    // the first time it opens (ImGui keeps wherever it is moved after that).
    bool drawsOwnWindows() const override { return true; }
    void drawWindowMenuItems() override { ImGui::Checkbox("Composer", &visible); }
    void drawBeforeWindows() override {
        if(!visible || container == nullptr) return;
        if(!placeBesideTimeline()) return;
        if(ImGui::Begin(kTitle, &visible, ImGuiWindowFlags_NoFocusOnAppearing)) draw();
        ImGui::End();
    }

    void draw() override {
        if(container == nullptr) return;
        if(!library.isReady() && !libraryStarted) startLibrary();
        if(ImGui::BeginTabBar("##composerTabs")) {
            if(ImGui::BeginTabItem("Chat")) { drawChat(); ImGui::EndTabItem(); }
            if(ImGui::BeginTabItem("Taste")) { drawTaste(); ImGui::EndTabItem(); }
            if(ImGui::BeginTabItem("Knowledge")) { drawKnowledge(); ImGui::EndTabItem(); }
            ImGui::EndTabBar();
        }
    }

private:
    static constexpr const char* kTitle = "Composer###timelineComposer";
    bool visible = false;   // opened from Window > Composer, never by itself at launch
    bool placed = false;
    int waitedFrames = 0;
    // First use only (no saved layout for it): split the timeline window's
    // dock node and put the Composer in a column on its right; a floating
    // timeline gets the Composer beside it. Waits for a timeline window.
    // False: not shown yet (waiting a moment for the timeline window to place it beside).
    bool placeBesideTimeline() {
        if(placed) return true;
        // Already docked somewhere by the user (a saved layout): left there. A
        // saved floating place is not kept: it goes beside the timeline.
        if(const auto* saved = ImGui::FindWindowSettingsByID(ImHashStr(kTitle)); saved != nullptr && saved->DockId != 0) { placed = true; return true; }
        ImGuiWindow* timelineWindow = nullptr;
        for(ImGuiWindow* window : ImGui::GetCurrentContext()->Windows)
            if(window->WasActive && std::strstr(window->Name, "###timelineWindow") != nullptr) { timelineWindow = window; break; }
        if(timelineWindow == nullptr) {
            if(++waitedFrames < 30) return false;   // no timeline window open: a floating window
            placed = true;
            ImGui::SetNextWindowSize(ImVec2(400, 640), ImGuiCond_FirstUseEver);
            return true;
        }
        placed = true;
        if(timelineWindow->DockNode != nullptr) {
            ImGuiID timelineSide = 0;
            const ImGuiID column = ImGui::DockBuilderSplitNode(timelineWindow->DockNode->ID, ImGuiDir_Right, 0.28f, nullptr, &timelineSide);
            ImGui::DockBuilderDockWindow(kTitle, column);
            ImGui::DockBuilderFinish(timelineWindow->DockNode->ID);
        } else {
            ImGui::SetNextWindowPos(ImVec2(timelineWindow->Pos.x + timelineWindow->Size.x, timelineWindow->Pos.y), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(400, std::max(400.0f, timelineWindow->Size.y)), ImGuiCond_Always);
        }
        return true;
    }
    using Agent = ofxOceanodeTimelineAssistant::Agent;
    std::shared_ptr<ofxOceanodeContainer> container;
    Agent agent;
    ofxOceanodeTimelineAssistant::LibraryIndex library;
    bool libraryStarted = false;
    ofxOceanodeTimelineAssistant::EditSession edits;
    ofxOceanodeTimelineAssistant::SoundSession sound;   // the request's sound changes, to put back
    ofxOceanodeTimelineAssistant::HearSession hear;     // renders, and what it proposed to remember
    static std::string learnedNotesPath() { return ofToDataPath("assistant/learned_notes.md", true); }
    // Copying: the conversation as a snapshot to select from (as the Log window's).
    bool selectingText = false, focusSelection = false;
    std::vector<char> selectionBuffer;
    std::string copyStatus;
    int copyStatusFrame = 0;
    ofxOceanodeTimelineRef requestRef;
    bool requestRefValid = false;
    std::vector<std::string> knowledgeFiles;
    std::string loadError;
    char input[4096] = {};
    char barsOverride[32] = {};
    bool useSelection = true;
    int effortChoice = 0;   // 0 auto, 1 high, 2 medium
    bool scrollToBottom = false;
    bool conversationStarted = false;   // its prefix is set (a stopped first request keeps it)
    size_t shownItems = 0;
    std::string tasteText;
    bool tasteLoaded = false, tasteDirty = false;
    std::vector<char> tasteBuffer;

    // ---- Context ----

    ofxOceanodeTimelineManager* manager() const {
        try { return &container->getTimelineManager(); } catch(...) { return nullptr; }
    }
    ofxOceanodeTimelineAssistant::LiveContext liveContext() {
        ofxOceanodeTimelineAssistant::LiveContext context;
        context.manager = manager();
        context.root = container.get();
        context.library = &library;
        context.knowledgeFiles = knowledgeFiles;
        const auto& selection = ofxOceanodeTimelineAssistant::publishedSelection();
        if(selection.valid && context.manager != nullptr && context.manager->findTimeline(selection.ref) != nullptr) {
            context.ref = selection.ref;
            context.selection = selection;
        } else if(context.manager != nullptr) {
            const auto refs = context.manager->timelinesOfCanvas("");
            if(!refs.empty()) context.ref = refs.front();
        }
        return context;
    }

    // The request's scope for edits: the selected tracks, and the beats of
    // the selected clips or the typed bars; nothing selected: the whole song.
    ofxOceanodeTimelineAssistant::EditScope requestScope(const ofxOceanodeTimelineAssistant::LiveContext& context) {
        using namespace ofxOceanodeTimelineAssistant;
        EditScope scope;
        const auto* sequence = context.sequence();
        if(sequence == nullptr) return scope;
        const auto info = context.songInfo();
        double from = 0.0, to = 0.0;
        const std::string typed = barsOverride;
        if(!typed.empty() && parseBars(typed, info, songEnd(*sequence, info), from, to)) { scope.hasRange = true; scope.from = from; scope.to = to; }
        if(!useSelection || !context.selection.valid) return scope;
        scope.trackIds = context.selection.trackIds;
        double clipFrom = 1e18, clipTo = -1e18;
        for(const auto& [trackId, clipId] : context.selection.clips) {
            scope.trackIds.insert(trackId);
            if(const auto* clip = sequence->findClip(trackId, clipId)) {
                clipFrom = std::min(clipFrom, clip->startBeat);
                clipTo = std::max(clipTo, clip->startBeat + clip->durationBeats);
            }
        }
        if(!scope.hasRange && clipTo > clipFrom) { scope.hasRange = true; scope.from = clipFrom; scope.to = clipTo; }
        return scope;
    }
    void undoRequest() {
        auto* timelines = manager();
        auto* sequence = timelines != nullptr && requestRefValid ? timelines->findTimeline(requestRef) : nullptr;
        // The request's sound changes first (they are in no history but ours).
        { auto context = liveContext(); if(requestRefValid) context.ref = requestRef; sound.undoAll(context); }
        if(sequence == nullptr || edits.steps <= 0) return;
        if(!edits.unchangedSinceLastWrite(*timelines, *sequence)) {
            // The user's own edit is the latest step now: theirs to undo.
            loadError = "You edited the timeline after the assistant: use Cmd+Z in the timeline to step back.";
            edits.stepRecorded = false;
            edits.steps = 0;
            return;
        }
        loadError.clear();
        // Every step the request left (its edits are one; a track it added is another).
        for(int i = 0; i < edits.steps; ++i) timelines->undoTimelineEdit(*sequence);
        timelines->invalidateSchedule();
        ++ofxOceanodeTimelineAssistant::contentSerial();
        edits.stepRecorded = false;
        edits.steps = 0;
    }
    void quickSend(const char* text) {
        std::snprintf(input, sizeof(input), "%s", text);
        send();
    }

    std::string selectionText(const ofxOceanodeTimelineAssistant::LiveContext& context) {
        return ofxOceanodeTimelineAssistant::selectionDescription(context, useSelection, barsOverride);
    }

    // ---- The conversation ----

    static std::string readFile(const std::string& path) { return ofxOceanodeTimelineAssistant::readTextFile(path); }
    void ensureTasteProfile() { ofxOceanodeTimelineAssistant::ensureTasteProfile(tasteProfilePath()); }
    std::vector<std::string> collectKnowledge() {
        auto files = ofxOceanodeTimelineAssistant::knowledgeFiles();
        // Notes the user accepted from the assistant (this machine's).
        std::error_code error;
        if(std::filesystem::exists(learnedNotesPath(), error)) files.push_back(learnedNotesPath());
        return files;
    }
    std::string buildSystem() {
        ensureTasteProfile();
        knowledgeFiles = collectKnowledge();
        // (The sound tools need an audio addon's provider.)
        const bool audio = ofxOceanodeTimelineAssistantProviders::provider() != nullptr;
        return ofxOceanodeTimelineAssistant::systemPrompt(knowledgeFiles, tasteProfilePath(), true, audio, audio, true, true);
    }
    bool startConversation() {
        Agent::Config config;
        config.apiKey = ofxOceanodeAnthropic::readKey(ofToDataPath("anthropic_api_key.txt", true));
        if(config.apiKey.empty()) {
            loadError = "No API key: put it in " + ofToDataPath("anthropic_api_key.txt", true) + " (the key alone).";
            return false;
        }
        loadError.clear();
        config.system = buildSystem();
        config.tools = ofxOceanodeTimelineAssistant::allToolDefinitions(ofxOceanodeTimelineAssistantProviders::provider() != nullptr);
        hear.folder = ofToDataPath("assistant/renders", true);
        config.maxRounds = 32;
        agent.reset(config);
        // An edit's first line is what the chat shows of it.
        agent.toolSummary = [](const std::string& name, const std::string& result) {
            if(!ofxOceanodeTimelineAssistant::isEditTool(name) && !ofxOceanodeTimelineAssistant::isSoundTool(name) &&
               !ofxOceanodeTimelineAssistant::isGraphTool(name) && !ofxOceanodeTimelineAssistant::isHearTool(name) &&
               !ofxOceanodeTimelineAssistant::isSourceTool(name) &&
               (!ofxOceanodeTimelineAssistant::isConvertTool(name) || name == "survey_patch")) return std::string();
            return result.substr(0, std::min<size_t>(result.find('\n'), 220));
        };
        shownItems = 0;
        conversationStarted = true;
        return true;
    }
    // Medium for a short question; high for the rest (composition, "why", suggestions).
    std::string effortFor(const std::string& text) const {
        if(effortChoice == 1) return "high";
        if(effortChoice == 2) return "medium";
        const auto lower = ofxOceanodeTimelineAssistant::lowerCopy(text);
        const bool question = text.find('?') != std::string::npos;
        const bool deep = lower.find("why") != std::string::npos || lower.find("suggest") != std::string::npos ||
                          lower.find("how") != std::string::npos || lower.find("improve") != std::string::npos ||
                          lower.find("idea") != std::string::npos;
        return question && !deep && text.size() < 120 ? "medium" : "high";
    }
    void send() {
        std::string text = ofxOceanodeRequesty::trim(input);
        if(text.empty() || agent.busy()) return;
        if(!conversationStarted && !startConversation()) return;
        // The song's state goes with the first request the conversation keeps.
        const bool first = !agent.hasConversation();
        auto context = liveContext();
        // What this request may change: the selection it goes with.
        requestRef = context.ref;
        requestRefValid = context.sequence() != nullptr;
        edits.beginRequest(context.manager, context.sequence(), requestScope(context));
        sound.beginRequest();
        const auto& transport = container->getTransportState();
        const auto block = ofxOceanodeTimelineAssistant::contextBlock(context, selectionText(context), transport.beatPosition,
                                                                       transport.isPlaying, first);
        agent.send(text, block + text, effortFor(text));
        input[0] = '\0';
        scrollToBottom = true;
    }
    void startLibrary() {
        libraryStarted = true;
        std::vector<ofxOceanodeTimelineAssistant::LibraryIndex::Root> roots;
        if(auto* provider = ofxOceanodeTimelineAssistantProviders::provider())
            for(const auto& root : provider->sampleRoots()) roots.push_back({root.path, root.label, root.rank});
        library.scan(roots);
    }

    // ---- Drawing ----

    void drawChat() {
        using namespace ofxOceanodeTimelineAssistant;
        const auto request = agent.requestCost();
        const auto session = agent.sessionCost();
        // The cost at the right of the first line when both fit, else on a line of its own.
        const std::string cost = "request " + dollarsText(request.dollars) + "  session " + dollarsText(session.dollars);
        const float rightEdge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        const float costWidth = ImGui::CalcTextSize(cost.c_str()).x;
        ImGui::TextDisabled(edits.enabled ? "Claude Opus 5.5 · reads, edits, builds and measures" : "Claude Opus 5.5 · reads the timeline, changes nothing");
        if(ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetStyle().ItemSpacing.x * 2.0f + costWidth <= rightEdge)
            ImGui::SameLine(rightEdge - costWidth);
        ImGui::TextUnformatted(cost.c_str());
        if(ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::Text("This request: %d calls, input %s, cache read %s, cache write %s, output %s", request.rounds,
                        tokensText(request.input).c_str(), tokensText(request.cacheRead).c_str(),
                        tokensText(request.cacheWrite).c_str(), tokensText(request.output).c_str());
            ImGui::Text("Opus 5.5: $4 in, $20 out, $0.20 cache read, $5 cache write per million tokens.");
            ImGui::EndTooltip();
        }
        // The conversation.
        const float footer = ImGui::GetFrameHeightWithSpacing() * 2 + 96.0f;
        // As the Log window does it: Copy all, or Select text, which shows the
        // conversation as one read-only field to select from and copy
        // (Cmd+C); new messages wait until it is unticked.
        if(ImGui::SmallButton("Copy all")) copyText(conversationText());
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Copies the whole conversation, tool lines and errors included.");
        ImGui::SameLine();
        if(ImGui::Checkbox("Select text", &selectingText) && selectingText) {
            const std::string text = conversationText();
            selectionBuffer.assign(text.begin(), text.end());
            selectionBuffer.push_back('\0');
            focusSelection = true;
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Shows the conversation as text you can select with the mouse and copy (Cmd+C).\nUntick to go back to the live chat.");
        if(!copyStatus.empty() && ImGui::GetFrameCount() - copyStatusFrame < 240) { ImGui::SameLine(); ImGui::TextDisabled("%s", copyStatus.c_str()); }
        if(selectingText) {
            if(focusSelection) { ImGui::SetKeyboardFocusHere(); focusSelection = false; }
            ImGui::InputTextMultiline("##composerSelection", selectionBuffer.data(), selectionBuffer.size(), ImVec2(-1, -footer),
                                      ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_WordWrap);
        }
        else if(ImGui::BeginChild("##composerChat", ImVec2(0, -footer), true)) {
            const auto items = agent.chat();
            for(size_t i = 0; i < items.size(); ++i) drawItem(items[i], i);
            const auto live = agent.liveText();
            const auto progress = agent.liveProgress();
            if(!progress.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.6f, 0.6f, 0.7f, 1.0f));
                ImGui::TextWrapped("%s", progress.c_str());
                ImGui::PopStyleColor();
            }
            if(!live.empty()) ImGui::TextWrapped("%s", live.c_str());
            if(agent.busy()) {
                static const char* spinner = "|/-\\";
                ImGui::TextDisabled("%c", spinner[(ImGui::GetFrameCount() / 8) % 4]);
            }
            if(items.size() != shownItems || agent.busy()) {
                if(items.size() != shownItems || ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 40.0f) scrollToBottom = true;
                shownItems = items.size();
            }
            if(scrollToBottom) { ImGui::SetScrollHereY(1.0f); scrollToBottom = false; }
        }
        if(!selectingText) ImGui::EndChild();
        // Context.
        auto context = liveContext();
        ImGui::TextDisabled("Context: %s", selectionText(context).c_str());
        ImGui::Checkbox("Use selection", &useSelection);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70);
        ImGui::InputTextWithHint("Bars##composerBars", "e.g. 5-8", barsOverride, sizeof(barsOverride));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90);
        const char* efforts[] = {"Auto", "High", "Medium"};
        ImGui::Combo("Effort##composerEffort", &effortChoice, efforts, 3);
        ImGui::SameLine();
        ImGui::Checkbox("Allow edits", &edits.enabled);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Off: the assistant only reads and suggests; its edit tools refuse.");
        ImGui::SameLine();
        ImGui::Checkbox("Allow renders", &hear.rendersAllowed);
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("A render stops playback for some seconds so the assistant can measure what plays.\nOff: it reasons from the notes and the patch only.");
        if(!hear.proposals.empty()) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.95f, 0.8f, 0.35f, 1.0f), "%d to review (Taste / Knowledge)", static_cast<int>(hear.proposals.size()));
        }
        // Input.
        const bool busy = agent.busy();
        ImGui::InputTextMultiline("##composerInput", input, sizeof(input), ImVec2(-1, 56), ImGuiInputTextFlags_WordWrap);
        const bool shortcut = ImGui::IsItemFocused() && (ImGui::GetIO().KeySuper || ImGui::GetIO().KeyCtrl) &&
                              ImGui::IsKeyPressed(ImGuiKey_Enter, false);
        ImGui::BeginDisabled(busy || input[0] == '\0');
        if(ImGui::Button("Send") || (shortcut && !busy)) send();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!busy);
        if(ImGui::Button("Stop")) {
            agent.stop();
            // A render it started gives the transport back at once.
            if(hear.rendering) {
                if(auto* provider = ofxOceanodeTimelineAssistantProviders::provider()) provider->cancelRender();
                hear.rendering = false;
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(busy || !agent.hasConversation());
        if(ImGui::Button("Go")) quickSend("Go ahead.");
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Approve the plan it just proposed.");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(busy || (edits.steps <= 0 && sound.undo.empty()));
        if(ImGui::Button("Undo request")) undoRequest();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Takes back what the last request changed: its timeline step (also Cmd+Z in the timeline)\nand its sound and mixer changes (only here).");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(busy);
        if(ImGui::Button("New conversation")) { agent.reset({}); shownItems = 0; conversationStarted = false; }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("Cmd+Enter sends");
        if(!loadError.empty()) ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "%s", loadError.c_str());
    }

    // The whole conversation as text: what Copy all copies and Select text shows.
    std::string conversationText() const {
        using Kind = ofxOceanodeTimelineAssistant::ChatItem::Kind;
        std::string all;
        for(const auto& item : agent.chat()) {
            all += item.kind == Kind::User ? "> " : item.kind == Kind::Tool ? "  [tool] " : item.kind == Kind::Error ? "[error] " : "";
            all += item.text + "\n" + (item.kind == Kind::User || item.kind == Kind::Assistant ? "\n" : "");
        }
        return ofxOceanodeClipboard::validText(all);
    }
    void copyText(const std::string& text) {
        copyStatus = ofxOceanodeClipboard::setText(text) ? "Copied to the clipboard" : "The clipboard refused the copy";
        copyStatusFrame = ImGui::GetFrameCount();
    }

    void drawItem(const ofxOceanodeTimelineAssistant::ChatItem& item, size_t index) {
        using Kind = ofxOceanodeTimelineAssistant::ChatItem::Kind;
        switch(item.kind) {
            case Kind::User:
                ImGui::Spacing();
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.8f, 1.0f, 1.0f));
                ImGui::TextWrapped("> %s", item.text.c_str());
                ImGui::PopStyleColor();
                break;
            case Kind::Assistant: ImGui::TextWrapped("%s", item.text.c_str()); break;
            case Kind::Progress:
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.6f, 0.6f, 0.7f, 1.0f));
                ImGui::TextWrapped("%s", item.text.c_str());
                ImGui::PopStyleColor();
                break;
            case Kind::Tool: ImGui::TextDisabled("  %s", item.text.c_str()); break;
            case Kind::Error: ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "%s", item.text.c_str()); break;
            case Kind::Info: ImGui::TextDisabled("%s", item.text.c_str()); break;
        }
        // Right-click a message: copy it.
        ImGui::PushID(static_cast<int>(index));
        if(ImGui::BeginPopupContextItem("##messageMenu")) {
            if(ImGui::MenuItem("Copy this message")) copyText(ofxOceanodeClipboard::validText(item.text));
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }

    // What the assistant proposed to remember: accepted or dismissed here, never silently.
    void drawProposals(ofxOceanodeTimelineAssistant::Proposal::Kind kind) {
        using Kind = ofxOceanodeTimelineAssistant::Proposal::Kind;
        int shown = 0;
        for(size_t i = 0; i < hear.proposals.size();) {
            auto& proposal = hear.proposals[i];
            if(proposal.kind != kind) { ++i; continue; }
            if(shown++ == 0) ImGui::TextColored(ImVec4(0.95f, 0.8f, 0.35f, 1.0f), kind == Kind::Taste ? "The assistant proposes for your taste profile:" : "The assistant proposes these notes:");
            ImGui::PushID(static_cast<int>(i));
            ImGui::TextWrapped("%s%s", proposal.subject.empty() ? "" : (proposal.subject + ": ").c_str(), proposal.text.c_str());
            bool gone = false;
            if(ImGui::SmallButton("Accept")) {
                std::error_code error;
                if(kind == Kind::Taste) {
                    ensureTasteProfile();
                    std::ofstream file(tasteProfilePath(), std::ios::app);
                    file << "\n- " << proposal.text << "\n";
                    tasteLoaded = false;   // the editor reads the file again
                } else {
                    std::filesystem::create_directories(std::filesystem::path(learnedNotesPath()).parent_path(), error);
                    const bool fresh = !std::filesystem::exists(learnedNotesPath(), error);
                    std::ofstream file(learnedNotesPath(), std::ios::app);
                    if(fresh) file << "# Learned notes\n\nFacts the assistant found and the user accepted on this machine. Edit or delete freely.\n";
                    file << "\n- **" << (proposal.subject.empty() ? "General" : proposal.subject) << ":** " << proposal.text << "\n";
                    knowledgeFiles.clear();
                }
                gone = true;
            }
            ImGui::SameLine();
            if(ImGui::SmallButton("Dismiss")) gone = true;
            ImGui::PopID();
            if(gone) hear.proposals.erase(hear.proposals.begin() + static_cast<long>(i)); else ++i;
        }
        if(shown > 0) { ImGui::TextDisabled("Accepted lines apply from the next conversation."); ImGui::Separator(); }
    }

    void drawTaste() {
        if(!tasteLoaded) {
            ensureTasteProfile();
            tasteText = readFile(tasteProfilePath());
            tasteBuffer.assign(tasteText.begin(), tasteText.end());
            tasteBuffer.resize(tasteText.size() + 16384, '\0');
            tasteLoaded = true;
            tasteDirty = false;
        }
        drawProposals(ofxOceanodeTimelineAssistant::Proposal::Kind::Taste);
        ImGui::TextWrapped("What you have told the assistant about your taste. It reads this at the start of every conversation; "
                           "it overrides recipes where they disagree. Saved in %s.", tasteProfilePath().c_str());
        if(ImGui::InputTextMultiline("##composerTaste", tasteBuffer.data(), tasteBuffer.size(), ImVec2(-1, -ImGui::GetFrameHeightWithSpacing() * 1.5f)))
            tasteDirty = true;
        ImGui::BeginDisabled(!tasteDirty);
        if(ImGui::Button("Save")) {
            std::ofstream file(tasteProfilePath());
            file << std::string(tasteBuffer.data());
            tasteDirty = false;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if(ImGui::Button("Reload")) tasteLoaded = false;
        ImGui::SameLine();
        ImGui::TextDisabled("Applies from the next conversation.");
    }

    void drawKnowledge() {
        drawProposals(ofxOceanodeTimelineAssistant::Proposal::Kind::Note);
        if(knowledgeFiles.empty()) knowledgeFiles = collectKnowledge();
        ImGui::TextWrapped("Files read at the start of a conversation (with the instructions in %s/prompt.md). "
                           "They are defaults and engine facts; the model's own musical knowledge leads.", addonFolder().c_str());
        for(const auto& file : knowledgeFiles) {
            std::error_code error;
            const auto size = std::filesystem::file_size(file, error);
            ImGui::BulletText("%s  (%s)", std::filesystem::path(file).filename().string().c_str(),
                              error ? "missing" : (std::to_string(size / 1024 + 1) + " KB").c_str());
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", file.c_str());
        }
        ImGui::Spacing();
        ImGui::Text("Sample library: %s", library.isReady() ? (std::to_string(library.size()) + " files indexed").c_str() : "indexing...");
        if(ImGui::Button("Reload list")) knowledgeFiles = collectKnowledge();
    }
};
