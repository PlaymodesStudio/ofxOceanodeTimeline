//
//  ofxOceanodeTimelineControllerChannelPanel.inl
//  ofxOceanodeTimeline
//
//  A channel track's graph under the timeline: its instrument and effect
//  pads, the mixer strip, the Replace menu (docs/daw-channels-plan.md).
//  Part of ofxOceanodeTimelineControllerTimelines.cpp (it uses that file's includes and
//  helpers), included from it. Not compiled on its own.
//

// ---- Track graph (channel tracks; docs/daw-channels-plan.md) ----

const std::vector<ofxOceanodeTimelineAudioModel>& ofxOceanodeTimelineController::cachedAudioModels(ofxOceanodeContainer& canvas) {
    // Built again only when a list opens after half a minute closed (new
    // SynthDefs or macros by then), never on every opening: building it
    // walks every SynthDef and library macro.
    const int frame = ImGui::GetFrameCount();
    const float now = ofGetElapsedTimef();
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    if(provider != nullptr && (audioModelsCache.empty() || (frame - audioModelsFrame > 1 && now - audioModelsBuilt > 30.0f))) {
        audioModelsCache = provider->audioModels(canvas);
        audioModelsBuilt = now;
    }
    audioModelsFrame = frame;
    return audioModelsCache;
}

ofxOceanodeNodeModel* ofxOceanodeTimelineController::trackInstrumentNode(ofxOceanodeTimelineManager& timeline,
                                                                         const ofxOceanodeTimelineTrack& track) const {
    // (Asked by each track's meter, the panel and the menu: once a frame.)
    auto& self = const_cast<ofxOceanodeTimelineController&>(*this);
    const int frame = ImGui::GetCurrentContext() != nullptr ? ImGui::GetFrameCount() : -2;
    if(frame != instrumentNodesFrame) { self.instrumentNodesThisFrame.clear(); self.instrumentNodesFrame = frame; }
    const std::string key = std::to_string(reinterpret_cast<uintptr_t>(&track)) + track.id;
    if(const auto known = instrumentNodesThisFrame.find(key); known != instrumentNodesThisFrame.end()) return known->second;
    auto& memo = self.instrumentNodesThisFrame[key];
    memo = nullptr;
    if(auto* node = timeline.channelNode(track)) return memo = node;
    if(container == nullptr) return nullptr;
    for(const auto& group : track.noteGroups) {
        for(const auto* id : {&group.gateBindingId, &group.pitchBindingId}) {
            if(id->empty()) continue;
            for(const auto& binding : track.bindings) {
                if(binding.id != *id || binding.parameterPath.empty()) continue;
                if(auto* parameter = container->findTimelineParameter(binding.parameterPath))
                    if(auto* node = parameter->getNodeModel()) return memo = node;
            }
        }
    }
    return nullptr;
}

