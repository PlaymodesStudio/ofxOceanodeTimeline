#pragma once

// Preset-local audio for Wave Track clips: a save copies each clip's file into
// "<preset folder>/samples/" and writes that copy's path, so a preset folder
// carries its audio with it. Only the saved path changes: the running clip
// keeps the file it was pointed at.
//
// The same convention as the sample synths of ofxOceanodeSuperCollider
// (scSampleEmbedding.h: samples/<content hash><extension>, one copy per
// distinct file), written again here because this addon does not depend on
// that one.

#include "ofMain.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <tuple>

namespace ofxOceanodeTimelineSamples {

constexpr const char* kWavePathKey = "waveFilePath";

// Where a clip's file is: as given, inside the data folder, or inside
// Supercollider/Samples. The input when it is nowhere.
inline std::string resolveAudioPath(const std::string& input) {
    if(input.empty()) return {};
    if(ofFile::doesFileExist(input)) return input;
    const std::string dataPath = ofToDataPath(input, true);
    if(ofFile::doesFileExist(dataPath)) return dataPath;
    const std::string samplePath = ofToDataPath("Supercollider/Samples/" + input, true);
    if(ofFile::doesFileExist(samplePath)) return samplePath;
    return input;
}

inline std::filesystem::path dataRoot() {
    namespace fs = std::filesystem;
    fs::path data = fs::path(ofToDataPath("", true)).lexically_normal();
    if(!data.has_filename()) data = data.parent_path();
    return data;
}

inline bool isInside(const std::filesystem::path& relative) {
    return !relative.empty() && relative != "." && *relative.begin() != "..";
}

// True when a save folder lives inside the data folder (Presets/, Macros/...).
// Copy, cut, encapsulate and canvas undo save through clipboardPreset or the
// system temp folder, which are deleted afterwards: nothing is embedded there.
inline bool isDurableSaveFolder(const std::string& folder) {
    namespace fs = std::filesystem;
    if(folder.empty()) return false;
    try {
        const fs::path target = fs::weakly_canonical(fs::path(ofToDataPath(folder, true)));
        for(const auto& part : target) if(part == "clipboardPreset") return false;
        return isInside(target.lexically_relative(fs::weakly_canonical(dataRoot())));
    } catch(const std::exception&) {
        return false;
    }
}

// Where a save into `folder` keeps its samples (absolute); empty: nowhere, the
// paths are saved as they are. A macro saved inside the open preset shares the
// preset's samples folder (its own folder's name changes when it is
// duplicated); anything else (a preset, a global macro, a source saved from a
// Macro Morphing Track) keeps them in its own folder.
inline std::string saveRoot(const std::string& folder, const std::string& currentPreset = std::string()) {
    namespace fs = std::filesystem;
    if(!isDurableSaveFolder(folder)) return {};
    try {
        const fs::path target = fs::weakly_canonical(fs::path(ofToDataPath(folder, true)));
        if(!currentPreset.empty()) {
            const fs::path preset = fs::weakly_canonical(fs::path(ofToDataPath(currentPreset, true)));
            if(isInside(target.lexically_relative(preset))) return preset.string();
        }
        return target.string();
    } catch(const std::exception&) {
        return {};
    }
}

// An embedded name: 16 lowercase hex digits (the content hash) + extension.
inline bool isHashName(const std::filesystem::path& file) {
    const std::string stem = file.stem().string();
    if(stem.size() != 16) return false;
    for(char c : stem) if(!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

// FNV-1a of the whole file, kept per (path, size, modification time): audio
// files are large, and an unchanged one is read once per session.
inline bool contentHash(const std::filesystem::path& source, uint64_t& hash) {
    namespace fs = std::filesystem;
    static std::mutex mutex;
    static std::map<std::string, std::tuple<uintmax_t, fs::file_time_type, uint64_t>> cache;
    std::error_code ec;
    const uintmax_t size = fs::file_size(source, ec);
    const bool statOk = !ec;
    const fs::file_time_type mtime = statOk ? fs::last_write_time(source, ec) : fs::file_time_type{};
    const bool cacheable = statOk && !ec;
    const std::string key = source.string();
    if(cacheable) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = cache.find(key);
        if(it != cache.end() && std::get<0>(it->second) == size && std::get<1>(it->second) == mtime) {
            hash = std::get<2>(it->second);
            return true;
        }
    }
    std::ifstream input(source, std::ios::binary);
    if(!input) return false;
    hash = 14695981039346656037ULL;
    char buffer[65536];
    while(input) {
        input.read(buffer, sizeof(buffer));
        for(std::streamsize i = 0; i < input.gcount(); ++i) {
            hash ^= static_cast<unsigned char>(buffer[i]);
            hash *= 1099511628211ULL;
        }
    }
    if(!input.eof()) return false;
    if(cacheable) {
        std::lock_guard<std::mutex> lock(mutex);
        cache[key] = std::make_tuple(size, mtime, hash);
    }
    return true;
}

// Copies the file `stored` names into "<root>/samples/" (unless it is there
// already) and returns the path to save: relative to the data folder. A file
// that is missing or cannot be copied keeps its path, and the save goes on.
inline std::string embed(const std::string& stored, const std::string& root) {
    namespace fs = std::filesystem;
    if(stored.empty() || root.empty()) return stored;
    try {
        const fs::path source = fs::path(ofToDataPath(resolveAudioPath(stored), true));
        std::error_code ec;
        const fs::path samples = fs::path(root) / "samples";
        std::string fileName;
        if(!fs::is_regular_file(source, ec)) {
            // Its file is gone (the preset it was loaded from was renamed or
            // deleted), but this root holds the same sample: that one.
            if(!isHashName(source.filename()) || !fs::is_regular_file(samples / source.filename(), ec)) return stored;
            fileName = source.filename().string();
        } else if(isHashName(source.filename()) && fs::equivalent(source.parent_path(), samples, ec)) {
            // Already one of this root's samples: it is its own destination.
            fileName = source.filename().string();
        } else {
            uint64_t hash = 0;
            if(!contentHash(source, hash)) return stored;
            std::ostringstream name;
            name << std::hex << std::setw(16) << std::setfill('0') << hash << source.extension().string();
            fileName = name.str();
        }
        const fs::path destination = samples / fileName;
        fs::create_directories(samples);
        if(!fs::exists(destination)) fs::copy_file(source, destination);
        else if(!fs::is_regular_file(destination, ec)) return stored;
        const fs::path relative = fs::weakly_canonical(destination).lexically_relative(fs::weakly_canonical(dataRoot()));
        return isInside(relative) ? relative.generic_string() : "samples/" + fileName;
    } catch(const std::exception& e) {
        ofLogWarning("ofxOceanodeTimeline") << "Could not copy " << stored << " into the preset's samples: " << e.what();
        return stored;
    }
}

template<typename Visit>
inline void forEachWavePath(ofJson& json, const Visit& visit) {
    if(json.is_object()) {
        for(auto it = json.begin(); it != json.end(); ++it) {
            if(it.key() == kWavePathKey) {
                if(it.value().is_string() && !it.value().get_ref<const std::string&>().empty()) visit(it.value());
            } else if(it.value().is_structured()) {
                forEachWavePath(it.value(), visit);
            }
        }
    } else if(json.is_array()) {
        for(auto& child : json) if(child.is_structured()) forEachWavePath(child, visit);
    }
}

// Before writing a timeline document: every Wave clip's file embedded under
// `root` (see saveRoot), one copy and one hash per distinct file.
inline void embedWavePaths(ofJson& json, const std::string& root) {
    if(root.empty()) return;
    std::map<std::string, std::string> done;
    forEachWavePath(json, [&](ofJson& value) {
        const std::string stored = value.get<std::string>();
        auto found = done.find(stored);
        if(found == done.end()) found = done.emplace(stored, embed(stored, root)).first;
        value = found->second;
    });
}

// After reading a timeline document from `folder`: an embedded path
// (".../samples/<file>": relative, or absolute and missing here) is the file
// in the samples folder of the folder it is read from, or of one above it (a
// macro inside a preset), whatever that folder was called when it was saved.
// So a preset that was renamed, duplicated or moved still finds its audio.
inline void rebaseWavePaths(ofJson& json, const std::string& folder) {
    namespace fs = std::filesystem;
    if(folder.empty()) return;
    forEachWavePath(json, [&](ofJson& value) {
        try {
            const fs::path stored(value.get<std::string>());
            if(stored.parent_path().filename() != "samples") return;
            std::error_code found;
            if(stored.is_absolute() && fs::exists(stored, found)) return;
            fs::path at = fs::path(ofToDataPath(folder, true)).lexically_normal();
            if(!at.has_filename()) at = at.parent_path();
            for(int level = 0; level < 4 && at.has_relative_path(); ++level, at = at.parent_path()) {
                const fs::path candidate = at / "samples" / stored.filename();
                std::error_code ec;
                if(fs::is_regular_file(candidate, ec)) { value = candidate.string(); return; }
            }
        } catch(const std::exception&) {}
    });
}

} // namespace ofxOceanodeTimelineSamples
