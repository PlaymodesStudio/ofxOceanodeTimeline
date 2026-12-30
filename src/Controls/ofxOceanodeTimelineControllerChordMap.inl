//
//  ofxOceanodeTimelineControllerChordMap.inl
//  ofxOceanodeTimeline
//
//  The chord map window: chords to find by ear, and its pool.
//  Part of ofxOceanodeTimelineControllerTimelines.cpp (it uses that file's includes and
//  helpers), included from it. Not compiled on its own.
//

// The chord map: the chords near a centre one, in three rings (the key's,
// its colours, moves from the centre), each placed by its root round the
// circle of fifths (the key's tonic at the top, the dominant side to the
// right). Click: hear; double-click: write at the cursor and go there;
// right-click: go there without writing.
void ofxOceanodeTimelineController::drawChordMap(ofxOceanodeTimelineManager& timeline, double writeBeat, double bar) {
    namespace theory = ofxOceanodeTimelineHarmonyTheory;
    auto& sequence = scope(timeline);
    auto& harmony = sequence.harmony;
    const float scale = ImGui::GetFontSize() / 13.0f;
    auto edit = [&]() { timeline.beginTimelineEdit(sequence); };   // (closed by the editor's gesture)
    // Another timeline shown: start over.
    if(chordMapOf != &harmony) {
        chordMapOf = &harmony;
        chordMapHasCentre = false;
        chordMapCursor = -1.0;
        chordMapBass = -1;
        chordMapSeenSelection.clear();
    }
    static const char* stepNames[] = {"1 beat", "1/2 bar", "1 bar", "2 bars"};
    chordMapStep = std::clamp(chordMapStep, 0, 3);
    const double step = chordMapStep == 0 ? 1.0 : chordMapStep == 1 ? bar * 0.5 : chordMapStep == 2 ? bar : bar * 2.0;
    // A chord selected on the track (the last of a selection) becomes the
    // centre, the cursor after it.
    if(harmonySelectionOf == &harmony && harmonySelection != chordMapSeenSelection) {
        chordMapSeenSelection = harmonySelection;
        if(!harmonySelection.empty()) {
            const double last = *std::max_element(harmonySelection.begin(), harmonySelection.end());
            for(const auto& c : harmony.chords)
                if(std::abs(c.beat - last) < 1e-6 && !c.isMarkov()) {
                    chordMapCentre = c;
                    chordMapHasCentre = true;
                    chordMapCursor = c.beat + c.length;
                }
        }
    }
    const double cursor = chordMapCursor >= 0.0 ? chordMapCursor : writeBeat;
    const auto key = theory::keyAt(harmony, cursor);
    // None picked: the chord before the cursor (it follows the playhead), else the key's I.
    if(!chordMapHasCentre) {
        const auto* before = cursor > 1e-6 ? theory::chordAt(harmony, cursor - 1e-6) : nullptr;
        if(before != nullptr && !before->isMarkov()) chordMapCentre = *before;
        else chordMapCentre = theory::fromChord(theory::diatonicChords(key, harmonySevenths).front(), 0.0, bar);
    }
    const auto centre = theory::toChord(chordMapCentre);
    const std::string target = harmonyHearTarget(timeline, sequence);
    // Heard as it sounds (the row's Tr, Sh, Inv, Neg), near the last one heard.
    auto hear = [&](const harmonybox::Chord& c) {
        if(target.empty()) return;
        theory::Data alone;
        const auto data = theory::fromChord(c, 0.0, 1.0);
        alone.chords = {harmony.transformed() ? theory::soundingChord(data, key, harmony) : data};
        const int around = chordMapBass < 0 ? 60 : std::clamp(chordMapBass + 6, 46, 66);
        const auto stack = theory::chordStack(alone, 0.0, around);
        if(stack.empty()) return;
        chordMapBass = stack.front();
        timeline.audition(scopeRef(), target, stack);
    };
    auto write = [&](const harmonybox::Chord& c) {
        edit();
        const auto data = theory::fromChord(c, cursor, step);
        theory::putChord(harmony, data);
        chordMapCentre = data;
        chordMapHasCentre = true;
        chordMapCursor = cursor + step;
        harmonySelection = {data.beat};
        harmonySelectionOf = &harmony;
        harmonySelAnchorBeat = data.beat;
        chordMapSeenSelection = harmonySelection;
        hear(c);
    };
    auto goTo = [&](const harmonybox::Chord& c) {
        chordMapCentre = theory::fromChord(c, cursor, step);
        chordMapHasCentre = true;
        if(chordMapCursor < 0.0) chordMapCursor = cursor;
    };
    auto nameOf = [&](const harmonybox::Chord& c) { return c.name(harmonybox::spellFlats(c, key)); };

    ImGui::SetNextWindowSize(ImVec2(540.0f * scale, 600.0f * scale), ImGuiCond_FirstUseEver);
    bool open = true;
    const std::string title = "Chord map##timelineChordMap" + std::to_string(windowId);
    if(!ImGui::Begin(title.c_str(), &open)) {
        ImGui::End();
        chordMapOpen = open;
        return;
    }
    // ---- The header: the key, the cursor, the step, the centre ----
    const int barNumber = static_cast<int>(std::floor(cursor / bar + 1e-9)) + 1;
    const double inBar = cursor - (barNumber - 1) * bar;
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s.  Writes at bar %d%s, each", theory::keyName(key).c_str(), barNumber,
                inBar > 1e-6 ? (" beat " + ofToString(inBar + 1.0, 2)).c_str() : "");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f * scale);
    ImGui::Combo("##chordMapStep", &chordMapStep, stepNames, 4);
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("How long a chord written from the map lasts");
    ImGui::SameLine();
    if(ImGui::SmallButton("Playhead##chordMap")) {
        chordMapHasCentre = false;
        chordMapCursor = -1.0;
    }
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Write from the playhead's bar again, the chord before it in the centre\n(it follows the playhead until you pick one)");
    ImGui::SameLine();
    if(ImGui::SmallButton(harmonySevenths ? "7##chordMapSize" : "3##chordMapSize")) harmonySevenths = !harmonySevenths;
    if(ImGui::IsItemHovered()) ImGui::SetTooltip(harmonySevenths ? "Sevenths (click for triads)" : "Triads (click for sevenths)");
    if(target.empty()) ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.4f, 1.0f), "Nothing to hear it on: add an instrument track (or pick one in Hear).");
    else ImGui::TextDisabled("Click: hear.  Double-click: write it and go there.  Right-click: go there.  Glow: likely next.");

    // ---- Shared by the tabs ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float pillHeight = ImGui::GetFontSize() * 2.3f;
    const float pi = 3.14159265f;
    // A chord dragged from a tab to the pool (a plain copy: root, bass, intervals).
    struct ChordMapDrag { int root = 0, bass = -1, count = 0; int iv[16] = {}; };
    auto addToPool = [&](const harmonybox::Chord& c, int at = -1) {
        const auto data = theory::fromChord(c, 0.0, step);
        if(at < 0 || at >= static_cast<int>(chordMapPool.size())) chordMapPool.push_back(data);
        else chordMapPool.insert(chordMapPool.begin() + at, data);
    };
    auto dragSource = [&](const harmonybox::Chord& c) {
        if(!ImGui::BeginDragDropSource()) return;
        ChordMapDrag d;
        d.root = c.root;
        d.bass = c.bass;
        d.count = std::min(16, static_cast<int>(c.iv.size()));
        for(int k = 0; k < d.count; ++k) d.iv[k] = c.iv[k];
        ImGui::SetDragDropPayload("CHORDMAP_CHORD", &d, sizeof(d));
        ImGui::Text("%s: to the pool", nameOf(c).c_str());
        ImGui::EndDragDropSource();
    };
    auto dropped = [](const ImGuiPayload* payload) {
        ChordMapDrag d;
        std::memcpy(&d, payload->Data, sizeof(d));
        return harmonybox::fromIntervals(d.root, std::vector<int>(d.iv, d.iv + std::clamp(d.count, 0, 16)), d.bass);
    };
    // Hovered: its tooltip, and the clicks (hear, write, go there).
    // (A tab can take the clicks over: the Axes tab's key areas.)
    std::function<void(const harmonybox::Chord&, bool)> interactInstead;
    auto interact = [&](const harmonybox::Chord& c, const std::string& relation, float likely, bool isCentre) {
        if(interactInstead) { interactInstead(c, isCentre); return; }
        const std::string name = nameOf(c), numeral = harmonybox::roman(c, key);
        if(ImGui::GetDragDropPayload() == nullptr)
            ImGui::SetTooltip("%s  (%s)\n%s%s\n\nClick: hear it.  Double-click: write it at bar %d (%s) and go there.  Right-click: go there.\n"
                              "Drag it to the pool below (or Shift+click) to build a progression there.",
                              name.c_str(), numeral.c_str(), relation.c_str(),
                              isCentre ? "" : ("\nFollows " + nameOf(centre) + ": " + std::to_string(static_cast<int>(std::lround(likely * 100.0f))) + "%").c_str(),
                              barNumber, stepNames[chordMapStep]);
        if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::GetIO().KeyShift) { addToPool(c); hear(c); }
        else if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) write(c);
        else if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) hear(c);
        else if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !isCentre) goTo(c);
    };
    // A chord: a pill with its name and numeral, coloured by function; a
    // glow as strong as it is likely to follow the centre. Faint: there,
    // but nothing new (a mode's chord the key has already).
    auto node = [&](const std::string& id, const harmonybox::Chord& c, ImVec2 pos, float halfWidth, const std::string& name,
                    const std::string& numeral, float likely, const std::string& relation, bool isCentre, bool faint = false, ImU32 colour = 0) {
        const float halfHeight = pillHeight * 0.5f * (isCentre ? 1.15f : 1.0f);
        const ImVec2 a(pos.x - halfWidth, pos.y - halfHeight), b(pos.x + halfWidth, pos.y + halfHeight);
        ImGui::SetCursorScreenPos(a);
        ImGui::InvisibleButton(id.c_str(), ImVec2(b.x - a.x, b.y - a.y));
        const bool hovered = ImGui::IsItemHovered();
        dragSource(c);
        if(likely > 0.45f) {
            const int alpha = static_cast<int>(std::clamp((likely - 0.45f) / 0.55f, 0.0f, 1.0f) * 200.0f) + 40;
            dl->AddRect(ImVec2(a.x - 3.0f * scale, a.y - 3.0f * scale), ImVec2(b.x + 3.0f * scale, b.y + 3.0f * scale),
                        IM_COL32(255, 200, 90, alpha), halfHeight, 0, 2.5f * scale);
        }
        const ImU32 fill = colour != 0 ? colour : harmonyChordFill(c, key, false);
        dl->AddRectFilled(a, b, faint ? ((fill & 0x00FFFFFFu) | (80u << 24)) : fill, halfHeight);
        if(hovered) dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 40), halfHeight);
        if(isCentre || hovered || c.same(centre))
            dl->AddRect(a, b, IM_COL32(255, 255, 255, isCentre || c.same(centre) ? 230 : 150), halfHeight, 0, isCentre || c.same(centre) ? 2.0f * scale : 1.0f);
        const ImVec2 nameSize = ImGui::CalcTextSize(name.c_str()), numeralSize = ImGui::CalcTextSize(numeral.c_str());
        dl->AddText(ImVec2(pos.x - nameSize.x * 0.5f, pos.y - nameSize.y + 1.0f), IM_COL32(245, 245, 245, faint ? 130 : 255), name.c_str());
        dl->AddText(ImVec2(pos.x - numeralSize.x * 0.5f, pos.y + 1.0f), IM_COL32(205, 205, 215, faint ? 100 : 200), numeral.c_str());
        if(hovered) interact(c, relation, likely, isCentre);
    };
    auto pillHalfWidth = [&](const std::string& name, const std::string& numeral) {
        return std::max(ImGui::CalcTextSize(name.c_str()).x, ImGui::CalcTextSize(numeral.c_str()).x) * 0.5f + 6.0f * scale;
    };
    // How many notes two chords share.
    auto common = [](const harmonybox::Chord& a, const harmonybox::Chord& b) { return harmonybox::maskCount(static_cast<uint16_t>(a.mask() & b.mask())); };

    // ---- Neighbours: three rings round the centre ----
    auto neighbours = [&]() {
        const auto map = theory::chordMap(centre, key, harmonySevenths);
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float side = std::max(200.0f * scale, std::min(avail.x, avail.y));
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 mid(origin.x + avail.x * 0.5f, origin.y + side * 0.5f);
        const float outer = side * 0.5f - pillHeight * 0.6f;
        const float radii[4] = {0.0f, outer * 0.40f, outer * 0.70f, outer * 0.98f};
        static const char* const ringNames[4] = {"", "the key", "colours", "moves"};
        for(int ring = 1; ring <= 3; ++ring) {
            dl->AddCircle(mid, radii[ring], IM_COL32(255, 255, 255, 22), 96, 1.0f);
            // (At the bottom: the tritone's place, where the key has no chord.)
            const ImVec2 size = ImGui::CalcTextSize(ringNames[ring]);
            dl->AddText(ImVec2(mid.x - size.x * 0.5f, mid.y + radii[ring] - size.y - 2.0f), IM_COL32(255, 255, 255, 70), ringNames[ring]);
        }
        // Each chord's place: its ring, its root round the circle of fifths;
        // chords of a ring that would touch are pushed apart along it.
        struct Placed { ImVec2 pos; float halfWidth = 0.0f; std::string name, numeral; };
        std::vector<Placed> placed(map.size());
        std::vector<float> angle(map.size());
        for(size_t i = 0; i < map.size(); ++i) {
            const int fifths = harmonybox::pc((map[i].chord.root - key.tonic) * 7);
            angle[i] = -pi * 0.5f + fifths * (2.0f * pi / 12.0f);
            placed[i].name = nameOf(map[i].chord);
            placed[i].numeral = harmonybox::roman(map[i].chord, key);
            placed[i].halfWidth = std::max(ImGui::CalcTextSize(placed[i].name.c_str()).x, ImGui::CalcTextSize(placed[i].numeral.c_str()).x) * 0.5f + 6.0f * scale;
        }
        for(int ring = 1; ring <= 3; ++ring) {
            std::vector<size_t> members;
            for(size_t i = 0; i < map.size(); ++i) if(map[i].ring == ring) members.push_back(i);
            if(members.size() < 2) continue;
            for(int pass = 0; pass < 40; ++pass) {
                std::sort(members.begin(), members.end(), [&](size_t a, size_t b) { return angle[a] < angle[b]; });
                bool moved = false;
                for(size_t k = 0; k < members.size(); ++k) {
                    const size_t a = members[k], b = members[(k + 1) % members.size()];
                    float gap = angle[b] - angle[a];
                    while(gap < 0.0f) gap += 2.0f * pi;
                    const float need = (std::max(placed[a].halfWidth, pillHeight * 0.5f) + std::max(placed[b].halfWidth, pillHeight * 0.5f) + 3.0f * scale) / radii[ring];
                    if(gap >= need) continue;
                    angle[a] -= (need - gap) * 0.5f;
                    angle[b] += (need - gap) * 0.5f;
                    moved = true;
                }
                for(size_t i : members) { while(angle[i] < -pi) angle[i] += 2.0f * pi; while(angle[i] >= pi) angle[i] -= 2.0f * pi; }
                if(!moved) break;
            }
        }
        for(size_t i = 0; i < map.size(); ++i)
            placed[i].pos = ImVec2(mid.x + std::cos(angle[i]) * radii[map[i].ring], mid.y + std::sin(angle[i]) * radii[map[i].ring]);
        // The progression up to the cursor (its last four chords), as a trail.
        {
            std::vector<harmonybox::Chord> trail;
            for(const auto& c : harmony.chords)
                if(c.beat < cursor - 1e-6 && !c.isMarkov()) trail.push_back(theory::toChord(c));
            if(trail.size() > 4) trail.erase(trail.begin(), trail.end() - 4);
            auto where = [&](const harmonybox::Chord& c, ImVec2& at) {
                if(c.same(centre)) { at = mid; return true; }
                for(size_t i = 0; i < map.size(); ++i) if(map[i].chord.same(c)) { at = placed[i].pos; return true; }
                return false;
            };
            for(size_t k = 0; k + 1 < trail.size(); ++k) {
                ImVec2 a, b;
                if(!where(trail[k], a) || !where(trail[k + 1], b)) continue;
                const float fade = 60.0f + 120.0f * static_cast<float>(k + 1) / static_cast<float>(trail.size());
                dl->AddLine(a, b, IM_COL32(255, 255, 255, static_cast<int>(fade)), 2.0f * scale);
                // An arrowhead short of the chord it goes to.
                const float dx = b.x - a.x, dy = b.y - a.y, length = std::sqrt(dx * dx + dy * dy);
                if(length < 30.0f * scale) continue;
                const float ux = dx / length, uy = dy / length;
                const ImVec2 tip(b.x - ux * pillHeight * 0.6f, b.y - uy * pillHeight * 0.6f);
                const float w = 5.0f * scale;
                dl->AddTriangleFilled(tip, ImVec2(tip.x - ux * 2.0f * w - uy * w, tip.y - uy * 2.0f * w + ux * w),
                                      ImVec2(tip.x - ux * 2.0f * w + uy * w, tip.y - uy * 2.0f * w - ux * w), IM_COL32(255, 255, 255, static_cast<int>(fade)));
            }
        }
        for(size_t i = 0; i < map.size(); ++i)
            node("##chordMap" + std::to_string(i), map[i].chord, placed[i].pos, placed[i].halfWidth, placed[i].name, placed[i].numeral,
                 map[i].likely, map[i].relation, false);
        {
            const std::string name = nameOf(centre), numeral = harmonybox::roman(centre, key);
            const float halfWidth = std::max(ImGui::CalcTextSize(name.c_str()).x, ImGui::CalcTextSize(numeral.c_str()).x) * 0.5f + 10.0f * scale;
            node("##chordMapCentre", centre, mid, halfWidth, name, numeral, 0.0f, chordMapHasCentre ? "The centre" : "The centre: the chord before the cursor", true);
        }
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + side));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
    };

    // ---- Tonnetz: the triads on the note lattice ----
    // Fifths to the right, major thirds up-right, minor thirds up-left; an
    // up-triangle a major triad, a down-triangle a minor one. Each edge is a
    // one-note move (P, L, R); the centre's triad in the middle.
    auto tonnetz = [&]() {
        int origin = key.tonic;
        bool up = true;
        if(!theory::tonnetzOrigin(centre, origin, up)) {
            origin = key.tonic;
            up = true;
            ImGui::TextDisabled("%s has no major or minor triad: the key's tonic in the middle.", nameOf(centre).c_str());
        }
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const float edge = 64.0f * scale, height = edge * 0.8660254f;
        auto lattice = [&](float i, float j) { return ImVec2(i * edge + j * edge * 0.5f, -j * height); };
        // The middle triangle's centroid at the canvas's middle.
        const ImVec2 c0 = up ? ImVec2((lattice(0, 0).x + lattice(1, 0).x + lattice(0, 1).x) / 3.0f, (lattice(0, 0).y + lattice(1, 0).y + lattice(0, 1).y) / 3.0f)
                             : ImVec2((lattice(1, 0).x + lattice(0, 1).x + lattice(1, 1).x) / 3.0f, (lattice(1, 0).y + lattice(0, 1).y + lattice(1, 1).y) / 3.0f);
        const ImVec2 mid(o.x + avail.x * 0.5f, o.y + avail.y * 0.5f);
        auto at = [&](int i, int j) { const ImVec2 p = lattice(static_cast<float>(i), static_cast<float>(j)); return ImVec2(p.x - c0.x + mid.x, p.y - c0.y + mid.y); };
        // The whole canvas takes the clicks (no window drag); the triangle under the mouse plays.
        ImGui::InvisibleButton("##chordMapTonnetz", ImVec2(std::max(1.0f, avail.x), std::max(1.0f, avail.y)));
        const bool canvasHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        const bool canvasPressed = ImGui::IsItemActivated();
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        dl->PushClipRect(o, ImVec2(o.x + avail.x, o.y + avail.y), true);
        // The 24 triads' scores after the centre, once.
        std::vector<harmonybox::Chord> triads;
        for(int r = 0; r < 12; ++r) { triads.push_back(harmonybox::makeChord(r, "")); triads.push_back(harmonybox::makeChord(r, "m")); }
        const auto scores = theory::likelyAfter(centre, triads, key);
        auto scoreOf = [&](const harmonybox::Chord& c) { return scores[static_cast<size_t>(harmonybox::pc(c.root) * 2 + (c.isMinor() ? 1 : 0))]; };
        auto inside = [](ImVec2 p, ImVec2 a, ImVec2 b, ImVec2 c) {
            auto cross = [](ImVec2 u, ImVec2 v, ImVec2 w) { return (v.x - u.x) * (w.y - u.y) - (v.y - u.y) * (w.x - u.x); };
            const float d1 = cross(a, b, p), d2 = cross(b, c, p), d3 = cross(c, a, p);
            return !((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0));
        };
        const int rows = static_cast<int>(std::ceil(avail.y * 0.5f / height)) + 2;
        const int cols = static_cast<int>(std::ceil(avail.x * 0.5f / edge)) + rows + 2;
        bool found = false;
        harmonybox::Chord hoveredChord;
        bool hoveredCentre = false;
        for(int j = -rows; j <= rows; ++j)
            for(int i = -cols; i <= cols; ++i)
                for(int half = 0; half < 2; ++half) {
                    const bool isUp = half == 0;
                    const ImVec2 a = isUp ? at(i, j) : at(i + 1, j), b = isUp ? at(i + 1, j) : at(i + 1, j + 1), c = at(i, j + 1);
                    const float minX = std::min({a.x, b.x, c.x}), maxX = std::max({a.x, b.x, c.x});
                    const float minY = std::min({a.y, b.y, c.y}), maxY = std::max({a.y, b.y, c.y});
                    if(maxX < o.x || minX > o.x + avail.x || maxY < o.y || minY > o.y + avail.y) continue;
                    const auto triad = theory::tonnetzTriad(origin, i, j, isUp);
                    const bool middle = i == 0 && j == 0 && isUp == up;
                    const bool same = middle || triad.same(centre);   // (the middle: the centre's triad, even of a seventh)
                    const bool over = canvasHovered && !found && inside(mouse, a, b, c);
                    ImU32 fill = harmonyChordFill(triad, key, false);
                    if(!key.contains(triad.root) || !key.contains(triad.root + (triad.isMinor() ? 3 : 4)) || !key.contains(triad.root + 7))
                        fill = (fill & 0x00FFFFFFu) | (110u << 24);   // (notes outside the key: dimmer)
                    dl->AddTriangleFilled(a, b, c, fill);
                    if(over) dl->AddTriangleFilled(a, b, c, IM_COL32(255, 255, 255, 50));
                    const float likely = scoreOf(triad);
                    if(likely > 0.45f && !same)
                        dl->AddTriangle(a, b, c, IM_COL32(255, 200, 90, static_cast<int>(std::clamp((likely - 0.45f) / 0.55f, 0.0f, 1.0f) * 200.0f) + 40), 2.0f * scale);
                    if(same) dl->AddTriangle(a, b, c, IM_COL32(255, 255, 255, middle ? 235 : 110), middle ? 2.5f * scale : 1.0f);
                    const ImVec2 centroid((a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f);
                    const std::string name = nameOf(triad);
                    const ImVec2 size = ImGui::CalcTextSize(name.c_str());
                    dl->AddText(ImVec2(centroid.x - size.x * 0.5f, centroid.y - size.y * 0.5f), IM_COL32(245, 245, 245, 230), name.c_str());
                    if(over) { found = true; hoveredChord = triad; hoveredCentre = middle || triad.same(centre); }
                }
        // The lattice's edges and its notes.
        for(int j = -rows; j <= rows + 1; ++j)
            for(int i = -cols; i <= cols + 1; ++i) {
                const ImVec2 p = at(i, j);
                if(p.x < o.x - edge || p.x > o.x + avail.x + edge || p.y < o.y - edge || p.y > o.y + avail.y + edge) continue;
                dl->AddLine(p, at(i + 1, j), IM_COL32(20, 20, 24, 255), 1.5f);
                dl->AddLine(p, at(i, j + 1), IM_COL32(20, 20, 24, 255), 1.5f);
                dl->AddLine(at(i + 1, j), at(i, j + 1), IM_COL32(20, 20, 24, 255), 1.5f);
                const int note = theory::tonnetzNote(origin, i, j);
                const std::string label = harmonybox::pcName(note, key.flats());
                const ImVec2 size = ImGui::CalcTextSize(label.c_str());
                const bool inKey = key.contains(note);
                dl->AddCircleFilled(p, size.x * 0.5f + 4.0f * scale, inKey ? IM_COL32(48, 48, 56, 255) : IM_COL32(32, 32, 36, 255));
                dl->AddText(ImVec2(p.x - size.x * 0.5f, p.y - size.y * 0.5f), inKey ? IM_COL32(230, 230, 235, 255) : IM_COL32(150, 150, 155, 255), label.c_str());
            }
        dl->PopClipRect();
        // A drag from the canvas carries the triad pressed (the canvas is the last item).
        if(canvasPressed && found) { chordMapDragChord = theory::fromChord(hoveredChord, 0.0, 1.0); chordMapDragValid = true; }
        if(chordMapDragValid) dragSource(theory::toChord(chordMapDragChord));
        if(!ImGui::IsMouseDown(ImGuiMouseButton_Left) && ImGui::GetDragDropPayload() == nullptr) chordMapDragValid = false;
        if(found && ImGui::GetDragDropPayload() == nullptr) {
            const int shared = common(hoveredChord, centre);
            const std::string relation = hoveredCentre ? std::string("The centre's triad")
                                       : shared == 2 ? "One note moves from " + nameOf(centre) + " (a shared edge: P, L or R)"
                                       : std::to_string(shared) + " note" + (shared == 1 ? "" : "s") + " shared with " + nameOf(centre);
            interact(hoveredChord, relation, hoveredCentre ? 0.0f : scoreOf(hoveredChord), hoveredCentre);
        }
    };

    // ---- Functions: the key's chords by function and by where they come from ----
    auto functions = [&]() {
        const auto grid = theory::functionGrid(key, harmonySevenths);
        std::vector<harmonybox::Chord> chords;
        for(const auto& g : grid) chords.push_back(g.chord);
        const auto scores = theory::likelyAfter(centre, chords, key);
        static const char* const columnNames[3] = {"Tonic", "Subdominant", "Dominant"};
        static const char* const rowNames[3] = {"In the key", "Borrowed", "Secondary,\nsubstitutes"};
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const float avail = ImGui::GetContentRegionAvail().x;
        const float labelWidth = 90.0f * scale, gap = 4.0f * scale;
        const float columnWidth = (avail - labelWidth) / 3.0f;
        float y = o.y;
        for(int c = 0; c < 3; ++c) {
            const ImVec2 size = ImGui::CalcTextSize(columnNames[c]);
            dl->AddText(ImVec2(o.x + labelWidth + columnWidth * (c + 0.5f) - size.x * 0.5f, y), IM_COL32(220, 220, 225, 255), columnNames[c]);
        }
        y += ImGui::GetTextLineHeightWithSpacing() + gap;
        for(int r = 0; r < 3; ++r) {
            // Each column's chords flow and wrap in its width; the row is as tall as its tallest column.
            float rowHeight = pillHeight;
            std::vector<std::pair<size_t, ImVec2>> places;
            for(int c = 0; c < 3; ++c) {
                float x = 0.0f, line = 0.0f;
                for(size_t k = 0; k < grid.size(); ++k) {
                    if(grid[k].row != r || grid[k].column != c) continue;
                    const float half = pillHalfWidth(nameOf(grid[k].chord), grid[k].label);
                    if(x > 0.0f && x + 2.0f * half > columnWidth - gap) { x = 0.0f; line += pillHeight + gap; }
                    places.push_back({k, ImVec2(o.x + labelWidth + columnWidth * c + gap + x + half, y + line + pillHeight * 0.5f)});
                    x += 2.0f * half + gap;
                }
                rowHeight = std::max(rowHeight, line + pillHeight);
            }
            dl->AddRectFilled(ImVec2(o.x, y - gap * 0.5f), ImVec2(o.x + avail, y + rowHeight + gap * 0.5f), IM_COL32(255, 255, 255, r % 2 == 0 ? 10 : 4));
            dl->AddText(ImVec2(o.x + 4.0f * scale, y + 2.0f * scale), IM_COL32(200, 200, 205, 220), rowNames[r]);
            for(const auto& [k, pos] : places)
                node("##chordMapGrid" + std::to_string(k), grid[k].chord, pos, pillHalfWidth(nameOf(grid[k].chord), grid[k].label), nameOf(grid[k].chord),
                     grid[k].label, scores[k], std::string(columnNames[grid[k].column]) + " function, " +
                     (r == 0 ? "in the key" : r == 1 ? "borrowed from the parallel mode" : "a secondary dominant or substitute"), false);
            y += rowHeight + gap * 2.0f;
        }
        ImGui::SetCursorScreenPos(ImVec2(o.x, y));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
    };

    // ---- Modes: each degree's chord in every mode on the key's tonic ----
    auto modes = [&]() {
        const auto table = theory::modalInterchange(key.tonic, harmonySevenths);
        const auto own = theory::diatonicChords(key, harmonySevenths);
        // Brightest to darkest, then the minor key's other two.
        static const int order[] = {harmonybox::MODE_LYDIAN, harmonybox::MODE_MAJOR, harmonybox::MODE_MIXOLYDIAN, harmonybox::MODE_DORIAN,
                                    harmonybox::MODE_MINOR, harmonybox::MODE_PHRYGIAN, harmonybox::MODE_LOCRIAN, harmonybox::MODE_HARMONIC,
                                    harmonybox::MODE_MELODIC};
        std::vector<harmonybox::Chord> chords;
        for(const auto& row : table) for(const auto& c : row) chords.push_back(c);
        const auto scores = theory::likelyAfter(centre, chords, key);
        const ImVec2 o = ImGui::GetCursorScreenPos();
        const float avail = ImGui::GetContentRegionAvail().x;
        const float labelWidth = 104.0f * scale, gap = 3.0f * scale;
        const float cellWidth = (avail - labelWidth) / 7.0f;
        float y = o.y;
        for(int d = 0; d < 7; ++d) {
            const std::string number = std::to_string(d + 1);
            const ImVec2 size = ImGui::CalcTextSize(number.c_str());
            dl->AddText(ImVec2(o.x + labelWidth + cellWidth * (d + 0.5f) - size.x * 0.5f, y), IM_COL32(200, 200, 205, 220), number.c_str());
        }
        y += ImGui::GetTextLineHeightWithSpacing() + gap;
        for(int mode : order) {
            const bool current = mode == key.mode;
            if(current) dl->AddRectFilled(ImVec2(o.x, y - gap * 0.5f), ImVec2(o.x + avail, y + pillHeight + gap * 0.5f), IM_COL32(170, 120, 60, 60), 3.0f);
            const std::string label = harmonybox::pcName(key.tonic, key.flats()) + " " + harmonybox::modeNames()[mode];
            dl->AddText(ImVec2(o.x + 4.0f * scale, y + (pillHeight - ImGui::GetFontSize()) * 0.5f), IM_COL32(220, 220, 225, current ? 255 : 200), label.c_str());
            for(int d = 0; d < 7 && d < static_cast<int>(table[mode].size()); ++d) {
                const auto& c = table[mode][d];
                const bool inKey = std::any_of(own.begin(), own.end(), [&](const auto& k) { return k.same(c); });
                const std::string name = nameOf(c), numeral = harmonybox::roman(c, key);
                const float half = std::min(pillHalfWidth(name, numeral), cellWidth * 0.5f - gap);
                node("##chordMapMode" + std::to_string(mode * 7 + d), c, ImVec2(o.x + labelWidth + cellWidth * (d + 0.5f), y + pillHeight * 0.5f), half, name,
                     numeral, scores[static_cast<size_t>(mode * 7 + d)],
                     "Degree " + std::to_string(d + 1) + " of " + label + (inKey ? " (the key has it)" : " (borrowed into " + theory::keyName(key) + ")"),
                     false, inKey && !current);
            }
            y += pillHeight + gap * 2.0f;
        }
        ImGui::SetCursorScreenPos(ImVec2(o.x, y));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
    };

    // ---- Axes: Bartók's axis system as a wheel ----
    // The roots round the circle of fifths (the tonic at the top), each
    // coloured by its axis: tonic, subdominant, dominant. Lines join each
    // axis's pole and counterpole (thick) and its secondary branch (thin);
    // majors outside, minors inside. Chords on one axis stand in for each other.
    auto axes = [&]() {
        static const ImU32 axisColours[3] = {IM_COL32(60, 110, 80, 255), IM_COL32(95, 85, 125, 255), IM_COL32(120, 70, 60, 255)};
        static const char* const axisNames[3] = {"tonic", "subdominant", "dominant"};
        // Chords, or key areas: an axis's roots are keys too (Eb major keeps C's tonic function).
        if(ImGui::RadioButton("Chords##chordMapAxes", !chordMapAxisKeys)) chordMapAxisKeys = false;
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Each root as a chord: double-click writes it");
        ImGui::SameLine();
        if(ImGui::RadioButton("Keys##chordMapAxes", chordMapAxisKeys)) chordMapAxisKeys = true;
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Each root as a key area (all its chords): double-click writes a key change\n"
                                                     "at the cursor, on the key row; the chords stay as written");
        if(chordMapAxisKeys) {
            interactInstead = [&](const harmonybox::Chord& c, bool isCentre) {
                const int mode = c.isMinor() ? harmonybox::MODE_MINOR : harmonybox::MODE_MAJOR;
                harmonybox::Key area;
                area.tonic = harmonybox::pc(c.root);
                area.mode = mode;
                const auto place = theory::axisOf(c.root, key);
                const auto tonic = harmonybox::makeChord(c.root, mode == harmonybox::MODE_MINOR ? "m" : "");
                ImGui::SetTooltip("%s: a key area\n%s of %s: it %s.\n\nClick: hear its tonic chord.  Double-click: a key change to it at bar %d"
                                  " (the chords stay as written).",
                                  theory::keyName(area).c_str(), theory::axisLabel(place).c_str(), theory::keyName(key).c_str(),
                                  place.axis == 0 ? "keeps the tonic function" : place.axis == 1 ? "takes the subdominant function" : "takes the dominant function",
                                  barNumber);
                if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::GetIO().KeyShift) { addToPool(tonic); hear(tonic); return; }
                if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    if(isCentre && area.tonic == key.tonic && area.mode == key.mode) return;   // (already the key)
                    edit();
                    theory::putKey(harmony, cursor, area.tonic, area.mode);
                    chordMapCentre = theory::fromChord(tonic, cursor, step);
                    chordMapHasCentre = true;
                    if(chordMapCursor < 0.0) chordMapCursor = cursor;
                    hear(tonic);
                } else if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) hear(tonic);
            };
        }
        const auto wheel = theory::axisWheel(key, harmonySevenths && !chordMapAxisKeys);
        std::vector<harmonybox::Chord> chords;
        for(const auto& w : wheel) chords.push_back(w.chord);
        const auto scores = theory::likelyAfter(centre, chords, key);
        const auto centrePlace = theory::axisOf(centre.root, key);
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float legend = ImGui::GetTextLineHeightWithSpacing() * 2.0f;
        const float side = std::max(200.0f * scale, std::min(avail.x, avail.y - legend));
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 mid(origin.x + avail.x * 0.5f, origin.y + side * 0.5f);
        const float outer = side * 0.5f - pillHeight * 0.6f;
        const float majorRadius = outer * 0.84f, minorRadius = outer * 0.54f, lineRadius = outer * 0.34f;
        auto angleOf = [&](int step) { return -pi * 0.5f + step * (2.0f * pi / 12.0f); };
        auto pointAt = [&](int step, float radius) { const float a = angleOf(step); return ImVec2(mid.x + std::cos(a) * radius, mid.y + std::sin(a) * radius); };
        // Each root's sector, in its axis's colour.
        for(int step = 0; step < 12; ++step) {
            const int axis = theory::axisOf(harmonybox::pc(key.tonic + 7 * step), key).axis;
            const float a0 = angleOf(step) - pi / 12.0f, a1 = angleOf(step) + pi / 12.0f;
            dl->PathArcTo(mid, outer + pillHeight * 0.45f, a0, a1, 12);
            dl->PathArcTo(mid, minorRadius - pillHeight * 0.65f, a1, a0, 12);
            dl->PathFillConvex((axisColours[axis] & 0x00FFFFFFu) | ((axis == centrePlace.axis ? 70u : 34u) << 24));
        }
        // Each axis: pole to counterpole, and its secondary branch.
        for(int axis = 0; axis < 3; ++axis) {
            const int pole = axis == 0 ? 0 : axis == 2 ? 1 : 11;
            const bool current = axis == centrePlace.axis;
            const ImU32 colour = (axisColours[axis] & 0x00FFFFFFu) | ((current ? 255u : 130u) << 24);
            dl->AddLine(pointAt(pole, lineRadius), pointAt(pole + 6, lineRadius), colour, (current ? 4.0f : 2.5f) * scale);
            dl->AddLine(pointAt(pole + 3, lineRadius), pointAt(pole + 9, lineRadius), colour, (current ? 2.0f : 1.0f) * scale);
        }
        for(size_t k = 0; k < wheel.size(); ++k) {
            const auto& w = wheel[k];
            const std::string name = nameOf(w.chord), numeral = harmonybox::roman(w.chord, key);
            const bool sameAxis = w.place.axis == centrePlace.axis;
            node("##chordMapAxis" + std::to_string(k), w.chord, pointAt(w.step, w.minor ? minorRadius : majorRadius), pillHalfWidth(name, numeral), name, numeral,
                 scores[k], theory::axisLabel(w.place) + (sameAxis && !w.chord.same(centre) ? "\nOn the centre's axis: it can stand in for " + nameOf(centre) : std::string()),
                 false, false, axisColours[w.place.axis]);
        }
        {
            const std::string name = nameOf(centre), numeral = harmonybox::roman(centre, key);
            node("##chordMapAxisCentre", centre, mid, pillHalfWidth(name, numeral) + 4.0f * scale, name, numeral, 0.0f,
                 "The centre: " + theory::axisLabel(centrePlace), true, false, axisColours[centrePlace.axis]);
        }
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + side));
        for(int axis = 0; axis < 3; ++axis) {
            if(axis > 0) ImGui::SameLine(0.0f, 12.0f * scale);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float box = ImGui::GetFontSize();
            dl->AddRectFilled(ImVec2(p.x, p.y + 2.0f), ImVec2(p.x + box, p.y + box), axisColours[axis], 2.0f);
            ImGui::Dummy(ImVec2(box, box));
            ImGui::SameLine(0.0f, 4.0f * scale);
            ImGui::TextDisabled("%s axis", axisNames[axis]);
        }
        ImGui::TextDisabled(chordMapAxisKeys ? "Thick line: pole and counterpole (a tritone apart); thin: the secondary branch. Major keys outside, minor inside."
                                             : "Thick line: pole and counterpole (a tritone apart); thin: the secondary branch. Majors outside, minors inside.");
        interactInstead = nullptr;
    };

    // The tabs above, the pool under them.
    const float poolHeight = pillHeight + ImGui::GetStyle().ScrollbarSize + ImGui::GetFrameHeightWithSpacing() + 14.0f * scale;
    ImGui::BeginChild("##chordMapTabsArea", ImVec2(0.0f, -poolHeight), false);
    dl = ImGui::GetWindowDrawList();
    if(ImGui::BeginTabBar("##chordMapTabs")) {
        if(ImGui::BeginTabItem("Neighbours")) { neighbours(); ImGui::EndTabItem(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Three rings round the centre: the key's chords, its colours, moves from the centre");
        if(ImGui::BeginTabItem("Tonnetz")) { tonnetz(); ImGui::EndTabItem(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The triads on the note lattice: neighbouring triangles share two notes (one note moves)");
        if(ImGui::BeginTabItem("Functions")) { functions(); ImGui::EndTabItem(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("The key's chords by function (tonic, subdominant, dominant) and where they come from");
        if(ImGui::BeginTabItem("Modes")) { modes(); ImGui::EndTabItem(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Each degree's chord in every mode on the key's tonic: what each mode lends the key");
        if(ImGui::BeginTabItem("Axes")) { axes(); ImGui::EndTabItem(); }
        if(ImGui::IsItemHovered()) ImGui::SetTooltip("Bartok's axis system: the circle of fifths in three axes (tonic, subdominant, dominant);\n"
                                                     "chords on one axis stand in for each other");
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    dl = ImGui::GetWindowDrawList();

    // ---- The pool: a progression built by hand, then sent to the Harmony track ----
    ImGui::Separator();
    double poolBeats = 0.0;
    for(const auto& c : chordMapPool) poolBeats += c.length;
    auto lengthName = [&](double beats) {
        if(std::abs(beats - bar) < 1e-6) return std::string("1 bar");
        if(std::abs(beats - bar * std::round(beats / bar)) < 1e-6 && beats > bar) return ofToString(std::lround(beats / bar)) + " bars";
        if(std::abs(beats - bar * 0.5) < 1e-6) return std::string("1/2 bar");
        return ofToString(beats, 2) + (std::abs(beats - 1.0) < 1e-6 ? " beat" : " beats");
    };
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Pool: %d chord%s, %s", static_cast<int>(chordMapPool.size()), chordMapPool.size() == 1 ? "" : "s",
                chordMapPool.empty() ? "empty" : lengthName(poolBeats).c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(chordMapPool.empty());
    if(ImGui::SmallButton("To Harmony track##chordMapPool")) {
        std::vector<theory::ProgressionItem> items;
        for(const auto& c : chordMapPool) items.push_back({theory::toChord(c), c.length});
        edit();
        const auto written = theory::writeProgression(harmony, items, key, cursor, bar, false);
        harmonySelection = written;
        harmonySelectionOf = &harmony;
        harmonySelAnchorBeat = written.empty() ? -1.0 : written.front();
        chordMapSeenSelection = harmonySelection;
        chordMapCentre = theory::fromChord(items.back().chord, cursor + poolBeats - chordMapPool.back().length, chordMapPool.back().length);
        chordMapHasCentre = true;
        chordMapCursor = cursor + poolBeats;
        chordMapPoolMessage = "Wrote " + std::to_string(items.size()) + " chords at bar " + std::to_string(barNumber) + ".";
    }
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Write the pool's chords at bar %d, one after another (over what is there), selected; the cursor moves after them", barNumber);
    ImGui::SameLine();
    if(ImGui::SmallButton("Clear##chordMapPool")) { chordMapPool.clear(); chordMapPoolMessage.clear(); }
    ImGui::EndDisabled();
    if(!chordMapPoolMessage.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", chordMapPoolMessage.c_str()); }
    // Its chords, as wide as they last; drag in from the tabs, drag to reorder.
    ImGui::BeginChild("##chordMapPool", ImVec2(0.0f, pillHeight + ImGui::GetStyle().ScrollbarSize + 6.0f * scale), false, ImGuiWindowFlags_HorizontalScrollbar);
    {
        ImDrawList* pdl = ImGui::GetWindowDrawList();
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const float perBar = 72.0f * scale, gap = 3.0f * scale;
        float x = start.x;
        int moveFrom = -1, moveTo = -1, insertAt = -1;
        harmonybox::Chord inserted;
        auto acceptDrops = [&](int at) {
            if(!ImGui::BeginDragDropTarget()) return;
            if(const auto* payload = ImGui::AcceptDragDropPayload("CHORDMAP_CHORD")) { inserted = dropped(payload); insertAt = at; }
            if(const auto* payload = ImGui::AcceptDragDropPayload("CHORDMAP_POOL")) { moveFrom = *static_cast<const int*>(payload->Data); moveTo = at; }
            ImGui::EndDragDropTarget();
        };
        for(int i = 0; i < static_cast<int>(chordMapPool.size()); ++i) {
            const auto& data = chordMapPool[i];
            const auto c = theory::toChord(data);
            const std::string name = nameOf(c), length = lengthName(data.length);
            const float width = std::max({ImGui::CalcTextSize(name.c_str()).x, ImGui::CalcTextSize(length.c_str()).x + 4.0f * scale,
                                          static_cast<float>(perBar * data.length / bar)}) + 10.0f * scale;
            const ImVec2 a(x, start.y), b(x + width, start.y + pillHeight);
            ImGui::SetCursorScreenPos(a);
            ImGui::InvisibleButton(("##chordMapPoolItem" + std::to_string(i)).c_str(), ImVec2(width, pillHeight));
            const bool hovered = ImGui::IsItemHovered();
            if(ImGui::BeginDragDropSource()) {
                ImGui::SetDragDropPayload("CHORDMAP_POOL", &i, sizeof(i));
                ImGui::Text("%s: move it", name.c_str());
                ImGui::EndDragDropSource();
            }
            acceptDrops(i);
            pdl->AddRectFilled(a, b, harmonyChordFill(c, key, false), 4.0f * scale);
            if(hovered) pdl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 40), 4.0f * scale);
            pdl->AddText(ImVec2(a.x + 5.0f * scale, a.y + 2.0f * scale), IM_COL32(245, 245, 245, 255), name.c_str());
            pdl->AddText(ImVec2(a.x + 5.0f * scale, a.y + pillHeight * 0.5f + 1.0f), IM_COL32(205, 205, 215, 200), length.c_str());
            if(hovered && ImGui::GetDragDropPayload() == nullptr) {
                ImGui::SetTooltip("%s, %s\nClick: hear it.  Drag: move it.  Right-click: its length, duplicate, remove.", name.c_str(), length.c_str());
                if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) hear(c);
                if(ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { chordMapPoolMenu = i; ImGui::OpenPopup("##chordMapPoolMenu"); }
            }
            x += width + gap;
        }
        // The rest of the strip: a drop lands at the end.
        const float rest = std::max(120.0f * scale, start.x + ImGui::GetContentRegionAvail().x - x);
        ImGui::SetCursorScreenPos(ImVec2(x, start.y));
        ImGui::InvisibleButton("##chordMapPoolEnd", ImVec2(rest, pillHeight));
        acceptDrops(static_cast<int>(chordMapPool.size()));
        if(chordMapPool.empty())
            pdl->AddText(ImVec2(x + 6.0f * scale, start.y + (pillHeight - ImGui::GetFontSize()) * 0.5f), IM_COL32(255, 255, 255, 90),
                         "Drag chords here from any tab (or Shift+click them) to build a progression");
        else pdl->AddRect(ImVec2(x, start.y), ImVec2(x + rest, start.y + pillHeight), IM_COL32(255, 255, 255, 25), 4.0f * scale);
        // (Applied after drawing: the list does not change under its own loop.)
        if(insertAt >= 0) addToPool(inserted, insertAt);
        if(moveFrom >= 0 && moveFrom < static_cast<int>(chordMapPool.size()) && moveTo >= 0) {
            const auto item = chordMapPool[moveFrom];
            chordMapPool.erase(chordMapPool.begin() + moveFrom);
            if(moveTo > moveFrom) --moveTo;
            chordMapPool.insert(chordMapPool.begin() + std::min<int>(moveTo, static_cast<int>(chordMapPool.size())), item);
        }
        if(ImGui::BeginPopup("##chordMapPoolMenu")) {
            if(chordMapPoolMenu >= 0 && chordMapPoolMenu < static_cast<int>(chordMapPool.size())) {
                auto& item = chordMapPool[chordMapPoolMenu];
                const double lengths[] = {1.0, bar * 0.5, bar, bar * 2.0, bar * 4.0};
                for(double length : lengths)
                    if(ImGui::MenuItem(lengthName(length).c_str(), nullptr, std::abs(item.length - length) < 1e-6)) item.length = length;
                ImGui::Separator();
                if(ImGui::MenuItem("Duplicate")) chordMapPool.insert(chordMapPool.begin() + chordMapPoolMenu + 1, item);
                else if(ImGui::MenuItem("Remove")) chordMapPool.erase(chordMapPool.begin() + chordMapPoolMenu);
            }
            ImGui::EndPopup();
        }
    }
    ImGui::EndChild();
    ImGui::End();
    chordMapOpen = open;
}