namespace {
// What a pad shows of a node: numbers, switches and lists a hand sets. Not
// audio ports, outputs, read-only values, nor the note inputs the timeline plays.
bool padParameter(ofxOceanodeAbstractParameter& parameter) {
    const auto flags = parameter.getFlags();
    if(flags & ofxOceanodeParameterFlags_ReadOnly) return false;
    if((flags & ofxOceanodeParameterFlags_DisableInConnection) && !(flags & ofxOceanodeParameterFlags_DisableOutConnection))
        return false; // an output
    const std::string type = parameter.valueType();
    if(type != typeid(float).name() && type != typeid(int).name() && type != typeid(bool).name() &&
       type != typeid(std::vector<float>).name() && type != typeid(std::vector<int>).name()) return false;
    static const std::set<std::string> notes = {"pitch", "gate", "velocity", "vel", "note", "midinote", "n chan", "on"};
    return notes.count(asciiLower(parameter.getName())) == 0;
}

// A search field and the provider's models, grouped by category (a flat,
// filtered list while searching): instruments, or effects. pick() is told
// which was chosen.
void pickAudioModel(const std::vector<ofxOceanodeTimelineAudioModel>& models, char* filterText, size_t filterSize,
                    bool effects, const std::function<void(const ofxOceanodeTimelineAudioModel&)>& pick) {
    using Role = ofxOceanodeTimelineAudioModel::Role;
    if(ImGui::IsWindowAppearing()) {
        filterText[0] = '\0';
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##modelFilter", effects ? "Search effects" : "Search", filterText, filterSize);
    const std::string filter = asciiLower(std::string(filterText));
    auto wanted = [&](const ofxOceanodeTimelineAudioModel& model) { return (model.role == Role::Effect) == effects; };
    auto item = [&](const ofxOceanodeTimelineAudioModel& model, bool withCategory) {
        std::string label = model.label;
        if(model.role == Role::Drum) label += "  (drum)";
        if(withCategory && !model.category.empty()) label += "  - " + model.category;
        if(ImGui::MenuItem((label + "##" + model.name).c_str())) pick(model);
    };
    bool any = false;
    if(!filter.empty()) {
        for(const auto& model : models) {
            if(!wanted(model)) continue;
            if(asciiLower(model.label).find(filter) == std::string::npos &&
               asciiLower(model.category).find(filter) == std::string::npos) continue;
            any = true;
            item(model, true);
        }
    } else {
        std::string category;
        bool started = false, open = false;
        for(const auto& model : models) {
            if(!wanted(model)) continue;
            any = true;
            if(!started || model.category != category) {
                if(open) ImGui::EndMenu();
                started = true;
                category = model.category;
                open = ImGui::BeginMenu(((category.empty() ? std::string("Other") : category) + "##modelCategory").c_str());
            }
            if(open) item(model, false);
        }
        if(open) ImGui::EndMenu();
    }
    if(!any) ImGui::TextDisabled(filter.empty() ? (effects ? "No effects are available." : "No instruments are available.")
                                                : (effects ? "No effect matches." : "No instrument matches."));
}

std::string padValueText(float value, float range, bool integer) {
    char text[32];
    if(integer) std::snprintf(text, sizeof(text), "%d", static_cast<int>(std::round(value)));
    else if(std::abs(range) >= 100.0f) std::snprintf(text, sizeof(text), "%.0f", value);
    else if(std::abs(range) >= 10.0f) std::snprintf(text, sizeof(text), "%.1f", value);
    else std::snprintf(text, sizeof(text), "%.2f", value);
    return text;
}
}

namespace {
// A macro's custom GUI (the optional custom GUI addon's panels inside it), as
// the canvas's "Show Custom GUI" offers it: a "GUI" button beside the pad's
// name (one panel: it toggles; several: a list), and items for its menu.
ofxOceanodeCustomGuiExtension* customGuiOf(ofxOceanodeNodeModel* node) {
    auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(node);
    auto inner = macro == nullptr ? nullptr : macro->getContainer();
    auto* gui = inner == nullptr ? nullptr : inner->getCustomGuiExtension();
    return gui != nullptr && !gui->panelWindows().empty() ? gui : nullptr;
}
void customGuiButton(ofxOceanodeNodeModel* node) {
    auto* gui = customGuiOf(node);
    if(gui == nullptr) return;
    const auto panels = gui->panelWindows();
    const bool anyOpen = std::any_of(panels.begin(), panels.end(), [](const auto& panel) { return panel.open; });
    ImGui::SameLine();
    if(anyOpen) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool clicked = ImGui::SmallButton("GUI##customGui");
    if(anyOpen) ImGui::PopStyleColor();
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip(panels.size() == 1 ? (panels.front().open ? "Hide its custom GUI" : "Show its custom GUI")
                                             : "Its custom GUI panels");
    if(clicked) {
        if(panels.size() == 1) gui->setPanelOpen(panels.front().id, !panels.front().open);
        else ImGui::OpenPopup("##customGuiPanels");
    }
    if(ImGui::BeginPopup("##customGuiPanels")) {
        for(const auto& panel : gui->panelWindows())
            if(ImGui::MenuItem(panel.name.c_str(), nullptr, panel.open)) gui->setPanelOpen(panel.id, !panel.open);
        ImGui::EndPopup();
    }
}
void customGuiMenuItems(ofxOceanodeNodeModel* node) {
    auto* gui = customGuiOf(node);
    if(gui == nullptr) return;
    const auto panels = gui->panelWindows();
    for(const auto& panel : panels) {
        const std::string label = panels.size() == 1 ? std::string("Show Custom GUI") : "Show Custom GUI: " + panel.name;
        if(ImGui::MenuItem(label.c_str(), nullptr, panel.open)) gui->setPanelOpen(panel.id, !panel.open);
    }
}

// A mixer strip's controls as knobs (and switches), side by side in a pad of
// two rows: through the provider, each automatable from its right-click menu.
void drawStripControls(ofxOceanodeTimelineAudioGraphProvider& provider, ofxOceanodeAutomationExtension* extension,
                       ofxOceanodeNodeModel& mixer, int kind, int index,
                       const std::vector<std::pair<std::string, std::string>>& controls, ImU32 accent,
                       float columnWidth, float rowHeight, float scale) {
    const ImVec2 base(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + 2.0f * scale);
    int shown = 0;
    for(const auto& [control, label] : controls) {
        ofxOceanodeTimelineAudioGraphProvider::StripControl now;
        if(!provider.stripControl(mixer, kind, index, control, now)) continue;
        ImGui::SetCursorScreenPos(ImVec2(base.x + static_cast<float>(shown / 2) * columnWidth,
                                         base.y + static_cast<float>(shown % 2) * rowHeight));
        ++shown;
        ImGui::PushID(control.c_str());
        if(now.toggle) {
            const bool on = now.value >= 0.5f;
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::PushStyleColor(ImGuiCol_Button, on ? ImGui::ColorConvertU32ToFloat4(accent) : ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
            if(ImGui::Button(on ? "On##b" : "Off##b", ImVec2(columnWidth - 6.0f * scale, 0.0f)))
                provider.setStripControl(mixer, kind, index, control, on ? 0.0f : 1.0f);
            ImGui::PopStyleColor();
            ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 2.0f * scale));
            ImGui::TextDisabled("%s", label.c_str());
        } else {
            float value = now.value;
            char text[32];
            std::snprintf(text, sizeof(text), std::abs(now.maximum - now.minimum) >= 10.0f ? "%.1f" : "%.2f", value);
            if(ofxOceanodeTimelineKnob::knob("##knob", value, now.minimum, now.maximum, now.reset, label.c_str(), text,
                                             false, false, false, accent))
                provider.setStripControl(mixer, kind, index, control, value);
        }
        if(ImGui::BeginPopupContextItem("##stripControlMenu")) {
            // (Made on demand, used at once: the mixer keeps it while a track binds it.)
            if(auto* parameter = provider.stripControlParameter(mixer, kind, index, control); parameter != nullptr && extension != nullptr)
                extension->drawParameterMenu(*parameter);
            else ImGui::TextDisabled("Not automatable.");
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if(shown == 0) ImGui::TextDisabled("Its strip is gone.");
}
}

void ofxOceanodeTimelineController::drawMixerTrackPanel(ofxOceanodeTimelineManager& timeline, const ofxOceanodeTimelineTrack& track,
                                                        float height) {
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    auto* mixer = timeline.mixerOf(track);
    if(provider == nullptr || mixer == nullptr) return;
    const int kind = ofxOceanodeTimelineManager::mixerKind(track);
    const float width = ImGui::GetContentRegionAvail().x;
    const float scale = ImGui::GetFontSize() / 13.0f;
    ImGui::BeginChild("##instrumentPanel", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar);
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + width, at.y + ImGui::GetFrameHeight() + 2.0f), IM_COL32(28, 28, 32, 255));
        ImGui::SetCursorScreenPos(ImVec2(at.x + 4.0f, at.y + 1.0f));
        if(ImGui::ArrowButton("##foldInstrumentPanel", channelPanelOpen ? ImGuiDir_Down : ImGuiDir_Right)) channelPanelOpen = !channelPanelOpen;
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        const char* what = kind == 1 ? "Group bus" : kind == 2 ? "Return" : "Master";
        ImGui::TextUnformatted((std::string(what) + ": " + track.name).c_str());
        if(!channelPanelOpen) { ImGui::EndChild(); return; }
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 4.0f));
    }
    const ImU32 accent = ImGui::ColorConvertFloat4ToU32(ImVec4(track.color.r / 255.0f, track.color.g / 255.0f, track.color.b / 255.0f, 1.0f));
    const float columnWidth = ofxOceanodeTimelineKnob::kWidth * scale, rowHeight = ofxOceanodeTimelineKnob::kHeight * scale;
    const float padHeight = ImGui::GetFrameHeight() + 4.0f * scale + 2.0f * rowHeight + 12.0f * scale;
    std::vector<std::pair<std::string, std::string>> controls;
    if(kind == 3) controls = {{"Level", "Level"}};
    else if(kind == 1) controls = {{"Level", "Level"}, {"Pan", "Pan"}};
    else controls = {{"Level", "Level"}, {"Pan", "Pan"}, {"Reverb", "Reverb"}, {"Reverb Mix", "Mix"},
                     {"Decay", "Decay"}, {"Size", "Size"}, {"Predelay", "Predelay"}};
    const int columns = static_cast<int>((controls.size() + 1) / 2);
    ImGui::BeginChild("##pad", ImVec2(std::max(150.0f * scale, columns * columnWidth + 14.0f * scale), padHeight), true,
                      ImGuiWindowFlags_NoScrollbar);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(kind == 1 ? "Bus" : kind == 2 ? "Return" : "Master");
    ImGui::SameLine();
    if(ImGui::SmallButton("Open mixer")) mixer->showNodeWindow();
    drawStripControls(*provider, container != nullptr ? container->getAutomationExtension() : nullptr, *mixer, kind,
                      timeline.mixerIndexOf(track), controls, accent, columnWidth, rowHeight, scale);
    ImGui::EndChild();
    ImGui::EndChild();
}

