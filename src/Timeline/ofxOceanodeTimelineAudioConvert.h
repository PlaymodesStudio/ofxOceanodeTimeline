#pragma once

// Sound files that are not WAV, made WAV for Wave tracks (which read WAV
// only: readWaveformCache, the audio engines' wave players). AIFF, MP3, M4A,
// FLAC and CAF are converted with macOS's afconvert, on a worker, into
// <data>/Supercollider/Samples/Converted/<name>_<hash>.wav: the hash is of the
// source's path, size and modification time, so the same file is converted
// once and two files of the same name never share a copy. A preset save then
// embeds the WAV like any other clip file (ofxOceanodeTimelineSampleEmbedding.h).
//
// Used by everything that puts a file on a Wave track: a drop from the
// Finder or the sample browser, "+ Track > Wave track...", a clip's
// "Wave file...", and the composition assistant's place_audio. Header only.

#include "ofMain.h"
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace ofxOceanodeTimelineAudioConvert {

inline std::string extensionOf(const std::string& path) {
    std::string ext = std::filesystem::path(path).extension().string();
    for(auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

inline bool isWav(const std::string& path) { return extensionOf(path) == ".wav"; }

// A file this machine can make WAV.
inline bool convertible(const std::string& path) {
#ifdef TARGET_OSX
    const auto ext = extensionOf(path);
    return ext == ".aif" || ext == ".aiff" || ext == ".aifc" || ext == ".mp3" || ext == ".m4a" || ext == ".flac" || ext == ".caf";
#else
    (void)path;
    return false;
#endif
}

// A file a Wave track can take: WAV, or one converted first.
inline bool placeable(const std::string& path) { return isWav(path) || convertible(path); }

// Main thread (ofToDataPath). Where `source`'s WAV goes.
inline std::string targetPath(const std::string& source) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path absolute = fs::absolute(source, ec);
    const auto size = fs::file_size(absolute, ec);
    const auto time = static_cast<long long>(fs::last_write_time(absolute, ec).time_since_epoch().count());
    const std::size_t hash = std::hash<std::string>()(absolute.string() + "|" + std::to_string(static_cast<unsigned long long>(size)) + "|" + std::to_string(time));
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
    std::string stem = absolute.stem().string();
    if(stem.size() > 60) stem.resize(60);
    const fs::path folder = fs::absolute(fs::path(ofToDataPath("Supercollider/Samples/Converted", true)), ec);
    return (folder / (stem + "_" + std::string(hex, 8) + ".wav")).lexically_normal().string();
}

inline std::string shellQuote(const std::string& text) {
    std::string out = "'";
    for(char c : text) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

// A file's length in seconds without converting it (afinfo, a few ms): for
// the drop outline. 0 when unknown.
inline double durationSeconds(const std::string& path) {
#ifdef TARGET_OSX
    std::string output;
    if(FILE* pipe = popen(("/usr/bin/afinfo " + shellQuote(path) + " 2>/dev/null").c_str(), "r")) {
        char buffer[512];
        while(fgets(buffer, sizeof(buffer), pipe) != nullptr) if(output.size() < 8000) output += buffer;
        pclose(pipe);
    }
    const auto at = output.find("estimated duration:");
    if(at == std::string::npos) return 0.0;
    try { return std::stod(output.substr(at + 19)); } catch(...) { return 0.0; }
#else
    (void)path;
    return 0.0;
#endif
}

// A conversion under way: `done` is set last, then `path` (the WAV) or `error`.
struct Job {
    std::atomic<bool> done{false};
    std::string source, path, error;
};


// Main thread. Starts making `source` WAV; a WAV, or one converted before,
// is done at once. The job may outlive whoever asked for it.
inline std::shared_ptr<Job> start(const std::string& source) {
    namespace fs = std::filesystem;
    auto job = std::make_shared<Job>();
    job->source = source;
    std::error_code ec;
    if(isWav(source)) { job->path = source; job->done = true; return job; }
    if(!fs::is_regular_file(source, ec)) { job->error = "No file " + source; job->done = true; return job; }
    if(!convertible(source)) {
        job->error = fs::path(source).filename().string() + " is not WAV, and this machine cannot convert " + extensionOf(source) + " files.";
        job->done = true;
        return job;
    }
    const std::string target = targetPath(source);
    if(fs::is_regular_file(target, ec) && fs::file_size(target, ec) > 44) { job->path = target; job->done = true; return job; }
    std::thread([job, source, target]() {
        std::error_code error;
        fs::create_directories(fs::path(target).parent_path(), error);
        // Under another name until whole: a clip never reads half a file.
        const std::string part = target + ".part.wav";
        // 24 bit keeps what an AIFF or FLAC holds; a 16-bit or MP3 source only costs disk.
        const std::string command = "/usr/bin/afconvert -f WAVE -d LEI24 " + shellQuote(source) + " " + shellQuote(part) + " 2>&1";
        std::string output;
        if(FILE* pipe = popen(command.c_str(), "r")) {
            char buffer[512];
            while(fgets(buffer, sizeof(buffer), pipe) != nullptr) if(output.size() < 2000) output += buffer;
            const int status = pclose(pipe);
            if(status == 0) fs::rename(part, target, error);
            else {
                fs::remove(part, error);
                job->error = "Could not convert " + fs::path(source).filename().string() + " to WAV" + (output.empty() ? "." : ": " + output.substr(0, 200));
            }
        } else {
            job->error = "Could not run afconvert.";
        }
        if(job->error.empty()) {
            if(error) job->error = "Could not write " + target + ": " + error.message();
            else job->path = target;
        }
        if(!job->error.empty()) ofLogWarning("ofxOceanodeTimeline") << job->error;
        job->done.store(true, std::memory_order_release);
    }).detach();
    return job;
}

}  // namespace ofxOceanodeTimelineAudioConvert
