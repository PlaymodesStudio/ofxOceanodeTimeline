//
//  ofxOceanodeTimelineAssistantHear.h
//  ofxOceanodeTimeline
//
//  Phase 4 of the composition assistant (docs/assistant.md): hear and learn.
//
//  - render: an offline render of a range of bars through the audio addon
//    (its Render Audio), the master and, when asked, each mixer strip as a
//    stem; when it ends the files are measured
//    (ofxOceanodeTimelineAssistantAnalysis.h) and the numbers come back. It
//    takes over the transport while it runs, so the panel can switch it off.
//  - analyze: more detail on a file of the last render, or on any WAV file.
//  - propose_taste / propose_note: what the assistant thinks is worth
//    remembering, queued for the user to accept or dismiss in the panel.
//    Nothing is learned silently: an accepted taste entry joins the taste
//    profile, an accepted note joins the learned notes (a knowledge file in
//    the data folder), both from the next conversation on.
//
//  Header only.
//

#pragma once

#include "ofxOceanodeTimelineAssistantGraph.h"
#include "ofxOceanodeTimelineAssistantAnalysis.h"
#include <chrono>
#include <future>

namespace ofxOceanodeTimelineAssistant {

struct Proposal {
    enum class Kind { Taste, Note } kind = Kind::Taste;
    std::string subject;   // a note's node or topic
    std::string text;
};

struct HearSession {
    bool rendersAllowed = false;       // the panel's switch: a render stops playback, so the user turns it on
    bool rendering = false;            // one is running (Stop cancels it)
    std::string folder;                // where renders go (absolute)
    int counter = 0;
    // The last render: its files (the master first) and its grid.
    std::vector<std::string> files;
    analysis::Grid grid;
    // What the assistant proposed to remember, for the panel.
    std::vector<Proposal> proposals;
};

inline bool isHearTool(const std::string& name) {
    return name == "render" || name == "analyze" || name == "propose_taste" || name == "propose_note";
}

inline nlohmann::json hearToolDefinitions(bool withRender) {
    using Json = nlohmann::json;
    auto tool = [](const std::string& name, const std::string& description, Json properties) {
        Json required = Json::array();
        for(auto it = properties.begin(); it != properties.end(); ++it) required.push_back(it.key());
        return Json{{"name", name}, {"description", description}, {"strict", true}, {"eager_input_streaming", true},
                    {"input_schema", {{"type", "object"}, {"properties", properties}, {"required", required}, {"additionalProperties", false}}}};
    };
    auto described = [](Json type, const std::string& description) { type["description"] = description; return type; };
    const Json text = {{"type", "string"}};
    Json tools = Json::array();
    if(withRender) {
        tools.push_back(tool("render",
            "Render a range of bars offline and measure it: loudness (LUFS, peak), spectral balance, the low end's note, stereo image, "
            "level per bar and onset timing against the grid; with stems, each mixer strip too and who masks whom. This is how you "
            "hear. It STOPS PLAYBACK and takes over the transport for some seconds (about as long as the music up to the last bar, "
            "less with fast capture): say you are about to render, and do not render on every small change.",
            {{"from_bar", Json{{"type", "integer"}}}, {"to_bar", described(Json{{"type", "integer"}}, "Last bar rendered, inclusive")},
             {"stems", described(Json{{"type", "boolean"}}, "Also each mixer strip on its own (to find what is buried, one-sided or masking); slower")}}));
        tools.push_back(tool("analyze",
            "More about a file of the last render, or any WAV file: \"onsets\" lists every onset with its distance from the grid, "
            "\"summary\" repeats the measurements.",
            {{"file", described(text, "\"master\", a stem's name as the render listed it, or an absolute path to a .wav")},
             {"detail", described(Json{{"type", "string"}, {"enum", {"summary", "onsets"}}}, "What to return")}}));
    }
    tools.push_back(tool("propose_taste",
        "Propose one line for the user's taste profile, when they have told you something lasting about what they like (\"too "
        "metallic\", \"I preferred the first one\", \"always keep the kick dry\"). They accept or dismiss it in the panel; it "
        "applies from the next conversation. One short line in their terms; never a guess about taste they did not express.",
        {{"entry", described(text, "One line, e.g. \"Snares: warm and short, never metallic.\"")}}));
    tools.push_back(tool("propose_note",
        "Propose a note about how a node or the app behaves, when you learned something that was not in your knowledge files "
        "(a control's real effect, a wiring quirk, a measurement that explained a problem). The user accepts or dismisses it.",
        {{"subject", described(text, "The node or topic (\"AnalogBox\", \"Mixer Pro\")")},
         {"note", described(text, "The fact, in one or two sentences, with the numbers that matter")}}));
    return tools;
}

// The files of a render at `path`: itself and the stems written beside it (<name>_<stem>.wav).
inline std::vector<std::string> renderFiles(const std::string& path) {
    std::vector<std::string> files;
    std::error_code error;
    const std::filesystem::path master(path);
    if(std::filesystem::is_regular_file(master, error)) files.push_back(master.string());
    const std::string stem = master.stem().string() + "_";
    std::vector<std::string> stems;
    for(std::filesystem::directory_iterator it(master.parent_path(), error), end; !error && it != end; it.increment(error)) {
        const auto name = it->path().filename().string();
        if(it->path().extension() != ".wav" || name.rfind(stem, 0) != 0) continue;
        if(name.find("_fullrender") != std::string::npos) continue;   // the uncut capture
        stems.push_back(it->path().string());
    }
    std::sort(stems.begin(), stems.end());
    files.insert(files.end(), stems.begin(), stems.end());
    return files;
}

// The measurements of a render's files as one text.
inline std::string renderReport(const std::vector<std::string>& files, const analysis::Grid& grid, const std::string& masterName) {
    std::ostringstream out;
    std::vector<analysis::Report> stems;
    for(size_t i = 0; i < files.size(); ++i) {
        analysis::Audio audio;
        std::string error;
        std::string name = std::filesystem::path(files[i]).stem().string();
        if(name == masterName) name = "master";
        else if(name.rfind(masterName + "_", 0) == 0) name = name.substr(masterName.size() + 1);
        if(!analysis::readWav(files[i], audio, error)) { out << name << ": " << error << "\n"; continue; }
        const auto report = analysis::measure(audio, name, grid);
        out << analysis::summary(report);
        if(name == "master") {
            out << analysis::barsText(report, grid) << analysis::onsetsText(report, grid, 8, true);
        }
        else { out << analysis::onsetsText(report, grid, 6); stems.push_back(report); }
    }
    out << analysis::compare(stems);
    return out.str();
}

inline std::string runHearTool(const std::string& name, const nlohmann::json& input, const LiveContext& context, HearSession& session,
                               const Defer& defer, bool& isError) {
    isError = false;
    auto fail = [&](const std::string& why) { isError = true; return why; };
    auto str = [&](const char* key) { return input.is_object() && input.contains(key) && input[key].is_string() ? input[key].get<std::string>() : std::string(); };

    if(name == "propose_taste" || name == "propose_note") {
        Proposal proposal;
        proposal.kind = name == "propose_taste" ? Proposal::Kind::Taste : Proposal::Kind::Note;
        proposal.subject = str("subject");
        proposal.text = str(name == "propose_taste" ? "entry" : "note");
        if(proposal.text.empty()) return fail("Nothing to propose.");
        for(const auto& existing : session.proposals) if(existing.text == proposal.text) return "Already proposed; it waits for the user in the panel.";
        if(session.proposals.size() >= 20) return fail("Too many proposals are waiting: let the user go through them first.");
        session.proposals.push_back(proposal);
        return std::string("Proposed. It waits in the panel's ") + (proposal.kind == Proposal::Kind::Taste ? "Taste" : "Knowledge") +
               " tab for the user to accept or dismiss; say in one line that you proposed it.";
    }

    if(name == "render") {
        auto* assistant = ofxOceanodeTimelineAssistantProviders::provider();
        const auto* sequence = context.sequence();
        if(assistant == nullptr || sequence == nullptr || context.manager == nullptr) return fail("No audio addon renders in this build.");
        if(!session.rendersAllowed) return fail("Renders are switched off in the panel (\"Allow renders\"): they stop playback. Reason from the notes and the patch, or ask the user to switch them on.");
        const int fromBar = input.value("from_bar", 1), toBar = input.value("to_bar", 1);
        const auto info = context.songInfo();
        const double bpb = info.beatsPerBar();
        if(fromBar < 1 || toBar < fromBar) return fail("Bars count from 1, and to_bar is the last bar rendered (inclusive).");
        if(toBar - fromBar + 1 > 64) return fail("At most 64 bars a render.");
        const double from = (fromBar - 1) * bpb, to = toBar * bpb;
        if(from >= songEnd(*sequence, info) - 1e-6) return fail("Bar " + std::to_string(fromBar) + " is past the end of the song.");
        if(sequence->play.free) return fail("This timeline runs on a clock of its own: Render Audio follows the global transport and cannot render it.");
        if(session.folder.empty()) return fail("No folder to render to.");
        std::error_code fsError;
        std::filesystem::create_directories(session.folder, fsError);
        const std::string base = "render_" + std::to_string(++session.counter);
        const std::string path = (std::filesystem::path(session.folder) / (base + ".wav")).string();
        // (A file of that name from an earlier session.)
        for(const auto& old : renderFiles(path)) std::filesystem::remove(old, fsError);
        std::string error;
        const bool stems = input.value("stems", false);
        if(!assistant->startRender(context.manager->timelineName(context.ref), from, to, bpb, static_cast<float>(info.bpm), stems, path, error))
            return fail("The render did not start: " + error);
        analysis::Grid grid;
        grid.bpm = info.bpm; grid.beatsPerBar = bpb; grid.startBeat = from;
        const auto started = std::chrono::steady_clock::now();
        const double limit = 120.0 + 4.0 * to * 60.0 / std::max(1.0, info.bpm);
        session.rendering = true;
        // The files are measured off the main thread (stems of many bars take a moment).
        auto measuring = std::make_shared<std::future<std::string>>();
        defer([&session, path, base, grid, started, limit, fromBar, toBar, measuring](std::string& text, bool& failed) {
            auto* provider = ofxOceanodeTimelineAssistantProviders::provider();
            if(measuring->valid()) {
                if(measuring->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
                text = "RENDER of bars " + std::to_string(fromBar) + "-" + std::to_string(toBar) + " (" + std::to_string(session.files.size()) + " file" +
                       (session.files.size() == 1 ? "" : "s") + ", with a 1 s tail). These are measurements, not judgements: the user's ears decide.\n" +
                       measuring->get();
                return true;
            }
            bool ok = false;
            std::string message;
            if(provider == nullptr) { session.rendering = false; failed = true; text = "The audio addon is gone."; return true; }
            if(!provider->renderEnded(ok, message)) {
                if(std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() < limit) return false;
                provider->cancelRender();   // (the transport goes back to the user)
                session.rendering = false;
                failed = true;
                text = "The render took too long and was cancelled.";
                return true;
            }
            session.rendering = false;
            if(!ok) { failed = true; text = "The render failed: " + message; return true; }
            const auto files = renderFiles(path);
            if(files.empty()) { failed = true; text = "The render ended (" + message + ") but wrote no file at " + path + "."; return true; }
            session.files = files;
            session.grid = grid;
            *measuring = std::async(std::launch::async, [files, grid, base]() { return renderReport(files, grid, base); });
            return false;
        });
        return "";
    }

    if(name == "analyze") {
        std::string file = str("file");
        analysis::Grid grid = session.grid;
        std::string path;
        if(!file.empty() && file.front() == '/') {
            path = file;
            const auto info = context.songInfo();
            grid.bpm = info.bpm; grid.beatsPerBar = info.beatsPerBar(); grid.startBeat = 0.0;
        } else {
            if(session.files.empty()) return fail("No render yet: render first, or give an absolute path to a .wav.");
            const auto wanted = lowerCopy(file);
            const std::string master = std::filesystem::path(session.files.front()).stem().string();
            for(const auto& candidate : session.files) {
                std::string label = std::filesystem::path(candidate).stem().string();
                label = label == master ? "master" : (label.rfind(master + "_", 0) == 0 ? label.substr(master.size() + 1) : label);
                if(lowerCopy(label) == wanted) path = candidate;
            }
            if(path.empty()) {
                std::string names = " master;";
                for(size_t i = 1; i < session.files.size(); ++i) names += " " + std::filesystem::path(session.files[i]).stem().string().substr(master.size() + 1) + ";";
                return fail("No file \"" + file + "\" in the last render. Files:" + names);
            }
        }
        analysis::Audio audio;
        std::string error;
        if(!analysis::readWav(path, audio, error)) return fail(error);
        const auto report = analysis::measure(audio, file.empty() ? "file" : file, grid);
        if(str("detail") == "onsets") {
            std::ostringstream out;
            out << "ONSETS of " << report.name << " (beat, distance from the nearest 16th):";
            const double beatSeconds = 60.0 / std::max(1.0, grid.bpm);
            int listed = 0;
            for(const auto& onset : report.onsets) {
                if(++listed > 200) { out << " ..."; break; }
                const double beat = grid.startBeat + onset.seconds / beatSeconds;
                const double off = (beat / 0.25 - std::round(beat / 0.25)) * 0.25 * beatSeconds * 1000.0;
                char buffer[64];
                std::snprintf(buffer, sizeof(buffer), " %.2f (%+.0f ms);", beat, off);
                out << buffer;
            }
            out << "\n" << analysis::onsetsText(report, grid, 16);
            return out.str();
        }
        return analysis::summary(report) + analysis::barsText(report, grid) + analysis::onsetsText(report, grid, 12, lowerCopy(file) == "master");
    }
    return fail("Unknown tool " + name + ".");
}

}  // namespace ofxOceanodeTimelineAssistant