void ofxOceanodeTimelineController::drawReplaceMenu(ofxOceanodeTimelineManager& timeline, ofxOceanodeNodeModel& node, bool effect) {
    auto* host = node.getHostContainer();
    if(host == nullptr || ofxOceanodeTimelineAudioGraph::provider() == nullptr) return;
    if(ImGui::BeginMenu(effect ? "Replace effect" : "Replace instrument")) {
        pickAudioModel(cachedAudioModels(*host), channelFilter, sizeof(channelFilter), effect,
                       [&](const ofxOceanodeTimelineAudioModel& model) {
                           timeline.requestReplaceNode(node, model.name, model.label);
                           ImGui::CloseCurrentPopup();
                       });
        ImGui::EndMenu();
    }
    if(ImGui::IsItemHovered())
        ImGui::SetTooltip("Another in its place: its cables, the settings that share a name, and its automation move to it.");
}

float ofxOceanodeTimelineController::channelPanelHeight() const {
    const float scale = ImGui::GetFontSize() / 13.0f;
    const float bar = ImGui::GetFrameHeight() + 4.0f * scale;
    if(!channelPanelOpen) return bar;
    const float pad = ImGui::GetFrameHeight() + 4.0f * scale + 2.0f * ofxOceanodeTimelineKnob::kHeight * scale + 12.0f * scale;
    return bar + pad + ImGui::GetStyle().ScrollbarSize + 8.0f * scale;
}

void ofxOceanodeTimelineController::drawChannelPanel(ofxOceanodeTimelineManager& timeline, float height) {
    if(container == nullptr || channelPanelTrack.empty()) return;
    auto& sequence = scope(timeline);
    const ofxOceanodeTimelineTrack* track = timeline.getTrack(sequence, channelPanelTrack);
    if(track != nullptr && track->isMixerTrack()) {
        drawMixerTrackPanel(timeline, *track, height);
        return;
    }
    ofxOceanodeNodeModel* source = track != nullptr ? trackInstrumentNode(timeline, *track) : nullptr;
    if(source == nullptr) return;
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::BeginChild("##instrumentPanel", ImVec2(width, height), false, ImGuiWindowFlags_NoScrollbar);
    // Its header: fold or unfold, and whose it is.
    {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + width, at.y + ImGui::GetFrameHeight() + 2.0f),
                                                  IM_COL32(28, 28, 32, 255));
        ImGui::SetCursorScreenPos(ImVec2(at.x + 4.0f, at.y + 1.0f));
        if(ImGui::ArrowButton("##foldInstrumentPanel", channelPanelOpen ? ImGuiDir_Down : ImGuiDir_Right))
            channelPanelOpen = !channelPanelOpen;
        if(ImGui::IsItemHovered()) ImGui::SetTooltip(channelPanelOpen ? "Fold the track graph" : "Unfold the track graph");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(("Track graph: " + track->name).c_str());
        if(!channelPanelOpen) {
            ImGui::EndChild();
            return;
        }
        ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 4.0f));
    }
    // The pads, side by side, scrolling sideways.
    ImGui::BeginChild("##instrumentPads", ImVec2(0.0f, 0.0f), false, ImGuiWindowFlags_HorizontalScrollbar);
    auto* provider = ofxOceanodeTimelineAudioGraph::provider();
    const auto chain = provider != nullptr ? provider->channelChain(*source) : std::vector<ofxOceanodeNodeModel*>{source};
    auto* mixer = provider != nullptr ? timeline.channelMixerOf(*source) : nullptr;
    // The automated parameters (their knobs follow and can't be turned):
    // found again four times a second, or when the patch changes. (Only
    // asked for membership: a stale pointer in it is never followed.)
    {
        const uint64_t revision = container != nullptr ? container->getCanvasHistoryRevision() : 0;
        if(ImGui::GetFrameCount() - boundParametersFrame >= 15 || revision != boundParametersRevision) {
            boundParameters.clear();
            timeline.collectBoundParameters(boundParameters);
            boundParametersFrame = ImGui::GetFrameCount();
            boundParametersRevision = revision;
        }
    }
    const auto& bound = boundParameters;
    const ImU32 accent = ImGui::ColorConvertFloat4ToU32(ImVec4(track->color.r / 255.0f, track->color.g / 255.0f,
                                                               track->color.b / 255.0f, 1.0f));
    const float scale = ImGui::GetFontSize() / 13.0f;
    const float columnWidth = ofxOceanodeTimelineKnob::kWidth * scale, rowHeight = ofxOceanodeTimelineKnob::kHeight * scale;
    const float headerHeight = ImGui::GetFrameHeight() + 4.0f * scale;
    const float padHeight = headerHeight + 2.0f * rowHeight + 12.0f * scale;
    auto* extension = container->getAutomationExtension();
    auto& io = ImGui::GetIO();

    const auto shownRef = scopeRef();
    const std::string trackId = track->id;
    const bool channel = track->isChannelTrack();
    // One control of a pad, in a column-wide cell. macroControl: a pin of the
    // track's macro (the Macro pad), renamed and removed from its menu.
    // like: what the pin drives, whose list or range it takes when its own
    // has none (a Dropdown router's pin: no labels, a 0..INT_MAX range).
    auto control = [&](ofxOceanodeAbstractParameter& parameter, bool macroControl, ofxOceanodeAbstractParameter* like) {
        const std::string name = parameter.getName();
        const std::string type = parameter.valueType();
        const bool driven = bound.count(&parameter) > 0 || parameter.hasInConnection();
        ImGui::PushID(name.c_str());
        bool typeValue = false;
        if(type == typeid(bool).name()) {
            auto& p = parameter.cast<bool>().getParameter();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::BeginDisabled(driven);
            ImGui::PushStyleColor(ImGuiCol_Button, p.get() ? ImGui::ColorConvertU32ToFloat4(accent) : ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
            if(ImGui::Button((p.get() ? "On##b" : "Off##b"), ImVec2(columnWidth - 6.0f * scale, 0.0f))) p.set(!p.get());
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 2.0f * scale));
            ImGui::PushClipRect(ImGui::GetCursorScreenPos(), ImVec2(at.x + columnWidth, at.y + rowHeight), true);
            ImGui::TextDisabled("%s", name.c_str());
            ImGui::PopClipRect();
        } else if(type == typeid(int).name() &&
                  (!parameter.getDropdownOptions().empty() || (like != nullptr && !like->getDropdownOptions().empty()))) {
            auto& p = parameter.cast<int>().getParameter();
            const auto options = !parameter.getDropdownOptions().empty() ? parameter.getDropdownOptions() : like->getDropdownOptions();
            const int current = ofClamp(p.get(), 0, static_cast<int>(options.size()) - 1);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::BeginDisabled(driven);
            ImGui::SetNextItemWidth(columnWidth - 6.0f * scale);
            if(ImGui::BeginCombo("##list", options[current].c_str(), ImGuiComboFlags_NoArrowButton)) {
                for(int i = 0; i < static_cast<int>(options.size()); ++i)
                    if(ImGui::Selectable(options[i].c_str(), i == current)) p.set(i);
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s: %s", name.c_str(), options[current].c_str());
            ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + ImGui::GetFrameHeight() + 2.0f * scale));
            ImGui::PushClipRect(ImGui::GetCursorScreenPos(), ImVec2(at.x + columnWidth, at.y + rowHeight), true);
            ImGui::TextDisabled("%s", name.c_str());
            ImGui::PopClipRect();
        } else {
            // A number, or a vector of them (turned as one: every entry takes the value).
            float value = 0.0f, lo = 0.0f, hi = 1.0f, reset = 0.0f;
            bool integer = false, mixed = false;
            std::function<void(float)> apply;
            if(type == typeid(float).name()) {
                auto& o = parameter.cast<float>();
                auto& p = o.getParameter();
                value = p.get(); lo = p.getMin(); hi = p.getMax(); reset = o.getDefaultValue();
                apply = [&p](float v) { p.set(v); };
            } else if(type == typeid(int).name()) {
                auto& o = parameter.cast<int>();
                auto& p = o.getParameter();
                value = static_cast<float>(p.get()); lo = static_cast<float>(p.getMin()); hi = static_cast<float>(p.getMax());
                reset = static_cast<float>(o.getDefaultValue());
                integer = true;
                // An unbounded pin: the range of the int it drives.
                if(like != nullptr && hi - lo > 100000.0f && like->valueType() == typeid(int).name()) {
                    auto& target = like->cast<int>().getParameter();
                    lo = static_cast<float>(target.getMin());
                    hi = static_cast<float>(target.getMax());
                    reset = std::clamp(reset, lo, hi);
                }
                apply = [&p](float v) { p.set(static_cast<int>(std::round(v))); };
            } else if(type == typeid(std::vector<float>).name()) {
                auto& o = parameter.cast<std::vector<float>>();
                auto& p = o.getParameter();
                const auto values = p.get();
                value = values.empty() ? 0.0f : values.front();
                for(float v : values) if(v != value) mixed = true;
                lo = p.getMin().empty() ? 0.0f : p.getMin().front();
                hi = p.getMax().empty() ? 1.0f : p.getMax().front();
                const auto defaults = o.getDefaultValue();
                reset = defaults.empty() ? lo : defaults.front();
                apply = [&p](float v) {
                    auto values = p.get();
                    if(values.empty()) values.push_back(v);
                    for(auto& entry : values) entry = v;
                    p.set(values);
                };
            } else {
                auto& o = parameter.cast<std::vector<int>>();
                auto& p = o.getParameter();
                const auto values = p.get();
                value = values.empty() ? 0.0f : static_cast<float>(values.front());
                for(int v : values) if(static_cast<float>(v) != value) mixed = true;
                lo = p.getMin().empty() ? 0.0f : static_cast<float>(p.getMin().front());
                hi = p.getMax().empty() ? 1.0f : static_cast<float>(p.getMax().front());
                const auto defaults = o.getDefaultValue();
                reset = defaults.empty() ? lo : static_cast<float>(defaults.front());
                integer = true;
                apply = [&p](float v) {
                    auto values = p.get();
                    if(values.empty()) values.push_back(0);
                    for(auto& entry : values) entry = static_cast<int>(std::round(v));
                    p.set(values);
                };
            }
            if(ofxOceanodeTimelineKnob::knob("##knob", value, lo, hi, reset, name.c_str(),
                                             padValueText(value, hi - lo, integer), integer, mixed, driven, accent))
                apply(value);
            typeValue = !driven && ImGui::IsItemClicked() && (io.KeySuper || io.KeyCtrl);
            if(typeValue) ImGui::OpenPopup("##typeValue");
            if(ImGui::BeginPopup("##typeValue")) {
                // (InputFloat takes no EnterReturnsTrue (it asserts): the typed
                // number is kept apart, then applied when the field is left
                // with an edit, by Enter or a click outside.)
                ImGuiStorage* storage = ImGui::GetStateStorage();
                const ImGuiID typedKey = ImGui::GetID("##typedValue");
                if(ImGui::IsWindowAppearing()) {
                    storage->SetFloat(typedKey, value);
                    ImGui::SetKeyboardFocusHere();
                }
                float typed = storage->GetFloat(typedKey, value);
                ImGui::SetNextItemWidth(90.0f * scale);
                if(ImGui::InputFloat("##typed", &typed, 0.0f, 0.0f, integer ? "%.0f" : "%.3f"))
                    storage->SetFloat(typedKey, typed);
                if(ImGui::IsItemDeactivatedAfterEdit()) {
                    apply(ofClamp(integer ? std::round(typed) : typed, lo, hi));
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        }
        // The parameter's own menu (Add to Timeline, ...), as on the canvas;
        // above it, the macro control's own items.
        if(ImGui::BeginPopupContextItem("##parameterMenu")) {
            if(macroControl) {
                if(ImGui::BeginMenu("Rename")) {
                    if(ImGui::IsWindowAppearing()) {
                        std::snprintf(macroControlName, sizeof(macroControlName), "%s", name.c_str());
                        ImGui::SetKeyboardFocusHere();
                    }
                    ImGui::SetNextItemWidth(160.0f * scale);
                    if(ImGui::InputText("##macroControlName", macroControlName, sizeof(macroControlName),
                                        ImGuiInputTextFlags_EnterReturnsTrue)) {
                        timeline.requestRenameMacroControl(parameter, macroControlName);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::TextDisabled("Enter to rename; its automation follows.");
                    ImGui::EndMenu();
                }
                if(ImGui::MenuItem("Remove")) timeline.requestRemoveMacroControl(parameter);
                if(ImGui::IsItemHovered())
                    ImGui::SetTooltip("What it drives keeps its value and takes its automation back.");
                ImGui::Separator();
            } else if(channel) {
                const bool cabled = parameter.hasInConnection();
                ImGui::BeginDisabled(cabled);
                if(ImGui::MenuItem("Add to macro controls")) timeline.requestMacroControl(shownRef, trackId, parameter);
                ImGui::EndDisabled();
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip(cabled ? "A cable sets it already."
                                             : "A knob on the track's Macro pad (a router in its macro) drives it; its automation moves there.");
                ImGui::Separator();
            }
            if(extension != nullptr) extension->drawParameterMenu(parameter);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    };

    // chainIndex: its place in the chain (-1: not in it). An effect's name
    // drags it; dropped on a pad, it goes right after that pad.
    auto pad = [&](ofxOceanodeNodeModel& node, bool removable, int chainIndex) {
        std::vector<ofxOceanodeAbstractParameter*> controls, every;
        ofxOceanodeAbstractParameter* on = nullptr;
        for(auto& entry : node.getParameterGroup()) {
            auto* parameter = dynamic_cast<ofxOceanodeAbstractParameter*>(entry.get());
            if(parameter == nullptr) continue;
            if(asciiLower(parameter->getName()) == "on" && parameter->valueType() == typeid(bool).name()) on = parameter;
            if(padParameter(*parameter)) every.push_back(parameter);
        }
        // The controls chosen for it (all, until some are), and whether it is folded.
        const std::string padKey = node.getParameterGroup().getEscapedName();
        const auto chosenIt = track->padControls.find(padKey);
        const std::vector<std::string>* chosen = chosenIt == track->padControls.end() || chosenIt->second.empty() ? nullptr : &chosenIt->second;
        for(auto* parameter : every)
            if(chosen == nullptr || std::find(chosen->begin(), chosen->end(), parameter->getName()) != chosen->end())
                controls.push_back(parameter);
        const bool folded = std::find(track->foldedPads.begin(), track->foldedPads.end(), padKey) != track->foldedPads.end();
        auto editTrack = [&]() -> ofxOceanodeTimelineTrack* {
            timeline.beginTimelineEdit(sequence);
            return timeline.getTrack(sequence, track->id);
        };
        // A node with an editor window of its own (box synths): that window
        // holds its controls; the pad opens it.
        const bool ownWindow = node.canShowNodeWindow();
        const int columns = ownWindow || folded ? 0 : static_cast<int>((controls.size() + 1) / 2);
        const float width = folded ? 120.0f * scale : std::max(150.0f * scale, columns * columnWidth + 14.0f * scale);
        ImGui::PushID(&node);
        ImGui::BeginChild("##pad", ImVec2(width, padHeight), true, ImGuiWindowFlags_NoScrollbar);
        // Its title bar: a soft wash of the track's colour; right-click for its menu.
        const ImVec2 barMin = ImGui::GetWindowPos();
        const ImVec2 barMax(barMin.x + width, barMin.y + ImGui::GetStyle().WindowPadding.y + ImGui::GetFrameHeight() + 1.0f * scale);
        {
            ImVec4 wash = ImGui::ColorConvertU32ToFloat4(accent);
            wash.w = 0.22f;
            ImGui::GetWindowDrawList()->AddRectFilled(barMin, barMax, ImGui::ColorConvertFloat4ToU32(wash),
                                                      ImGui::GetStyle().ChildRounding, ImDrawFlags_RoundCornersTop);
        }
        const bool enabledNow = on == nullptr || on->cast<bool>().getParameter().get();
        if(ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
           ImGui::IsMouseHoveringRect(barMin, barMax) && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
            ImGui::OpenPopup("##padMenu");
        if(ImGui::BeginPopup("##padMenu")) {
            const bool instrument = chainIndex == 0;
            const bool effect = removable && chainIndex > 0;
            auto* host = node.getHostContainer();
            if((instrument || effect) && host != nullptr) {
                drawReplaceMenu(timeline, node, effect);
            }
            if(ImGui::MenuItem("Show in canvas") && host != nullptr) {
                const auto& byName = host->getParameterGroupNodesMap();
                const auto found = byName.find(node.getParameterGroup().getEscapedName());
                if(found != byName.end() && found->second != nullptr) host->showNodeInCanvas(*found->second);
            }
            if(node.canShowNodeWindow() && ImGui::MenuItem("Open editor")) node.showNodeWindow();
            customGuiMenuItems(&node);
            // Folded to its title; and which of its controls the pad shows.
            if(ImGui::MenuItem(folded ? "Unfold" : "Fold")) {
                if(auto* edited = editTrack()) {
                    auto& list = edited->foldedPads;
                    if(folded) list.erase(std::remove(list.begin(), list.end(), padKey), list.end());
                    else list.push_back(padKey);
                }
            }
            if(!ownWindow && !every.empty() && ImGui::BeginMenu("Choose controls")) {
                if(ImGui::MenuItem("All of them", nullptr, chosen == nullptr))
                    if(auto* edited = editTrack()) edited->padControls.erase(padKey);
                ImGui::Separator();
                for(auto* parameter : every) {
                    const bool shown = chosen == nullptr || std::find(chosen->begin(), chosen->end(), parameter->getName()) != chosen->end();
                    if(ImGui::MenuItem(parameter->getName().c_str(), nullptr, shown)) {
                        if(auto* edited = editTrack()) {
                            // From "all": every one but this; else this one in or out.
                            auto list = chosen != nullptr ? *chosen : std::vector<std::string>();
                            if(chosen == nullptr) for(auto* p : every) list.push_back(p->getName());
                            if(shown) list.erase(std::remove(list.begin(), list.end(), parameter->getName()), list.end());
                            else list.push_back(parameter->getName());
                            if(list.size() == every.size() || list.empty()) edited->padControls.erase(padKey);
                            else edited->padControls[padKey] = list;
                        }
                    }
                }
                ImGui::EndMenu();
            }
            if(on != nullptr) {
                if(ImGui::MenuItem(chainIndex > 0 ? "Bypass" : "Off", nullptr, !enabledNow))
                    on->cast<bool>().getParameter().set(!enabledNow);
            }
            if(removable) {
                ImGui::Separator();
                if(ImGui::MenuItem("Remove")) timeline.requestRemoveEffect(node);
            }
            ImGui::EndPopup();
        }
        ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y - 1.0f * scale));
        if(on != nullptr) {
            auto& p = on->cast<bool>().getParameter();
            bool enabled = p.get();
            if(ImGui::Checkbox("##on", &enabled)) p.set(enabled);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip(enabled ? "On: click to switch it off (an effect then passes its input through)"
                                                                 : "Off: click to switch it on");
            ImGui::SameLine(0.0f, 4.0f * scale);
        }
        ImGui::AlignTextToFramePadding();
        std::string label = node.getParameterGroup().getName();
        if(label.rfind("SC ", 0) == 0) label = label.substr(3);
        ImGui::TextUnformatted(label.c_str());
        if(removable && chainIndex > 0 && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            ImGui::SetDragDropPayload("TIMELINE_CHAIN_EFFECT", &chainIndex, sizeof(int));
            ImGui::Text("Move %s: drop it on the pad it goes after", label.c_str());
            ImGui::EndDragDropSource();
        }
        if(ImGui::IsItemHovered() && !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            ImGui::SetTooltip(removable ? "Drag by its name to move it in the chain; right-click for replace, bypass, remove..."
                                        : "Right-click for replace, show in canvas...");
        // A macro with a custom GUI (a library macro as the synth or an effect).
        customGuiButton(&node);
        if(removable) {
            ImGui::SameLine();
            if(ImGui::SmallButton("x##removeEffect")) timeline.requestRemoveEffect(node);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this effect: what feeds it then feeds what it fed.");
        }
        if(folded) {
            ImGui::Spacing();
            if(ImGui::SmallButton("Unfold##unfoldPad"))
                if(auto* edited = editTrack())
                    edited->foldedPads.erase(std::remove(edited->foldedPads.begin(), edited->foldedPads.end(), padKey), edited->foldedPads.end());
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Show its controls (folded from its title's right-click menu)");
        } else if(ownWindow) {
            ImGui::SameLine();
            if(ImGui::SmallButton("Edit")) node.showNodeWindow();
            ImGui::Spacing();
            ImGui::TextDisabled("Its own window holds\nits controls.");
            if(ImGui::Button("Open editor", ImVec2(-1.0f, 0.0f))) node.showNodeWindow();
        } else if(controls.empty()) {
            ImGui::TextDisabled("Nothing to set.");
        } else {
            const ImVec2 base(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + 2.0f * scale);
            for(size_t i = 0; i < controls.size(); ++i) {
                ImGui::SetCursorScreenPos(ImVec2(base.x + static_cast<float>(i / 2) * columnWidth,
                                                 base.y + static_cast<float>(i % 2) * rowHeight));
                control(*controls[i], false, nullptr);
            }
        }
        ImGui::EndChild();
        // A dragged effect dropped here takes this pad's place: dragged left,
        // it goes before the pad (after the one before it); dragged right,
        // after it. On the synth's pad: the first effect.
        if(chainIndex >= 0 && ImGui::BeginDragDropTarget()) {
            if(const auto* payload = ImGui::AcceptDragDropPayload("TIMELINE_CHAIN_EFFECT")) {
                const int from = *static_cast<const int*>(payload->Data);
                if(from > 0 && from < static_cast<int>(chain.size()) && from != chainIndex && chain[from] != nullptr) {
                    const int after = from > chainIndex ? std::max(0, chainIndex - 1) : chainIndex;
                    if(chain[after] != nullptr && after != from) timeline.requestMoveEffect(*chain[from], *chain[after]);
                }
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::PopID();
    };

    // Between two pads (and before the mixer): "+", an effect after the pad on its left.
    auto insertAfter = [&](ofxOceanodeNodeModel& after) {
        ImGui::SameLine(0.0f, 3.0f * scale);
        const float y = ImGui::GetCursorPosY();
        ImGui::SetCursorPosY(y + padHeight * 0.5f - ImGui::GetFrameHeight() * 0.5f);
        ImGui::PushID(&after);
        if(ImGui::Button("+##insertEffect", ImVec2(ImGui::GetFrameHeight(), 0.0f))) {
            channelFilter[0] = '\0';
            ImGui::OpenPopup("##effectMenu");
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Add an effect here");
        if(ImGui::BeginPopup("##effectMenu")) {
            if(auto* host = source->getHostContainer())
                pickAudioModel(cachedAudioModels(*host), channelFilter, sizeof(channelFilter), true,
                               [&](const ofxOceanodeTimelineAudioModel& model) {
                                   timeline.requestInsertEffect(after, model.name);
                                   ImGui::CloseCurrentPopup();
                               });
            ImGui::EndPopup();
        }
        ImGui::PopID();
        ImGui::SameLine(0.0f, 3.0f * scale);
        ImGui::SetCursorPosY(y);
    };
    const float top = ImGui::GetCursorPosY();
    // The Macro pad, first: the track macro's controls (routers), and its menu.
    if(channel) {
        auto* macro = timeline.trackMacro(*track);
        const auto controls = macro != nullptr ? timeline.macroControls(*macro) : std::vector<ofxOceanodeTimelineManager::MacroControl>{};
        const int columns = static_cast<int>((controls.size() + 1) / 2);
        const float width = std::max(150.0f * scale, columns * columnWidth + 14.0f * scale);
        ImGui::SetCursorPosY(top);
        ImGui::PushID("##macroPad");
        ImGui::BeginChild("##pad", ImVec2(width, padHeight), true, ImGuiWindowFlags_NoScrollbar);
        const ImVec2 barMin = ImGui::GetWindowPos();
        const ImVec2 barMax(barMin.x + width, barMin.y + ImGui::GetStyle().WindowPadding.y + ImGui::GetFrameHeight() + 1.0f * scale);
        {
            ImVec4 wash = ImGui::ColorConvertU32ToFloat4(accent);
            wash.w = 0.45f;
            ImGui::GetWindowDrawList()->AddRectFilled(barMin, barMax, ImGui::ColorConvertFloat4ToU32(wash),
                                                      ImGui::GetStyle().ChildRounding, ImDrawFlags_RoundCornersTop);
        }
        if(ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
           ImGui::IsMouseHoveringRect(barMin, barMax) && ImGui::IsMouseReleased(ImGuiMouseButton_Right))
            ImGui::OpenPopup("##macroPadMenu");
        if(ImGui::BeginPopup("##macroPadMenu")) {
            customGuiMenuItems(macro);
            {
                // The chance controls the timeline reads (ofxOceanodeTimelineChanceControls.h).
                bool all = macro != nullptr;
                if(macro != nullptr) {
                    std::set<std::string> names;
                    for(const auto& existing : controls) if(existing.pin != nullptr) names.insert(existing.pin->getName());
                    for(const char* name : {"Chance", "Level Chance", "Relation", "Clip Chance"}) all = all && names.count(name) > 0;
                }
                if(ImGui::MenuItem("Add chance controls", nullptr, false, !all)) timeline.requestChanceControls(shownRef, track->id);
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("Four knobs the timeline reads as it plays, 1 = as written:\n"
                                      "Chance: the chance of every note of this track.\n"
                                      "Level Chance: the chance of its other lanes (a level held at 1 or at 0 for a clip)\n"
                                      "and of a Random generator's level shape.\n"
                                      "Relation: how much its lanes' Relations take away.\n"
                                      "Clip Chance: the chance each clip of this track plays at all (a chance per phrase).\n"
                                      "They take cables and automation like any macro control.");
            }
            if(ImGui::MenuItem("Save track graph as macro...")) openSaveTrackMacro = true;
            if(ImGui::IsItemHovered())
                ImGui::SetTooltip("Into the Macro library (Macros/AUDIO): its macro controls become the saved macro's inputs. "
                                  "+ Track > Instrument > Macros makes it again.");
            if(macro != nullptr && ImGui::MenuItem("Show macro in canvas"))
                if(auto* outer = macro->getHostContainer()) {
                    const auto& byName = outer->getParameterGroupNodesMap();
                    const auto found = byName.find(macro->getParameterGroup().getEscapedName());
                    if(found != byName.end() && found->second != nullptr) outer->showNodeInCanvas(*found->second);
                }
            ImGui::EndPopup();
        }
        ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y - 1.0f * scale));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Macro");
        if(ImGui::IsItemHovered())
            ImGui::SetTooltip("The track's macro controls. Right-click a knob on another pad: Add to macro controls. "
                              "Right-click this title to save the track's graph as a macro.");
        // The track macro's custom GUI (a library macro with one, loaded as a track).
        customGuiButton(macro);
        if(controls.empty()) {
            ImGui::TextDisabled("No controls yet:\nright-click a knob,\nAdd to macro controls.");
        } else {
            const ImVec2 base(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + 2.0f * scale);
            for(size_t i = 0; i < controls.size(); ++i) {
                ImGui::SetCursorScreenPos(ImVec2(base.x + static_cast<float>(i / 2) * columnWidth,
                                                 base.y + static_cast<float>(i % 2) * rowHeight));
                control(*controls[i].pin, true, controls[i].drives.empty() ? nullptr : controls[i].drives.front());
                if(controls[i].drives.empty() && ImGui::IsItemHovered()) {
                    const std::string name = controls[i].pin->getName();
                    if(ofxOceanodeTimelineManager::isChanceControlName(name))
                        ImGui::SetTooltip("%s", name == "Chance" ? "The chance of every note of this track (1: as written). Read by the timeline as it plays."
                                              : name == "Level Chance" ? "The chance of this track's level lanes (held at 1 or at 0 for a clip) and of its generator's level shape (1: as written)."
                                              : name == "Clip Chance" ? "The chance each clip of this track plays at all, notes and other lanes together (1: as set on each clip). A chance per phrase."
                                              : "How much of the notes' chance this track's Relations can take (1: as set on each lane).");
                    else ImGui::SetTooltip("%s drives nothing now (its node was removed or replaced).", name.c_str());
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::SameLine(0.0f, 6.0f * scale);
    }
    // The node the roll plays, when it is not the synth (a Piano Roll node
    // the notes go through first): its pad leads.
    ofxOceanodeNodeModel* played = nullptr;
    for(const auto& group : track->noteGroups) {
        for(const auto& binding : track->bindings)
            if(binding.id == group.gateBindingId && !binding.parameterPath.empty())
                if(auto* parameter = container->findTimelineParameter(binding.parameterPath)) played = parameter->getNodeModel();
        if(played != nullptr) break;
    }
    if(played != nullptr && played != source && std::find(chain.begin(), chain.end(), played) == chain.end()) {
        ImGui::SetCursorPosY(top);
        pad(*played, false, -1);
        ImGui::SameLine(0.0f, 3.0f * scale);
        ImGui::SetCursorPosY(top + padHeight * 0.5f - ImGui::GetFontSize() * 0.5f);
        ImGui::TextDisabled(">");
        ImGui::SameLine(0.0f, 3.0f * scale);
    }
    for(size_t i = 0; i < chain.size(); ++i) {
        if(chain[i] == nullptr) continue;
        ImGui::SetCursorPosY(top);
        pad(*chain[i], i > 0, static_cast<int>(i));
        insertAfter(*chain[i]);
    }
    // A path that splits or merges on the way (patched by hand): the pads
    // above are the line the timeline can see; the rest is on the canvas.
    if(provider != nullptr && !provider->channelPathPlain(*source)) {
        ImGui::SetCursorPosY(top);
        ImGui::BeginChild("##handPatchedPad", ImVec2(140.0f * scale, padHeight), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Patched by hand");
        ImGui::TextDisabled("Its path splits or\nmerges: reorder it\non the canvas.");
        if(ImGui::Button("Show in canvas", ImVec2(-1.0f, 0.0f)))
            if(auto* host = source->getHostContainer()) {
                const auto& byName = host->getParameterGroupNodesMap();
                const auto found = byName.find(source->getParameterGroup().getEscapedName());
                if(found != byName.end() && found->second != nullptr) host->showNodeInCanvas(*found->second);
            }
        ImGui::EndChild();
        ImGui::SameLine(0.0f, 3.0f * scale);
    }
    if(mixer != nullptr) {
        ImGui::SetCursorPosY(top);
        ImGui::PushID(mixer);
        // Its strip: level, pan and a send to each return (the return tracks' names).
        const int strip = provider != nullptr ? timeline.channelStripOf(*source) : -1;
        std::vector<std::pair<std::string, std::string>> stripControls = {{"Level", "Level"}, {"Pan", "Pan"}};
        if(strip >= 0)
            for(const auto& [index, name] : timeline.returnsFor(*track))
                stripControls.emplace_back("Send " + std::to_string(index + 1), "> " + name);
        const int stripColumns = static_cast<int>((stripControls.size() + 1) / 2);
        ImGui::BeginChild("##mixerPad", ImVec2(std::max(120.0f * scale, stripColumns * columnWidth + 14.0f * scale), padHeight), true,
                          ImGuiWindowFlags_NoScrollbar);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Mixer");
        ImGui::SameLine();
        if(ImGui::SmallButton("Open")) mixer->showNodeWindow();
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Its strip in the Mixer Pro window: EQ, inserts, sidechain...");
        if(strip >= 0 && provider != nullptr)
            drawStripControls(*provider, extension, *mixer, 0, strip, stripControls, accent, columnWidth, rowHeight, scale);
        else ImGui::TextDisabled("Its sound reaches\nno strip.");
        ImGui::EndChild();
        ImGui::PopID();
    }
    // The last "+" leaves the cursor moved back up with nothing after it (as
    // when the chain reaches no mixer, e.g. rewired by hand): ImGui wants an
    // item there before the row closes.
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    // Right-click on the row's empty space: the track's graph on the canvas.
    if(ImGui::BeginPopupContextWindow("##instrumentPadsMenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        if(ImGui::MenuItem("View graph on canvas")) {
            // A graph in a macro of its own (the notes' node and the mixer
            // outside it): that macro, its notes and its mixer, on their canvas.
            auto* inside = source->getHostContainer();
            auto* outer = played != nullptr ? played->getHostContainer() : nullptr;
            if(inside != nullptr && outer != nullptr && outer != inside) {
                std::vector<ofxOceanodeNode*> nodes;
                for(auto* node : outer->getAllModules()) {
                    auto& model = node->getNodeModel();
                    auto* macro = dynamic_cast<ofxOceanodeNodeMacro*>(&model);
                    if(&model == played || &model == mixer || (macro != nullptr && macro->getContainer().get() == inside))
                        nodes.push_back(node);
                }
                if(!nodes.empty()) outer->showNodesInCanvas(nodes);
            } else if(auto* host = inside) {
                std::vector<ofxOceanodeNodeModel*> models(chain.begin(), chain.end());
                if(played != nullptr) models.push_back(played);
                if(mixer != nullptr) models.push_back(mixer);
                std::vector<ofxOceanodeNode*> nodes;
                const auto& byName = host->getParameterGroupNodesMap();
                for(auto* model : models) {
                    if(model == nullptr || model->getHostContainer() != host) continue;
                    const auto found = byName.find(model->getParameterGroup().getEscapedName());
                    if(found != byName.end() && found->second != nullptr) nodes.push_back(found->second);
                }
                if(!nodes.empty()) host->showNodesInCanvas(nodes);
            }
        }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Selects this track's nodes (its notes, synth, effects and mixer) and centres the canvas on them");
        if(channel && ImGui::MenuItem("Save track graph as macro...")) openSaveTrackMacro = true;
        ImGui::EndPopup();
    }
    if(std::exchange(openSaveTrackMacro, false)) {
        std::snprintf(trackMacroName, sizeof(trackMacroName), "%s", track->name.c_str());
        trackMacroOverwrite = false;
        ImGui::OpenPopup("##saveTrackMacro");
    }
    if(ImGui::BeginPopup("##saveTrackMacro")) {
        ImGui::TextUnformatted("Save track graph as macro");
        ImGui::TextDisabled("Into the Macro library, Macros/AUDIO. Its macro controls\n"
                            "become the macro's inputs; the track then uses it.");
        if(ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(240.0f * scale);
        const bool enter = ImGui::InputText("##trackMacroName", trackMacroName, sizeof(trackMacroName),
                                            ImGuiInputTextFlags_EnterReturnsTrue);
        const std::string wanted = ofTrim(std::string(trackMacroName));
        const bool exists = !wanted.empty() && ofDirectory::doesDirectoryExist(ofxOceanodeTimelineManager::trackMacroLibraryPath(wanted));
        if(exists) ImGui::Checkbox("Replace the one with this name", &trackMacroOverwrite);
        ImGui::BeginDisabled(wanted.empty() || (exists && !trackMacroOverwrite));
        if(ImGui::Button("Save") || (enter && !wanted.empty() && (!exists || trackMacroOverwrite))) {
            timeline.requestSaveTrackMacro(shownRef, trackId, wanted, exists && trackMacroOverwrite);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if(ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    ImGui::EndChild();
}
