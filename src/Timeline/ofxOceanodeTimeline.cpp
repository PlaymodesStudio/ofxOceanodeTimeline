#include "Timeline/ofxOceanodeTimeline.h"

#include "Managers/ofxOceanodeContainer.h"
#include "Managers/PresetSaveCleanup.h"
#include "ofxOceanodeParameter.h"
#include "Nodes/ofxOceanodeNodeModel.h"
#include "Nodes/Default_Nodes/Base/baseOscillator.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <cctype>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <locale.h>
#include <cstring>
#if defined(__APPLE__)
#include <xlocale.h>
#endif
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <string_view>
#include <type_traits>
#include "Timeline/ofxOceanodeTimelineInternal.h"
#include "Timeline/ofxOceanodeTimelineSampleEmbedding.h"
#include "Timeline/ofxOceanodeTimelineTempoLfo.h"

using namespace ofxOceanodeTimelineDetail;

namespace ofxOceanodeTimelineCurve {

CurveInterpolationMode curveInterpolationMode(const std::string& name) {
    if(name == "Step") return CurveInterpolationMode::Step;
    if(name == "Log / Exp") return CurveInterpolationMode::LogExp;
    if(name == "Sigmoid") return CurveInterpolationMode::Sigmoid;
    return CurveInterpolationMode::Linear;
}

float sigmoidFlex(float x, float inflection, float steepness) {
    x = ofClamp(x, 0.0f, 1.0f);
    inflection = ofClamp(inflection, 0.01f, 0.99f);
    steepness = ofClamp(steepness, 0.1f, 10.0f);
    // The neutral sigmoid must be an exact identity. Besides avoiding tiny
    // floating-point bends, this makes newly-created curve segments truly
    // linear in both evaluation and drawing.
    if(std::abs(inflection - 0.5f) <= 1e-6f && std::abs(steepness - 1.0f) <= 1e-6f) return x;
    constexpr float epsilon = 0.0001f;
    if(x < epsilon) return 0.0f;
    if(x > 1.0f - epsilon) return 1.0f;
    const float xSafe = ofClamp(x, epsilon, 1.0f - epsilon);
    const float pSafe = ofClamp(inflection, epsilon, 1.0f - epsilon);
    const float a = std::pow(xSafe / pSafe, steepness);
    const float b = std::pow((1.0f - xSafe) / (1.0f - pSafe), steepness);
    const float denominator = a + b;
    return denominator < epsilon ? 0.5f : a / denominator;
}

float curveSegmentShape(float x, CurveInterpolationMode interpolation,
                        const ofxOceanodeTimelineCurveTension& tension) {
    x = ofClamp(x, 0.0f, 1.0f);
    switch(interpolation) {
        case CurveInterpolationMode::Step: return x >= 1.0f ? 1.0f : 0.0f;
        case CurveInterpolationMode::Linear: return x;
        case CurveInterpolationMode::LogExp:
            // steepness is clamped symmetrically around 1 (0.1 <-> 10) so the
            // "logarithmic" (steepness < 1) and "exponential" (steepness > 1)
            // ends are true reciprocals of each other and bend by comparable
            // amounts. A lower bound closer to 0 makes pow(x, steepness)
            // degenerate into a near-vertical rise right at x=0 followed by a
            // flat plateau, which reads as "broken" rather than "logarithmic".
            return std::pow(x, ofClamp(tension.steepness, 0.1f, 10.0f));
        case CurveInterpolationMode::Sigmoid:
            return sigmoidFlex(x, tension.inflection, tension.steepness);
    }
    return x;
}

float valueAtBeat(const std::vector<ofxOceanodeTimelineCurvePoint>& points,
                  const std::vector<ofxOceanodeTimelineCurveTension>& tensions,
                  const std::string& interpolation, double beat, float fallback) {
    if(points.empty()) return fallback;
    if(points.size() == 1) return points.front().value;
    if(beat < points.front().beat) return points.front().value;
    if(beat >= points.back().beat) return points.back().value;
    const auto mode = curveInterpolationMode(interpolation);
    // The segment starting at or before the beat. Two points on one beat are
    // a vertical step, in effect from that beat on: an event on the beat (a
    // kick the curve opens for) already gets the later point's value.
    const auto right = std::upper_bound(points.begin() + 1, points.end(), beat,
        [](double targetBeat, const ofxOceanodeTimelineCurvePoint& point) {
            return targetBeat < point.beat;
        });
    const size_t i = static_cast<size_t>(right - points.begin());
    const double span = std::max(1e-9, points[i].beat - points[i - 1].beat);
    const float t = static_cast<float>(ofClamp((beat - points[i - 1].beat) / span, 0.0, 1.0));
    const auto tension = i - 1 < tensions.size() ? tensions[i - 1] : ofxOceanodeTimelineCurveTension{};
    return ofLerp(points[i - 1].value, points[i].value, curveSegmentShape(t, mode, tension));
}

ofxOceanodeTimelineCurveTension fitSegmentShape(const std::vector<ofxOceanodeTimelineCurvePoint>& points,
                                                const std::vector<ofxOceanodeTimelineCurveTension>& tensions,
                                                const std::string& interpolation, double x0, double x1) {
    const auto mode = curveInterpolationMode(interpolation);
    const float fallback = points.empty() ? 0.0f : points.front().value;
    auto valueAt = [&](double beat) { return valueAtBeat(points, tensions, interpolation, beat, fallback); };
    ofxOceanodeTimelineCurveTension best{};
    if(mode == CurveInterpolationMode::Linear || mode == CurveInterpolationMode::Step) return best;
    const float v0 = valueAt(x0), v1 = valueAt(x1);
    if(std::abs(v1 - v0) < 1e-6f) return best;
    constexpr int kSamples = 16;
    float target[kSamples];
    for(int i = 0; i < kSamples; ++i) target[i] = valueAt(x0 + (x1 - x0) * (i + 1) / (kSamples + 1.0));
    double bestError = 1e30;
    for(int a = 0; a < 50; ++a) {
        const float inflection = 0.01f + a * (0.98f / 49.0f);
        for(int b = 0; b < 48; ++b) {
            const float steepness = 0.1f * std::pow(100.0f, b / 47.0f); // 0.1 .. 10
            const ofxOceanodeTimelineCurveTension candidate{inflection, steepness};
            double error = 0.0;
            for(int i = 0; i < kSamples && error < bestError; ++i) {
                const float u = static_cast<float>((i + 1) / (kSamples + 1.0));
                const float d = ofLerp(v0, v1, curveSegmentShape(u, mode, candidate)) - target[i];
                error += d * d;
            }
            if(error < bestError) { bestError = error; best = candidate; }
        }
    }
    // Refine around the best grid point.
    const ofxOceanodeTimelineCurveTension coarse = best;
    for(int a = -20; a <= 20; ++a) {
        const float inflection = ofClamp(coarse.inflection + a * 0.001f, 0.01f, 0.99f);
        for(int b = -20; b <= 20; ++b) {
            const float steepness = ofClamp(coarse.steepness * std::pow(1.005f, static_cast<float>(b)), 0.1f, 10.0f);
            const ofxOceanodeTimelineCurveTension candidate{inflection, steepness};
            double error = 0.0;
            for(int i = 0; i < kSamples && error < bestError; ++i) {
                const float u = static_cast<float>((i + 1) / (kSamples + 1.0));
                const float d = ofLerp(v0, v1, curveSegmentShape(u, mode, candidate)) - target[i];
                error += d * d;
            }
            if(error < bestError) { bestError = error; best = candidate; }
        }
    }
    return best;
}
} // namespace ofxOceanodeTimelineCurve

namespace ofxOceanodeTimelineWaveform {
const std::vector<std::string>& crossfadeCurves() {
    static const std::vector<std::string> curves{"Equal power", "Linear", "S-curve", "Fast start", "Slow start"};
    return curves;
}

float crossfadeShape(const std::string& curve, float position) {
    const float t = ofClamp(position, 0.0f, 1.0f);
    if(curve == "Linear") return t;
    if(curve == "S-curve") return t * t * (3.0f - 2.0f * t);
    if(curve == "Fast start") return 1.0f - (1.0f - t) * (1.0f - t);
    if(curve == "Slow start") return t * t;
    return std::sin(t * 1.57079632679f); // equal power: the two sum to a constant loudness
}

bool slice(const ofxOceanodeTimelineClip& clip, float bpm, double& start, double& span) {
    const double content = ofxOceanodeTimelineClipTime::sourceDuration(clip);
    const double file = std::max(content + clip.waveSourceStartBeat,
        clip.waveFileDurationBeats > 0.0 ? clip.waveFileDurationBeats
        : clip.waveFileDurationMs > 0.0 ? clip.waveFileDurationMs * std::max(1.0f, bpm) / 60000.0
        : content);
    if(!(file > 0.0)) return false;
    start = std::max(0.0, std::min(1.0, clip.waveSourceStartBeat / file));
    span = std::min(content / file, 1.0 - start);
    return span > 0.0;
}

float peak(const ofxOceanodeTimelineClip& clip, float bpm) {
    double start = 0.0, span = 0.0;
    if(!slice(clip, bpm, start, span)) return 0.0f;
    float loudest = 0.0f;
    for(int channel = 0; channel < clip.waveNumChannels; ++channel) {
        float low = 0.0f, high = 0.0f;
        if(range(clip.waveformPeaks, clip.waveNumChannels, channel, start, start + span, low, high))
            loudest = std::max({loudest, std::abs(low), std::abs(high)});
    }
    return loudest;
}

Fades resolveFades(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip) {
    Fades result;
    fades(clip, result.in, result.out);
    result.inTension = clip.waveFadeInTension;
    result.outTension = clip.waveFadeOutTension;
    const double length = std::max(0.0, clip.durationBeats), start = clip.startBeat, end = start + length;
    constexpr double epsilon = 1e-6;
    if(track.isWaveTrack && !clip.muted) {
        // Staggered neighbours that sound only: a clip lying wholly inside
        // another just mixes with it, and one with no file is not faded for.
        double crossIn = 0.0, crossOutFrom = end;
        for(const auto& other : track.clips) {
            if(&other == &clip || other.id == clip.id || other.muted || other.waveFilePath.empty()) continue;
            const double otherEnd = other.startBeat + other.durationBeats;
            if(other.startBeat < start - epsilon && otherEnd > start + epsilon && otherEnd <= end + epsilon)
                crossIn = std::max(crossIn, otherEnd - start);
            if(other.startBeat > start + epsilon && other.startBeat < end - epsilon && otherEnd >= end - epsilon &&
               other.startBeat < crossOutFrom) {
                crossOutFrom = other.startBeat;
                result.crossOutClipId = other.id;
                result.outCurve = other.waveCrossfadeCurve;
            }
        }
        if(crossIn > 0.0) {
            result.crossIn = true;
            result.in = std::min(crossIn, length);
            result.inCurve = clip.waveCrossfadeCurve;
        }
        if(crossOutFrom < end) {
            result.crossOut = true;
            result.out = end - crossOutFrom;
        }
        result.out = std::min(result.out, length - result.in);
    }
    return result;
}

float fadeGain(const Fades& fades, const ofxOceanodeTimelineClip& clip, double localBeat) {
    using ofxOceanodeTimelineCurve::sigmoidFlex;
    float gain = 1.0f;
    if(fades.in > 0.0 && localBeat < fades.in) {
        const float t = static_cast<float>(std::max(0.0, localBeat / fades.in));
        gain = fades.crossIn ? crossfadeShape(fades.inCurve, t) : sigmoidFlex(t, fades.inTension.inflection, fades.inTension.steepness);
    }
    if(fades.out > 0.0 && localBeat > clip.durationBeats - fades.out) {
        const float t = static_cast<float>(std::max(0.0, (clip.durationBeats - localBeat) / fades.out));
        gain *= fades.crossOut ? crossfadeShape(fades.outCurve, t) : sigmoidFlex(t, fades.outTension.inflection, fades.outTension.steepness);
    }
    return gain;
}

float fadeGain(const ofxOceanodeTimelineClip& clip, double localBeat) {
    Fades own;
    fades(clip, own.in, own.out);
    own.inTension = clip.waveFadeInTension;
    own.outTension = clip.waveFadeOutTension;
    return fadeGain(own, clip, localBeat);
}
} // namespace ofxOceanodeTimelineWaveform

namespace {

std::string resolveTimelineAudioPath(const std::string& input) {
    return ofxOceanodeTimelineSamples::resolveAudioPath(input);
}

// Reads a WAV file's channel count, duration and envelope cache (see
// ofxOceanodeTimelineWaveform): PCM 8/16/24/32 and 32/64 bit float, first
// fmt/data chunks used. Pure file IO with no SuperCollider dependency, safe
// to call whether or not an audio provider is registered.
// filePath is in/out: it is rewritten when the file is found through the
// data/Samples search path rather than as given.
bool readWaveformCache(std::string& filePath, int& outNumChannels,
                       double& outDurationMs, std::vector<float>& outPeaks) {
    outNumChannels = 0;
    outDurationMs = 0.0;
    outPeaks.clear();
    if(filePath.empty()) return true;

    const std::string resolvedPath = resolveTimelineAudioPath(filePath);
    if(resolvedPath != filePath && ofFile::doesFileExist(resolvedPath))
        filePath = resolvedPath;

    ofFile file(filePath, ofFile::ReadOnly, true);
    if(!file.is_open()) {
        ofLogWarning("ofxOceanodeTimeline") << "Could not open wave file: " << filePath;
        return false;
    }

    char riff[4], wave[4];
    uint32_t riffSize = 0;
    if(!file.read((char*)&riff, 4) || !file.read((char*)&riffSize, 4) || !file.read((char*)&wave, 4)) {
        ofLogWarning("ofxOceanodeTimeline") << "Invalid or truncated wave header: " << filePath;
        file.close();
        return false;
    }
    if(std::strncmp(riff, "RIFF", 4) != 0 || std::strncmp(wave, "WAVE", 4) != 0) {
        ofLogWarning("ofxOceanodeTimeline") << "Selected file is not a RIFF/WAVE file: " << filePath;
        file.close();
        return false;
    }

    int numChannels = 0;
    uint32_t sampleRate = 0;
    uint16_t bitsPerSample = 0;
    uint16_t formatType = 0;
    uint32_t dataSize = 0;
    bool haveFmt = false, haveData = false;
    std::streamoff dataStart = 0;

    while(true) {
        char chunkId[4];
        uint32_t chunkSize = 0;
        if(!file.read((char*)&chunkId, 4)) break;
        if(!file.read((char*)&chunkSize, 4)) break;

        if(std::strncmp(chunkId, "fmt ", 4) == 0 && chunkSize >= 16) {
            uint16_t channels = 0, bits = 0;
            uint32_t srate = 0, byteRate = 0;
            uint16_t blockAlign = 0;
            file.read((char*)&formatType, 2);
            file.read((char*)&channels, 2);
            file.read((char*)&srate, 4);
            file.read((char*)&byteRate, 4);
            file.read((char*)&blockAlign, 2);
            file.read((char*)&bits, 2);
            numChannels = channels;
            sampleRate = srate;
            bitsPerSample = bits;
            haveFmt = true;
            if(chunkSize > 16) {
                const uint32_t extraBytes = chunkSize - 16;
                // WAVE_FORMAT_EXTENSIBLE wraps the real PCM/float subtype
                // in a 40-byte fmt chunk. Recover that subtype so a 32-bit
                // PCM file is not interpreted as IEEE float samples.
                if(formatType == 0xFFFE && extraBytes >= 24) {
                    uint16_t extensionSize = 0, validBits = 0, subtype = 0;
                    uint32_t channelMask = 0;
                    file.read((char*)&extensionSize, 2);
                    file.read((char*)&validBits, 2);
                    file.read((char*)&channelMask, 4);
                    file.read((char*)&subtype, 2);
                    formatType = subtype;
                    if(extraBytes > 10) file.seekg(extraBytes - 10, std::ios::cur);
                } else {
                    file.seekg(extraBytes, std::ios::cur);
                }
            }
        } else if(std::strncmp(chunkId, "data", 4) == 0) {
            dataSize = chunkSize;
            dataStart = file.tellg();
            haveData = true;
            break;
        } else {
            file.seekg(chunkSize, std::ios::cur);
        }
        if(chunkSize & 1u) file.seekg(1, std::ios::cur);
    }

    if(!haveFmt || !haveData || sampleRate == 0 || numChannels <= 0 || numChannels > 16 || bitsPerSample == 0) {
        ofLogWarning("ofxOceanodeTimeline") << "Wave file has no usable fmt/data chunks: " << filePath;
        file.close();
        return false;
    }

    const int bytesPerSample = bitsPerSample / 8;
    // As before, a 32 bit file that is not plain PCM is read as float.
    const bool isFloat = bitsPerSample == 64 || (bitsPerSample == 32 && formatType != 1);
    if(bitsPerSample != 8 && bitsPerSample != 16 && bitsPerSample != 24 && bitsPerSample != 32 && bitsPerSample != 64) {
        ofLogWarning("ofxOceanodeTimeline") << "Unsupported wave bit depth (" << bitsPerSample
            << ") in " << filePath;
        file.close();
        return false;
    }
    // A header can state more data than the file holds (a recording that was
    // cut short) or none at all (a streamed file): what is there counts.
    file.seekg(0, std::ios::end);
    const std::streamoff fileEnd = file.tellg();
    const uint64_t available = fileEnd > dataStart ? static_cast<uint64_t>(fileEnd - dataStart) : 0;
    const uint64_t dataBytes = dataSize == 0 ? available : std::min<uint64_t>(dataSize, available);
    const size_t frameBytes = static_cast<size_t>(bytesPerSample) * numChannels;
    const int64_t totalFrames = static_cast<int64_t>(dataBytes / frameBytes);
    outDurationMs = static_cast<double>(totalFrames) / sampleRate * 1000.0;
    outNumChannels = numChannels;
    if(totalFrames <= 0) {
        file.close();
        return true;
    }

    // Each bin takes the frames of its own slice of the file, so the last
    // bin ends on the last frame whatever the file's length.
    const int bins = static_cast<int>(std::min<int64_t>(ofxOceanodeTimelineWaveform::kMaxBins, totalFrames));
    outPeaks.assign(static_cast<size_t>(numChannels) * bins * 2, 0.0f);
    auto sampleAt = [&](const char* at) {
        double sample = 0.0;
        if(isFloat) {
            if(bitsPerSample == 32) { float raw = 0.0f; std::memcpy(&raw, at, 4); sample = raw; }
            else std::memcpy(&sample, at, 8);
            if(!std::isfinite(sample)) sample = 0.0;
        } else if(bitsPerSample == 8) {
            sample = (static_cast<unsigned char>(*at) - 128.0) / 128.0;
        } else if(bitsPerSample == 16) {
            int16_t raw = 0;
            std::memcpy(&raw, at, 2);
            sample = raw / 32768.0;
        } else if(bitsPerSample == 24) {
            int32_t raw = 0;
            std::memcpy(&raw, at, 3);
            if(raw & 0x800000) raw |= static_cast<int32_t>(0xFF000000);
            sample = raw / 8388608.0;
        } else {
            int32_t raw = 0;
            std::memcpy(&raw, at, 4);
            sample = raw / 2147483648.0;
        }
        return static_cast<float>(sample);
    };
    file.clear();
    file.seekg(dataStart, std::ios::beg);
    constexpr int64_t kBlockFrames = 16384;
    std::vector<char> block(static_cast<size_t>(kBlockFrames) * frameBytes);
    int64_t frame = 0;
    int bin = 0;
    int64_t binEnd = totalFrames / bins; // of bin 0: frame * bins / totalFrames
    bool binStarted = false;
    while(frame < totalFrames) {
        const int64_t wanted = std::min(kBlockFrames, totalFrames - frame);
        file.read(block.data(), static_cast<std::streamsize>(wanted * frameBytes));
        const int64_t got = static_cast<int64_t>(file.gcount()) / static_cast<int64_t>(frameBytes);
        if(got <= 0) break;
        for(int64_t f = 0; f < got; ++f, ++frame) {
            while(frame >= binEnd && bin < bins - 1) {
                ++bin;
                binEnd = (static_cast<int64_t>(bin) + 1) * totalFrames / bins;
                binStarted = false;
            }
            const char* at = block.data() + static_cast<size_t>(f) * frameBytes;
            for(int ch = 0; ch < numChannels; ++ch) {
                const float sample = sampleAt(at + static_cast<size_t>(ch) * bytesPerSample);
                float* pair = outPeaks.data() + (static_cast<size_t>(ch) * bins + bin) * 2;
                if(!binStarted) pair[0] = pair[1] = sample;
                else {
                    if(sample < pair[0]) pair[0] = sample;
                    if(sample > pair[1]) pair[1] = sample;
                }
            }
            binStarted = true;
        }
        if(got < wanted) break;
    }
    file.close();
    return true;
}

constexpr float kFrequencyGridFactors[3] = {1.0f, 2.0f / 3.0f, 1.5f}; // straight, triplet, dotted
float lfoUnmapValue(float minimum, float maximum, bool logScale, float value) {
    if(logScale && minimum > 0.0f && maximum > minimum) {
        const double v = std::max<double>(value, minimum);
        return ofClamp(static_cast<float>(std::log(v / minimum) / std::log(static_cast<double>(maximum) / minimum)), 0.0f, 1.0f);
    }
    if(std::abs(maximum - minimum) < 1e-9f) return 0.0f;
    return ofClamp((value - minimum) / (maximum - minimum), 0.0f, 1.0f);
}

float normalizedLfoLaneValue(const ofxOceanodeTimelineLane& lane, double beat,
                             float fallback) {
    if(lane.curveInterpolation == "Value") return lane.lfoValue;
    return valueAtBeat(lane.curvePoints, lane.curveTensions,
                       lane.curveInterpolation, beat, fallback);
}
} // namespace
namespace ofxOceanodeTimelineLfo {



float laneValueFromNormalized(const ofxOceanodeTimelineLane& lane, float normalized) {
    return static_cast<float>(lfoMapNormalized(lane.valueMin, lane.valueMax, lfoLaneIsLog(lane), normalized));
}

float laneNormalizedFromValue(const ofxOceanodeTimelineLane& lane, float value) {
    return lfoUnmapValue(lane.valueMin, lane.valueMax, lfoLaneIsLog(lane), value);
}

const std::vector<float>& frequencyGridValues(int mode) {
    struct Grids {
        std::vector<float> values[3];
        Grids() {
            const auto* definition = lfoParameterDefinition("frequency");
            const float lo = definition != nullptr ? definition->minimum : 0.125f;
            const float hi = definition != nullptr ? definition->maximum : 64.0f;
            for(int m = 0; m < 3; ++m) {
                for(int exponent = -4; exponent <= 7; ++exponent) {
                    const float value = std::ldexp(1.0f, exponent) * kFrequencyGridFactors[m];
                    if(value >= lo - 1e-6f && value <= hi + 1e-6f) values[m].push_back(value);
                }
            }
        }
    };
    static const Grids grids;
    return grids.values[std::max(0, std::min(2, mode))];
}

std::string frequencyGridLabel(float beats, int mode) {
    const int m = std::max(0, std::min(2, mode));
    const float base = beats / kFrequencyGridFactors[m]; // the straight length it derives from
    std::string label = base < 1.0f ? "1/" + ofToString(static_cast<int>(std::lround(1.0f / base)))
                                    : ofToString(static_cast<int>(std::lround(base)));
    if(m == 1) label += "T";
    else if(m == 2) label += ".";
    return label;
}

float snapFrequencyValue(float beats, int mode) {
    // Nearest grid value in log distance (musically: nearest note length of the mode).
    const auto& grid = frequencyGridValues(mode);
    float best = grid.front();
    double bestDistance = 1e30;
    for(float g : grid) {
        const double distance = std::abs(std::log(std::max(1e-6f, beats) / g));
        if(distance < bestDistance) { bestDistance = distance; best = g; }
    }
    return best;
}

float evaluateParameter(const ofxOceanodeTimelineLane& lfoLane,
                        const std::string& parameter, double sourceBeat,
                        float fallback, const ofxOceanodeTimelinePlayContext* context) {
    const auto* definition = lfoParameterDefinition(parameter);
    if(definition == nullptr) return fallback;
    for(const auto& lane : lfoLane.lfoControls) {
        if(!lfoControlAudible(lfoLane, lane) || lane.lfoParameter != parameter ||
           (context != nullptr && ofxOceanodeTimelineLaneChanceSilenced(lane, *context))) continue;
        const float defaultNormalized = lfoUnmapValue(definition->minimum, definition->maximum,
                                                      lfoLaneIsLog(lane), definition->defaultValue);
        const float normalized = normalizedLfoLaneValue(lane, sourceBeat, defaultNormalized);
        return static_cast<float>(lfoMapNormalized(definition->minimum, definition->maximum,
                                                   lfoLaneIsLog(lane), normalized));
    }
    return fallback;
}

double cyclesAt(const ofxOceanodeTimelineLane& lfoLane, double sourceBeat, const ofxOceanodeTimelinePlayContext* context) {
    return lfoCycles(lfoLane, sourceBeat, context);
}

bool controlAudible(const ofxOceanodeTimelineLane& lfoLane, const ofxOceanodeTimelineLane& control) {
    return lfoControlAudible(lfoLane, control);
}

void ensureControls(ofxOceanodeTimelineLane& lfoLane, double contentDurationBeats) {
    // Missing ones are added, then all are put in kLfoParameters order;
    // anything that is not a known control is dropped.
    std::vector<ofxOceanodeTimelineLane> controls;
    controls.reserve(sizeof(kLfoParameters) / sizeof(kLfoParameters[0]));
    for(const auto& definition : kLfoParameters) {
        const auto found = std::find_if(lfoLane.lfoControls.begin(), lfoLane.lfoControls.end(),
            [&](const auto& control) { return control.lfoParameter == definition.id; });
        if(found != lfoLane.lfoControls.end()) {
            controls.push_back(std::move(*found));
            controls.back().id = ofxOceanodeTimelineLfoControlKey(lfoLane.id, definition.id);
            continue;
        }
        ofxOceanodeTimelineLane control;
        control.name = definition.name;
        control.type = ofxOceanodeTimelineLaneType::Curve;
        control.lfoParameter = definition.id;
        control.id = ofxOceanodeTimelineLfoControlKey(lfoLane.id, definition.id);
        control.valueMin = definition.minimum;
        control.valueMax = definition.maximum;
        if(control.lfoParameter == "frequency") control.lfoSnap = true;
        const float normalized = lfoUnmapValue(definition.minimum, definition.maximum,
                                               lfoLaneIsLog(control), definition.defaultValue);
        control.lfoValue = normalized;
        control.curvePoints = {{0.0, normalized}, {std::max(1.0 / 24.0, contentDurationBeats), normalized}};
        control.curveTensions.assign(1, ofxOceanodeTimelineCurveTension{});
        controls.push_back(std::move(control));
    }
    lfoLane.lfoControls = std::move(controls);
}

const ofxOceanodeTimelineLane* firstLane(const ofxOceanodeTimelineClip& clip) {
    for(const auto& lane : clip.lanes)
        if(ofxOceanodeTimelineIsLfoLane(lane.type)) return &lane;
    return nullptr;
}

float evaluate(const ofxOceanodeTimelineLane& lfoLane, double sourceBeat, const ofxOceanodeTimelinePlayContext* context) {
    // Phase from the integrated frequency curve (see lfoCycles), wrapped in double
    // precision before handing it to the oscillator.
    const double cycles = lfoCycles(lfoLane, sourceBeat, context);
    const double phase = cycles - std::floor(cycles);
    baseOscillator oscillator;
    oscillator.phaseOffset_Param = evaluateParameter(lfoLane, "phaseOffset", sourceBeat, 0.0f, context);
    oscillator.pow_Param = evaluateParameter(lfoLane, "pow", sourceBeat, 0.0f, context);
    oscillator.pulseWidth_Param = evaluateParameter(lfoLane, "pw", sourceBeat, 0.5f, context);
    oscillator.quant_Param = 0;
    oscillator.scale_Param = evaluateParameter(lfoLane, "scale", sourceBeat, 1.0f, context);
    oscillator.offset_Param = evaluateParameter(lfoLane, "yOffset", sourceBeat, 0.0f, context);
    oscillator.randomAdd_Param = 0.0f;
    oscillator.biPow_Param = evaluateParameter(lfoLane, "bipow", sourceBeat, 0.0f, context);
    oscillator.waveSelect_Param = 0;
    oscillator.amplitude_Param = 1.0f;
    oscillator.invert_Param = 0.0f;
    oscillator.skew_Param = evaluateParameter(lfoLane, "skew", sourceBeat, 0.0f, context);
    oscillator.roundness_Param = evaluateParameter(lfoLane, "roundness", sourceBeat, 0.5f, context);
    return oscillator.computeFunc(static_cast<float>(phase));
}
} // namespace ofxOceanodeTimelineLfo
namespace {



// Sets the parameter to an automation value. Returns false, without notifying
// anyone, when it already holds that value: the comparison is on the typed
// value, so nothing has to be formatted back to text to find that out.
// The write is marked, so the parameter's listeners can tell a timeline value
// from a GUI or preset one (a MacroMixer starts its transition on Target).
// continuous: a value lane (not notes or gates) wrote it, so the parameter's
// automation filter may reshape a number or numeric vector first (a MacroMixer
// morph blends a timeline that has just started into the running value).
bool applyAutomationValue(ofxOceanodeAbstractParameter& parameter,
                          const std::string& value,
                          const std::string& valueType,
                          bool continuous = false) {
    ofxOceanodeAbstractParameter::AutomationWriteScope writing(parameter);
    auto setIfChanged = [](auto& target, auto&& next) {
        if(target.get() == next) return false;
        target.set(next);
        return true;
    };
    auto filtered = [&](auto next) {
        using T = std::decay_t<decltype(next)>;
        return continuous ? parameter.cast<T>().filterAutomationValue(next) : next;
    };
    if(valueType == typeid(float).name())
        return setIfChanged(parameter.cast<float>().getParameter(), filtered(static_cast<float>(automationText::parse(value))));
    if(valueType == typeid(int).name())
        return setIfChanged(parameter.cast<int>().getParameter(), filtered(static_cast<int>(automationText::parse(value))));
    if(valueType == typeid(bool).name()) {
        const char* begin = value.data();
        const char* end = begin + value.size();
        while(begin < end && automationText::isSpace(*begin)) ++begin;
        while(end > begin && automationText::isSpace(end[-1])) --end;
        return setIfChanged(parameter.cast<bool>().getParameter(), automationText::parseBool(begin, end));
    }
    if(valueType == typeid(std::string).name())
        return setIfChanged(parameter.cast<std::string>().getParameter(), value);
    if(ofxOceanodeTimelineIsColorType(valueType)) {
        // "r, g, b" or "r, g, b, a"; anything else is not a colour.
        float channels[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        size_t count = 0;
        automationText::forEachToken(value, [&](const char* begin, const char* end) {
            if(count < 4) channels[count] = static_cast<float>(automationText::parse(begin, end));
            ++count;
        });
        if(count < 3) return false;
        if(valueType == typeid(ofFloatColor).name())
            return setIfChanged(parameter.cast<ofFloatColor>().getParameter(),
                                ofFloatColor(channels[0], channels[1], channels[2], count > 3 ? channels[3] : 1.0f));
        auto byte = [](float channel) { return static_cast<unsigned char>(ofClamp(std::round(channel), 0.0f, 255.0f)); };
        return setIfChanged(parameter.cast<ofColor>().getParameter(),
                            ofColor(byte(channels[0]), byte(channels[1]), byte(channels[2]), count > 3 ? byte(channels[3]) : 255));
    }
    if(valueType == typeid(std::vector<float>).name()) {
        std::vector<float> result;
        automationText::forEachToken(value, [&](const char* begin, const char* end) {
            result.push_back(static_cast<float>(automationText::parse(begin, end)));
        });
        // The voices a keyboard holds keep their values (ofxOceanodeTimelineLiveInput.h).
        ofxOceanodeTimelineLiveOverlay::apply(&parameter, result);
        return setIfChanged(parameter.cast<std::vector<float>>().getParameter(), filtered(std::move(result)));
    }
    if(valueType == typeid(std::vector<int>).name()) {
        std::vector<int> result;
        automationText::forEachToken(value, [&](const char* begin, const char* end) {
            result.push_back(static_cast<int>(automationText::parse(begin, end)));
        });
        return setIfChanged(parameter.cast<std::vector<int>>().getParameter(), filtered(std::move(result)));
    }
    if(valueType == typeid(std::vector<bool>).name()) {
        std::vector<bool> result;
        automationText::forEachToken(value, [&](const char* begin, const char* end) {
            result.push_back(automationText::parseBool(begin, end));
        });
        return setIfChanged(parameter.cast<std::vector<bool>>().getParameter(), result);
    }
    if(valueType == typeid(std::vector<std::string>).name()) {
        std::vector<std::string> result;
        automationText::forEachToken(value, [&](const char* begin, const char* end) { result.emplace_back(begin, end); });
        return setIfChanged(parameter.cast<std::vector<std::string>>().getParameter(), result);
    }
    if(parameterValueForAutomation(parameter) == value) return false;
    parameter.fromString(value);
    return true;
}
} // namespace

ofFloatColor ofxOceanodeTimelineColorOfPoint(const ofxOceanodeTimelineLane& lane, float value) {
    const long index = std::lround(value);
    return index >= 0 && index < static_cast<long>(lane.colors.size()) ? lane.colors[static_cast<size_t>(index)]
                                                                         : ofFloatColor(1.0f, 1.0f, 1.0f, 1.0f);
}

bool ofxOceanodeTimelineColorAt(const ofxOceanodeTimelineLane& lane, double beat, ofFloatColor& color) {
    const auto& points = lane.curvePoints;
    if(points.empty()) return false;
    // The key at or before the beat (the first one, ahead of it).
    const auto after = std::upper_bound(points.begin(), points.end(), beat,
        [](double b, const auto& point) { return b < point.beat; });
    const size_t index = after == points.begin() ? 0 : static_cast<size_t>(after - points.begin()) - 1;
    const ofFloatColor from = ofxOceanodeTimelineColorOfPoint(lane, points[index].value);
    if(index + 1 >= points.size() || beat <= points[index].beat) { color = from; return true; }
    const double span = points[index + 1].beat - points[index].beat;
    if(span <= kEpsilon) { color = from; return true; }
    const float linear = static_cast<float>(std::max(0.0, std::min(1.0, (beat - points[index].beat) / span)));
    const ofxOceanodeTimelineCurveTension tension = index < lane.curveTensions.size() ? lane.curveTensions[index]
                                                                                      : ofxOceanodeTimelineCurveTension{};
    const float t = ofxOceanodeTimelineCurve::sigmoidFlex(linear, tension.inflection, tension.steepness);
    const ofFloatColor to = ofxOceanodeTimelineColorOfPoint(lane, points[index + 1].value);
    color = ofFloatColor(from.r + (to.r - from.r) * t, from.g + (to.g - from.g) * t,
                         from.b + (to.b - from.b) * t, from.a + (to.a - from.a) * t);
    return true;
}

std::string ofxOceanodeTimelineColorText(const ofFloatColor& color, bool bytes) {
    std::string text;
    const float channels[4] = {color.r, color.g, color.b, color.a};
    for(int i = 0; i < 4; ++i) {
        if(i > 0) text += ",";
        if(bytes) automationText::appendInt(text, static_cast<int>(ofClamp(std::round(channels[i] * 255.0f), 0.0f, 255.0f)));
        else automationText::appendFloat(text, channels[i]);
    }
    return text;
}

void ofxOceanodeTimelineMergeOverlappingGates(std::vector<ofxOceanodeTimelineGateRegion>& row) {
    std::stable_sort(row.begin(), row.end(), [](const auto& a, const auto& b) { return a.startBeat < b.startBeat; });
    std::vector<ofxOceanodeTimelineGateRegion> merged;
    for(const auto& region : row) {
        if(!merged.empty() && region.startBeat < merged.back().end() - kEpsilon)
            merged.back().durationBeats = std::max(merged.back().end(), region.end()) - merged.back().startBeat;
        else merged.push_back(region);
    }
    row = std::move(merged);
}

namespace ofxOceanodeTimelineClipTime {


double sourceDuration(const ofxOceanodeTimelineClip& clip) {
    return std::max(1.0 / 24.0, clip.contentDurationBeats);
}

double stretch(const ofxOceanodeTimelineClip& clip) {
    return std::max(1.0 / 1024.0, clip.contentStretch);
}

double effectiveStretch(const ofxOceanodeTimelineClip& clip) {
    return clip.repeatContent ? stretch(clip) : clip.durationBeats / sourceDuration(clip);
}

double cycleDuration(const ofxOceanodeTimelineClip& clip) {
    return sourceDuration(clip) * stretch(clip);
}

double contentOffset(const ofxOceanodeTimelineClip& clip) {
    if(!(clip.contentOffsetBeats > 0.0) || !std::isfinite(clip.contentOffsetBeats)) return 0.0;
    const double offset = positiveModulo(clip.contentOffsetBeats, sourceDuration(clip));
    return offset < sourceDuration(clip) - 1e-9 ? offset : 0.0;
}

double playedOffset(const ofxOceanodeTimelineClip& clip) {
    if(clip.playOffsetBeats == 0.0 || !std::isfinite(clip.playOffsetBeats)) return contentOffset(clip);
    const double offset = positiveModulo(contentOffset(clip) - clip.playOffsetBeats, sourceDuration(clip));
    return offset > 1e-9 && offset < sourceDuration(clip) - 1e-9 ? offset : 0.0;
}

double sourceToTimelineBeat(const ofxOceanodeTimelineClip& clip,
                            double sourceBeat, int64_t cycle) {
    const double content = sourceDuration(clip);
    // Where in the cycle that content beat plays: content before the offset
    // plays after the content's end.
    if(const double offset = playedOffset(clip); offset > 0.0) {
        sourceBeat -= offset;
        if(sourceBeat < -kEpsilon) sourceBeat += content;
    }
    if(clip.repeatContent)
        return clip.startBeat + (static_cast<double>(cycle) * content + sourceBeat) * stretch(clip);
    return clip.startBeat + sourceBeat * clip.durationBeats / content;
}

double timelineToSourceBeat(const ofxOceanodeTimelineClip& clip,
                            double timelineBeat) {
    const double localBeat = std::max(0.0, timelineBeat - clip.startBeat);
    const double played = clip.repeatContent
        ? positiveModulo(localBeat, cycleDuration(clip)) / stretch(clip)
        : localBeat * sourceDuration(clip) / std::max(1.0 / 24.0, clip.durationBeats);
    const double offset = playedOffset(clip);
    if(offset <= 0.0) return played;
    const double rotated = played + offset;
    return rotated >= sourceDuration(clip) ? rotated - sourceDuration(clip) : rotated;
}

int64_t cycleIndex(const ofxOceanodeTimelineClip& clip, double timelineBeat) {
    if(!clip.repeatContent) return 0;
    return static_cast<int64_t>(std::floor(
        std::max(0.0, timelineBeat - clip.startBeat) / cycleDuration(clip)));
}

bool showsRepeats(const ofxOceanodeTimelineClip& clip) {
    if(!clip.repeatContent) return false;
    if(contentOffset(clip) > 1e-9) return true;
    return clip.durationBeats / effectiveStretch(clip) > sourceDuration(clip) + 1e-6;
}
} // namespace ofxOceanodeTimelineClipTime
namespace ofxOceanodeTimelineDrumGrid {



void normalizeRow(ofxOceanodeTimelineDrumRow& row) {
    row.slot = std::max(0, std::min(row.slot, 1023));
    row.length = std::isfinite(row.length) ? ofClamp(row.length, kMinLength, kMaxLength) : 4.0;
    row.gate = std::isfinite(row.gate) ? ofClamp(row.gate, 0.05f, 1.0f) : 0.5f;
    auto finite = [](auto value, auto fallback) { return std::isfinite(value) ? value : fallback; };
    for(auto& step : row.steps) {
        // Before 0: a nudged migrated hit. At or past the length: hidden.
        step.beat = ofClamp(finite(step.beat, 0.0), -row.length, kMaxLength);
        step.length = ofClamp(finite(step.length, 0.25), 1.0 / 96.0, 16.0);
        step.gate = ofClamp(finite(step.gate, 0.5f), 0.05f, 1.0f);
        step.velocity = ofClamp(finite(step.velocity, 0.8f), 0.0f, 1.0f);
        step.pitch = std::max(-24, std::min(step.pitch, 24));
        step.probability = ofClamp(finite(step.probability, 1.0f), 0.0f, 1.0f);
        step.ratchet = std::max(1, std::min(step.ratchet, kMaxRatchet));
        step.duration = ofClamp(finite(step.duration, 1.0f), 0.1f, kMaxDuration);
        step.filter = ofClamp(finite(step.filter, 0.0f), -1.0f, 1.0f);
        step.stutter = ofClamp(finite(step.stutter, 0.0f), 0.0f, 127.0f);
    }
    std::stable_sort(row.steps.begin(), row.steps.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    if(row.steps.size() > static_cast<size_t>(kMaxHitsPerRow)) row.steps.resize(static_cast<size_t>(kMaxHitsPerRow));
}

std::vector<ofxOceanodeTimelineDrumRow> defaultRows(int count, const std::vector<std::string>& names, double lengthBeats) {
    std::vector<ofxOceanodeTimelineDrumRow> rows;
    count = std::max(1, std::min(count, kMaxRows));
    for(int i = 0; i < count; ++i) {
        ofxOceanodeTimelineDrumRow row;
        row.slot = i;
        row.name = i < static_cast<int>(names.size()) && !names[i].empty() ? names[i] : "Row " + std::to_string(i + 1);
        row.length = lengthBeats;
        normalizeRow(row);
        rows.push_back(std::move(row));
    }
    return rows;
}

bool rowAudible(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row) {
    if(row.mute) return false;
    const bool anySolo = std::any_of(lane.drumRows.begin(), lane.drumRows.end(), [](const auto& r) { return r.solo; });
    return !anySolo || row.solo;
}
namespace {

// The hit's index on the lane's swing grid, when it sits on that grid.
bool swingIndex(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumStep& step, int64_t& index) {
    const double grid = std::max(1.0 / 96.0, lane.drumSwingBeats);
    const double k = std::round(step.beat / grid);
    if(std::abs(step.beat - k * grid) > 1e-6) return false;
    index = static_cast<int64_t>(k);
    return true;
}
} // namespace

double swingOffset(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumStep& step) {
    int64_t index = 0;
    if(lane.drumSwing <= 0.0f || !swingIndex(lane, step, index) || (index & 1) == 0) return 0.0;
    return ofClamp(lane.drumSwing, 0.0f, 0.75f) * std::max(1.0 / 96.0, lane.drumSwingBeats);
}

bool probabilityPasses(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumStep& step, int slot,
                       int64_t cycle, uint64_t epoch, float scale) {
    const float probability = ofClamp(step.probability, 0.0f, 1.0f) * scale;
    if(probability <= 0.0f) return false;
    if(probability >= 1.0f) return true;
    // One stable roll per hit and pattern cycle (and clip start, through
    // epoch), keyed by its place: its swing-grid index when it is on that
    // grid (as the first, index-based Drum Grid did), else its position.
    int64_t index = 0;
    const bool grouped = step.chanceGroup > 0;
    // A chance group rolls once for all its hits: keyed by the group alone
    // (not the hit's place or row).
    const uint64_t key = grouped ? 0x4000000000000000ULL ^ static_cast<uint64_t>(step.chanceGroup)
        : swingIndex(lane, step, index)
        ? static_cast<uint64_t>(static_cast<uint32_t>(index) + 1)
        : 0x8000000000000000ULL ^ static_cast<uint64_t>(std::llround(step.beat * 9600.0));
    uint64_t hash = key * 0x9e3779b97f4a7c15ULL;
    if(!grouped) hash ^= static_cast<uint64_t>(static_cast<uint32_t>(slot) + 1) * 0x632be59bd9b4e019ULL;
    hash ^= static_cast<uint64_t>(cycle) * 0xbf58476d1ce4e5b9ULL;
    hash ^= static_cast<uint64_t>(static_cast<uint32_t>(lane.probabilitySeed)) * 0xd6e8feb86659fd93ULL;
    hash ^= epoch * 0x94d049bb133111ebULL;
    hash ^= hash >> 30;
    hash *= 0xbf58476d1ce4e5b9ULL;
    hash ^= hash >> 27;
    hash *= 0x94d049bb133111ebULL;
    hash ^= hash >> 31;
    return static_cast<float>(hash & 0xffffULL) / 65535.0f < probability;
}

double effectiveStepBeats(const ofxOceanodeTimelineLane& lane, double masterGridBeats) {
    const double beats = lane.drumStepFollow ? (masterGridBeats > 0.0 ? masterGridBeats : 0.25) : lane.beatsPerStep;
    return std::max(1.0 / 24.0, beats);
}

int stepInRange(const ofxOceanodeTimelineDrumRow& row, double fromBeat, double toBeat, double preferBeat) {
    int best = -1;
    for(size_t i = 0; i < row.steps.size(); ++i) {
        const double beat = row.steps[i].beat;
        if(beat < fromBeat - 1e-9 || beat >= toBeat - 1e-9) continue;
        if(best < 0 || std::abs(beat - preferBeat) < std::abs(row.steps[static_cast<size_t>(best)].beat - preferBeat))
            best = static_cast<int>(i);
    }
    return best;
}

ofColor rowColor(const std::vector<ofColor>& colors, const ofxOceanodeTimelineDrumRow& row, const ofColor& fallback) {
    if(row.slot >= 0 && row.slot < static_cast<int>(colors.size()) && colors[static_cast<size_t>(row.slot)].a > 0)
        return colors[static_cast<size_t>(row.slot)];
    return fallback;
}

int addStep(ofxOceanodeTimelineDrumRow& row, const ofxOceanodeTimelineDrumStep& step) {
    if(row.steps.size() >= static_cast<size_t>(kMaxHitsPerRow)) return -1;
    const auto it = std::upper_bound(row.steps.begin(), row.steps.end(), step.beat,
                                     [](double beat, const auto& s) { return beat < s.beat; });
    return static_cast<int>(row.steps.insert(it, step) - row.steps.begin());
}
namespace {

// The raw sub-hits of pattern `pattern` (counted from beat 0 of `repeat`), in
// that repeat's source beats; open = start, before any retrigger gap. A
// negative pattern belongs to the previous repeat (shifted back by one content
// length) so a pattern's wrap sees what played just before it.
void patternHits(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row,
                 int64_t pattern, int64_t repeat, double contentLength, uint64_t epoch,
                 std::vector<ofxOceanodeTimelineDrumHit>& out, const HitGate* decides = nullptr) {
    if(lane.behavior == "Mute" || row.steps.empty()) return;
    const double length = ofClamp(row.length, kMinLength, kMaxLength);
    const int64_t perRepeat = patternsPerRepeat(length, contentLength);
    double shift = 0.0;
    while(pattern < 0) {
        if(repeat <= 0) return;
        --repeat;
        pattern += perRepeat;
        shift -= contentLength;
    }
    if(pattern >= perRepeat) return;
    const int64_t cycle = repeat * perRepeat + pattern;
    const bool roll = lane.probabilityEnabled && lane.behavior != "Always";
    const double base = static_cast<double>(pattern) * length;
    for(size_t i = 0; i < row.steps.size(); ++i) {
        const auto& step = row.steps[i];
        if(step.velocity <= 0.0f || step.beat >= length - 1e-9) continue; // hidden past the length
        const double hitStart = base + step.beat + swingOffset(lane, step);
        // (A track in the chance dialogue decides the hit whole; else its own probability, as ever.)
        if(decides != nullptr) { if(!(*decides)(row, step, repeat, cycle, hitStart)) continue; }
        else if(roll && !probabilityPasses(lane, step, row.slot, cycle, epoch)) continue;
        const int ratchet = std::max(1, std::min(step.ratchet, kMaxRatchet));
        const double sub = std::max(1.0 / 96.0, step.length) / ratchet;
        const double open = sub * ofClamp(step.gate, 0.05f, 1.0f);
        for(int r = 0; r < ratchet; ++r) {
            double start = hitStart + r * sub;
            double close = start + open;
            start = std::max(0.0, start);
            close = std::min(close, contentLength);
            if(start >= contentLength - 1e-9 || close <= start + 1e-9) continue;
            ofxOceanodeTimelineDrumHit hit;
            hit.start = hit.open = start + shift;
            hit.close = close + shift;
            hit.velocity = ofClamp(step.velocity, 0.0f, 1.0f);
            hit.pitch = kBasePitch + std::max(-24, std::min(step.pitch, 24));
            hit.duration = ofClamp(step.duration, 0.1f, kMaxDuration);
            hit.filter = ofClamp(step.filter, -1.0f, 1.0f);
            hit.stutter = ofClamp(step.stutter, 0.0f, 127.0f);
            hit.step = static_cast<int>(i);
            out.push_back(hit);
        }
    }
}

// Hits of patterns [firstPattern, lastPattern] in start order, each opening
// after the retrigger gap when the hit before it had not been closed for that
// long, so a repeated hit is always a fresh rising edge.
void resolvedHits(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row,
                  int64_t firstPattern, int64_t lastPattern, int64_t repeat, double contentLength, double gap,
                  uint64_t epoch, std::vector<ofxOceanodeTimelineDrumHit>& hits, const HitGate* decides = nullptr) {
    hits.clear();
    // Two patterns earlier than asked: hits may sit up to a pattern outside
    // their own, and the hit before the first one decides its gap.
    for(int64_t p = firstPattern - 2; p <= lastPattern + 1; ++p) patternHits(lane, row, p, repeat, contentLength, epoch, hits, decides);
    std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
    for(size_t i = 1; i < hits.size(); ++i) {
        auto& previous = hits[i - 1];
        auto& hit = hits[i];
        if(gap > 0.0 && previous.close > hit.start - gap) {
            hit.open = hit.start + gap;
            // A gate shorter than the gap still opens.
            if(hit.close < hit.open + gap) hit.close = hit.open + gap;
        }
        // The next hit closes the one before it.
        if(previous.close > hit.start) previous.close = hit.start;
    }
}
} // namespace

bool rowStateAt(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row,
                double sourceBeat, int64_t repeat, double contentLength, double gap,
                uint64_t epoch, float& gate, int& heldPitch, float* heldDuration, float* heldFilter,
                float* heldStutter, const HitGate* decides) {
    gate = 0.0f;
    heldPitch = kBasePitch;
    if(heldDuration != nullptr) *heldDuration = 1.0f;
    if(heldFilter != nullptr) *heldFilter = 0.0f;
    if(heldStutter != nullptr) *heldStutter = 0.0f;
    if(row.steps.empty()) return false;
    const double length = ofClamp(row.length, kMinLength, kMaxLength);
    const int64_t p = static_cast<int64_t>(std::floor(sourceBeat / length));
    thread_local std::vector<ofxOceanodeTimelineDrumHit> hits;
    resolvedHits(lane, row, p, p, repeat, contentLength, gap, epoch, hits, decides);
    const ofxOceanodeTimelineDrumHit* current = nullptr;
    for(const auto& hit : hits) {
        if(hit.start > sourceBeat + 1e-9) break;
        current = &hit;
    }
    if(current != nullptr) {
        heldPitch = current->pitch;
        if(heldDuration != nullptr) *heldDuration = current->duration;
        if(heldFilter != nullptr) *heldFilter = current->filter;
        if(heldStutter != nullptr) *heldStutter = current->stutter;
        if(sourceBeat >= current->open - 1e-9 && sourceBeat < current->close - 1e-9) {
            gate = current->velocity;
            return true;
        }
        return false;
    }
    // Nothing near: hold the last hit played in earlier patterns, else the
    // row's last placed hit (a loop holds what the previous pass ended on).
    for(int64_t q = p - 3; q >= p - 8; --q) {
        hits.clear();
        patternHits(lane, row, q, repeat, contentLength, epoch, hits, decides);
        if(!hits.empty()) {
            std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
            heldPitch = hits.back().pitch;
            if(heldDuration != nullptr) *heldDuration = hits.back().duration;
            if(heldFilter != nullptr) *heldFilter = hits.back().filter;
            if(heldStutter != nullptr) *heldStutter = hits.back().stutter;
            return false;
        }
        if(q < 0 && repeat <= 0) break;
    }
    // The last audible one (hidden hits sit at the end).
    for(auto it = row.steps.rbegin(); it != row.steps.rend(); ++it) {
        if(stepHidden(row, *it)) continue;
        heldPitch = kBasePitch + std::max(-24, std::min(it->pitch, 24));
        if(heldDuration != nullptr) *heldDuration = ofClamp(it->duration, 0.1f, kMaxDuration);
        if(heldFilter != nullptr) *heldFilter = ofClamp(it->filter, -1.0f, 1.0f);
        if(heldStutter != nullptr) *heldStutter = ofClamp(it->stutter, 0.0f, 127.0f);
        break;
    }
    return false;
}

void rowHits(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row,
             double fromBeat, double toBeat, int64_t repeat, double contentLength, double gap,
             uint64_t epoch, std::vector<ofxOceanodeTimelineDrumHit>& out, const HitGate* decides) {
    if(toBeat < fromBeat || row.steps.empty()) return;
    const double length = ofClamp(row.length, kMinLength, kMaxLength);
    const int64_t first = static_cast<int64_t>(std::floor(fromBeat / length));
    const int64_t last = std::min<int64_t>(static_cast<int64_t>(std::floor(toBeat / length)), first + 4096);
    std::vector<ofxOceanodeTimelineDrumHit> hits;
    resolvedHits(lane, row, first, last, repeat, contentLength, gap, epoch, hits, decides);
    for(const auto& hit : hits)
        if(hit.start >= fromBeat - 1e-9 && hit.start <= toBeat + 1e-9) out.push_back(hit);
}

void writtenHits(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineDrumRow& row, int64_t repeat,
                 double contentLength, std::vector<WrittenHit>& out) {
    // (As patternHits lays them out: every pattern of the repeat, the hidden and silent ones left out.)
    if(lane.behavior == "Mute" || row.steps.empty()) return;
    const double length = ofClamp(row.length, kMinLength, kMaxLength);
    const int64_t perRepeat = patternsPerRepeat(length, contentLength);
    for(int64_t pattern = 0; pattern < perRepeat && out.size() < 65536; ++pattern)
        for(size_t i = 0; i < row.steps.size(); ++i) {
            const auto& step = row.steps[i];
            if(step.velocity <= 0.0f || step.beat >= length - 1e-9) continue;
            const double start = static_cast<double>(pattern) * length + step.beat + swingOffset(lane, step);
            if(start >= contentLength - 1e-9) continue;
            out.push_back({static_cast<int>(i), pattern, repeat * perRepeat + pattern, start});
        }
}
} // namespace ofxOceanodeTimelineDrumGrid


void ofxOceanodeTimelineStepLane::sortSteps() {
    std::sort(steps.begin(), steps.end(), [](const auto& a, const auto& b) {
        return a.startBeat < b.startBeat;
    });
}

void ofxOceanodeTimelineStepLane::setStep(double startBeat, const std::string& value,
                                          double durationBeats, float probability) {
    startBeat = std::max(0.0, startBeat);
    durationBeats = std::max(0.0, durationBeats);
    probability = ofClamp(probability, 0.0f, 1.0f);
    for(auto& step : steps) {
        if(std::abs(step.startBeat - startBeat) <= kEpsilon) {
            step.value = value;
            step.durationBeats = durationBeats;
            step.probability = probability;
            sortSteps();
            return;
        }
    }
    steps.push_back({startBeat, durationBeats, value, probability});
    sortSteps();
}

bool ofxOceanodeTimelineStepLane::removeStep(double startBeat, double epsilon) {
    const auto oldSize = steps.size();
    steps.erase(std::remove_if(steps.begin(), steps.end(), [&](const auto& step) {
        return std::abs(step.startBeat - startBeat) <= epsilon;
    }), steps.end());
    return steps.size() != oldSize;
}

ofxOceanodeTimelineManager::ofxOceanodeTimelineManager(ofxOceanodeContainer* owner) : container(owner),
    clipChanceSalt(static_cast<uint64_t>(ofRandom(1.0f, 16777216.0f)) * 0x9e3779b97f4a7c15ULL) {
    playContext.salt = clipChanceSalt;
}

namespace {
const char* const kEditLockFile = "timelineLock.json";
// Read from its file the first time it is asked for.
bool& editLockState() {
    static bool locked = [] {
        const std::string path = ofToDataPath(kEditLockFile, true);
        if(!ofFile::doesFileExist(path)) return false;
        const ofJson json = ofLoadJson(path);
        return json.is_object() && json.value("editLocked", false);
    }();
    return locked;
}
}

bool ofxOceanodeTimelineManager::isEditLocked() { return editLockState(); }

void ofxOceanodeTimelineManager::setEditLocked(bool locked) {
    if(editLockState() == locked) return;
    editLockState() = locked;
    ofJson json;
    json["editLocked"] = locked;
    if(!ofSavePrettyJson(ofToDataPath(kEditLockFile, true), json))
        ofLogWarning("ofxOceanodeTimeline") << "Could not save the edit lock to " << kEditLockFile;
}

bool ofxOceanodeTimelineManager::setMetronomeEnabled(bool enabled, const TimelineRef& given) {
    const auto ref = normalizedRef(given);
    if(!enabled) {
        metronome.reset();
        return true;
    }
    if(metronome && ref == metronomeRef) return true;
    // That timeline's transport, whatever its clock source (the global one,
    // its own, or its preview when dependent).
    auto transport = transportFor(ref);
    if(transport == nullptr) return false;
    auto output = std::make_unique<ofxOceanodeTimelineMetronome>(transport);
    const auto* sequence = timelineFor(ref);
    if(sequence != nullptr && !followsGlobalTransport(*sequence))
        output->setMeter(sequence->play.timeSignatureNumerator, sequence->play.timeSignatureDenominator);
    else output->setMeter(timeSignatureNumerator, timeSignatureDenominator);
    if(!output->start()) {
        ofLogWarning("ofxOceanodeTimeline") << "Could not open metronome audio output";
        return false;
    }
    metronome = std::move(output);
    metronomeRef = ref;
    return true;
}

void ofxOceanodeTimelineManager::rebuildParameterTrackColorCache() const {
    parameterTrackColorCache.clear();
    // Only what a lane drives: a target its track merely keeps to choose
    // from (unchecked in every lane's Targets list) is not marked.
    auto driven = [](const ofxOceanodeTimelineTrack& track, const std::string& bindingId) {
        for(const auto& clip : track.clips)
            for(const auto& lane : clip.lanes)
                if(std::find(lane.bindingIds.begin(), lane.bindingIds.end(), bindingId) != lane.bindingIds.end() ||
                   lane.pianoPitchBindingId == bindingId || lane.pianoGateBindingId == bindingId ||
                   lane.pianoVelocityBindingId == bindingId || lane.drumDurationBindingId == bindingId ||
                   lane.drumFilterBindingId == bindingId || lane.drumStutterBindingId == bindingId) return true;
        return false;
    };
    // First track wins for a parameter published to more than one track
    // (the root canvas's timelines first, in order).
    for(const auto& timeline : rootTimelines.timelines)
        for(const auto& track : timeline->tracks)
            for(const auto& binding : track.bindings)
                if(driven(track, binding.id)) parameterTrackColorCache.emplace(binding.parameterPath, track.color);
    // A macro canvas's timelines hold paths relative to the macro: keyed
    // here by the parameter's path from the root.
    if(container != nullptr) {
        pruneMacroSequences();
        for(const auto& entry : macroSequences)
            for(const auto& timeline : entry.timelines->timelines)
                for(const auto& track : timeline->tracks)
                    for(const auto& binding : track.bindings) {
                        if(!driven(track, binding.id)) continue;
                        if(auto* parameter = findTarget(*entry.address, binding.parameterPath))
                            parameterTrackColorCache.emplace(container->getTimelineParameterPath(*parameter), track.color);
                    }
    }
    parameterTrackColorCacheFrame = static_cast<uint64_t>(ofGetFrameNum());
}

ofxOceanodeTimelineManager::~ofxOceanodeTimelineManager() { dropTempoCurve(); }

void ofxOceanodeTimelineManager::setContainer(ofxOceanodeContainer* owner) {
    if(container == owner) return;
    dropTempoCurve();
    for(const auto& timeline : rootTimelines.timelines)
        for(const auto& track : timeline->tracks) clearTimelineFlag(track);
    container = owner;
    invalidateEvaluationIndexes();
    std::set<std::string> parameterPaths;
    for(const auto& timeline : rootTimelines.timelines)
        for(const auto& track : timeline->tracks)
            for(const auto& binding : track.bindings)
                parameterPaths.insert(binding.parameterPath);
    for(const auto& path : parameterPaths) refreshTimelineFlag(path);
}

// ---- Paths of targets outside a macro ----
// Plain text work on canvas ids and parameter paths: no macro node involved,
// so it lives here, with the resolver, rather than with the macro timelines.

namespace {
bool outsideRootCanvas(const std::string& canvas) { return canvas.empty() || canvas == "Canvas" || canvas == "0"; }
}

size_t ofxOceanodeTimelineOutside::levels(const std::string& path) {
    size_t count = 0;
    while(path.compare(count * 3, 3, "../") == 0) ++count;
    return count;
}

std::vector<std::string> ofxOceanodeTimelineOutside::canvasLevels(const std::string& canvas) {
    std::vector<std::string> result;
    if(outsideRootCanvas(canvas)) return result;
    size_t from = 0;
    for(size_t cut = canvas.find(" / "); cut != std::string::npos; cut = canvas.find(" / ", from)) {
        result.push_back(canvas.substr(from, cut - from));
        from = cut + 3;
    }
    result.push_back(canvas.substr(from));
    return result;
}

std::string ofxOceanodeTimelineOutside::joinLevels(const std::vector<std::string>& levels, size_t from, size_t to) {
    std::string result;
    for(size_t i = from; i < to && i < levels.size(); ++i) result += (result.empty() ? "" : " / ") + levels[i];
    return result;
}

std::string ofxOceanodeTimelineOutside::relativePath(const std::string& canvas, const std::string& absolutePath) {
    const size_t separator = absolutePath.find("::");
    const auto from = canvasLevels(canvas);
    const auto to = canvasLevels(separator == std::string::npos ? std::string() : absolutePath.substr(0, separator));
    const std::string local = separator == std::string::npos ? absolutePath : absolutePath.substr(separator + 2);
    size_t common = 0;
    while(common < from.size() && common < to.size() && from[common] == to[common]) ++common;
    std::string result;
    for(size_t i = common; i < from.size(); ++i) result += "../";
    const std::string below = joinLevels(to, common, to.size());
    // As the timelines of the canvas it is counted from name its nodes (a
    // source morphed in place runs them under other numbers: see
    // ofxOceanodeTimelineAliases.h).
    return result + ofxOceanodeTimelineAliases::toSaved(joinLevels(to, 0, common),
                                                              below.empty() ? local : below + "::" + local);
}

// "Node/Param" is in the canvas itself, "Macro 2::Node/Param" further in,
// "../Node/Param" in the canvas above.
std::string ofxOceanodeTimelineOutside::absolutePath(const std::string& canvas, const std::string& path) {
    if(outsideRootCanvas(canvas)) return path; // (a "../" left here leads nowhere)
    if(isOutside(path)) {
        const size_t cut = canvas.rfind(" / ");
        return absolutePath(cut == std::string::npos ? std::string() : canvas.substr(0, cut), path.substr(3));
    }
    // From the root a path is in running names: what the canvas's timelines
    // call its nodes becomes what they are called now.
    const std::string running = ofxOceanodeTimelineAliases::toRunning(canvas, path);
    return running.find("::") == std::string::npos ? canvas + "::" + running : canvas + " / " + running;
}

ofxOceanodeAbstractParameter* ofxOceanodeTimelineManager::findTarget(const ofxOceanodeContainer& base, const std::string& path) const {
    return ofxOceanodeTimelineResolver{const_cast<ofxOceanodeContainer*>(&base), container}.find(path);
}

ofxOceanodeAbstractParameter* ofxOceanodeTimelineResolver::find(const std::string& path) const {
    if(base == nullptr) return nullptr;
    if(!ofxOceanodeTimelineOutside::isOutside(path))
        return base->findTimelineParameter(ofxOceanodeTimelineAliases::toRunning(base->getCanvasID(), path));
    // A target outside the macro: from the root, by its whole path.
    if(root == nullptr || root == base) return nullptr;
    const std::string absolute = ofxOceanodeTimelineOutside::absolutePath(base->getCanvasID(), path);
    return ofxOceanodeTimelineOutside::isOutside(absolute) ? nullptr : root->findTimelineParameter(absolute);
}

std::string ofxOceanodeTimelineResolver::pathOf(ofxOceanodeAbstractParameter& parameter) const {
    return base == nullptr ? std::string()
        : ofxOceanodeTimelineAliases::toSaved(base->getCanvasID(), base->getTimelineParameterPath(parameter, *base));
}

std::string ofxOceanodeTimelineResolver::outsidePathOf(ofxOceanodeAbstractParameter& parameter) const {
    if(base == nullptr || root == nullptr || root == base) return std::string();
    const std::string path = ofxOceanodeTimelineOutside::relativePath(base->getCanvasID(), root->getTimelineParameterPath(parameter));
    return ofxOceanodeTimelineOutside::isOutside(path) ? path : std::string();
}

ofColor ofxOceanodeTimelineManager::defaultTrackColor(size_t trackIndex) {
    static const ofColor defaultColors[] = {
        ofColor(65, 165, 245, 255),
        ofColor(75, 190, 125, 255),
        ofColor(235, 165, 65, 255),
        ofColor(190, 95, 220, 255),
        ofColor(235, 90, 95, 255)
    };
    return defaultColors[trackIndex % (sizeof(defaultColors) / sizeof(defaultColors[0]))];
}

std::string ofxOceanodeTimelineManager::createTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName) {
    ofxOceanodeTimelineTrack track;
    track.id = sequence.makeUniqueTrackId();
    track.name = sequence.makeUniqueTrackName(requestedName);
    track.color = defaultTrackColor(sequence.tracks.size());
    ++sequence.nextTrackNumber;
    sequence.tracks.push_back(std::move(track));
    invalidateEvaluationIndexes();
    return sequence.tracks.back().id;
}

std::string ofxOceanodeTimelineManager::insertTrackCopy(ofxOceanodeTimelineSequence& sequence, ofxOceanodeTimelineTrack copy,
    const std::string& name, size_t index) {
    // A timeline has one Macro Morphing Track: no copy of it beside another.
    if(copy.isMorphTrack && morphTrackOf(sequence) != nullptr) return std::string();
    const auto id = createTrack(sequence, name);
    copy.name = getTrack(sequence, id)->name;
    copy.id = id;
    *getTrack(sequence, id) = std::move(copy);
    auto& duplicate = *getTrack(sequence, id);
    // A channel's node belongs to one track: a copy (duplicate, paste, a
    // split) plays the same node as an ordinary instrument track.
    duplicate.channelSource.clear();
    duplicate.channelCanvas.clear();
    duplicate.mixerRole.clear();
    duplicate.mixerIndex = -1;
    duplicate.mixerCanvas.clear();
    duplicate.mixerNode.clear();
    std::map<std::string, std::string> bindings;
    for(auto& binding : duplicate.bindings) {
        const auto old = binding.id;
        binding.id = sequence.makeUniqueBindingId(); ++sequence.nextBindingNumber;
        bindings[old] = binding.id;
        binding.hasLiveOverride = false;
        binding.liveOverrideValue.clear();
    }
    auto remap = [&](std::string& binding) {
        const auto found = bindings.find(binding);
        binding = found == bindings.end() ? std::string() : found->second;
    };
    size_t noteNumber = 1;
    for(auto& group : duplicate.noteGroups) {
        group.id = id + "_notes_" + ofToString(noteNumber++);
        remap(group.pitchBindingId); remap(group.gateBindingId); remap(group.velocityBindingId); remap(group.durationBindingId);
        remap(group.filterBindingId); remap(group.stutterBindingId);
    }
    // (Its other patterns' clips are copied too, with ids of their own.)
    std::vector<ofxOceanodeTimelineClip*> copiedClips;
    for(auto& clip : duplicate.clips) copiedClips.push_back(&clip);
    for(auto& stored : duplicate.patternClips) for(auto& clip : stored.second) copiedClips.push_back(&clip);
    for(auto* copiedClip : copiedClips) {
        auto& clip = *copiedClip;
        clip.id = sequence.makeUniqueClipId(); ++sequence.nextClipNumber;
        for(auto& lane : clip.lanes) {
            lane.id = sequence.makeUniqueLaneId(); ++sequence.nextLaneNumber;
            ofxOceanodeTimelineSyncLfoControlIds(lane);
            for(auto& binding : lane.bindingIds) remap(binding);
            lane.bindingIds.erase(std::remove(lane.bindingIds.begin(), lane.bindingIds.end(), std::string()), lane.bindingIds.end());
            for(auto& binding : lane.hiddenBindingIds) remap(binding);
            lane.hiddenBindingIds.erase(std::remove(lane.hiddenBindingIds.begin(), lane.hiddenBindingIds.end(), std::string()),
                                        lane.hiddenBindingIds.end());
            remap(lane.pianoPitchBindingId); remap(lane.pianoGateBindingId); remap(lane.pianoVelocityBindingId);
            lane.remapExpression([&](std::string id){remap(id);return id;});
            remap(lane.drumDurationBindingId); remap(lane.drumFilterBindingId); remap(lane.drumStutterBindingId);
        }
    }
    std::rotate(sequence.tracks.begin() + index, sequence.tracks.end() - 1, sequence.tracks.end());
    sequence.normalizeFolders(); // a copy placed next to a folder goes after its contents
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return id;
}

std::string ofxOceanodeTimelineManager::createInstrumentTrack(ofxOceanodeTimelineSequence& sequence, const std::string& name,
                                                             const ofxOceanodeTimelineInstrument& instrument,
                                                             double clipStart, double clipBeats,
                                                             std::string* clipIdOut, std::string* laneIdOut) {
    if(instrument.gate == nullptr && instrument.pitch == nullptr) return {};
    const std::string trackId = createTrack(sequence, name);
    auto bind = [&](ofxOceanodeAbstractParameter* parameter) {
        return parameter == nullptr ? std::string() : addBinding(sequence, trackId, *parameter);
    };
    const std::string pitchId = bind(instrument.pitch), gateId = bind(instrument.gate), velocityId = bind(instrument.velocity);
    const std::string groupId = createNoteGroup(sequence, trackId, name, pitchId, gateId, velocityId);
    if(groupId.empty()) {
        removeTrack(sequence, trackId);
        return {};
    }
    // As the dialog leaves it: the instrument's own voice count.
    setNoteGroupVoices(sequence, trackId, groupId, 0);
    // A kit's inputs its Drum Grid lanes write.
    if(const auto id = bind(instrument.duration); !id.empty()) setNoteGroupDuration(sequence, trackId, groupId, id);
    if(const auto id = bind(instrument.filter); !id.empty()) setNoteGroupFilter(sequence, trackId, groupId, id);
    if(const auto id = bind(instrument.stutter); !id.empty()) setNoteGroupStutter(sequence, trackId, groupId, id);
    const std::string clipId = createNoteGroupClip(sequence, trackId, groupId, name, std::max(0.0, clipStart),
                                                   std::max(1.0 / 64.0, clipBeats), laneIdOut,
                                                   instrument.kit ? ofxOceanodeTimelineLaneType::DrumGrid
                                                                  : ofxOceanodeTimelineLaneType::PianoRoll);
    if(clipIdOut != nullptr) *clipIdOut = clipId;
    if(auto* track = getTrack(sequence, trackId)) track->collapsed = false;
    return trackId;
}

std::string ofxOceanodeTimelineManager::duplicateTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId) {
    const std::string sourceId = trackId; // caller may pass the track's own id by reference
    const auto* source = getTrack(sequence, sourceId);
    if(source == nullptr) return {};
    // Its copy would be the timeline's second Macro Morphing (Marker, Global) Track.
    if(source->isMorphTrack || source->isMarkerTrack || source->isGlobalTrack) return {};
    const auto groups = sequence.clipGroups;
    std::vector<std::string> originals;
    for(const auto& clip : source->clips) originals.push_back(clip.id);
    const size_t index = static_cast<size_t>(source - sequence.tracks.data()) + 1;
    const auto id = insertTrackCopy(sequence, *source, source->name + " copy", index);
    if(auto* copy = getTrack(sequence, id); copy != nullptr && copy->isFxTrack) {
        // A copy of an FX Track plays through nodes of its own, on a free FX
        // output: made from its effects' models in the root update (serviceFxTracks).
        std::set<int> used;
        for(const auto& entry : allTimelineSequences())
            for(const auto& track : entry.second->tracks) if(track.isFxTrack && &track != copy) used.insert(track.fxSlot);
        for(const auto& track : sequence.tracks) if(track.isFxTrack && &track != copy) used.insert(track.fxSlot);
        int slot = 0;
        while(used.count(slot) > 0) ++slot;
        copy->fxSlot = slot;
        copy->fxReturn.clear();
        copy->fxCanvas.clear();
        for(auto& effect : copy->fxEffects) {
            for(auto& value : effect.values) if(value.node == effect.node) value.node.clear();
            effect.node.clear();
        }
    }
    std::map<std::string, std::string> clips;
    const auto& copied = getTrack(sequence, id)->clips;
    for(size_t i = 0; i < originals.size(); ++i) clips[originals[i]] = copied[i].id;
    // Independent groups only; never link copies back to another track.
    for(const auto& group : groups) {
        std::vector<std::pair<std::string, std::string>> members;
        for(const auto& member : group.members) {
            const auto found = clips.find(member.second);
            if(member.first == sourceId && found != clips.end()) members.emplace_back(id, found->second);
        }
        if(members.size() > 1) groupClips(sequence, members);
    }
    if(getTrack(sequence, id)->isFolder) {
        // A folder's copy holds copies of everything inside the original.
        std::vector<std::string> children;
        for(const auto& track : sequence.tracks) if(track.parentId == sourceId) children.push_back(track.id);
        for(const auto& child : children) {
            const auto childCopy = duplicateTrack(sequence, child);
            if(!childCopy.empty()) moveTrack(sequence, childCopy, id, std::numeric_limits<size_t>::max());
        }
    }
    return id;
}

std::vector<std::pair<std::string, std::string>> ofxOceanodeTimelineManager::breakClipLanesIntoTracks(ofxOceanodeTimelineSequence& sequence, 
    const std::string& trackId, const std::string& clipId) {
    const std::string sourceId = trackId, sourceClipId = clipId;
    const auto* source = getTrack(sequence, sourceId);
    const auto* sourceClip = getClip(sequence, sourceId, sourceClipId);
    if(source == nullptr || sourceClip == nullptr || source->isWaveTrack ||
       sourceClip->lanes.size() < 2) return {};
    size_t index = static_cast<size_t>(source - sequence.tracks.data()) + 1;
    // Copy track settings without copying all the other clips for every lane.
    ofxOceanodeTimelineTrack settings;
    settings.name = source->name;
    settings.color = source->color;
    settings.collapsed = source->collapsed;
    settings.bindings = source->bindings;
    settings.noteGroups = source->noteGroups;
    settings.parentId = source->parentId; // the new tracks stay in the source's folder
    auto clip = *sourceClip;
    auto lanes = std::move(clip.lanes);
    clip.lanes.clear();
    std::vector<std::pair<std::string, std::string>> result;
    for(const auto& lane : lanes) {
        auto copy = settings;
        if(!ofxOceanodeTimelineLaneUsesNoteRoles(lane.type)) copy.noteGroups.clear();
        std::set<std::string> used(lane.bindingIds.begin(), lane.bindingIds.end());
        for(const auto* role : {&lane.pianoPitchBindingId, &lane.pianoGateBindingId, &lane.pianoVelocityBindingId,
                                &lane.drumDurationBindingId, &lane.drumFilterBindingId, &lane.drumStutterBindingId})
            if(!role->empty()) used.insert(*role);
        copy.bindings.erase(std::remove_if(copy.bindings.begin(), copy.bindings.end(),
            [&](const auto& binding) { return !used.count(binding.id); }), copy.bindings.end());
        for(auto& group : copy.noteGroups) {
            for(auto* role : {&group.pitchBindingId, &group.gateBindingId, &group.velocityBindingId, &group.durationBindingId,
                              &group.filterBindingId, &group.stutterBindingId})
                if(!used.count(*role)) role->clear();
        }
        copy.noteGroups.erase(std::remove_if(copy.noteGroups.begin(), copy.noteGroups.end(),
            [](const auto& group) { return group.members().empty(); }), copy.noteGroups.end());
        copy.clips.push_back(clip);
        copy.clips.front().lanes.push_back(lane);
        const auto id = insertTrackCopy(sequence, std::move(copy), settings.name + " / " + lane.name, index++);
        result.emplace_back(id, getTrack(sequence, id)->clips.front().id);
    }
    removeClip(sequence, sourceId, sourceClipId);
    return result;
}

namespace {

// A Macro Morphing Track's clips in play order (by start, then id), whatever
// order the track keeps them in; `exceptId` left out.
std::vector<const ofxOceanodeTimelineClip*> morphOrder(const ofxOceanodeTimelineTrack& track,
                                                       const std::string& exceptId = std::string()) {
    std::vector<const ofxOceanodeTimelineClip*> order;
    for(const auto& clip : track.clips)
        if(exceptId.empty() || clip.id != exceptId) order.push_back(&clip);
    std::stable_sort(order.begin(), order.end(), [](const auto* a, const auto* b) {
        return a->startBeat != b->startBeat ? a->startBeat < b->startBeat : a->id < b->id;
    });
    return order;
}

double morphEnd(const ofxOceanodeTimelineClip& clip) { return clip.startBeat + clip.durationBeats; }

// The timing nearest to the one asked that keeps a Macro Morphing Track's
// overlap rules (see kMorphMinOffsetBeats), for the clip `clipId`: one of the
// track's, or one about to be added (an id no clip has). anchorBeat says
// where it sits among the others (its start now; for a new one, the start
// asked): it is never taken past a neighbour. keepLength: a move, which
// keeps the length while that fits. False, with nothing changed: no valid
// timing there.
bool fitMorphTiming(const ofxOceanodeTimelineTrack& track, const std::string& clipId, double anchorBeat,
                    bool keepLength, double& startBeat, double& durationBeats) {
    const double offset = ofxOceanodeTimelineManager::kMorphMinOffsetBeats;
    const double minimumLength = 1.0 / 24.0;
    const auto others = morphOrder(track, clipId);
    size_t next = 0;
    while(next < others.size() && (others[next]->startBeat < anchorBeat ||
                                   (others[next]->startBeat == anchorBeat && others[next]->id < clipId))) ++next;
    const auto* before = next > 0 ? others[next - 1] : nullptr;
    const auto* twoBefore = next > 1 ? others[next - 2] : nullptr;
    const auto* after = next < others.size() ? others[next] : nullptr;
    const auto* twoAfter = next + 1 < others.size() ? others[next + 1] : nullptr;
    // Between two clips that overlap each other, three would play at once.
    if(before != nullptr && after != nullptr && after->startBeat < morphEnd(*before) - kEpsilon) return false;
    const double infinity = std::numeric_limits<double>::infinity();
    double startLow = 0.0, startHigh = infinity, endLow = 0.0, endHigh = infinity;
    if(before != nullptr) {
        startLow = std::max(startLow, before->startBeat + offset);
        endLow = morphEnd(*before) + offset;
    }
    if(twoBefore != nullptr) startLow = std::max(startLow, morphEnd(*twoBefore));
    if(after != nullptr) {
        startHigh = after->startBeat - offset;
        endHigh = morphEnd(*after) - offset;
    }
    if(twoAfter != nullptr) endHigh = std::min(endHigh, twoAfter->startBeat);
    startHigh = std::min(startHigh, endHigh - minimumLength);
    if(startLow > startHigh + kEpsilon || endLow > endHigh + kEpsilon) return false;
    double start = std::max(0.0, startBeat);
    const double length = std::max(minimumLength, durationBeats);
    if(keepLength) {
        const double low = std::max(startLow, endLow - length), high = std::min(startHigh, endHigh - length);
        if(low <= high + kEpsilon) {
            startBeat = std::max(low, std::min(start, high));
            durationBeats = length;
            return true;
        }
    }
    start = std::max(startLow, std::min(start, startHigh));
    const double end = std::max(std::max(endLow, start + minimumLength), std::min(start + length, endHigh));
    startBeat = start;
    durationBeats = end - start;
    return true;
}

// Whether a clip of a Macro Morphing Track can be cut at a beat: where it
// plays alone, clear of its neighbours by the minimum offset, so that the
// two halves keep the overlap rules.
bool morphSplitAllowed(const ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineClip& clip, double beat) {
    const double offset = ofxOceanodeTimelineManager::kMorphMinOffsetBeats;
    if(beat < clip.startBeat + offset - kEpsilon || beat > morphEnd(clip) - offset + kEpsilon) return false;
    for(const auto& other : track.clips) {
        if(other.id == clip.id) continue;
        if(beat > other.startBeat - offset + kEpsilon && beat < morphEnd(other) + offset - kEpsilon) return false;
    }
    return true;
}
} // namespace

std::string ofxOceanodeTimelineManager::createMorphTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName) {
    if(morphTrackOf(sequence) != nullptr) return std::string();
    const auto trackId = createTrack(sequence, requestedName);
    if(auto* track = getTrack(sequence, trackId)) track->isMorphTrack = true;
    return trackId;
}

ofxOceanodeTimelineTrack* ofxOceanodeTimelineManager::morphTrackOf(ofxOceanodeTimelineSequence& sequence) {
    for(auto& track : sequence.tracks) if(track.isMorphTrack) return &track;
    return nullptr;
}

const ofxOceanodeTimelineTrack* ofxOceanodeTimelineManager::morphTrackOf(const ofxOceanodeTimelineSequence& sequence) const {
    for(const auto& track : sequence.tracks) if(track.isMorphTrack) return &track;
    return nullptr;
}

std::string ofxOceanodeTimelineManager::createMorphClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                        const std::string& sourceId, double startBeat, double durationBeats) {
    const auto* track = getTrack(sequence, trackId);
    if(track == nullptr || !track->isMorphTrack || sourceId.empty() ||
       !std::isfinite(startBeat) || !std::isfinite(durationBeats)) return std::string();
    // (createClip holds the timing to the track's overlap rules.)
    const auto id = createClip(sequence, trackId, sourceId, startBeat, durationBeats);
    auto* clip = getClip(sequence, trackId, id);
    if(clip == nullptr) return std::string();
    clip->morphSource = sourceId;
    invalidateSchedule();
    return id;
}

double ofxOceanodeTimelineManager::beatsInSecondsBefore(const ofxOceanodeTimelineSequence& sequence, double beat,
                                                        double seconds) const {
    if(!(seconds > 0.0) || !(beat > 0.0)) return 0.0;
    const auto root = container != nullptr ? container->getRootTransport() : nullptr;
    const float rootBpm = root != nullptr ? std::max(1.0f, root->getState().bpm) : 120.0f;
    const auto& play = sequence.play;
    if(!play.free) {
        // The global transport's tempo: its lane when one plays.
        const double from = secondsToBeat(std::max(0.0, beatToSeconds(beat, rootBpm) - seconds), rootBpm);
        return std::max(0.0, std::min(beat, beat - from));
    }
    // Free: its own tempo (with a tempo lane, the last point at or before the beat).
    float bpm = play.followClockTempo ? rootBpm * play.tempoRatio : play.bpm;
    if(play.bpmAutomationEnabled && !play.bpmPoints.empty()) {
        bpm = play.bpmPoints.front().value;
        for(const auto& point : play.bpmPoints) if(point.beat <= beat) bpm = point.value;
    }
    return std::min(beat, seconds * static_cast<double>(std::max(1.0f, bpm)) / 60.0);
}

std::string ofxOceanodeTimelineManager::appendMorphClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                        const std::string& sourceId, double durationBeats,
                                                        double overlapSeconds) {
    const auto* track = getTrack(sequence, trackId);
    if(track == nullptr || !track->isMorphTrack || !std::isfinite(durationBeats)) return std::string();
    const ofxOceanodeTimelineClip* last = nullptr;
    for(const auto& clip : track->clips)
        if(last == nullptr || morphEnd(clip) > morphEnd(*last)) last = &clip;
    if(last == nullptr) return createMorphClip(sequence, trackId, sourceId, 0.0, durationBeats);
    const double length = std::max(1.0 / 24.0, durationBeats);
    const double end = morphEnd(*last);
    double overlap = std::isfinite(overlapSeconds) ? beatsInSecondsBefore(sequence, end, overlapSeconds) : 0.0;
    overlap = std::max(0.0, std::min(overlap, 0.5 * std::min(last->durationBeats, length)));
    return createMorphClip(sequence, trackId, sourceId, end - overlap, length);
}

std::vector<ofxOceanodeTimelineMorphOverlap> ofxOceanodeTimelineManager::morphOverlaps(const ofxOceanodeTimelineTrack& track) {
    std::vector<ofxOceanodeTimelineMorphOverlap> overlaps;
    if(!track.isMorphTrack) return overlaps;
    const auto order = morphOrder(track);
    for(size_t i = 1; i < order.size(); ++i) {
        const auto& earlier = *order[i - 1];
        const auto& later = *order[i];
        const double from = later.startBeat, to = std::min(morphEnd(earlier), morphEnd(later));
        if(to - from > kEpsilon) overlaps.push_back({earlier.id, later.id, from, to});
    }
    return overlaps;
}

ofxOceanodeTimelineMorphScene ofxOceanodeTimelineManager::morphSceneAt(const ofxOceanodeTimelineTrack& track, double beat) {
    ofxOceanodeTimelineMorphScene scene;
    if(!track.isMorphTrack) return scene;
    // The last two clips playing at the beat, in start order (a valid track has no more).
    const ofxOceanodeTimelineClip* origin = nullptr;
    const ofxOceanodeTimelineClip* target = nullptr;
    for(const auto* clip : morphOrder(track)) {
        if(beat < clip->startBeat || beat >= morphEnd(*clip)) continue;
        if(target != nullptr) origin = target;
        if(origin == nullptr) origin = clip; else target = clip;
    }
    if(origin == nullptr) return scene;
    scene.originClipId = origin->id;
    if(target == nullptr) return scene;
    scene.targetClipId = target->id;
    const double from = target->startBeat, to = std::min(morphEnd(*origin), morphEnd(*target));
    scene.position = to - from > kEpsilon
        ? static_cast<float>(std::max(0.0, std::min(1.0, (beat - from) / (to - from)))) : 1.0f;
    return scene;
}

bool ofxOceanodeTimelineManager::setMorphState(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                               const ofJson& state) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr || !track->isMorphTrack) return false;
    track->morphState = state;
    track->morphStateStamp = ofxOceanodeTimelineMorphTransition::nextStamp();
    invalidateEvaluationIndexes();
    return true;
}

bool ofxOceanodeTimelineManager::setMorphTransition(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                    const std::string& clipId,
                                                    const ofxOceanodeTimelineMorphTransition& transition) {
    const auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr || !track->isMorphTrack) return false;
    clip->morphIn = transition;
    clip->morphIn.biPow = ofClamp(clip->morphIn.biPow, -1.0f, 1.0f);
    clip->morphIn.stamp = ofxOceanodeTimelineMorphTransition::nextStamp();
    invalidateEvaluationIndexes();
    return true;
}

std::string ofxOceanodeTimelineManager::createWaveTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName) {
    // Any timeline there is (each engine keys its voices apart); not a played copy.
    if(!isLiveSequence(sequence)) return std::string();
    const auto trackId = createTrack(sequence, requestedName);
    if(auto* track = getTrack(sequence, trackId)) {
        track->isWaveTrack = true;
        track->waveTrackHeight = 96.0f;
        track->waveVolumeAutomationEnabled = true;
        track->waveVolumePoints = {{0.0, track->waveVolume}, {4.0, track->waveVolume}};
        track->waveVolumeTensions.assign(1, ofxOceanodeTimelineCurveTension{});
    }
    return trackId;
}

std::string ofxOceanodeTimelineManager::createWaveVolumeLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                             const std::string& clipId) {
    const auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr || !track->isWaveTrack) return {};
    // Compatibility shim for older callers. Volume belongs to the whole
    // Wave Track now, so never create a lane inside this clip.
    auto* editableTrack = getTrack(sequence, trackId);
    editableTrack->waveVolumeAutomationEnabled = true;
    if(editableTrack->waveVolumePoints.empty()) {
        const double endBeat = std::max(1.0 / 24.0, clip->startBeat + clip->durationBeats);
        editableTrack->waveVolumePoints = {{0.0, editableTrack->waveVolume},
                                           {endBeat, editableTrack->waveVolume}};
        editableTrack->waveVolumeTensions.assign(1, ofxOceanodeTimelineCurveTension{});
    }
    return "track-volume:" + trackId;
}

float ofxOceanodeTimelineManager::evaluateWaveClipVolume(const std::string& trackId,
                                                         const std::string& clipId,
                                                         double beat) const {
    const auto* track = getTrack(trackId);
    const auto* clip = getClip(trackId, clipId);
    if(track == nullptr || clip == nullptr || !track->isWaveTrack) return 1.0f;
    return evaluateWaveClipVolume(*track, *clip, beat);
}

float ofxOceanodeTimelineManager::evaluateWaveClipVolume(const ofxOceanodeTimelineTrack& track,
                                                         const ofxOceanodeTimelineClip& clip, double beat) const {
    return evaluateWaveTrackVolume(track, beat) *
        ofxOceanodeTimelineWaveform::fadeGain(ofxOceanodeTimelineWaveform::resolveFades(track, clip), clip, beat - clip.startBeat);
}

float ofxOceanodeTimelineManager::evaluateWaveTrackVolume(const std::string& trackId, double beat) const {
    const auto* track = getTrack(trackId);
    return track == nullptr ? 1.0f : evaluateWaveTrackVolume(*track, beat);
}

float ofxOceanodeTimelineManager::evaluateWaveTrackVolume(const ofxOceanodeTimelineTrack& track, double beat) const {
    if(!track.isWaveTrack) return 1.0f;
    // The automation toggle is authoritative: with it off the track plays at
    // its plain gain, whatever points happen to be stored.
    if(!track.waveVolumeAutomationEnabled || track.waveVolumePoints.empty())
        return ofClamp(track.waveVolume, 0.0f, 4.0f);
    return ofClamp(valueAtBeat(track.waveVolumePoints, track.waveVolumeTensions,
                               track.waveVolumeInterpolation, beat, track.waveVolume), 0.0f, 4.0f);
}

bool ofxOceanodeTimelineManager::normalizeWaveClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                   const std::string& clipId) {
    const auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr || !track->isWaveTrack) return false;
    const float bpm = container != nullptr ? container->getTransportState().bpm : 120.0f;
    const float loudest = ofxOceanodeTimelineWaveform::peak(*clip, bpm);
    if(loudest <= 1e-6f) return false;
    // Its own gain, so the clip gain stays as set and still goes on top.
    // Rounded down, so the peak lands on full scale or just under it.
    clip->waveNormalizeGain = ofClamp(std::floor(1000.0f / loudest) / 1000.0f, 0.0f, kWaveNormalizeGainMax);
    return true;
}

bool ofxOceanodeTimelineManager::clearWaveClipNormalization(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                            const std::string& clipId) {
    const auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr || !track->isWaveTrack || clip->waveNormalizeGain == 1.0f) return false;
    clip->waveNormalizeGain = 1.0f;
    return true;
}

bool ofxOceanodeTimelineManager::setWaveClipFades(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                  const std::string& clipId, double fadeInBeats, double fadeOutBeats) {
    const auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr || !track->isWaveTrack) return false;
    const double length = std::max(0.0, clip->durationBeats);
    fadeInBeats = ofClamp(fadeInBeats, 0.0, length);
    fadeOutBeats = ofClamp(fadeOutBeats, 0.0, length);
    // Whichever is being changed stops at the other (the fade out, when both are).
    if(fadeInBeats + fadeOutBeats > length) {
        if(fadeInBeats != clip->waveFadeInBeats && fadeOutBeats == clip->waveFadeOutBeats) fadeInBeats = length - fadeOutBeats;
        else fadeOutBeats = length - fadeInBeats;
    }
    if(fadeInBeats == clip->waveFadeInBeats && fadeOutBeats == clip->waveFadeOutBeats) return false;
    clip->waveFadeInBeats = fadeInBeats;
    clip->waveFadeOutBeats = fadeOutBeats;
    return true;
}

std::vector<ofxOceanodeTimelineCurvePoint>& ofxOceanodeTimelineManager::getWaveTrackVolumePoints(ofxOceanodeTimelineSequence& sequence, const std::string& trackId) {
    static std::vector<ofxOceanodeTimelineCurvePoint> empty;
    auto* track = getTrack(sequence, trackId);
    return track != nullptr ? track->waveVolumePoints : empty;
}

const std::vector<ofxOceanodeTimelineCurvePoint>& ofxOceanodeTimelineManager::getWaveTrackVolumePoints(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId) const {
    static const std::vector<ofxOceanodeTimelineCurvePoint> empty;
    const auto* track = getTrack(sequence, trackId);
    return track != nullptr ? track->waveVolumePoints : empty;
}

bool ofxOceanodeTimelineManager::addWaveTrackVolumePoint(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double beat, float value) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr || !track->isWaveTrack) return false;
    track->waveVolumeAutomationEnabled = true;
    // In its place, with a straight segment after it: the other segments
    // keep their bends (the one it splits keeps its own on the left part).
    auto& points = track->waveVolumePoints;
    auto& tensions = track->waveVolumeTensions;
    tensions.resize(points.size() > 1 ? points.size() - 1 : 0);
    const ofxOceanodeTimelineCurvePoint added{std::max(0.0, beat), ofClamp(value, 0.0f, 4.0f)};
    const auto at = std::upper_bound(points.begin(), points.end(), added,
                                     [](const auto& a, const auto& b) { return a.beat < b.beat; });
    const size_t index = static_cast<size_t>(at - points.begin());
    points.insert(at, added);
    if(points.size() > 1) tensions.insert(tensions.begin() + std::min(index, tensions.size()), ofxOceanodeTimelineCurveTension{});
    return true;
}

bool ofxOceanodeTimelineManager::removeWaveTrackVolumePoint(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double beat, double epsilon) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr || !track->isWaveTrack) return false;
    auto& points = track->waveVolumePoints;
    auto& tensions = track->waveVolumeTensions;
    const auto oldSize = points.size();
    tensions.resize(oldSize > 1 ? oldSize - 1 : 0);
    // Each point leaves with the segment after it (the last, with the one before).
    for(size_t index = points.size(); index-- > 0;) {
        if(std::abs(points[index].beat - beat) > epsilon) continue;
        points.erase(points.begin() + index);
        if(!tensions.empty()) tensions.erase(tensions.begin() + std::min(index, tensions.size() - 1));
    }
    return oldSize != points.size();
}

bool ofxOceanodeTimelineManager::renameTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& requestedName) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr || requestedName.empty()) return false;
    if(track->name == requestedName) return true;
    track->name = sequence.makeUniqueTrackName(requestedName);
    return true;
}

void ofxOceanodeTimelineManager::requestTrackRename(const std::string& trackId, bool isNewTrack) {
    if(getTrack(trackId) != nullptr) {
        pendingTrackRenameId = trackId;
        pendingTrackRenameRef = {};
        pendingTrackRenameIsNew = isNewTrack;
    }
}

void ofxOceanodeTimelineManager::requestTrackRename(const TimelineRef& ref, const std::string& trackId, bool isNewTrack) {
    const auto* sequence = findTimeline(normalizedRef(ref));
    if(sequence != nullptr && getTrack(*sequence, trackId) != nullptr) {
        pendingTrackRenameId = trackId;
        pendingTrackRenameRef = normalizedRef(ref);
        pendingTrackRenameIsNew = isNewTrack;
    }
}

bool ofxOceanodeTimelineManager::consumePendingTrackRename(std::string& trackId, bool* isNewTrack, TimelineRef* ref) {
    if(pendingTrackRenameId.empty()) return false;
    trackId = pendingTrackRenameId;
    if(isNewTrack != nullptr) *isNewTrack = pendingTrackRenameIsNew;
    if(ref != nullptr) *ref = pendingTrackRenameRef;
    pendingTrackRenameId.clear();
    pendingTrackRenameRef = {};
    pendingTrackRenameIsNew = false;
    return true;
}

bool ofxOceanodeTimelineManager::removeTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId) {
    invalidateSchedule(); // correct queued events while the track still exists
    auto it = std::find_if(sequence.tracks.begin(), sequence.tracks.end(), [&](const auto& track) { return track.id == trackId; });
    if(it == sequence.tracks.end()) return false;
    std::set<std::string> affectedPaths;
    auto* engine = enginePlaying(sequence);
    for(const auto& binding : it->bindings) {
        affectedPaths.insert(binding.parameterPath);
        if(engine != nullptr) {
            engine->dropStateCaptureOverride(trackId, binding.id);
            engine->stateCaptureLastAppliedValues.erase(absolutePathOf(sequence, binding.parameterPath));
        }
    }
    // Every clip on this track is about to disappear along with it -- drop
    // it from any group first so removeClipFromGroups' bookkeeping
    // (dissolving a group that drops below two members) runs the same way
    // it would from removeClip, instead of leaving a group half-full of
    // references to a track that no longer exists. Any Wave lane also
    // needs its audio backend released the same way, or a registered
    // provider would keep a synth/buffer alive for a lane that no longer
    // exists anywhere in this manager.
    for(const auto& clip : it->clips) {
        removeClipFromGroups(sequence, trackId, clip.id);
        if(engine != nullptr) engine->releaseWaveClipIfNeeded(trackId, clip.id);
    }
    sequence.tracks.erase(it);
    sequence.normalizeFolders(); // a removed folder's tracks move to the top level
    invalidateEvaluationIndexes();
    for(const auto& path : affectedPaths) refreshTimelineFlag(sequence, path);
    return true;
}

ofxOceanodeTimelineTrack* ofxOceanodeTimelineManager::getTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId) {
    // The id cache indexes the main timeline only; ids repeat between sequences.
    if(evaluationIndexesValid && isPlayedSequence(sequence)) {
        const auto cached = trackByIdCache.find(trackId);
        if(cached != trackByIdCache.end()) return cached->second;
    }
    return sequence.findTrack(trackId);
}

const ofxOceanodeTimelineTrack* ofxOceanodeTimelineManager::getTrack(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId) const {
    // The id cache indexes the main timeline only; ids repeat between sequences.
    if(evaluationIndexesValid && isPlayedSequence(sequence)) {
        const auto cached = trackByIdCache.find(trackId);
        if(cached != trackByIdCache.end()) return cached->second;
    }
    return sequence.findTrack(trackId);
}

std::string ofxOceanodeTimelineManager::addBinding(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                   ofxOceanodeAbstractParameter& parameter,
                                                   ofxOceanodeTimelineAutomationMode mode) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr || track->isWaveTrack || track->isGlobalTrack || track->isFolder || track->isMacroTrack() ||
       track->isMorphTrack || track->isMarkerTrack || track->isMuteTrack || track->isFxTrack || container == nullptr ||
       !isStepLaneCompatible(parameter)) return std::string();

    // A gated macro's Active belongs to its macro track.
    if(isGatedMacroActive(parameter)) return std::string();
    // Relative to the sequence's container. A macro's timeline may also
    // drive a parameter of a canvas above its macro: an outside target
    // ("../" for each canvas up), kept by that canvas, never by the macro.
    const auto resolver = resolverFor(sequence);
    std::string path = resolver.pathOf(parameter);
    if(path.empty()) path = resolver.outsidePathOf(parameter);
    if(path.empty()) return std::string();
    // A parameter may be published to several tracks. Each track owns an
    // independent binding (and blend mode), while duplicate bindings inside
    // one track would only create ambiguous rows and are therefore rejected.
    if(std::any_of(track->bindings.begin(), track->bindings.end(), [&](const auto& existing) {
        return existing.parameterPath == path;
    })) return std::string();

    ofxOceanodeTimelineParameterBinding binding;
    binding.id = sequence.makeUniqueBindingId();
    binding.parameterPath = path;
    binding.valueType = parameter.valueType();
    binding.defaultValue = parameterValueForAutomation(parameter);
    binding.mode = mode;
    if(auto* model = parameter.getNodeModel()) binding.valueScale = model->getTimelineValueScale(parameter);
    // a toggle's clips default to a Toggle lane (a one-row gate)
    if(binding.valueType == typeid(bool).name()) binding.laneType = ofxOceanodeTimelineLaneType::MultiGate;
    // a chord bank's gates to a Chords lane (a Multi Gate, one row per chord)
    if(ofxOceanodeTimelineChordInstrument(&parameter)) binding.laneType = ofxOceanodeTimelineLaneType::MultiGate;
    // and a dropdown's to a Dropdown lane
    if(!ofxOceanodeTimelineDropdownOptions(parameter).empty()) binding.laneType = ofxOceanodeTimelineLaneType::Dropdown;
    // a colour's to a Colour lane
    if(ofxOceanodeTimelineIsColorType(binding.valueType)) binding.laneType = ofxOceanodeTimelineLaneType::Color;
    track->bindings.push_back(binding);
    invalidateEvaluationIndexes();

    // No clip or lane is created here, whether this is the track's first
    // binding or its fifth -- a binding just joins the track's pool of
    // automatable parameters. The user creates a clip explicitly (right-click
    // a row -> "New clip here", or the clip-creation dialog) and only then
    // does it get a lane pointed at one of these bindings. Previously the
    // very first binding on a brand-new track got a starter clip/lane
    // automatically, which was inconsistent with every binding added after
    // it (and surprising: it meant the *order* parameters were bound in
    // silently decided whether a clip appeared).
    parameter.setTimelined(true);
    ++sequence.nextBindingNumber;
    return binding.id;
}

bool ofxOceanodeTimelineManager::requestParameterLane(const std::string& trackId,
                                                        ofxOceanodeAbstractParameter& parameter) {
    TimelineRef ref;
    if(!refOf(editSequence(), ref)) ref = {};
    return requestParameterLane(ref, trackId, parameter);
}

bool ofxOceanodeTimelineManager::requestParameterLane(const TimelineRef& given, const std::string& trackId,
                                                        ofxOceanodeAbstractParameter& parameter) {
    const auto ref = normalizedRef(given);
    auto* sequence = ref.timeline.empty() ? &editSequence() : findTimeline(ref);
    if(sequence == nullptr) return false;
    const auto* track = getTrack(*sequence, trackId);
    if(track == nullptr || track->isWaveTrack || container == nullptr ||
       !isStepLaneCompatible(parameter) || (parameter.getFlags() & ofxOceanodeParameterFlags_ReadOnly)) return false;
    const auto path = resolverFor(*sequence).pathOf(parameter);
    if(path.empty()) return false; // not inside the timeline's canvas
    std::string bindingId;
    for(const auto& binding : track->bindings)
        if(binding.parameterPath == path) { bindingId = binding.id; break; }
    if(bindingId.empty()) bindingId = addBinding(*sequence, trackId, parameter);
    if(bindingId.empty()) return false;
    const bool pending = std::any_of(pendingParameterLanes.begin(), pendingParameterLanes.end(), [&](const auto& request) {
        return request.ref == ref && request.trackId == trackId && request.bindingId == bindingId;
    });
    if(!pending) pendingParameterLanes.push_back({ref, trackId, bindingId});
    return true;
}

bool ofxOceanodeTimelineManager::bindClipTarget(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
    const std::string& laneId, const std::string& path, ofxOceanodeTimelineTargetRole role) {
    auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    auto* parameter = container == nullptr ? nullptr : container->findTimelineParameter(path);
    if(track == nullptr || track->isWaveTrack || clip == nullptr || parameter == nullptr ||
       !isStepLaneCompatible(*parameter) || (parameter->getFlags() & ofxOceanodeParameterFlags_ReadOnly)) return false;
    using Role = ofxOceanodeTimelineTargetRole;
    // An LFO control sublane drives its oscillator, never a target.
    if(lane == nullptr || !lane->lfoParameter.empty() ||
       (role != Role::Lane && !ofxOceanodeTimelineLaneUsesNoteRoles(lane->type))) return false;
    // The track's own target for it, by the path this timeline keeps (from
    // its canvas; "../" in front for a parameter outside its macro).
    const auto resolver = resolverFor(sequence);
    std::string kept = resolver.pathOf(*parameter);
    if(kept.empty()) kept = resolver.outsidePathOf(*parameter);
    std::string bindingId;
    for(const auto& binding : track->bindings) if(binding.parameterPath == kept) bindingId = binding.id;
    if(bindingId.empty()) bindingId = addBinding(sequence, trackId, *parameter);
    if(bindingId.empty()) return false;
    if(role == Role::Expression) {
        if(lane->type!=ofxOceanodeTimelineLaneType::PianoRoll || bindingId==lane->pianoPitchBindingId ||
           bindingId==lane->pianoGateBindingId || bindingId==lane->pianoVelocityBindingId) return false;
        if(std::find(lane->expressionIds.begin(),lane->expressionIds.end(),bindingId)==lane->expressionIds.end())
            lane->expressionIds.push_back(bindingId);
        if(std::find(lane->bindingIds.begin(),lane->bindingIds.end(),bindingId)==lane->bindingIds.end())
            lane->bindingIds.push_back(bindingId);
    } else if(role == Role::Lane) {
        addBindingToLane(sequence, trackId, clipId, laneId, bindingId);
    } else {
        if((role == Role::Duration || role == Role::Filter || role == Role::Stutter) && lane->type != ofxOceanodeTimelineLaneType::DrumGrid) return false;
        std::string* selected = role == Role::Pitch ? &lane->pianoPitchBindingId
            : role == Role::Gate ? &lane->pianoGateBindingId
            : role == Role::Duration ? &lane->drumDurationBindingId
            : role == Role::Filter ? &lane->drumFilterBindingId
            : role == Role::Stutter ? &lane->drumStutterBindingId : &lane->pianoVelocityBindingId;
        const std::string previous = *selected;
        for(auto* other : {&lane->pianoPitchBindingId, &lane->pianoGateBindingId, &lane->pianoVelocityBindingId,
                           &lane->drumDurationBindingId, &lane->drumFilterBindingId, &lane->drumStutterBindingId})
            if(other != selected && *other == bindingId) other->clear();
        lane->dropExpression(bindingId);
        *selected = bindingId;
        addBindingToLane(sequence, trackId, clipId, laneId, bindingId);
        if(!previous.empty() && previous != bindingId && previous != lane->pianoPitchBindingId &&
           previous != lane->pianoGateBindingId && previous != lane->pianoVelocityBindingId &&
           previous != lane->drumDurationBindingId && previous != lane->drumFilterBindingId &&
           previous != lane->drumStutterBindingId)
            removeBindingFromLane(sequence, trackId, clipId, laneId, previous);
    }
    invalidateEvaluationIndexes(); invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::isParameterBound(const ofxOceanodeAbstractParameter& parameter) const {
    if(container == nullptr) return false;
    const std::string path = container->getTimelineParameterPath(const_cast<ofxOceanodeAbstractParameter&>(parameter));
    if(parameterTrackColorCacheFrame != static_cast<uint64_t>(ofGetFrameNum()))
        rebuildParameterTrackColorCache();
    return parameterTrackColorCache.find(path) != parameterTrackColorCache.end();
}

bool ofxOceanodeTimelineManager::getParameterTrackColor(const ofxOceanodeAbstractParameter& parameter, ofColor& color) const {
    if(container == nullptr) return false;
    const std::string path = container->getTimelineParameterPath(const_cast<ofxOceanodeAbstractParameter&>(parameter));
    if(parameterTrackColorCacheFrame != static_cast<uint64_t>(ofGetFrameNum()))
        rebuildParameterTrackColorCache();
    const auto it = parameterTrackColorCache.find(path);
    if(it != parameterTrackColorCache.end()) {
        color = it->second;
        return true;
    }
    // What a Global Track is moving right now (noted this frame, or the
    // one before when the GUI draws ahead of the engines' pass).
    const uint64_t frame = static_cast<uint64_t>(ofGetFrameNum());
    if(globalMovingColors.empty() || (globalMovingFrame != frame && globalMovingFrame + 1 != frame)) return false;
    const auto moving = globalMovingColors.find(path);
    if(moving == globalMovingColors.end()) return false;
    color = moving->second;
    return true;
}

std::vector<std::string> ofxOceanodeTimelineDropdownOptions(ofxOceanodeAbstractParameter& parameter) {
    if(parameter.valueType() == typeid(int).name()) return parameter.cast<int>().getDropdownOptions();
    if(parameter.valueType() == typeid(float).name()) return parameter.cast<float>().getDropdownOptions();
    return {};
}

bool ofxOceanodeTimelineManager::isStepLaneCompatible(const ofxOceanodeAbstractParameter& parameter) const {
    const std::string type = parameter.valueType();
    return type == typeid(float).name() ||
           type == typeid(int).name() ||
           type == typeid(bool).name() ||
           type == typeid(std::string).name() ||
           type == typeid(std::vector<float>).name() ||
           type == typeid(std::vector<int>).name() ||
           type == typeid(std::vector<bool>).name() ||
           type == typeid(std::vector<std::string>).name() ||
           ofxOceanodeTimelineIsColorType(type); // a Colour lane's
}

bool ofxOceanodeTimelineManager::moveBinding(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId, int newIndex) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr || track->bindings.empty()) return false;
    auto it = std::find_if(track->bindings.begin(), track->bindings.end(),
                           [&](const auto& binding) { return binding.id == bindingId; });
    if(it == track->bindings.end()) return false;
    const int from = static_cast<int>(it - track->bindings.begin());
    const int to = std::max(0, std::min(newIndex, static_cast<int>(track->bindings.size()) - 1));
    if(from == to) return false;
    auto binding = std::move(*it);
    track->bindings.erase(it);
    track->bindings.insert(track->bindings.begin() + to, std::move(binding));
    normalizeNoteGroups(*track);
    invalidateEvaluationIndexes();
    return true;
}


bool ofxOceanodeTimelineManager::setBindingOrder(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::vector<std::string>& orderedBindingIds) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    std::vector<ofxOceanodeTimelineParameterBinding> ordered;
    ordered.reserve(track->bindings.size());
    for(const auto& id : orderedBindingIds) {
        auto it = std::find_if(track->bindings.begin(), track->bindings.end(), [&](const auto& b) { return b.id == id; });
        if(it == track->bindings.end()) continue;
        ordered.push_back(std::move(*it));
        track->bindings.erase(it);
    }
    for(auto& remaining : track->bindings) ordered.push_back(std::move(remaining));
    track->bindings = std::move(ordered);
    normalizeNoteGroups(*track);
    invalidateEvaluationIndexes();
    return true;
}

const ofxOceanodeTimelineNoteGroup* ofxOceanodeTimelineManager::findNoteGroupForBinding(
    const ofxOceanodeTimelineTrack& track, const std::string& bindingId) {
    for(const auto& group : track.noteGroups) if(group.contains(bindingId)) return &group;
    return nullptr;
}

ofxOceanodeTimelineNoteGroup* ofxOceanodeTimelineManager::getNoteGroup(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return nullptr;
    for(auto& group : track->noteGroups) if(group.id == groupId) return &group;
    return nullptr;
}

void ofxOceanodeTimelineManager::normalizeNoteGroups(ofxOceanodeTimelineTrack& track) {
    auto hasBinding = [&](const std::string& id) {
        return std::any_of(track.bindings.begin(), track.bindings.end(), [&](const auto& b) { return b.id == id; });
    };
    for(auto& group : track.noteGroups) {
        for(auto* role : {&group.pitchBindingId, &group.gateBindingId, &group.velocityBindingId, &group.durationBindingId,
                          &group.filterBindingId, &group.stutterBindingId})
            if(!role->empty() && !hasBinding(*role)) role->clear();
        if(group.durationBindingId == group.pitchBindingId || group.durationBindingId == group.gateBindingId ||
           group.durationBindingId == group.velocityBindingId) group.durationBindingId.clear();
        if(group.filterBindingId == group.pitchBindingId || group.filterBindingId == group.gateBindingId ||
           group.filterBindingId == group.velocityBindingId || group.filterBindingId == group.durationBindingId)
            group.filterBindingId.clear();
        if(group.stutterBindingId == group.pitchBindingId || group.stutterBindingId == group.gateBindingId ||
           group.stutterBindingId == group.velocityBindingId || group.stutterBindingId == group.durationBindingId ||
           group.stutterBindingId == group.filterBindingId)
            group.stutterBindingId.clear();
        if(group.gateBindingId == group.pitchBindingId) group.gateBindingId.clear();
        if(group.velocityBindingId == group.pitchBindingId || group.velocityBindingId == group.gateBindingId)
            group.velocityBindingId.clear();
    }
    track.noteGroups.erase(std::remove_if(track.noteGroups.begin(), track.noteGroups.end(),
                                          [](const auto& group) { return group.members().empty(); }),
                           track.noteGroups.end());
    for(const auto& group : track.noteGroups) {
        const auto members = group.members();
        size_t insertAt = track.bindings.size();
        for(size_t i = 0; i < track.bindings.size(); ++i) {
            if(group.contains(track.bindings[i].id)) { insertAt = i; break; }
        }
        std::vector<ofxOceanodeTimelineParameterBinding> extracted;
        for(const auto& id : members) {
            auto it = std::find_if(track.bindings.begin(), track.bindings.end(), [&](const auto& b) { return b.id == id; });
            if(it == track.bindings.end()) continue;
            if(static_cast<size_t>(it - track.bindings.begin()) < insertAt) --insertAt;
            extracted.push_back(std::move(*it));
            track.bindings.erase(it);
        }
        insertAt = std::min(insertAt, track.bindings.size());
        track.bindings.insert(track.bindings.begin() + insertAt,
                              std::make_move_iterator(extracted.begin()), std::make_move_iterator(extracted.end()));
    }
}

void ofxOceanodeTimelineManager::syncNoteGroupLanes(ofxOceanodeTimelineTrack& track, const ofxOceanodeTimelineNoteGroup& group,
                                                    const std::vector<std::string>& affectedBindingIds) {
    const auto members = group.members();
    for(auto& clip : track.clips) {
        for(auto& lane : clip.lanes) {
            if(!ofxOceanodeTimelineLaneUsesNoteRoles(lane.type)) continue;
            const bool uses = std::any_of(lane.bindingIds.begin(), lane.bindingIds.end(), [&](const auto& id) {
                return std::find(affectedBindingIds.begin(), affectedBindingIds.end(), id) != affectedBindingIds.end();
            });
            if(!uses) continue;
            lane.bindingIds = members;
            for(const auto& id:members)lane.dropExpression(id);
            for(const auto& id:lane.expressionIds)lane.bindingIds.push_back(id);
            lane.pianoPitchBindingId = group.pitchBindingId;
            lane.pianoGateBindingId = group.gateBindingId;
            lane.pianoVelocityBindingId = group.velocityBindingId;
            lane.drumDurationBindingId = lane.type == ofxOceanodeTimelineLaneType::DrumGrid ? group.durationBindingId : std::string();
            lane.drumFilterBindingId = lane.type == ofxOceanodeTimelineLaneType::DrumGrid ? group.filterBindingId : std::string();
            lane.drumStutterBindingId = lane.type == ofxOceanodeTimelineLaneType::DrumGrid ? group.stutterBindingId : std::string();
            if(lane.type != ofxOceanodeTimelineLaneType::DrumGrid)
                for(const auto* kitOnly : {&group.durationBindingId, &group.filterBindingId, &group.stutterBindingId})
                    if(!kitOnly->empty())
                        lane.bindingIds.erase(std::remove(lane.bindingIds.begin(), lane.bindingIds.end(), *kitOnly),
                                              lane.bindingIds.end());
        }
    }
}

std::string ofxOceanodeTimelineManager::createNoteGroup(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& name,
                                                        const std::string& pitchBindingId, const std::string& gateBindingId,
                                                        const std::string& velocityBindingId) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr || track->isWaveTrack) return std::string();
    ofxOceanodeTimelineNoteGroup group;
    uint64_t number = 1;
    do {
        group.id = ofxOceanodeTimelineSequence::makeId("timeline_notes", number++);
    } while(std::any_of(track->noteGroups.begin(), track->noteGroups.end(), [&](const auto& g) { return g.id == group.id; }));
    group.name = name.empty() ? std::string("Notes") : name;
    track->noteGroups.push_back(group);
    const std::string id = group.id;
    if(!setNoteGroupRoles(sequence, trackId, id, pitchBindingId, gateBindingId, velocityBindingId)) return std::string();
    return getNoteGroup(sequence, trackId, id) != nullptr ? id : std::string();
}

bool ofxOceanodeTimelineManager::setNoteGroupRoles(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId,
                                                   const std::string& pitchBindingId, const std::string& gateBindingId,
                                                   const std::string& velocityBindingId) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    auto groupIt = std::find_if(track->noteGroups.begin(), track->noteGroups.end(), [&](const auto& g) { return g.id == groupId; });
    if(groupIt == track->noteGroups.end()) return false;
    const std::vector<std::string> newMembers = {pitchBindingId, gateBindingId, velocityBindingId};
    // A binding leaves any other group it was in (that group's lanes stop using it).
    for(auto& other : track->noteGroups) {
        if(other.id == groupId) continue;
        const auto before = other.members();
        bool changed = false;
        for(auto* role : {&other.pitchBindingId, &other.gateBindingId, &other.velocityBindingId}) {
            if(!role->empty() && std::find(newMembers.begin(), newMembers.end(), *role) != newMembers.end()) {
                role->clear();
                changed = true;
            }
        }
        if(changed) syncNoteGroupLanes(*track, other, before);
    }
    auto& group = *std::find_if(track->noteGroups.begin(), track->noteGroups.end(), [&](const auto& g) { return g.id == groupId; });
    std::vector<std::string> affected = group.members();
    group.pitchBindingId = pitchBindingId;
    group.gateBindingId = gateBindingId;
    group.velocityBindingId = velocityBindingId;
    const auto members = group.members();
    affected.insert(affected.end(), members.begin(), members.end());
    const auto groupCopy = group;
    syncNoteGroupLanes(*track, groupCopy, affected);
    normalizeNoteGroups(*track);
    invalidateEvaluationIndexes();
    return true;
}
namespace {

// The kit-only roles of a note group (Drum Grid lanes write them): the
// binding field, its "decided" flag and the lane field.
struct KitRole {
    std::string ofxOceanodeTimelineNoteGroup::* group;
    bool ofxOceanodeTimelineNoteGroup::* decided;
    std::string ofxOceanodeTimelineLane::* lane;
};
const KitRole kDurationRole{&ofxOceanodeTimelineNoteGroup::durationBindingId, &ofxOceanodeTimelineNoteGroup::durationDecided,
                            &ofxOceanodeTimelineLane::drumDurationBindingId};
const KitRole kFilterRole{&ofxOceanodeTimelineNoteGroup::filterBindingId, &ofxOceanodeTimelineNoteGroup::filterDecided,
                          &ofxOceanodeTimelineLane::drumFilterBindingId};
const KitRole kStutterRole{&ofxOceanodeTimelineNoteGroup::stutterBindingId, &ofxOceanodeTimelineNoteGroup::stutterDecided,
                           &ofxOceanodeTimelineLane::drumStutterBindingId};
} // namespace

bool ofxOceanodeTimelineManager::setNoteGroupDuration(const std::string& trackId, const std::string& groupId,
                                                      const std::string& durationBindingId) {
    return setNoteGroupKitRole(trackId, groupId, durationBindingId, 0);
}

bool ofxOceanodeTimelineManager::setNoteGroupFilter(const std::string& trackId, const std::string& groupId,
                                                    const std::string& filterBindingId) {
    return setNoteGroupKitRole(trackId, groupId, filterBindingId, 1);
}

bool ofxOceanodeTimelineManager::setNoteGroupStutter(const std::string& trackId, const std::string& groupId,
                                                     const std::string& stutterBindingId) {
    return setNoteGroupKitRole(trackId, groupId, stutterBindingId, 2);
}

bool ofxOceanodeTimelineManager::setNoteGroupKitRole(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId,
                                                     const std::string& bindingId, int which) {
    const auto& role = which == 0 ? kDurationRole : which == 1 ? kFilterRole : kStutterRole;
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    auto it = std::find_if(track->noteGroups.begin(), track->noteGroups.end(), [&](const auto& g) { return g.id == groupId; });
    if(it == track->noteGroups.end()) return false;
    if(!bindingId.empty() && it->contains(bindingId) && (*it).*role.group != bindingId) return false;
    // A binding belongs to one group only.
    if(const auto* other = findNoteGroupForBinding(*track, bindingId); other != nullptr && other->id != groupId) return false;
    std::vector<std::string> affected = it->members();
    (*it).*role.group = bindingId;
    (*it).*role.decided = true;
    const auto members = it->members();
    affected.insert(affected.end(), members.begin(), members.end());
    const auto groupCopy = *it;
    syncNoteGroupLanes(*track, groupCopy, affected);
    normalizeNoteGroups(*track);
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setNoteGroupDuration(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                      const std::string& groupId, const std::string& durationBindingId) {
    return setNoteGroupKitRole(sequence, trackId, groupId, durationBindingId, 0);
}

bool ofxOceanodeTimelineManager::setNoteGroupFilter(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                    const std::string& groupId, const std::string& filterBindingId) {
    return setNoteGroupKitRole(sequence, trackId, groupId, filterBindingId, 1);
}

bool ofxOceanodeTimelineManager::setNoteGroupStutter(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                     const std::string& groupId, const std::string& stutterBindingId) {
    return setNoteGroupKitRole(sequence, trackId, groupId, stutterBindingId, 2);
}

bool ofxOceanodeTimelineManager::renameNoteGroup(const std::string& trackId, const std::string& groupId, const std::string& name) {
    return renameNoteGroup(editSequence(), trackId, groupId, name);
}

bool ofxOceanodeTimelineManager::renameNoteGroup(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                 const std::string& groupId, const std::string& name) {
    auto* group = getNoteGroup(sequence, trackId, groupId);
    if(group == nullptr || name.empty()) return false;
    group->name = name;
    return true;
}

bool ofxOceanodeTimelineManager::removeNoteGroup(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId, bool removeBindings) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    auto it = std::find_if(track->noteGroups.begin(), track->noteGroups.end(), [&](const auto& g) { return g.id == groupId; });
    if(it == track->noteGroups.end()) return false;
    const auto members = it->members();
    track->noteGroups.erase(it);
    if(removeBindings) {
        for(const auto& id : members) removeBinding(sequence, trackId, id);
    }
    return true;
}

bool ofxOceanodeTimelineManager::setNoteGroupVoices(const std::string& trackId, const std::string& groupId, int voices) {
    return setNoteGroupVoices(editSequence(), trackId, groupId, voices);
}

bool ofxOceanodeTimelineManager::setNoteGroupVoices(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                    const std::string& groupId, int voices) {
    auto* group = getNoteGroup(sequence, trackId, groupId);
    if(group == nullptr) return false;
    group->voices = std::max(0, std::min(voices, 128));
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

std::string ofxOceanodeTimelineManager::createNoteGroupClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& groupId,
                                                            const std::string& requestedName, double startBeat,
                                                            double durationBeats, std::string* laneIdOut,
                                                            ofxOceanodeTimelineLaneType laneType) {
    const auto* groupPtr = getNoteGroup(sequence, trackId, groupId);
    if(groupPtr == nullptr) return std::string();
    const auto group = *groupPtr;
    const std::string clipId = createClip(sequence, trackId, requestedName.empty() ? group.name : requestedName, startBeat, durationBeats);
    if(clipId.empty()) return clipId;
    if(laneType == ofxOceanodeTimelineLaneType::DrumGrid) {
        const std::string laneId = createLane(sequence, trackId, clipId, group.name, ofxOceanodeTimelineLaneType::DrumGrid);
        if(laneId.empty()) return clipId;
        if(auto* lane = getLane(sequence, trackId, clipId, laneId)) {
            lane->pianoPitchBindingId = group.pitchBindingId;
            lane->pianoGateBindingId = group.gateBindingId;
            lane->pianoVelocityBindingId = group.velocityBindingId;
            lane->drumDurationBindingId = group.durationBindingId;
            lane->drumFilterBindingId = group.filterBindingId;
            lane->drumStutterBindingId = group.stutterBindingId;
            lane->bindingIds = group.members();
            int voices = 0;
            std::vector<std::string> names;
            const auto* track = getTrack(sequence, trackId);
            if(track == nullptr || !drumGridInstrument(*track, *lane, voices, names) || voices <= 0) voices = 4;
            if(group.voices > 0) voices = group.voices;
            const auto* clip = getClip(sequence, trackId, clipId);
            // Rows as long as the clip's content (at most 16 beats).
            const double length = std::min(16.0, clip == nullptr ? 4.0 : clip->contentDurationBeats);
            lane->drumRows = ofxOceanodeTimelineDrumGrid::defaultRows(voices, names, length);
        }
        invalidateEvaluationIndexes();
        if(laneIdOut != nullptr) *laneIdOut = laneId;
        return clipId;
    }
    const std::string laneId = createLane(sequence, trackId, clipId, group.name, ofxOceanodeTimelineLaneType::PianoRoll);
    if(laneId.empty()) return clipId;
    // A track that follows the harmony: its new clip too (as its other rolls).
    int followsHarmony = 0;
    if(const auto* owner = getTrack(sequence, trackId))
        for(const auto& clip : owner->clips)
            for(const auto& other : clip.lanes)
                if(other.type == ofxOceanodeTimelineLaneType::PianoRoll && other.id != laneId && other.pianoHarmony != 0)
                    followsHarmony = other.pianoHarmony;
    if(auto* lane = getLane(sequence, trackId, clipId, laneId)) {
        lane->pianoHarmony = followsHarmony;
        lane->pianoPitchBindingId = group.pitchBindingId;
        lane->pianoGateBindingId = group.gateBindingId;
        lane->pianoVelocityBindingId = group.velocityBindingId;
        lane->bindingIds = group.members();
        // A piano roll does not drive a kit's Duration.
        if(!group.filterBindingId.empty())
            lane->bindingIds.erase(std::remove(lane->bindingIds.begin(), lane->bindingIds.end(), group.filterBindingId),
                                   lane->bindingIds.end());
        if(!group.stutterBindingId.empty())
            lane->bindingIds.erase(std::remove(lane->bindingIds.begin(), lane->bindingIds.end(), group.stutterBindingId),
                                   lane->bindingIds.end());
        if(!group.durationBindingId.empty())
            lane->bindingIds.erase(std::remove(lane->bindingIds.begin(), lane->bindingIds.end(), group.durationBindingId),
                                   lane->bindingIds.end());
        // Show the keys the pitch parameter can actually play, when that is a
        // note range narrower than the whole keyboard; a kit shows its pads.
        lane->pianoLowPitch = 48;   // two octaves: the roll zooms out from there
        lane->pianoHighPitch = 71;
        const auto* track = getTrack(sequence, trackId);
        int voices = 0;
        bool kit = false;
        if(track != nullptr) pianoLaneVoicesAndKit(*track, *lane, voices, kit);
        if(kit) {
            lane->pianoLowPitch = 36;
            lane->pianoHighPitch = 36 + std::max(12, voices) - 1;
        } else if(const auto* pitchBinding = getBinding(sequence, trackId, group.pitchBindingId)) {
            if(auto* parameter = container == nullptr ? nullptr : container->findTimelineParameter(pitchBinding->parameterPath)) {
                float minimum = 0.0f, maximum = 0.0f;
                bool numeric = true;
                const auto& type = pitchBinding->valueType;
                // A piano roll may have widened it already: use the parameter's own range.
                const auto saved = savedPianoRanges.find(pitchBinding->parameterPath);
                const bool hasSaved = saved != savedPianoRanges.end();
                auto lowest = [](const auto& v) { return v.empty() ? 0.0f : static_cast<float>(*std::min_element(v.begin(), v.end())); };
                auto highest = [](const auto& v) { return v.empty() ? 0.0f : static_cast<float>(*std::max_element(v.begin(), v.end())); };
                if(type == typeid(float).name()) {
                    minimum = hasSaved ? saved->second.floatMin : parameter->cast<float>().getParameter().getMin();
                    maximum = hasSaved ? saved->second.floatMax : parameter->cast<float>().getParameter().getMax();
                } else if(type == typeid(int).name()) {
                    minimum = hasSaved ? saved->second.intMin : parameter->cast<int>().getParameter().getMin();
                    maximum = hasSaved ? saved->second.intMax : parameter->cast<int>().getParameter().getMax();
                } else if(type == typeid(std::vector<float>).name()) {
                    minimum = lowest(hasSaved ? saved->second.floatVectorMin : parameter->cast<std::vector<float>>().getParameter().getMin());
                    maximum = highest(hasSaved ? saved->second.floatVectorMax : parameter->cast<std::vector<float>>().getParameter().getMax());
                } else if(type == typeid(std::vector<int>).name()) {
                    minimum = lowest(hasSaved ? saved->second.intVectorMin : parameter->cast<std::vector<int>>().getParameter().getMin());
                    maximum = highest(hasSaved ? saved->second.intVectorMax : parameter->cast<std::vector<int>>().getParameter().getMax());
                } else numeric = false;
                if(numeric && minimum >= 0.0f && maximum <= 127.0f && maximum - minimum >= 12.0f && maximum - minimum <= 72.0f) {
                    lane->pianoLowPitch = static_cast<int>(std::ceil(minimum));
                    lane->pianoHighPitch = static_cast<int>(std::floor(maximum));
                }
            }
        }
    }
    if(laneIdOut != nullptr) *laneIdOut = laneId;
    return clipId;
}
namespace ofxOceanodeTimelineScale {

bool isDecibels(const ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineParameterBinding* binding) {
    if(lane.type != ofxOceanodeTimelineLaneType::Curve || lane.valueMax <= 0.0f) return false;
    if(lane.curveScale == "dB") return true;
    if(!lane.curveScale.empty()) return false;
    return binding != nullptr && binding->valueScale == "dB";
}
float topDb(const ofxOceanodeTimelineLane& lane) {
    return 20.0f * std::log10(std::max(1e-6f, lane.valueMax));
}
float normalizedToDb(const ofxOceanodeTimelineLane& lane, float normalized) {
    if(normalized <= 0.0f) return -std::numeric_limits<float>::infinity();
    return kDbFloor + std::min(1.0f, normalized) * (topDb(lane) - kDbFloor);
}
float dbToNormalized(const ofxOceanodeTimelineLane& lane, float db) {
    if(!std::isfinite(db) || db <= kDbFloor) return 0.0f;
    const float span = std::max(1e-6f, topDb(lane) - kDbFloor);
    return ofClamp((db - kDbFloor) / span, 0.0f, 1.0f);
}
float normalizedToGain(const ofxOceanodeTimelineLane& lane, float normalized) {
    const float floorGain = std::max(0.0f, std::min(lane.valueMin, lane.valueMax));
    if(normalized <= 0.0f) return floorGain;
    const float gain = std::pow(10.0f, normalizedToDb(lane, normalized) / 20.0f);
    return ofClamp(gain, floorGain, lane.valueMax);
}
float gainToNormalized(const ofxOceanodeTimelineLane& lane, float gain) {
    if(gain <= 0.0f) return 0.0f;
    return dbToNormalized(lane, 20.0f * std::log10(gain));
}
} // namespace ofxOceanodeTimelineScale

int ofxOceanodeTimelineManager::retargetParameterPaths(ofxOceanodeTimelineSequence& sequence, const std::map<std::string, std::string>& oldToNew) {
    int changed = 0;
    for(auto& track : sequence.tracks) {
        for(auto& binding : track.bindings) {
            const auto it = oldToNew.find(binding.parameterPath);
            if(it == oldToNew.end() || it->second.empty() || it->second == it->first) continue;
            binding.parameterPath = it->second;
            binding.missingTarget = false;
            changed++;
        }
        // A Global Track's keyframes keep their values under the new paths.
        for(auto& clip : track.clips) for(auto& keyframe : clip.globalKeyframes) {
            if(!keyframe.values) continue;
            bool any = false;
            for(const auto& entry : *keyframe.values) {
                const auto it = oldToNew.find(entry.first);
                if(it != oldToNew.end() && !it->second.empty() && it->second != it->first) { any = true; break; }
            }
            if(!any) continue;
            auto moved = std::make_shared<std::map<std::string, std::string>>();
            for(const auto& entry : *keyframe.values) {
                const auto it = oldToNew.find(entry.first);
                const bool renamed = it != oldToNew.end() && !it->second.empty() && it->second != it->first;
                (*moved)[renamed ? it->second : entry.first] = entry.second;
                if(renamed) changed++;
            }
            keyframe.values = std::move(moved);
            keyframe.stamp = ofxOceanodeTimelineGlobalKeyframe::nextStamp();
        }
    }
    // Macro tracks follow a moved macro: its canvas id changed as its
    // parameters' paths did (same node and parameter after "::").
    std::map<std::string, std::string> canvases;
    for(const auto& entry : oldToNew) {
        const auto oldCut = entry.first.find("::"), newCut = entry.second.find("::");
        if(oldCut == std::string::npos || newCut == std::string::npos) continue;
        if(entry.first.substr(oldCut) != entry.second.substr(newCut)) continue;
        canvases.emplace(entry.first.substr(0, oldCut), entry.second.substr(0, newCut));
    }
    for(auto& track : sequence.tracks) {
        if(!track.isMacroTrack()) continue;
        for(const auto& canvas : canvases) {
            if(track.macroCanvas == canvas.first) track.macroCanvas = canvas.second;
            else if(track.macroCanvas.rfind(canvas.first + " / ", 0) == 0)
                track.macroCanvas = canvas.second + track.macroCanvas.substr(canvas.first.size());
            else continue;
            ++changed;
            break;
        }
    }
    // Channel tracks follow their node when it moves (encapsulated into a
    // macro, by hand or as a track's graph is wrapped, and back by undo):
    // any of its parameters' paths says where it went. Only for moves of
    // nodes (retargetAllParameterPaths), not a parameter's automation
    // re-pointed elsewhere.
    for(auto& track : sequence.tracks) {
        if(!followChannelNodes || !track.isChannelTrack()) continue;
        // (A parameter path names its canvas unless it is the root's, as
        // ofxOceanodeContainer::getTimelineParameterPath writes it.)
        const std::string& canvasId = track.channelCanvas;
        const bool root = canvasId.empty() || canvasId == "Canvas" || canvasId == "0" ||
                          (container != nullptr && canvasId == container->getCanvasID());
        const std::string prefix = (root ? std::string() : canvasId + "::") + track.channelSource + "/";
        const auto found = oldToNew.lower_bound(prefix);
        if(found == oldToNew.end() || found->first.compare(0, prefix.size(), prefix) != 0 || found->second.empty()) continue;
        const std::string& moved = found->second;
        const auto cut = moved.find("::");
        const std::string local = cut == std::string::npos ? moved : moved.substr(cut + 2);
        const auto slash = local.find('/');
        if(slash == std::string::npos) continue;
        const std::string canvas = cut == std::string::npos ? (container != nullptr ? container->getCanvasID() : track.channelCanvas)
                                                            : moved.substr(0, cut);
        const std::string source = local.substr(0, slash);
        if(canvas == track.channelCanvas && source == track.channelSource) continue;
        track.channelCanvas = canvas;
        track.channelSource = source;
        ++changed;
    }
    if(changed > 0) {
        invalidateEvaluationIndexes();
        invalidateSchedule();
    }
    return changed;
}

bool ofxOceanodeTimelineManager::removeBinding(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId) {
    invalidateSchedule(); // correct queued events while the binding still exists
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    auto it = std::find_if(track->bindings.begin(), track->bindings.end(), [&](const auto& binding) { return binding.id == bindingId; });
    if(it == track->bindings.end()) return false;
    const std::string parameterPath = it->parameterPath;
    if(auto* engine = enginePlaying(sequence)) {
        engine->dropStateCaptureOverride(trackId, bindingId);
        engine->stateCaptureLastAppliedValues.erase(absolutePathOf(sequence, parameterPath));
    }
    for(auto& clip : track->clips) {
        for(auto& lane : clip.lanes) {
            lane.bindingIds.erase(std::remove(lane.bindingIds.begin(), lane.bindingIds.end(), bindingId), lane.bindingIds.end());
            lane.hiddenBindingIds.erase(std::remove(lane.hiddenBindingIds.begin(), lane.hiddenBindingIds.end(), bindingId),
                                        lane.hiddenBindingIds.end());
            if(lane.pianoPitchBindingId == bindingId) lane.pianoPitchBindingId.clear();
            if(lane.pianoGateBindingId == bindingId) lane.pianoGateBindingId.clear();
            if(lane.pianoVelocityBindingId == bindingId) lane.pianoVelocityBindingId.clear();
            lane.dropExpression(bindingId);
            if(lane.drumDurationBindingId == bindingId) lane.drumDurationBindingId.clear();
            if(lane.drumFilterBindingId == bindingId) lane.drumFilterBindingId.clear();
            if(lane.drumStutterBindingId == bindingId) lane.drumStutterBindingId.clear();
        }
    }
    track->bindings.erase(it);
    normalizeNoteGroups(*track);
    invalidateEvaluationIndexes();
    refreshTimelineFlag(sequence, parameterPath);
    return true;
}

bool ofxOceanodeTimelineManager::setBindingMode(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                const std::string& bindingId,
                                                ofxOceanodeTimelineAutomationMode mode) {
    auto* binding = getBinding(sequence, trackId, bindingId);
    if(binding == nullptr) return false;
    binding->mode = mode;
    return true;
}

bool ofxOceanodeTimelineManager::setBindingClamp(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                 const std::string& bindingId,
                                                 bool clampToParameterRange) {
    auto* binding = getBinding(sequence, trackId, bindingId);
    if(binding == nullptr) return false;
    binding->clampToParameterRange = clampToParameterRange;
    return true;
}

int ofxOceanodeTimelineManager::captureStateAsCurvePoints(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                          const std::string& bindingId,
                                                          double timelineBeat) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr || track->isWaveTrack || container == nullptr) return 0;

    struct CaptureTarget {
        std::string bindingId;
        std::string parameterPath;
        std::string valueType;
        float value = 0.0f;
        float rangeMin = 0.0f;
        float rangeMax = 1.0f;
        bool boundedRange = true;
    };
    std::vector<CaptureTarget> targets;
    targets.reserve(bindingId.empty() ? track->bindings.size() : 1);

    for(const auto& binding : track->bindings) {
        if(!bindingId.empty() && binding.id != bindingId) continue;
        auto* parameter = container->findTimelineParameter(binding.parameterPath);
        if(parameter == nullptr) continue;

        CaptureTarget target;
        target.bindingId = binding.id;
        target.parameterPath = binding.parameterPath;
        target.valueType = binding.valueType;
        if(binding.valueType == typeid(float).name()) {
            auto& value = parameter->cast<float>().getParameter();
            target.value = value.get();
            target.rangeMin = value.getMin();
            target.rangeMax = value.getMax();
            target.boundedRange = std::isfinite(target.rangeMin) && std::isfinite(target.rangeMax) &&
                target.rangeMax > target.rangeMin &&
                target.rangeMin > std::numeric_limits<float>::lowest() * 0.5f &&
                target.rangeMax < std::numeric_limits<float>::max() * 0.5f;
        } else if(binding.valueType == typeid(int).name()) {
            auto& value = parameter->cast<int>().getParameter();
            target.value = static_cast<float>(value.get());
            target.rangeMin = static_cast<float>(value.getMin());
            target.rangeMax = static_cast<float>(value.getMax());
            target.boundedRange = value.getMin() != std::numeric_limits<int>::lowest() &&
                value.getMax() != std::numeric_limits<int>::max() && value.getMax() > value.getMin();
        } else if(binding.valueType == typeid(bool).name()) {
            target.value = parameter->cast<bool>().getParameter().get() ? 1.0f : 0.0f;
            target.rangeMin = 0.0f;
            target.rangeMax = 1.0f;
        } else if(binding.valueType == typeid(std::vector<float>).name()) {
            auto& value = parameter->cast<std::vector<float>>().getParameter();
            const auto current = value.get();
            const auto minimum = value.getMin();
            const auto maximum = value.getMax();
            target.value = current.empty() ? 0.0f : current.front();
            target.rangeMin = minimum.empty() ? std::min(0.0f, target.value) : minimum.front();
            target.rangeMax = maximum.empty() ? std::max(1.0f, target.value) : maximum.front();
            target.boundedRange = !minimum.empty() && !maximum.empty() &&
                std::isfinite(target.rangeMin) && std::isfinite(target.rangeMax) &&
                target.rangeMax > target.rangeMin &&
                target.rangeMin > std::numeric_limits<float>::lowest() * 0.5f &&
                target.rangeMax < std::numeric_limits<float>::max() * 0.5f;
        } else if(binding.valueType == typeid(std::vector<int>).name()) {
            auto& value = parameter->cast<std::vector<int>>().getParameter();
            const auto current = value.get();
            const auto minimum = value.getMin();
            const auto maximum = value.getMax();
            target.value = current.empty() ? 0.0f : static_cast<float>(current.front());
            target.rangeMin = minimum.empty() ? std::min(0.0f, target.value) : static_cast<float>(minimum.front());
            target.rangeMax = maximum.empty() ? std::max(1.0f, target.value) : static_cast<float>(maximum.front());
            target.boundedRange = !minimum.empty() && !maximum.empty() &&
                minimum.front() != std::numeric_limits<int>::lowest() &&
                maximum.front() != std::numeric_limits<int>::max() && maximum.front() > minimum.front();
        } else if(binding.valueType == typeid(std::vector<bool>).name()) {
            auto& value = parameter->cast<std::vector<bool>>().getParameter();
            const auto current = value.get();
            target.value = !current.empty() && current.front() ? 1.0f : 0.0f;
            target.rangeMin = 0.0f;
            target.rangeMax = 1.0f;
        } else {
            continue; // Text values cannot be interpolated as a curve.
        }

        if(!target.boundedRange) {
            target.rangeMin = std::min(0.0f, target.value);
            target.rangeMax = std::max(1.0f, target.value);
            if(target.rangeMax - target.rangeMin < 1e-6f) target.rangeMax = target.rangeMin + 1.0f;
        }
        targets.push_back(std::move(target));
    }
    if(targets.empty()) return 0;

    timelineBeat = std::max(0.0, timelineBeat);
    constexpr double captureTail = 1.0 / 24.0;
    std::string fallbackCaptureClipId;
    for(const auto& clip : track->clips) {
        if(!clip.isStateCapture) continue;
        fallbackCaptureClipId = clip.id;
        break;
    }
    if(fallbackCaptureClipId.empty()) {
        fallbackCaptureClipId = createClip(sequence, trackId, "Captured State", timelineBeat, captureTail);
        auto* created = getClip(sequence, trackId, fallbackCaptureClipId);
        if(created == nullptr) return 0;
        created->isStateCapture = true;
        created->repeatContent = false;
    }

    // A shared capture clip remains shared until the user explicitly
    // separates it. Once separated, locate each parameter's own destination
    // by its binding so later track-level captures preserve that independence.
    std::vector<std::string> targetClipIds;
    targetClipIds.reserve(targets.size());
    for(const auto& target : targets) {
        std::string exactClipId;
        if(const auto* currentTrack = getTrack(sequence, trackId)) {
            for(const auto& clip : currentTrack->clips) {
                if(!clip.isStateCapture) continue;
                const bool ownsBinding = std::any_of(clip.lanes.begin(), clip.lanes.end(), [&](const auto& lane) {
                    return lane.type == ofxOceanodeTimelineLaneType::Curve &&
                        std::find(lane.bindingIds.begin(), lane.bindingIds.end(), target.bindingId) != lane.bindingIds.end();
                });
                if(ownsBinding) {
                    exactClipId = clip.id;
                    break;
                }
            }
        }
        targetClipIds.push_back(exactClipId.empty() ? fallbackCaptureClipId : exactClipId);
    }

    // Bake any user stretch into absolute point positions before growing each
    // distinct destination clip. This is deliberately per clip: separated
    // parameter clips may have been moved or stretched independently.
    std::unordered_map<std::string, double> captureSourceBeats;
    for(const auto& captureClipId : targetClipIds) {
        if(captureSourceBeats.count(captureClipId) > 0) continue;
        auto* captureClip = getClip(sequence, trackId, captureClipId);
        if(captureClip == nullptr) continue;
        std::vector<std::vector<double>> absolutePointBeats(captureClip->lanes.size());
        for(size_t laneIndex = 0; laneIndex < captureClip->lanes.size(); ++laneIndex) {
            const auto& lane = captureClip->lanes[laneIndex];
            absolutePointBeats[laneIndex].reserve(lane.curvePoints.size());
            for(const auto& point : lane.curvePoints)
                absolutePointBeats[laneIndex].push_back(
                    ofxOceanodeTimelineClipTime::sourceToTimelineBeat(*captureClip, point.beat));
        }
        const double oldEnd = captureClip->startBeat + captureClip->durationBeats;
        const double newStart = std::min(captureClip->startBeat, timelineBeat);
        const double newEnd = std::max(oldEnd, timelineBeat + captureTail);
        for(size_t laneIndex = 0; laneIndex < captureClip->lanes.size(); ++laneIndex) {
            auto& lane = captureClip->lanes[laneIndex];
            for(size_t pointIndex = 0; pointIndex < lane.curvePoints.size(); ++pointIndex)
                lane.curvePoints[pointIndex].beat = absolutePointBeats[laneIndex][pointIndex] - newStart;
        }
        captureClip->startBeat = newStart;
        captureClip->durationBeats = std::max(captureTail, newEnd - newStart);
        captureClip->contentDurationBeats = captureClip->durationBeats;
        captureClip->contentStretch = 1.0;
        captureClip->repeatContent = false;
        captureSourceBeats[captureClipId] = timelineBeat - newStart;
    }

    auto remapCurveRange = [](ofxOceanodeTimelineLane& lane, float newMin, float newMax) {
        if(newMax - newMin < 1e-9f) newMax = newMin + 1.0f;
        const float oldMin = lane.valueMin;
        const float oldSpan = lane.valueMax - lane.valueMin;
        const float newSpan = newMax - newMin;
        for(auto& point : lane.curvePoints) {
            const float actual = std::abs(oldSpan) < 1e-9f ? oldMin : oldMin + point.value * oldSpan;
            point.value = ofClamp((actual - newMin) / newSpan, 0.0f, 1.0f);
        }
        lane.valueMin = newMin;
        lane.valueMax = newMax;
    };
    auto setCurvePoint = [](ofxOceanodeTimelineLane& lane, double beat, float value) {
        const auto existing = std::lower_bound(lane.curvePoints.begin(), lane.curvePoints.end(), beat,
            [](const auto& point, double candidate) { return point.beat < candidate; });
        if(existing != lane.curvePoints.end() && std::abs(existing->beat - beat) <= 1e-6) {
            existing->value = value;
            return;
        }
        const size_t oldCount = lane.curvePoints.size();
        auto oldTensions = lane.curveTensions;
        oldTensions.resize(oldCount > 0 ? oldCount - 1 : 0);
        const size_t insertionIndex = static_cast<size_t>(existing - lane.curvePoints.begin());
        lane.curvePoints.insert(existing, {beat, value});
        std::vector<ofxOceanodeTimelineCurveTension> tensions(
            lane.curvePoints.size() > 0 ? lane.curvePoints.size() - 1 : 0);
        for(size_t segment = 0; segment < tensions.size(); ++segment) {
            if((insertionIndex > 0 && segment == insertionIndex - 1) || segment == insertionIndex) continue;
            const size_t oldSegment = segment < insertionIndex ? segment : segment - 1;
            if(oldSegment < oldTensions.size()) tensions[segment] = oldTensions[oldSegment];
        }
        lane.curveTensions = std::move(tensions);
    };

    int captured = 0;
    for(size_t targetIndex = 0; targetIndex < targets.size(); ++targetIndex) {
        const auto& target = targets[targetIndex];
        const auto& captureClipId = targetClipIds[targetIndex];
        auto* captureClip = getClip(sequence, trackId, captureClipId); // createLane may move lane storage.
        const auto sourceBeatIt = captureSourceBeats.find(captureClipId);
        if(captureClip == nullptr || sourceBeatIt == captureSourceBeats.end()) continue;
        const double sourceBeat = sourceBeatIt->second;
        ofxOceanodeTimelineLane* lane = nullptr;
        for(auto& candidate : captureClip->lanes) {
            if(candidate.type == ofxOceanodeTimelineLaneType::Curve &&
               std::find(candidate.bindingIds.begin(), candidate.bindingIds.end(), target.bindingId) != candidate.bindingIds.end()) {
                lane = &candidate;
                break;
            }
        }
        if(lane == nullptr) {
            const auto laneId = createLane(sequence, trackId, captureClipId, target.parameterPath,
                                           ofxOceanodeTimelineLaneType::Curve);
            if(laneId.empty() || !addBindingToLane(sequence, trackId, captureClipId, laneId, target.bindingId)) continue;
            lane = getLane(sequence, trackId, captureClipId, laneId);
            if(lane == nullptr) continue;
            lane->curvePoints.clear(); // remove createLane's generic diagonal.
            lane->curveTensions.clear();
            lane->valueMin = target.rangeMin;
            lane->valueMax = target.rangeMax;
            lane->curveInterpolation = target.valueType == typeid(bool).name() ||
                target.valueType == typeid(std::vector<bool>).name() ? "Step" : "Linear";
        } else if(target.boundedRange) {
            if(std::abs(lane->valueMin - target.rangeMin) > 1e-6f ||
               std::abs(lane->valueMax - target.rangeMax) > 1e-6f)
                remapCurveRange(*lane, target.rangeMin, target.rangeMax);
        } else if(target.value < lane->valueMin || target.value > lane->valueMax) {
            remapCurveRange(*lane, std::min(lane->valueMin, target.value),
                            std::max(lane->valueMax, target.value));
        }

        const float span = lane->valueMax - lane->valueMin;
        const bool decibels = ofxOceanodeTimelineScale::isDecibels(*lane, getBinding(sequence, trackId, target.bindingId));
        const float normalized = decibels ? ofxOceanodeTimelineScale::gainToNormalized(*lane, target.value)
            : std::abs(span) < 1e-9f ? 0.0f
            : ofClamp((target.value - lane->valueMin) / span, 0.0f, 1.0f);
        setCurvePoint(*lane, sourceBeat, normalized);

        // The engine playing it: the captured value is what it applied last,
        // and the edit it came from is no longer an override.
        if(auto* engine = enginePlaying(sequence)) {
            engine->dropStateCaptureOverride(trackId, target.bindingId);
            const std::string absolutePath = absolutePathOf(sequence, target.parameterPath);
            if(auto* parameter = container != nullptr ? container->findTimelineParameter(absolutePath) : nullptr)
                engine->noteStateCaptured(absolutePath, parameterValueForAutomation(*parameter));
        }
        ++captured;
    }

    if(auto* sortedTrack = getTrack(sequence, trackId)) {
        std::sort(sortedTrack->clips.begin(), sortedTrack->clips.end(), [](const auto& a, const auto& b) {
            if(std::abs(a.startBeat - b.startBeat) > 1e-9) return a.startBeat < b.startBeat;
            return a.id < b.id;
        });
    }
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return captured;
}

std::string ofxOceanodeTimelineManager::createClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                   const std::string& requestedName,
                                                   double startBeat,
                                                   double durationBeats) {
    auto* track = getTrack(sequence, trackId);
    // (A Marker Track holds markers, never clips.)
    if(track == nullptr || track->isFolder || track->isMarkerTrack) return std::string();

    // A Macro Morphing Track keeps its overlap rules: the clip goes to the
    // nearest valid timing, or nowhere.
    if(track->isMorphTrack && !fitMorphTiming(*track, std::string(), std::max(0.0, startBeat), true, startBeat, durationBeats))
        return std::string();

    ofxOceanodeTimelineClip clip;
    clip.id = sequence.makeUniqueClipId();
    clip.name = ofxOceanodeTimelineSequence::makeUniqueClipName(*track, requestedName);
    clip.startBeat = std::max(0.0, startBeat);
    clip.durationBeats = std::max(1.0 / 24.0, durationBeats);
    clip.contentDurationBeats = clip.durationBeats;
    // (Audio plays its slice once: it loops only when asked to.)
    if(track->isWaveTrack) clip.repeatContent = false;
    ++sequence.nextClipNumber;
    track->clips.push_back(std::move(clip));
    invalidateEvaluationIndexes();
    // A Mute Track's clip comes with its one Toggle lane (its gates); an FX Track's too (its blocks).
    if(track->isMuteTrack || track->isFxTrack) {
        const auto id = track->clips.back().id;
        const auto laneId = createLane(sequence, trackId, id, track->isFxTrack ? "FX" : "Mute", ofxOceanodeTimelineLaneType::MultiGate);
        if(auto* lane = getLane(sequence, trackId, id, laneId)) {
            lane->multiRowCount = 1;   // a Toggle: one row
            lane->multiGateRows.resize(1);
        }
        return id;
    }
    return track->clips.back().id;
}

namespace {

// ---- Clip splitting helpers (all positions in a clip's source beats) ----

// The part of a curve between from and to, moved to placeAt. Boundary
// points carry the curve's value there; segments kept whole keep their
// tension, and a cut segment gets the tension that best reproduces its
// part of the original shape.
void appendCurveWindow(const ofxOceanodeTimelineLane& lane, double from, double to, double placeAt,
                       std::vector<ofxOceanodeTimelineCurvePoint>& outPoints,
                       std::vector<ofxOceanodeTimelineCurveTension>& outTensions) {
    auto points = lane.curvePoints;
    std::stable_sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    const float fallback = points.empty() ? 0.0f : points.front().value;
    auto valueAt = [&](double beat) {
        return valueAtBeat(points, lane.curveTensions, lane.curveInterpolation, beat, fallback);
    };
    auto fitTension = [&](double x0, double x1) {
        return ofxOceanodeTimelineCurve::fitSegmentShape(points, lane.curveTensions, lane.curveInterpolation, x0, x1);
    };
    // Emitted points with their original beat and index (-1: a boundary point).
    struct WindowPoint { double originalBeat; float value; int index; };
    std::vector<WindowPoint> window;
    // The point on a beat: of several there (a vertical step), the first is
    // where the curve arrives and the last where it goes on from.
    auto pointIndexAt = [&](double beat, bool last = false) {
        int found = -1;
        for(size_t i = 0; i < points.size(); ++i)
            if(std::abs(points[i].beat - beat) <= kEpsilon) {
                found = static_cast<int>(i);
                if(!last) break;
            }
        return found;
    };
    // The window starts with the value the curve has from `from` on, and ends
    // with the one it arrives at `to` with: a step on either edge stays outside.
    const int fromIndex = pointIndexAt(from, true), toIndex = pointIndexAt(to);
    window.push_back({from, fromIndex >= 0 ? points[fromIndex].value : valueAt(from), fromIndex});
    for(size_t i = 0; i < points.size(); ++i) {
        if(points[i].beat > from + kEpsilon && points[i].beat < to - kEpsilon)
            window.push_back({points[i].beat, points[i].value, static_cast<int>(i)});
    }
    window.push_back({to, toIndex >= 0 ? points[toIndex].value : valueAt(to), toIndex});
    // Joining a second window: the previous window's last point stays and a
    // new point at the same beat starts this one (a jump, as at a cycle wrap).
    if(!outPoints.empty()) outTensions.push_back({});
    for(size_t i = 0; i < window.size(); ++i) {
        if(i > 0) {
            const int a = window[i - 1].index, b = window[i].index;
            // A whole segment keeps its tension; one the lane holds no tension
            // for is neutral, as it plays (valueAtBeat). Fitting it instead
            // would misread a segment that starts on a jump (two points on
            // one beat), sampling the value before the jump as its start.
            const bool wholeSegment = a >= 0 && b == a + 1;
            outTensions.push_back(wholeSegment ? (static_cast<size_t>(a) < lane.curveTensions.size()
                                                      ? lane.curveTensions[a] : ofxOceanodeTimelineCurveTension{})
                                               : fitTension(window[i - 1].originalBeat, window[i].originalBeat));
        }
        outPoints.push_back({placeAt + window[i].originalBeat - from, window[i].value});
    }
}

// Events ([start, start + length)) that overlap [from, to), clipped to it and moved to placeAt.
template<typename Event>
void appendEventWindow(const std::vector<Event>& events, double from, double to, double placeAt,
                       std::vector<Event>& out) {
    for(const auto& event : events) {
        const double start = std::max(event.startBeat, from);
        const double end = std::min(event.startBeat + event.durationBeats, to);
        if(end - start <= 1e-6) continue;
        Event piece = event;
        piece.startBeat = placeAt + start - from;
        piece.durationBeats = end - start;
        out.push_back(piece);
    }
}

// ---- Clip merging helpers --------------------------------------------------
// A clip's lane laid out as the clip plays it, on a span that starts `placeAt`
// beats into the merged clip and lasts the clip's own length: the content
// offset is baked in by the caller, repeats are unrolled and the stretch is
// applied, so one merged beat is one timeline beat. Pattern lanes (Step,
// Multi Slider, Drum Grid) become a single pattern as long as the merged clip
// (`total` beats), holding events only over this clip's span.
struct ClipLayout {
    double placeAt = 0.0; // where the clip starts in the merged clip
    double length = 0.0;  // its timeline length
    double content = 1.0; // source beats per repeat
    double stretch = 1.0; // timeline beats per source beat
    // Each repeat k as source range [0, to) placed at k * content (unrolled source beats).
    template<class F> void forEachRepeat(F&& f) const {
        for(int64_t k = 0; static_cast<double>(k) * content * stretch < length - kEpsilon; ++k)
            f(static_cast<double>(k) * content, std::min(content, (length - static_cast<double>(k) * content * stretch) / stretch));
    }
    double toMerged(double unrolledSourceBeat) const { return placeAt + unrolledSourceBeat * stretch; }
    // Pattern occurrences of position q (pattern `period` long) inside the
    // played span, as unrolled source beats.
    template<class F> void forEachOccurrence(double period, double q, F&& f) const {
        forEachRepeat([&](double base, double to) {
            for(double patternStart = 0.0; patternStart < to - kEpsilon; patternStart += period)
                if(patternStart + q < to - kEpsilon) f(base + patternStart + q, base + to);
        });
    }
};

void layOutCurve(const ofxOceanodeTimelineLane& lane, const ClipLayout& layout,
                 std::vector<ofxOceanodeTimelineCurvePoint>& points, std::vector<ofxOceanodeTimelineCurveTension>& tensions) {
    points.clear(); tensions.clear();
    layout.forEachRepeat([&](double base, double to) { appendCurveWindow(lane, 0.0, to, base, points, tensions); });
    for(auto& point : points) point.beat = layout.toMerged(point.beat);
}

template<class Event>
std::vector<Event> layOutEvents(const std::vector<Event>& events, const ClipLayout& layout) {
    std::vector<Event> out;
    layout.forEachRepeat([&](double base, double to) { appendEventWindow(events, 0.0, to, base, out); });
    for(auto& event : out) {
        event.startBeat = layout.toMerged(event.startBeat);
        event.durationBeats *= layout.stretch;
    }
    return out;
}

// A clip's lane laid out as the clip plays it over `layout` (see ClipLayout),
// in a clip `total` beats long. Sets `refused` when a Drum Grid would have
// to be longer than a pattern can be.
ofxOceanodeTimelineLane layOutClipLane(const ofxOceanodeTimelineLane& source, const ClipLayout& layout,
                                       double total, bool& refused) {
    const bool isCurveLane = source.type == ofxOceanodeTimelineLaneType::Curve || ofxOceanodeTimelineIsHeldValueLane(source.type);
    ofxOceanodeTimelineLane lane = source;
    if(isCurveLane) {
        if(!source.curvePoints.empty()) layOutCurve(source, layout, lane.curvePoints, lane.curveTensions);
    } else if(source.type == ofxOceanodeTimelineLaneType::MultiCurve) {
        for(size_t curve = 0; curve < source.multiCurves.size(); ++curve)
            if(!source.multiCurves[curve].curvePoints.empty())
                layOutCurve(source.multiCurves[curve], layout,
                            lane.multiCurves[curve].curvePoints, lane.multiCurves[curve].curveTensions);
    } else if(source.type == ofxOceanodeTimelineLaneType::PianoRoll) {
        lane.pianoNotes = layOutEvents(source.pianoNotes, layout);
        lane.pianoSourceNotes = layOutEvents(source.pianoSourceNotes, layout);
        if(ofxOceanodeTimelineHasPianoChanceCurve(source))
            layOutCurve(source.pianoChanceCurve.front(), layout,
                        lane.pianoChanceCurve.front().curvePoints, lane.pianoChanceCurve.front().curveTensions);
        for(size_t curve = 0; curve < source.pianoToolCurves.size() && curve < lane.pianoToolCurves.size(); ++curve)
            if(!source.pianoToolCurves[curve].curvePoints.empty())
                layOutCurve(source.pianoToolCurves[curve], layout,
                            lane.pianoToolCurves[curve].curvePoints, lane.pianoToolCurves[curve].curveTensions);
    } else if(source.type == ofxOceanodeTimelineLaneType::MultiGate) {
        for(size_t row = 0; row < source.multiGateRows.size(); ++row) lane.multiGateRows[row] = layOutEvents(source.multiGateRows[row], layout);
    } else if(source.type == ofxOceanodeTimelineLaneType::MultiValue) {
        for(size_t row = 0; row < source.multiValueRows.size(); ++row) lane.multiValueRows[row] = layOutEvents(source.multiValueRows[row], layout);
    } else if(source.type == ofxOceanodeTimelineLaneType::Step) {
        const double cell = std::max(1.0 / 24.0, source.beatsPerStep);
        const double period = std::max(cell, source.stepCount * cell);
        lane.step.steps.clear();
        for(const auto& step : source.step.steps) {
            if(step.startBeat >= period - kEpsilon) continue;
            layout.forEachOccurrence(period, step.startBeat, [&](double at, double limit) {
                auto piece = step;
                const double length = std::min(step.durationBeats > kEpsilon ? step.durationBeats : cell, limit - at);
                piece.startBeat = layout.toMerged(at);
                piece.durationBeats = length * layout.stretch;
                lane.step.steps.push_back(piece);
            });
        }
        lane.beatsPerStep = cell * layout.stretch;
        lane.stepCount = std::max(1, static_cast<int>(std::ceil(total / lane.beatsPerStep - 1e-9)));
        lane.step.sortSteps();
    } else if(source.type == ofxOceanodeTimelineLaneType::MultiSlider) {
        const double cell = std::max(1.0 / 24.0, source.beatsPerStep);
        const int count = std::max(1, source.stepCount);
        lane.beatsPerStep = cell * layout.stretch;
        lane.stepCount = std::max(1, static_cast<int>(std::ceil(total / lane.beatsPerStep - 1e-9)));
        // Cells outside this clip's span are filled in after joining (NaN until then).
        lane.multiSliderValues.assign(static_cast<size_t>(lane.stepCount), std::numeric_limits<float>::quiet_NaN());
        for(int m = 0; m < lane.stepCount; ++m) {
            const double local = (m + 0.5) * lane.beatsPerStep - layout.placeAt;
            if(local < 0.0 || local >= layout.length) continue;
            const double sourceBeat = positiveModulo(local / layout.stretch, layout.content);
            const int index = std::min(count - 1, static_cast<int>(std::floor(positiveModulo(sourceBeat, cell * count) / cell)));
            if(index < static_cast<int>(source.multiSliderValues.size())) lane.multiSliderValues[static_cast<size_t>(m)] = source.multiSliderValues[static_cast<size_t>(index)];
        }
    } else if(source.type == ofxOceanodeTimelineLaneType::DrumGrid) {
        // Each row becomes one pattern as long as the merged clip.
        if(total > ofxOceanodeTimelineDrumGrid::kMaxLength + kEpsilon) refused = true;
        for(size_t r = 0; r < source.drumRows.size(); ++r) {
            const auto& row = source.drumRows[r];
            auto& placedRow = lane.drumRows[r];
            placedRow.steps.clear();
            placedRow.length = std::min(total, ofxOceanodeTimelineDrumGrid::kMaxLength);
            const double period = ofClamp(row.length, ofxOceanodeTimelineDrumGrid::kMinLength, ofxOceanodeTimelineDrumGrid::kMaxLength);
            for(const auto& step : row.steps) {
                if(ofxOceanodeTimelineDrumGrid::stepHidden(row, step)) continue;
                layout.forEachOccurrence(period, step.beat, [&](double at, double) {
                    auto piece = step;
                    piece.beat = layout.toMerged(at);
                    piece.length = step.length * layout.stretch;
                    placedRow.steps.push_back(piece);
                });
            }
            ofxOceanodeTimelineDrumGrid::normalizeRow(placedRow);
        }
        lane.drumSwingBeats = source.drumSwingBeats * layout.stretch;
    }
    return lane;
}

// Slider cells no laid-out clip covered (NaN) hold the nearest covered value.
void fillUncoveredSliderCells(ofxOceanodeTimelineLane& lane) {
    if(lane.type != ofxOceanodeTimelineLaneType::MultiSlider) return;
    auto& values = lane.multiSliderValues;
    float last = std::numeric_limits<float>::quiet_NaN();
    for(auto& value : values) { if(std::isnan(value)) value = last; else last = value; }
    float next = std::numeric_limits<float>::quiet_NaN();
    for(auto it = values.rbegin(); it != values.rend(); ++it) { if(std::isnan(*it)) *it = next; else next = *it; }
    for(auto& value : values) if(std::isnan(value)) value = 0.0f;
}

// Value of a placed curve at a merged beat (the points' own interpolation).
float placedCurveValue(const ofxOceanodeTimelineLane& lane, const std::vector<ofxOceanodeTimelineCurvePoint>& points,
                       const std::vector<ofxOceanodeTimelineCurveTension>& tensions, double beat) {
    return valueAtBeat(points, tensions, lane.curveInterpolation, beat, points.empty() ? 0.0f : points.front().value);
}
} // namespace

bool ofxOceanodeTimelineManager::computeClipSplit(const ofxOceanodeTimelineClip& placed, double timelineBeat,
                                                  ofxOceanodeTimelineClip& left, ofxOceanodeTimelineClip& right) const {
    // Cut content as it plays: a rotated clip is laid out from its offset first.
    ofxOceanodeTimelineClip original = placed;
    bakeContentOffset(original);
    // The content as written: a notes node's Step Offset (drawn, not saved)
    // turns both parts again once they play.
    original.playOffsetBeats = 0.0;
    const double minimum = 1.0 / 96.0;
    const double clipEnd = original.startBeat + original.durationBeats;
    if(timelineBeat <= original.startBeat + minimum || timelineBeat >= clipEnd - minimum) return false;

    const double content = ofxOceanodeTimelineClipTime::sourceDuration(original);
    const bool repeating = original.repeatContent;
    // Source beat at the cut. A repeating clip keeps its content and the
    // right part starts that far into it; a stretched one-shot is cut there.
    const double cut = ofClamp(ofxOceanodeTimelineClipTime::timelineToSourceBeat(original, timelineBeat), 0.0, content);

    left = original;
    right = original;
    // What a Trim hid before the clip's start stays with the part that starts there.
    right.hiddenStart.reset();
    left.durationBeats = timelineBeat - original.startBeat;
    right.startBeat = timelineBeat;
    right.durationBeats = clipEnd - timelineBeat;
    if(!repeating) {
        left.contentDurationBeats = std::max(1.0 / 24.0, cut);
        right.contentDurationBeats = std::max(1.0 / 24.0, content - cut);
    }

    cutClipContent(original, cut, repeating, left, right);
    // Lanes' in and out points stay where they are on the timeline: counted
    // from the right part's start there (the left part's end cuts its own).
    const double moved = timelineBeat - original.startBeat;
    for(auto& lane : right.lanes) {
        if(!ofxOceanodeTimelineLaneHasWindow(lane)) continue;
        lane.windowInBeats = std::max(0.0, lane.windowInBeats - moved);
        if(lane.windowOutBeats >= 0.0) lane.windowOutBeats = std::max(0.0, lane.windowOutBeats - moved);
    }
    return true;
}

void ofxOceanodeTimelineManager::cutClipContent(const ofxOceanodeTimelineClip& original, double cut, bool repeating,
                                                ofxOceanodeTimelineClip& left, ofxOceanodeTimelineClip& right) const {
    const double content = ofxOceanodeTimelineClipTime::sourceDuration(original);
    for(size_t laneIndex = 0; laneIndex < original.lanes.size(); ++laneIndex) {
        const auto& lane = original.lanes[laneIndex];
        auto& leftLane = left.lanes[laneIndex];
        auto& rightLane = right.lanes[laneIndex];
        // Right part, as source ranges of the original placed one after the
        // other: [cut, content) then, when repeating, [0, cut).
        struct Piece { double from, to, placeAt; };
        std::vector<Piece> rightPieces = {{cut, content, 0.0}};
        if(repeating && cut > kEpsilon) rightPieces.push_back({0.0, cut, content - cut});

        auto cutCurve = [&](const ofxOceanodeTimelineLane& source, ofxOceanodeTimelineLane& leftCurve,
                            ofxOceanodeTimelineLane& rightCurve) {
            if(source.curvePoints.empty() || source.curveInterpolation == "Value") return;
            rightCurve.curvePoints.clear();
            rightCurve.curveTensions.clear();
            for(const auto& piece : rightPieces)
                appendCurveWindow(source, piece.from, piece.to, piece.placeAt, rightCurve.curvePoints, rightCurve.curveTensions);
            if(!repeating) {
                leftCurve.curvePoints.clear();
                leftCurve.curveTensions.clear();
                appendCurveWindow(source, 0.0, cut, 0.0, leftCurve.curvePoints, leftCurve.curveTensions);
            }
        };
        if(lane.type == ofxOceanodeTimelineLaneType::Curve || ofxOceanodeTimelineIsHeldValueLane(lane.type))
            cutCurve(lane, leftLane, rightLane);
        if(lane.type == ofxOceanodeTimelineLaneType::MultiCurve) {
            const size_t curves = std::min({lane.multiCurves.size(), leftLane.multiCurves.size(), rightLane.multiCurves.size()});
            for(size_t curve = 0; curve < curves; ++curve)
                cutCurve(lane.multiCurves[curve], leftLane.multiCurves[curve], rightLane.multiCurves[curve]);
        }
        // A piano roll's chance curve is cut with its notes.
        if(!lane.pianoChanceCurve.empty() && !leftLane.pianoChanceCurve.empty() && !rightLane.pianoChanceCurve.empty())
            cutCurve(lane.pianoChanceCurve.front(), leftLane.pianoChanceCurve.front(), rightLane.pianoChanceCurve.front());
        for(size_t curve = 0; curve < lane.pianoToolCurves.size() && curve < leftLane.pianoToolCurves.size() &&
                              curve < rightLane.pianoToolCurves.size(); ++curve)
            cutCurve(lane.pianoToolCurves[curve], leftLane.pianoToolCurves[curve], rightLane.pianoToolCurves[curve]);
        if(ofxOceanodeTimelineIsLfoLane(lane.type)) {
            // Every control envelope is cut like a curve.
            const size_t controls = std::min({lane.lfoControls.size(), leftLane.lfoControls.size(), rightLane.lfoControls.size()});
            for(size_t control = 0; control < controls; ++control)
                cutCurve(lane.lfoControls[control], leftLane.lfoControls[control], rightLane.lfoControls[control]);
            // An LFO restarts its phase at the start of its content: carry
            // the phase it had reached at the cut into the right part's
            // phase offset.
            const double cycles = ofxOceanodeTimelineLfo::cyclesAt(lane, cut);
            const float phase = static_cast<float>(cycles - std::floor(cycles));
            auto wrap = [&](float value) { float v = value + phase; return v - std::floor(v); };
            for(auto& control : rightLane.lfoControls) {
                if(control.lfoParameter != "phaseOffset") continue;
                if(control.curveInterpolation == "Value") control.lfoValue = wrap(control.lfoValue);
                else for(auto& point : control.curvePoints) point.value = wrap(point.value);
            }
        }
        auto splitEvents = [&](const auto& events, auto& leftEvents, auto& rightEvents) {
            rightEvents.clear();
            for(const auto& piece : rightPieces) appendEventWindow(events, piece.from, piece.to, piece.placeAt, rightEvents);
            if(!repeating) {
                leftEvents.clear();
                appendEventWindow(events, 0.0, cut, 0.0, leftEvents);
            }
        };
        splitEvents(lane.pianoNotes, leftLane.pianoNotes, rightLane.pianoNotes);
        splitEvents(lane.pianoSourceNotes, leftLane.pianoSourceNotes, rightLane.pianoSourceNotes);
        for(size_t row = 0; row < lane.multiValueRows.size(); ++row)
            splitEvents(lane.multiValueRows[row], leftLane.multiValueRows[row], rightLane.multiValueRows[row]);
        for(size_t row = 0; row < lane.multiGateRows.size(); ++row)
            splitEvents(lane.multiGateRows[row], leftLane.multiGateRows[row], rightLane.multiGateRows[row]);

        // Step patterns repeat every pattern length inside the content: the
        // right part's pattern starts that far into it (steps crossing the
        // start are split in two).
        const double cellLength = std::max(1.0 / 24.0, lane.beatsPerStep);
        const double patternLength = std::max(cellLength, lane.stepCount * cellLength);
        const double patternShift = positiveModulo(cut, patternLength);
        if(!lane.step.steps.empty() && patternShift > kEpsilon) {
            rightLane.step.steps.clear();
            for(const auto& step : lane.step.steps) {
                const double duration = step.durationBeats > kEpsilon ? step.durationBeats : cellLength;
                const double start = step.startBeat;
                const double end = start + duration;
                auto addStep = [&](double s, double d, bool whole) {
                    if(d <= 1e-6) return;
                    auto piece = step;
                    piece.startBeat = s;
                    if(!whole) piece.durationBeats = d; // a whole step keeps "one cell" (0) as is
                    rightLane.step.steps.push_back(piece);
                };
                if(start >= patternShift - kEpsilon) addStep(start - patternShift, duration, true);
                else if(end > patternShift + kEpsilon) {
                    addStep(0.0, end - patternShift, false);
                    addStep(start - patternShift + patternLength, patternShift - start, false);
                } else addStep(start - patternShift + patternLength, duration, true);
            }
            rightLane.step.sortSteps();
        }
        if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid && cut > kEpsilon) {
            // Each row continues from where its pattern was at the cut.
            for(auto& row : rightLane.drumRows) {
                const double shift = positiveModulo(cut, row.length);
                for(auto& step : row.steps)
                    if(!ofxOceanodeTimelineDrumGrid::stepHidden(row, step)) step.beat = positiveModulo(step.beat - shift, row.length);
                ofxOceanodeTimelineDrumGrid::normalizeRow(row);
            }
        }
        if(lane.type == ofxOceanodeTimelineLaneType::MultiSlider && !lane.multiSliderValues.empty()) {
            const int count = static_cast<int>(lane.multiSliderValues.size());
            const int shiftCells = static_cast<int>(std::llround(patternShift / cellLength)) % std::max(1, count);
            std::rotate(rightLane.multiSliderValues.begin(), rightLane.multiSliderValues.begin() + shiftCells,
                        rightLane.multiSliderValues.end());
        }
    }
    // A Global Track's keyframes: each goes to the part its beat is in (the
    // right part's rotated like the rest of its content when repeating).
    if(!original.globalKeyframes.empty()) {
        right.globalKeyframes.clear();
        if(!repeating) left.globalKeyframes.clear();
        for(const auto& keyframe : original.globalKeyframes) {
            auto moved = keyframe;
            if(keyframe.beat >= cut - kEpsilon) moved.beat = std::max(0.0, keyframe.beat - cut);
            else if(repeating) moved.beat = keyframe.beat + content - cut;
            else { left.globalKeyframes.push_back(keyframe); continue; }
            right.globalKeyframes.push_back(moved);
        }
        std::stable_sort(right.globalKeyframes.begin(), right.globalKeyframes.end(),
                         [](const auto& a, const auto& b) { return a.beat < b.beat; });
    }
}

void ofxOceanodeTimelineManager::bakeContentOffset(ofxOceanodeTimelineClip& clip) const {
    const double offset = ofxOceanodeTimelineClipTime::contentOffset(clip);
    clip.contentOffsetBeats = 0.0;
    if(offset <= 0.0) return;
    // The right part of a repeating cut at the offset is the content rotated
    // to start there.
    ofxOceanodeTimelineClip left = clip, rotated = clip;
    cutClipContent(clip, offset, true, left, rotated);
    clip.lanes = std::move(rotated.lanes);
    clip.globalKeyframes = std::move(rotated.globalKeyframes);
}

namespace {
// ---- Reversing -------------------------------------------------------------
// Each lane's content over [0, length) rewritten as its time-mirror: what it
// played, read backwards. Content past `length` did not play and is dropped.

// The steepness k for which x^k best follows `shape` (0 -> 0, 1 -> 1).
template<typename Shape>
float fittedPowerSteepness(Shape&& shape) {
    float best = 1.0f;
    double bestError = 1e30;
    for(int i = 0; i <= 240; ++i) {
        const float k = 0.1f * std::pow(100.0f, i / 240.0f);
        double error = 0.0;
        for(int j = 1; j < 32; ++j) {
            const double x = j / 32.0;
            const double d = std::pow(x, static_cast<double>(k)) - shape(x);
            error += d * d;
        }
        if(error < bestError) { bestError = error; best = k; }
    }
    return best;
}
// The mirror of a Log / Exp segment, 1 - (1 - x)^s, is not a power curve:
// it is laid out as kPieces segments, each a fitted power curve.
constexpr int kMirroredPowerPieces = 4;
// How long a Global Track channel or a binding whose parameter was not found
// waits before looking it up again (about half a second), unless nodes are
// made or deleted meanwhile (then at once): a miss scans its whole canvas.
constexpr uint64_t kMissingTargetRetryFrames = 30;

void mirrorCurve(ofxOceanodeTimelineLane& lane, double length) {
    if(lane.curvePoints.empty()) return;
    const bool held = ofxOceanodeTimelineIsHeldValueLane(lane.type);
    auto windowed = lane;
    if(held) windowed.curveInterpolation = "Step"; // as held values play
    std::vector<ofxOceanodeTimelineCurvePoint> points;
    std::vector<ofxOceanodeTimelineCurveTension> tensions;
    appendCurveWindow(windowed, 0.0, length, 0.0, points, tensions);
    const auto mode = curveInterpolationMode(windowed.curveInterpolation);
    const size_t n = points.size();
    std::vector<ofxOceanodeTimelineCurvePoint> mirrored(n);
    for(size_t k = 0; k < n; ++k) mirrored[k] = {length - points[n - 1 - k].beat, points[n - 1 - k].value};
    if(mode == CurveInterpolationMode::Step && n >= 2) {
        // A step holds its left point's value: mirrored, each segment takes
        // the value of the segment it mirrors.
        for(size_t k = 0; k + 1 < n; ++k) mirrored[k].value = points[n - 2 - k].value;
        mirrored[n - 1].value = points.front().value;
    }
    std::vector<ofxOceanodeTimelineCurveTension> mirroredTensions;
    std::vector<ofxOceanodeTimelineCurvePoint> laidOut;
    for(size_t k = 0; k < n; ++k) {
        laidOut.push_back(mirrored[k]);
        if(k + 1 == n) break;
        auto tension = n - 2 - k < tensions.size() ? tensions[n - 2 - k] : ofxOceanodeTimelineCurveTension{};
        if(mode == CurveInterpolationMode::Sigmoid) tension.inflection = 1.0f - tension.inflection; // exact
        if(mode != CurveInterpolationMode::LogExp || std::abs(mirrored[k + 1].value - mirrored[k].value) < 1e-6f ||
           mirrored[k + 1].beat - mirrored[k].beat < 1e-6) {
            mirroredTensions.push_back(tension);
            continue;
        }
        const double s = ofClamp(tension.steepness, 0.1f, 10.0f);
        auto mirrorShape = [&](double x) { return 1.0 - std::pow(1.0 - x, s); };
        for(int piece = 0; piece < kMirroredPowerPieces; ++piece) {
            const double a = piece / double(kMirroredPowerPieces), b = (piece + 1) / double(kMirroredPowerPieces);
            const double ha = mirrorShape(a), hb = mirrorShape(b);
            ofxOceanodeTimelineCurveTension fitted = tension;
            fitted.steepness = fittedPowerSteepness([&](double w) { return (mirrorShape(a + w * (b - a)) - ha) / std::max(1e-12, hb - ha); });
            mirroredTensions.push_back(fitted);
            if(piece + 1 < kMirroredPowerPieces)
                laidOut.push_back({ofLerp(mirrored[k].beat, mirrored[k + 1].beat, b),
                                   static_cast<float>(mirrored[k].value + (mirrored[k + 1].value - mirrored[k].value) * hb)});
        }
    }
    lane.curvePoints = std::move(laidOut);
    lane.curveTensions = std::move(mirroredTensions);
}

template<typename Event>
void mirrorEvents(std::vector<Event>& events, double length) {
    std::vector<Event> mirrored;
    appendEventWindow(events, 0.0, length, 0.0, mirrored);
    for(auto& event : mirrored) event.startBeat = length - event.startBeat - event.durationBeats;
    std::stable_sort(mirrored.begin(), mirrored.end(), [](const auto& a, const auto& b) { return a.startBeat < b.startBeat; });
    events = std::move(mirrored);
}

// Whether a pattern `period` long fits a whole number of times in length.
bool wholePatterns(double length, double period) {
    const double count = length / std::max(1e-9, period);
    return count >= 1.0 - 1e-6 && std::abs(count - std::round(count)) < 1e-6;
}

void mirrorSteps(ofxOceanodeTimelineLane& lane, double length) {
    const double cell = std::max(1.0 / 24.0, lane.beatsPerStep);
    const double period = std::max(cell, lane.stepCount * cell);
    auto durationOf = [&](const ofxOceanodeTimelineStep& step) { return step.durationBeats > kEpsilon ? step.durationBeats : cell; };
    std::vector<ofxOceanodeTimelineStep> played, hidden;
    double span = period;
    if(wholePatterns(length, period)) {
        // Every repeat of the pattern plays whole: mirror the pattern itself.
        for(const auto& step : lane.step.steps) (step.startBeat < period - kEpsilon ? played : hidden).push_back(step);
    } else {
        // A partial last pattern: one pattern over the whole content.
        span = length;
        for(double base = 0.0; base < length - kEpsilon; base += period)
            for(const auto& step : lane.step.steps) {
                if(step.startBeat >= period - kEpsilon) continue;
                const double start = base + std::max(0.0, step.startBeat);
                if(start >= length - kEpsilon) continue;
                auto piece = step;
                piece.startBeat = start;
                const double duration = std::min(durationOf(step), length - start);
                piece.durationBeats = std::abs(duration - cell) < 1e-9 && step.durationBeats <= kEpsilon ? 0.0 : duration;
                played.push_back(piece);
            }
        lane.stepCount = std::max(1, static_cast<int>(std::ceil(length / cell - 1e-9)));
    }
    for(auto& step : played) step.startBeat = std::max(0.0, span - std::max(0.0, step.startBeat) - durationOf(step));
    played.insert(played.end(), hidden.begin(), hidden.end());
    lane.step.steps = std::move(played);
    lane.step.sortSteps();
}

void mirrorSlider(ofxOceanodeTimelineLane& lane, double length) {
    if(lane.multiSliderValues.empty()) return;
    const double cell = std::max(1.0 / 24.0, lane.beatsPerStep);
    const int count = std::max(1, lane.stepCount);
    auto& values = lane.multiSliderValues;
    if(wholePatterns(length, cell * count)) {
        if(static_cast<int>(values.size()) < count) values.resize(static_cast<size_t>(count), 0.0f);
        std::reverse(values.begin(), values.begin() + count);
        return;
    }
    // One pattern over the whole content, cells in reverse order (exact when
    // the content is a whole number of cells).
    const int cells = std::max(1, static_cast<int>(std::ceil(length / cell - 1e-9)));
    std::vector<float> unrolled(static_cast<size_t>(cells));
    for(int i = 0; i < cells; ++i) {
        const size_t index = static_cast<size_t>(i % count);
        unrolled[static_cast<size_t>(i)] = index < values.size() ? values[index] : 0.0f;
    }
    std::reverse(unrolled.begin(), unrolled.end());
    values = std::move(unrolled);
    lane.stepCount = cells;
}

void mirrorDrumRows(ofxOceanodeTimelineLane& lane, double length) {
    for(auto& row : lane.drumRows) {
        if(!wholePatterns(length, row.length) && length <= ofxOceanodeTimelineDrumGrid::kMaxLength) {
            // A partial last pattern: the row becomes one pattern over the content.
            std::vector<ofxOceanodeTimelineDrumStep> unrolled;
            for(double base = 0.0; base < length - kEpsilon; base += row.length)
                for(const auto& step : row.steps) {
                    if(ofxOceanodeTimelineDrumGrid::stepHidden(row, step)) continue;
                    const double at = base + step.beat;
                    if(at >= length - kEpsilon) continue;
                    auto copy = step;
                    copy.beat = at;
                    copy.length = std::min(step.length, length - at);
                    unrolled.push_back(copy);
                }
            row.steps = std::move(unrolled);
            row.length = length;
        }
        for(auto& step : row.steps)
            if(!ofxOceanodeTimelineDrumGrid::stepHidden(row, step)) step.beat = row.length - step.beat - step.length;
        ofxOceanodeTimelineDrumGrid::normalizeRow(row);
    }
}
} // namespace

void ofxOceanodeTimelineManager::mirrorClipContent(ofxOceanodeTimelineClip& clip) const {
    // The content is mirrored as written; the offset says where it is read from.
    const double offset = ofxOceanodeTimelineClipTime::contentOffset(clip);
    const double length = ofxOceanodeTimelineClipTime::sourceDuration(clip);
    for(auto& keyframe : clip.globalKeyframes) keyframe.beat = std::max(0.0, length - keyframe.beat);
    std::reverse(clip.globalKeyframes.begin(), clip.globalKeyframes.end());
    // Each transition's easing stays with it, read backwards: it was kept by
    // the keyframe that is now the transition's end.
    for(size_t index = 0; index + 1 < clip.globalKeyframes.size(); ++index) {
        auto ease = clip.globalKeyframes[index + 1].ease;
        ease.inflection = 1.0f - ease.inflection;
        clip.globalKeyframes[index].ease = ease;
    }
    if(!clip.globalKeyframes.empty()) clip.globalKeyframes.back().ease = {};
    for(auto& lane : clip.lanes) {
        // Its in and out points swap ends with the content.
        if(ofxOceanodeTimelineLaneHasWindow(lane)) {
            double from = 0.0, to = 0.0;
            ofxOceanodeTimelineLaneWindow(clip, lane, from, to);
            const double end = clip.startBeat + std::max(0.0, clip.durationBeats);
            lane.windowInBeats = std::max(0.0, end - to);
            lane.windowOutBeats = from <= clip.startBeat + 1e-9 ? -1.0 : end - from;
        }
        if(!lane.curvePoints.empty() && lane.curveInterpolation != "Value") mirrorCurve(lane, length);
        mirrorEvents(lane.pianoNotes, length);
        if(ofxOceanodeTimelineHasPianoChanceCurve(lane)) mirrorCurve(lane.pianoChanceCurve.front(), length);
        mirrorEvents(lane.pianoSourceNotes, length);
        for(auto& curve : lane.pianoToolCurves) if(!curve.curvePoints.empty()) mirrorCurve(curve, length);
        for(auto& row : lane.multiValueRows) mirrorEvents(row, length);
        for(auto& row : lane.multiGateRows) mirrorEvents(row, length);
        if(!lane.step.steps.empty()) mirrorSteps(lane, length);
        if(lane.type == ofxOceanodeTimelineLaneType::MultiSlider) mirrorSlider(lane, length);
        if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid) mirrorDrumRows(lane, length);
        if(lane.type == ofxOceanodeTimelineLaneType::MultiCurve)
            for(auto& curve : lane.multiCurves) mirrorCurve(curve, length);
        // An LFO lane's control envelopes are mirrored; the oscillator itself
        // still runs forwards (a rising saw stays rising).
        if(ofxOceanodeTimelineIsLfoLane(lane.type))
            for(auto& control : lane.lfoControls)
                if(!control.curvePoints.empty() && control.curveInterpolation != "Value") mirrorCurve(control, length);
    }
    // Played backwards from its end: a repeating clip ending partway through
    // its content starts there.
    clip.contentOffsetBeats = reversedContentOffset(clip, offset);
}

double ofxOceanodeTimelineManager::reversedContentOffset(const ofxOceanodeTimelineClip& clip, double offset) const {
    // Forward the clip reads (offset + t / stretch) mod content; backwards,
    // over mirrored content, that is offset' = content - offset - played span.
    const double content = ofxOceanodeTimelineClipTime::sourceDuration(clip);
    const double span = clip.repeatContent
        ? std::max(1.0 / 24.0, clip.durationBeats) / ofxOceanodeTimelineClipTime::stretch(clip) : content;
    const double reversed = positiveModulo(content - offset - span, content);
    return reversed < content - 1e-9 && reversed > 1e-9 ? reversed : 0.0;
}

bool ofxOceanodeTimelineManager::reverseClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                             const std::string& clipId) {
    const auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr) return false;
    // A Macro Morphing Track's clip plays a source's graph, which only runs
    // forwards (a macro clip, below, reverses the timeline it plays).
    if(track->isMorphTrack) return false;
    if(track->isWaveTrack) clip->waveReverse = !clip->waveReverse;
    else if(track->isMacroTrack()) {
        // The macro's timeline is shared: the clip plays it backwards instead.
        clip->contentOffsetBeats = reversedContentOffset(*clip, ofxOceanodeTimelineClipTime::contentOffset(*clip));
        clip->reversed = !clip->reversed;
    } else mirrorClipContent(*clip);
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::reverseClip(const std::string& trackId, const std::string& clipId) {
    return reverseClip(editSequence(), trackId, clipId);
}

std::string ofxOceanodeTimelineManager::mergeClips(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                   const std::string& firstClipId, const std::string& secondClipId) {
    const auto* track = getTrack(sequence, trackId);
    if(track == nullptr || track->isWaveTrack || track->isMacroTrack() || track->isMorphTrack ||
       firstClipId == secondClipId) return std::string();
    const auto* first = getClip(sequence, trackId, firstClipId);
    const auto* second = getClip(sequence, trackId, secondClipId);
    if(first == nullptr || second == nullptr) return std::string();
    for(const auto* clip : {first, second})
        if(ofxOceanodeTimelineClipHasLfoLane(*clip) || clip->isStateCapture) return std::string();
    // The earlier clip leads: it keeps its id and settings, and the later
    // one's content wins where they overlap (as overlapping clips play).
    auto order = [&](const std::string& id) {
        return std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& c) { return c.id == id; }) - track->clips.begin();
    };
    ofxOceanodeTimelineClip a = *first, b = *second;
    if(b.startBeat < a.startBeat - kEpsilon ||
       (std::abs(b.startBeat - a.startBeat) <= kEpsilon && order(b.id) < order(a.id))) std::swap(a, b);
    bakeContentOffset(a);
    bakeContentOffset(b);
    const double start = a.startBeat;
    const double total = std::max(a.startBeat + a.durationBeats, b.startBeat + b.durationBeats) - start;
    auto layoutOf = [&](const ofxOceanodeTimelineClip& clip) {
        ClipLayout layout;
        layout.placeAt = clip.startBeat - start;
        layout.length = clip.durationBeats;
        layout.content = ofxOceanodeTimelineClipTime::sourceDuration(clip);
        layout.stretch = ofxOceanodeTimelineClipTime::effectiveStretch(clip);
        return layout;
    };
    const ClipLayout firstLayout = layoutOf(a), secondLayout = layoutOf(b);
    const double cut = secondLayout.placeAt; // the second clip's data starts here
    auto isCurve = [](const ofxOceanodeTimelineLane& lane) {
        return lane.type == ofxOceanodeTimelineLaneType::Curve || ofxOceanodeTimelineIsHeldValueLane(lane.type);
    };

    // "The same parameters with the same kind of lane": one lane in the result.
    auto keyOf = [&](const ofxOceanodeTimelineLane& lane, const ClipLayout& layout) {
        auto ids = lane.bindingIds;
        std::sort(ids.begin(), ids.end());
        std::string key = ofToString(static_cast<int>(lane.type)) + "|" + lane.curveInterpolation + "|" +
            ofToString(lane.valueMin, 6) + "|" + ofToString(lane.valueMax, 6) + "|";
        for(const auto& id : ids) key += id + ",";
        // A Colour lane's points index its own colours: never joined with another's.
        if(lane.type == ofxOceanodeTimelineLaneType::Color) key += "|" + lane.id;
        key += "|" + lane.pianoPitchBindingId + "," + lane.pianoGateBindingId + "," + lane.pianoVelocityBindingId + "," +
               lane.drumDurationBindingId + "," + lane.drumFilterBindingId + "," + lane.drumStutterBindingId;
        // Pattern lanes share one grid: the same cell once stretched.
        if(lane.type == ofxOceanodeTimelineLaneType::Step || lane.type == ofxOceanodeTimelineLaneType::MultiSlider)
            key += "|" + ofToString(std::max(1.0 / 24.0, lane.beatsPerStep) * layout.stretch, 6);
        return key;
    };

    bool refused = false;
    auto layOut = [&](const ofxOceanodeTimelineLane& source, const ClipLayout& layout) {
        return layOutClipLane(source, layout, total, refused);
    };

    // Joining the second clip's lane into the first's: the first gives way at `cut`.
    auto cropEvents = [&](auto& events) {
        events.erase(std::remove_if(events.begin(), events.end(), [&](const auto& e) { return e.startBeat >= cut - kEpsilon; }), events.end());
        for(auto& e : events) e.durationBeats = std::min(e.durationBeats, cut - e.startBeat);
    };
    auto joinCurve = [&](ofxOceanodeTimelineLane& into, const ofxOceanodeTimelineLane& from) {
            if(from.curvePoints.empty()) return;
            if(into.curvePoints.empty()) { into.curvePoints = from.curvePoints; into.curveTensions = from.curveTensions; return; }
            // The first clip's value holds until the second starts (or is cut there).
            const float held = placedCurveValue(into, into.curvePoints, into.curveTensions, cut);
            while(!into.curvePoints.empty() && into.curvePoints.back().beat > cut + kEpsilon) into.curvePoints.pop_back();
            into.curveTensions.resize(into.curvePoints.empty() ? 0 : into.curvePoints.size() - 1);
            if(into.curvePoints.empty() || into.curvePoints.back().beat < cut - kEpsilon) {
                if(!into.curvePoints.empty()) into.curveTensions.push_back({});
                into.curvePoints.push_back({cut, held});
            }
            into.curveTensions.push_back({}); // a step from the held value to the second clip's first point
            into.curvePoints.insert(into.curvePoints.end(), from.curvePoints.begin(), from.curvePoints.end());
            into.curveTensions.insert(into.curveTensions.end(), from.curveTensions.begin(), from.curveTensions.end());
            into.curveTensions.resize(into.curvePoints.size() - 1);
    };
    auto join = [&](ofxOceanodeTimelineLane& into, const ofxOceanodeTimelineLane& from) {
        // The joined lane plays to the new clip's end (the first clip's out
        // point would hide the second's content); its in point stays.
        into.windowOutBeats = -1.0;
        if(isCurve(into)) {
            joinCurve(into, from);
        } else if(into.type == ofxOceanodeTimelineLaneType::MultiCurve) {
            // Curve by curve; a curve only the second clip has starts there.
            if(into.multiCurves.size() < from.multiCurves.size()) into.multiCurves.resize(from.multiCurves.size());
            ofxOceanodeTimelineSyncMultiCurves(into);
            for(size_t curve = 0; curve < from.multiCurves.size(); ++curve)
                joinCurve(into.multiCurves[curve], from.multiCurves[curve]);
            ofxOceanodeTimelineSyncMultiCurves(into);
        } else if(into.type == ofxOceanodeTimelineLaneType::PianoRoll) {
            cropEvents(into.pianoNotes);
            into.pianoNotes.insert(into.pianoNotes.end(), from.pianoNotes.begin(), from.pianoNotes.end());
            cropEvents(into.pianoSourceNotes);
            into.pianoSourceNotes.insert(into.pianoSourceNotes.end(), from.pianoSourceNotes.begin(), from.pianoSourceNotes.end());
            // The tools' curves, key by key, one after the other; a clip
            // without one holds the other's value over its stretch.
            for(const auto& fromCurve : from.pianoToolCurves) {
                const auto key = ofxOceanodeTimelinePianoToolCurveKey(fromCurve);
                if(ofxOceanodeTimelinePianoToolCurve(into, key) == nullptr && !fromCurve.curvePoints.empty()) {
                    auto& made = ofxOceanodeTimelineEnsurePianoToolCurve(into, key, fromCurve.name, fromCurve.valueMin,
                                                                         fromCurve.valueMax, fromCurve.curvePoints.front().value, cut);
                    made.curvePoints = {{0.0, fromCurve.curvePoints.front().value}, {std::max(0.0, cut), fromCurve.curvePoints.front().value}};
                    made.curveTensions.assign(1, {});
                }
            }
            for(auto& intoCurve : into.pianoToolCurves) {
                if(intoCurve.curvePoints.empty()) continue;
                const auto* fromCurve = ofxOceanodeTimelinePianoToolCurve(from, ofxOceanodeTimelinePianoToolCurveKey(intoCurve));
                ofxOceanodeTimelineLane held;
                held.type = ofxOceanodeTimelineLaneType::Curve;
                held.curveInterpolation = "Linear";
                held.curvePoints = {{cut, intoCurve.curvePoints.back().value}};
                joinCurve(intoCurve, fromCurve != nullptr && !fromCurve->curvePoints.empty() ? *fromCurve : held);
            }
            // Their chance curves, one after the other; a clip without one
            // keeps its notes at 100%.
            const bool intoChance = ofxOceanodeTimelineHasPianoChanceCurve(into);
            const bool fromChance = ofxOceanodeTimelineHasPianoChanceCurve(from);
            if(intoChance || fromChance) {
                ofxOceanodeTimelineLane always;
                always.type = ofxOceanodeTimelineLaneType::Curve;
                always.curveInterpolation = "Linear";
                always.curvePoints = {{cut, 1.0f}};
                if(!intoChance) {
                    auto& made = ofxOceanodeTimelineEnsurePianoChanceCurve(into, cut);
                    made.curvePoints = {{0.0, 1.0f}, {std::max(0.0, cut), 1.0f}};
                    made.curveTensions.assign(1, {});
                }
                joinCurve(into.pianoChanceCurve.front(), fromChance ? from.pianoChanceCurve.front() : always);
            }
        } else if(into.type == ofxOceanodeTimelineLaneType::MultiGate || into.type == ofxOceanodeTimelineLaneType::MultiValue) {
            into.multiRowCount = std::max(into.multiRowCount, from.multiRowCount);
            into.multiGateRows.resize(std::max(into.multiGateRows.size(), from.multiGateRows.size()));
            into.multiValueRows.resize(std::max(into.multiValueRows.size(), from.multiValueRows.size()));
            for(size_t row = 0; row < into.multiGateRows.size(); ++row) {
                cropEvents(into.multiGateRows[row]);
                if(row < from.multiGateRows.size())
                    into.multiGateRows[row].insert(into.multiGateRows[row].end(), from.multiGateRows[row].begin(), from.multiGateRows[row].end());
            }
            for(size_t row = 0; row < into.multiValueRows.size(); ++row) {
                cropEvents(into.multiValueRows[row]);
                if(row < from.multiValueRows.size())
                    into.multiValueRows[row].insert(into.multiValueRows[row].end(), from.multiValueRows[row].begin(), from.multiValueRows[row].end());
            }
        } else if(into.type == ofxOceanodeTimelineLaneType::Step) {
            cropEvents(into.step.steps);
            into.step.steps.insert(into.step.steps.end(), from.step.steps.begin(), from.step.steps.end());
            into.step.sortSteps();
        } else if(into.type == ofxOceanodeTimelineLaneType::MultiSlider) {
            for(size_t m = 0; m < into.multiSliderValues.size() && m < from.multiSliderValues.size(); ++m)
                if(!std::isnan(from.multiSliderValues[m])) into.multiSliderValues[m] = from.multiSliderValues[m];
        } else if(into.type == ofxOceanodeTimelineLaneType::DrumGrid) {
            for(const auto& fromRow : from.drumRows) {
                auto row = std::find_if(into.drumRows.begin(), into.drumRows.end(), [&](const auto& r) { return r.slot == fromRow.slot; });
                if(row == into.drumRows.end()) { into.drumRows.push_back(fromRow); continue; }
                row->steps.erase(std::remove_if(row->steps.begin(), row->steps.end(), [&](const auto& s) { return s.beat >= cut - kEpsilon; }), row->steps.end());
                row->steps.insert(row->steps.end(), fromRow.steps.begin(), fromRow.steps.end());
                ofxOceanodeTimelineDrumGrid::normalizeRow(*row);
            }
        }
    };

    ofxOceanodeTimelineClip merged = a;
    merged.startBeat = start;
    merged.durationBeats = total;
    merged.contentDurationBeats = total;
    merged.contentStretch = 1.0;
    merged.repeatContent = false;
    merged.contentOffsetBeats = 0.0;
    merged.lanes.clear();
    std::vector<std::string> firstKeys;
    std::vector<bool> joined;
    for(const auto& lane : a.lanes) {
        merged.lanes.push_back(layOut(lane, firstLayout));
        firstKeys.push_back(keyOf(lane, firstLayout));
        joined.push_back(false);
    }
    for(const auto& lane : b.lanes) {
        auto placed = layOut(lane, secondLayout);
        const auto key = keyOf(lane, secondLayout);
        size_t match = firstKeys.size();
        for(size_t i = 0; i < firstKeys.size(); ++i)
            if(!joined[i] && firstKeys[i] == key) { match = i; break; }
        if(match == firstKeys.size()) { merged.lanes.push_back(std::move(placed)); continue; } // keeps its own lane id
        join(merged.lanes[match], placed);
        joined[match] = true;
    }
    if(refused) return std::string();
    // Slider cells no clip covers hold the nearest covered value.
    for(auto& lane : merged.lanes) fillUncoveredSliderCells(lane);

    const std::string mergedId = a.id, removedId = b.id;
    *getClip(sequence, trackId, mergedId) = std::move(merged);
    removeClip(sequence, trackId, removedId);
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return mergedId;
}

std::string ofxOceanodeTimelineManager::mergeClips(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                   const std::vector<std::string>& clipIds) {
    const auto* track = getTrack(sequence, trackId);
    if(track == nullptr || track->isWaveTrack || track->isMacroTrack() || track->isMorphTrack ||
       clipIds.size() < 2) return std::string();
    // Everything is checked first, so a refusal never leaves a partial merge.
    struct Entry { std::string id; double start; size_t order; };
    std::vector<Entry> entries;
    double start = std::numeric_limits<double>::max(), end = std::numeric_limits<double>::lowest();
    bool hasDrumGrid = false;
    for(const auto& id : clipIds) {
        const auto found = std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& c) { return c.id == id; });
        if(found == track->clips.end() || ofxOceanodeTimelineClipHasLfoLane(*found) || found->isStateCapture) return std::string();
        if(std::any_of(entries.begin(), entries.end(), [&](const Entry& e) { return e.id == id; })) return std::string();
        entries.push_back({id, found->startBeat, static_cast<size_t>(found - track->clips.begin())});
        start = std::min(start, found->startBeat);
        end = std::max(end, found->startBeat + found->durationBeats);
        for(const auto& lane : found->lanes) hasDrumGrid = hasDrumGrid || lane.type == ofxOceanodeTimelineLaneType::DrumGrid;
    }
    // The last pairwise merge spans all of them, so this is the only Drum Grid refusal.
    if(hasDrumGrid && end - start > ofxOceanodeTimelineDrumGrid::kMaxLength + kEpsilon) return std::string();
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return std::abs(a.start - b.start) > kEpsilon ? a.start < b.start : a.order < b.order;
    });
    // Folding in start order: each next clip joins the clip merged so far,
    // which is never later than it, so later clips win where they overlap.
    std::string merged = entries.front().id;
    for(size_t i = 1; i < entries.size(); ++i) {
        merged = mergeClips(sequence, trackId, merged, entries[i].id);
        if(merged.empty()) return std::string();
    }
    return merged;
}

std::string ofxOceanodeTimelineManager::splitClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, double timelineBeat) {
    auto* track = getTrack(sequence, trackId);
    const auto* sourceClip = getClip(sequence, trackId, clipId);
    if(track == nullptr || sourceClip == nullptr || track->isWaveTrack) return std::string();
    const ofxOceanodeTimelineClip original = *sourceClip;
    ofxOceanodeTimelineClip left, right;
    if(!computeClipSplit(original, timelineBeat, left, right)) return std::string();
    // Keep the original/left half as the track's capture destination. The
    // right half is an ordinary editable curve clip after the split.
    right.isStateCapture = false;
    // A Macro Morphing Track's clip is cut where it plays alone. Both halves
    // play its source and meet without a transition: the left one keeps the
    // transition into the clip, the right one starts with the default.
    const bool morphTrack = track->isMorphTrack;
    if(morphTrack) {
        if(!morphSplitAllowed(*track, original, timelineBeat)) return std::string();
        right.morphIn = ofxOceanodeTimelineMorphTransition();
    }

    // Splitting dissolves a clip group: the halves become independent.
    if(getGroupForClip(sequence, trackId, clipId) != nullptr) ungroupClip(sequence, trackId, clipId);

    // (There the left half shrinks first: the right one is placed by the overlap rules.)
    if(morphTrack) if(auto* leftClip = getClip(sequence, trackId, clipId)) *leftClip = left;
    const std::string rightId = createClip(sequence, trackId, original.name, right.startBeat, right.durationBeats);
    if(rightId.empty()) {
        if(morphTrack) if(auto* leftClip = getClip(sequence, trackId, clipId)) *leftClip = original;
        return std::string();
    }
    auto* rightClip = getClip(sequence, trackId, rightId);
    const std::string rightName = rightClip->name;
    auto rightLanes = std::move(right.lanes);
    right.lanes.clear();
    right.id = rightId;
    right.name = rightName;
    *rightClip = right;
    for(auto& lane : rightLanes) {
        const std::string laneId = sequence.makeUniqueLaneId();
        ++sequence.nextLaneNumber;
        lane.id = laneId;
        ofxOceanodeTimelineSyncLfoControlIds(lane);
        if(auto* clip = getClip(sequence, trackId, rightId)) clip->lanes.push_back(lane);
    }
    if(auto* leftClip = getClip(sequence, trackId, clipId)) *leftClip = left;

    if(auto* sortedTrack = getTrack(sequence, trackId)) {
        std::sort(sortedTrack->clips.begin(), sortedTrack->clips.end(), [](const auto& a, const auto& b) {
            if(std::abs(a.startBeat - b.startBeat) > 1e-9) return a.startBeat < b.startBeat;
            return a.id < b.id;
        });
    }
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return rightId;
}

namespace {

// A clip only goes to a track of its own kind.
int clipTrackKind(const ofxOceanodeTimelineTrack& track) {
    if(track.isWaveTrack) return 1;
    if(track.isMorphTrack) return 2;
    if(track.isGlobalTrack) return 3;
    if(track.isMarkerTrack) return 4;
    if(track.isFolder) return 5;
    if(track.isMacroTrack()) return 6;
    return 0; // drives parameters through its bindings
}

// A parameter path in parts: "Macro 5::SC_WaspBox*_2/Pitch" is the node
// "Macro 5::SC_WaspBox*_2", of type "SC_WaspBox*", and the parameter "Pitch".
struct ParameterPathParts {
    std::string node, nodeType, parameter;
};

ParameterPathParts parameterPathParts(const std::string& path) {
    ParameterPathParts parts;
    const auto slash = path.rfind('/');
    parts.parameter = slash == std::string::npos ? path : path.substr(slash + 1);
    parts.node = slash == std::string::npos ? std::string() : path.substr(0, slash);
    const auto scope = parts.node.rfind("::");
    std::string type = scope == std::string::npos ? parts.node : parts.node.substr(scope + 2);
    size_t end = type.size();
    while(end > 0 && std::isdigit(static_cast<unsigned char>(type[end - 1]))) --end;
    if(end < type.size() && end > 0 && type[end - 1] == '_') type.resize(end - 1);
    parts.nodeType = std::move(type);
    return parts;
}

// Finds a track's binding for each binding of another track: the same
// parameter path; else the same parameter of a node of the same type (another
// instance, in another macro); else a parameter of the same name. Where
// several fit, one on a node already matched goes first, then the track's
// order. Each answer is kept, so one binding always gets the same target.
class ClipBindingMatcher {
public:
    ClipBindingMatcher(const ofxOceanodeTimelineTrack& from, const ofxOceanodeTimelineTrack& to) : from(from), to(to) {}

    std::string operator()(const std::string& bindingId) {
        if(bindingId.empty()) return std::string();
        const auto known = matched.find(bindingId);
        if(known != matched.end()) return known->second;
        const auto* binding = find(from, bindingId);
        const std::string target = binding == nullptr ? std::string() : match(binding->parameterPath);
        matched[bindingId] = target;
        if(const auto* chosen = find(to, target)) nodes.insert(parameterPathParts(chosen->parameterPath).node);
        return target;
    }

    // The parameter path the target track uses for one of the other's ("": none).
    std::string mapPath(const std::string& path) {
        for(const auto& binding : from.bindings) {
            if(binding.parameterPath != path) continue;
            const auto* target = find(to, (*this)(binding.id));
            return target == nullptr ? std::string() : target->parameterPath;
        }
        return std::string();
    }

private:
    static const ofxOceanodeTimelineParameterBinding* find(const ofxOceanodeTimelineTrack& track, const std::string& id) {
        if(id.empty()) return nullptr;
        for(const auto& binding : track.bindings)
            if(binding.id == id) return &binding;
        return nullptr;
    }

    std::string match(const std::string& path) const {
        for(const auto& candidate : to.bindings)
            if(candidate.parameterPath == path) return candidate.id;
        const auto wanted = parameterPathParts(path);
        for(const bool sameNodeType : {true, false}) {
            const ofxOceanodeTimelineParameterBinding* first = nullptr;
            for(const auto& candidate : to.bindings) {
                const auto parts = parameterPathParts(candidate.parameterPath);
                if(parts.parameter != wanted.parameter || (sameNodeType && parts.nodeType != wanted.nodeType)) continue;
                if(nodes.count(parts.node) > 0) return candidate.id;
                if(first == nullptr) first = &candidate;
            }
            if(first != nullptr) return first->id;
        }
        return std::string();
    }

    const ofxOceanodeTimelineTrack& from;
    const ofxOceanodeTimelineTrack& to;
    std::map<std::string, std::string> matched;
    std::set<std::string> nodes;
};

// Points a piano roll or drum grid lane at a note group's roles.
void driveTimelineNoteGroup(ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineNoteGroup& group) {
    const bool drums = lane.type == ofxOceanodeTimelineLaneType::DrumGrid;
    lane.pianoPitchBindingId = group.pitchBindingId;
    lane.pianoGateBindingId = group.gateBindingId;
    lane.pianoVelocityBindingId = group.velocityBindingId;
    lane.drumDurationBindingId = drums ? group.durationBindingId : std::string();
    lane.drumFilterBindingId = drums ? group.filterBindingId : std::string();
    lane.drumStutterBindingId = drums ? group.stutterBindingId : std::string();
    std::vector<std::string> ids = group.members();
    // Its notes' expression targets stay targets.
    for(const auto& id : lane.expressionIds)
        if(std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    lane.bindingIds = std::move(ids);
}

// Points the lanes of a clip of track `from` at the parameters of track `to`
// (tracks that drive parameters), matched by ClipBindingMatcher. A piano roll
// or drum grid whose pitch or gate finds no match plays a note group of `to`
// that no other lane drives, when there is one. Whatever finds no match is
// left without a target: the lane stays, with its content, to be given one
// on its Targets list.
void retargetClipLanes(const ofxOceanodeTimelineTrack& from, const ofxOceanodeTimelineTrack& to,
                       std::vector<ofxOceanodeTimelineLane>& lanes) {
    ClipBindingMatcher map(from, to);
    auto mapIds = [&](std::vector<std::string>& ids) {
        std::vector<std::string> mapped;
        for(const auto& id : ids) {
            const std::string target = map(id);
            if(!target.empty() && std::find(mapped.begin(), mapped.end(), target) == mapped.end()) mapped.push_back(target);
        }
        ids = std::move(mapped);
    };
    std::set<std::string> takenGroups; // note groups of `to` a lane already drives
    std::vector<bool> lostNoteRole(lanes.size(), false);
    for(size_t i = 0; i < lanes.size(); ++i) {
        auto& lane = lanes[i];
        mapIds(lane.bindingIds);
        mapIds(lane.hiddenBindingIds);
        std::map<std::string, float> probability;
        for(const auto& [path, chance] : lane.targetProbability) {
            const std::string target = map.mapPath(path);
            if(!target.empty()) probability[target] = chance;
        }
        lane.targetProbability = std::move(probability);
        if(!ofxOceanodeTimelineLaneUsesNoteRoles(lane.type)) continue;
        for(auto* role : {&lane.pianoPitchBindingId, &lane.pianoGateBindingId}) {
            if(role->empty()) continue;
            *role = map(*role);
            if(role->empty()) lostNoteRole[i] = true;
        }
        for(auto* role : {&lane.pianoVelocityBindingId, &lane.drumDurationBindingId,
                          &lane.drumFilterBindingId, &lane.drumStutterBindingId})
            *role = map(*role);
        lane.remapExpression(map);
        if(!lostNoteRole[i])
            for(const auto& id : lane.bindingIds)
                if(const auto* group = ofxOceanodeTimelineManager::findNoteGroupForBinding(to, id)) takenGroups.insert(group->id);
    }
    // Notes are not tied to one instrument.
    for(size_t i = 0; i < lanes.size(); ++i) {
        if(!lostNoteRole[i]) continue;
        for(const auto& group : to.noteGroups) {
            if(takenGroups.count(group.id) > 0 || group.members().empty()) continue;
            driveTimelineNoteGroup(lanes[i], group);
            takenGroups.insert(group.id);
            break;
        }
    }
}

} // namespace

bool ofxOceanodeTimelineManager::clipsChangeTrack(const ofxOceanodeTimelineTrack& track) {
    const int kind = clipTrackKind(track);
    return kind == 0 || kind == 1;
}

bool ofxOceanodeTimelineManager::canMoveClipBetween(const ofxOceanodeTimelineTrack& from, const ofxOceanodeTimelineTrack& to) {
    return &from != &to && clipsChangeTrack(from) && clipTrackKind(from) == clipTrackKind(to);
}

std::string ofxOceanodeTimelineManager::duplicateClip(ofxOceanodeTimelineSequence& sequence, const std::string& srcTrackId, const std::string& clipId,
                                                      const std::string& dstTrackId, double newStartBeat,
                                                      const std::string& srcLaneId,
                                                      const std::string& dstBindingId) {
    const auto* srcTrack = getTrack(sequence, srcTrackId);
    const auto* dstTrack = getTrack(sequence, dstTrackId);
    const auto* sourceClip = getClip(sequence, srcTrackId, clipId);
    if(srcTrack == nullptr || dstTrack == nullptr || sourceClip == nullptr) return std::string();
    if(clipTrackKind(*srcTrack) != clipTrackKind(*dstTrack)) return std::string();
    // A Macro Morphing Track's clip stays on its track (a source belongs to
    // that track's engine).
    const bool morphTrack = dstTrack->isMorphTrack;
    if(morphTrack && (srcTrackId != dstTrackId || !dstBindingId.empty())) return std::string();
    // Macro, Global and marker clips stay on their track too.
    if(srcTrackId != dstTrackId && !clipsChangeTrack(*srcTrack)) return std::string();
    // A value copy: createClip below may reallocate the source track's clips.
    ofxOceanodeTimelineClip copy = *sourceClip;
    // A duplicate is ordinary automation; otherwise the next capture would
    // have two ambiguous destination clips on the same track.
    copy.isStateCapture = false;
    const bool sameTrack = srcTrackId == dstTrackId;

    if(!dstBindingId.empty()) {
        if(clipTrackKind(*dstTrack) != 0 || getBinding(sequence, dstTrackId, dstBindingId) == nullptr) return std::string();
        const auto laneIt = std::find_if(copy.lanes.begin(), copy.lanes.end(),
                                         [&](const auto& lane) { return lane.id == srcLaneId; });
        if(laneIt == copy.lanes.end()) return std::string();
        ofxOceanodeTimelineLane lane = *laneIt;
        if(ofxOceanodeTimelineLaneUsesNoteRoles(lane.type)) {
            const auto* group = findNoteGroupForBinding(*dstTrack, dstBindingId);
            if(group == nullptr) return std::string();
            if(!sameTrack) {
                ClipBindingMatcher map(*srcTrack, *dstTrack);
                lane.remapExpression(map);
            }
            driveTimelineNoteGroup(lane, *group);
        } else {
            lane.bindingIds = {dstBindingId};
        }
        copy.lanes = {lane};
    } else if(!sameTrack && clipTrackKind(*dstTrack) == 0) {
        retargetClipLanes(*srcTrack, *dstTrack, copy.lanes);
    }

    const std::string newId = createClip(sequence, dstTrackId, copy.name, newStartBeat, copy.durationBeats);
    auto* newClip = getClip(sequence, dstTrackId, newId);
    if(newClip == nullptr) return std::string();
    copy.id = newId;
    copy.name = newClip->name;
    copy.startBeat = std::max(0.0, newStartBeat);
    // (Placed by the track's overlap rules; refused above when it fits nowhere there.)
    if(morphTrack) { copy.startBeat = newClip->startBeat; copy.durationBeats = newClip->durationBeats; }
    // Lanes go in one at a time: makeUniqueLaneId() only avoids ids already
    // in the timeline, so ids handed out before insertion could repeat.
    auto lanes = std::move(copy.lanes);
    copy.lanes.clear();
    *newClip = std::move(copy);
    for(auto& lane : lanes) {
        lane.id = sequence.makeUniqueLaneId();
        ++sequence.nextLaneNumber;
        ofxOceanodeTimelineSyncLfoControlIds(lane);
        if(auto* clip = getClip(sequence, dstTrackId, newId)) clip->lanes.push_back(std::move(lane));
    }
    invalidateSchedule();
    return newId;
}

int ofxOceanodeTimelineManager::separateStateCaptureClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                         const std::string& clipId) {
    const auto* source = getClip(sequence, trackId, clipId);
    const auto* track = getTrack(sequence, trackId);
    if(source == nullptr || track == nullptr || track->isWaveTrack ||
       !source->isStateCapture || source->lanes.size() < 2) return 0;

    // Copy the descriptors before duplicateClip() grows the track's clip
    // vector and invalidates every pointer/reference into it.
    const double startBeat = source->startBeat;
    const auto lanes = source->lanes;
    for(const auto& lane : lanes)
        if(lane.bindingIds.empty()) return 0;

    std::vector<std::string> createdClipIds;
    createdClipIds.reserve(lanes.size() - 1);
    for(size_t laneIndex = 1; laneIndex < lanes.size(); ++laneIndex) {
        const auto newClipId = duplicateClip(sequence, trackId, clipId, trackId, startBeat,
                                             lanes[laneIndex].id,
                                             lanes[laneIndex].bindingIds.front());
        if(newClipId.empty()) {
            for(const auto& createdId : createdClipIds) removeClip(sequence, trackId, createdId);
            return 0;
        }
        if(getClip(sequence, trackId, newClipId) != nullptr) {
            createdClipIds.push_back(newClipId);
        } else {
            removeClip(sequence, trackId, newClipId);
            for(const auto& createdId : createdClipIds) removeClip(sequence, trackId, createdId);
            return 0;
        }
    }

    for(const auto& createdId : createdClipIds)
        if(auto* created = getClip(sequence, trackId, createdId)) created->isStateCapture = true;
    if(getGroupForClip(sequence, trackId, clipId) != nullptr) ungroupClip(sequence, trackId, clipId);
    if(auto* original = getClip(sequence, trackId, clipId)) {
        original->lanes = {lanes.front()};
        original->isStateCapture = true;
    }
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return static_cast<int>(createdClipIds.size() + 1);
}

bool ofxOceanodeTimelineManager::trimClipStart(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, double newStartBeat) {
    auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr || track->isWaveTrack) return false;
    ofxOceanodeTimelineClip base = *clip;
    newStartBeat = std::max(0.0, newStartBeat);
    const double end = base.startBeat + base.durationBeats;
    if(track->isMorphTrack) {
        // Held to the track's overlap rules (the end stays where it is).
        double start = newStartBeat, length = end - newStartBeat;
        if(!fitMorphTiming(*track, clipId, base.startBeat, false, start, length)) return false;
        newStartBeat = start;
    }
    if(newStartBeat >= end - 1.0 / 96.0) return false;
    if(newStartBeat < base.startBeat) {
        // Growing to the left: only repeating content can (it is the same
        // content one cycle earlier). Extend by whole cycles, then cut.
        if(!base.repeatContent) return false;
        const double cycle = ofxOceanodeTimelineClipTime::cycleDuration(base);
        const double cycles = std::ceil((base.startBeat - newStartBeat) / std::max(kEpsilon, cycle));
        base.startBeat -= cycles * cycle;
        base.durationBeats += cycles * cycle;
    }
    ofxOceanodeTimelineClip trimmed = base;
    if(std::abs(newStartBeat - base.startBeat) > 1e-9) {
        ofxOceanodeTimelineClip left;
        if(!computeClipSplit(base, newStartBeat, left, trimmed)) return false;
    }
    trimmed.startBeat = newStartBeat;
    trimmed.durationBeats = end - newStartBeat;
    // Same clip (id, name, lane ids): only its start and content moved.
    *clip = trimmed;
    std::sort(track->clips.begin(), track->clips.end(), [](const auto& a, const auto& b) {
        if(std::abs(a.startBeat - b.startBeat) > 1e-9) return a.startBeat < b.startBeat;
        return a.id < b.id;
    });
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::extendClipStart(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, double newStartBeat) {
    auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr || track->isWaveTrack) return false;
    newStartBeat = std::max(0.0, newStartBeat);
    if(newStartBeat >= clip->startBeat - 1e-9) return trimClipStart(sequence, trackId, clipId, newStartBeat);
    // A Macro Morphing Track's clip has no content of its own to extend: it
    // grows by repeats, within the overlap rules.
    if(track->isMorphTrack) return trimClipStart(sequence, trackId, clipId, newStartBeat);
    bakeContentOffset(*clip);

    const double stretch = ofxOceanodeTimelineClipTime::stretch(*clip);
    auto isGridLane = [](const ofxOceanodeTimelineLane& lane) {
        return lane.type == ofxOceanodeTimelineLaneType::Step || lane.type == ofxOceanodeTimelineLaneType::MultiSlider ||
               lane.type == ofxOceanodeTimelineLaneType::DrumGrid;
    };
    // Step grids (Step, Multi Slider) can only grow by whole cells, so the
    // added source time is a whole number of the first grid lane's cells --
    // never more than fits before beat 0.
    const double maxSourceDelta = clip->startBeat / stretch;
    double sourceDelta = (clip->startBeat - newStartBeat) / stretch;
    for(const auto& lane : clip->lanes) {
        if(!isGridLane(lane)) continue;
        const double cell = std::max(1.0 / 24.0, lane.beatsPerStep);
        sourceDelta = std::min(std::round(sourceDelta / cell), std::floor(maxSourceDelta / cell + 1e-9)) * cell;
        break;
    }
    sourceDelta = std::min(sourceDelta, maxSourceDelta);
    if(sourceDelta <= 1e-9) return false;

    for(auto& lane : clip->lanes) {
        // In and out points stay where they are on the timeline (an in point
        // at the clip's start stays at its start).
        if(lane.windowInBeats > 1e-9) lane.windowInBeats += sourceDelta * stretch;
        if(lane.windowOutBeats >= 0.0) lane.windowOutBeats += sourceDelta * stretch;
        for(auto& point : lane.curvePoints) point.beat += sourceDelta;
        for(auto& curve : lane.multiCurves)
            for(auto& point : curve.curvePoints) point.beat += sourceDelta;
        for(auto& note : lane.pianoNotes) note.startBeat += sourceDelta;
        for(auto& curve : lane.pianoChanceCurve)
            for(auto& point : curve.curvePoints) point.beat += sourceDelta;
        for(auto& note : lane.pianoSourceNotes) note.startBeat += sourceDelta;
        for(auto& curve : lane.pianoToolCurves)
            for(auto& point : curve.curvePoints) point.beat += sourceDelta;
        for(auto& row : lane.multiValueRows) for(auto& region : row) region.startBeat += sourceDelta;
        for(auto& row : lane.multiGateRows) for(auto& region : row) region.startBeat += sourceDelta;
        if(ofxOceanodeTimelineIsLfoLane(lane.type)) {
            // The oscillator also runs through the added time: its envelopes
            // move with the content, and the phase offset takes back the
            // cycles run there, so it plays as before where it was.
            for(auto& control : lane.lfoControls)
                for(auto& point : control.curvePoints) point.beat += sourceDelta;
            const double cycles = ofxOceanodeTimelineLfo::cyclesAt(lane, sourceDelta);
            const float phase = static_cast<float>(cycles - std::floor(cycles));
            auto wrap = [&](float value) { float v = value - phase; return v - std::floor(v); };
            for(auto& control : lane.lfoControls) {
                if(control.lfoParameter != "phaseOffset") continue;
                if(control.curveInterpolation == "Value") control.lfoValue = wrap(control.lfoValue);
                else for(auto& point : control.curvePoints) point.value = wrap(point.value);
            }
        }
        if(!isGridLane(lane)) continue;
        // A grid lane with another cell size shifts by as many of its own
        // cells as fit (its pattern may then sit slightly off).
        const double cell = std::max(1.0 / 24.0, lane.beatsPerStep);
        const int addedCells = static_cast<int>(std::llround(sourceDelta / cell));
        if(addedCells <= 0) continue;
        if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid) {
            // Rows keep repeating from the new start: shift each pattern so
            // the hits already placed stay where they were.
            for(auto& row : lane.drumRows) {
                for(auto& step : row.steps)
                    if(!ofxOceanodeTimelineDrumGrid::stepHidden(row, step)) step.beat = positiveModulo(step.beat + addedCells * cell, row.length);
                ofxOceanodeTimelineDrumGrid::normalizeRow(row);
            }
            continue;
        }
        for(auto& step : lane.step.steps) step.startBeat += addedCells * cell;
        lane.step.sortSteps();
        if(lane.type == ofxOceanodeTimelineLaneType::MultiSlider)
            lane.multiSliderValues.insert(lane.multiSliderValues.begin(), static_cast<size_t>(addedCells), 0.0f);
        lane.stepCount += addedCells;
    }

    clip->contentDurationBeats = ofxOceanodeTimelineClipTime::sourceDuration(*clip) + sourceDelta;
    const double end = clip->startBeat + clip->durationBeats;
    clip->startBeat = std::max(0.0, clip->startBeat - sourceDelta * stretch);
    clip->durationBeats = end - clip->startBeat;
    std::sort(track->clips.begin(), track->clips.end(), [](const auto& a, const auto& b) {
        if(std::abs(a.startBeat - b.startBeat) > 1e-9) return a.startBeat < b.startBeat;
        return a.id < b.id;
    });
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::renameClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                            const std::string& requestedName) {
    auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr || requestedName.empty()) return false;
    if(clip->name == requestedName) return true;
    clip->name = ofxOceanodeTimelineSequence::makeUniqueClipName(*track, requestedName);
    return true;
}

bool ofxOceanodeTimelineManager::removeClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return false;
    if(const auto* clip = getClip(sequence, trackId, clipId)) {
        auto* engine = enginePlaying(sequence);
        if(engine != nullptr) engine->releaseWaveClipIfNeeded(trackId, clip->id);
        if(clip->isStateCapture && engine != nullptr) {
            for(const auto& lane : clip->lanes) {
                for(const auto& bindingId : lane.bindingIds) {
                    engine->dropStateCaptureOverride(trackId, bindingId);
                    if(const auto* binding = getBinding(sequence, trackId, bindingId))
                        engine->stateCaptureLastAppliedValues.erase(absolutePathOf(sequence, binding->parameterPath));
                }
            }
        }
    }
    const auto oldSize = track->clips.size();
    track->clips.erase(std::remove_if(track->clips.begin(), track->clips.end(), [&](const auto& clip) {
        return clip.id == clipId;
    }), track->clips.end());
    const bool removed = track->clips.size() != oldSize;
    if(removed) {
        removeClipFromGroups(sequence, trackId, clipId);
        invalidateEvaluationIndexes();
    }
    return removed;
}

bool ofxOceanodeTimelineManager::moveClipToTrack(ofxOceanodeTimelineSequence& sequence, const std::string& srcTrackId,
                                                 const std::string& clipId, const std::string& dstTrackId,
                                                 const std::string& lanesTrackId,
                                                 const std::vector<ofxOceanodeTimelineLane>* lanes) {
    const std::string from = srcTrackId, id = clipId, to = dstTrackId; // callers may pass ids that move
    auto* src = getTrack(sequence, from);
    auto* dst = getTrack(sequence, to);
    if(src == nullptr || dst == nullptr || !canMoveClipBetween(*src, *dst)) return false;
    const auto found = std::find_if(src->clips.begin(), src->clips.end(), [&](const auto& clip) { return clip.id == id; });
    if(found == src->clips.end()) return false;
    const auto* lanesTrack = lanes != nullptr ? getTrack(sequence, lanesTrackId) : src;
    if(lanesTrack == nullptr || (lanesTrack != dst && !canMoveClipBetween(*lanesTrack, *dst))) return false;
    // Its voice is keyed by the track it plays on: the next evaluation starts it on the new one.
    if(auto* engine = enginePlaying(sequence)) {
        engine->releaseWaveClipIfNeeded(from, id);
        if(found->isStateCapture) {
            for(const auto& lane : found->lanes) {
                for(const auto& bindingId : lane.bindingIds) {
                    engine->dropStateCaptureOverride(from, bindingId);
                    if(const auto* binding = getBinding(sequence, from, bindingId))
                        engine->stateCaptureLastAppliedValues.erase(absolutePathOf(sequence, binding->parameterPath));
                }
            }
        }
    }
    ofxOceanodeTimelineClip clip = std::move(*found);
    src->clips.erase(found);
    if(!dst->isWaveTrack) {
        if(lanes != nullptr) clip.lanes = *lanes;
        if(lanesTrack != dst) retargetClipLanes(*lanesTrack, *dst, clip.lanes);
        // One clip per track takes the next capture.
        if(std::any_of(dst->clips.begin(), dst->clips.end(), [](const auto& other) { return other.isStateCapture; }))
            clip.isStateCapture = false;
    }
    clip.name = ofxOceanodeTimelineSequence::makeUniqueClipName(*dst, clip.name);
    dst->clips.push_back(std::move(clip));
    for(auto& group : sequence.clipGroups)
        for(auto& member : group.members)
            if(member.first == from && member.second == id) member.first = to;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

void ofxOceanodeTimelineManager::removeClipFromGroups(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId) {
    for(auto& group : sequence.clipGroups) {
        group.members.erase(std::remove_if(group.members.begin(), group.members.end(), [&](const auto& member) {
            return member.first == trackId && member.second == clipId;
        }), group.members.end());
    }
    // A "group" of zero or one member is meaningless -- drop it rather than
    // leave an inert record around that the UI's group outline/Ungroup
    // button would otherwise have to special-case.
    sequence.clipGroups.erase(std::remove_if(sequence.clipGroups.begin(), sequence.clipGroups.end(), [](const auto& group) {
        return group.members.size() < 2;
    }), sequence.clipGroups.end());
}

std::string ofxOceanodeTimelineManager::groupClips(ofxOceanodeTimelineSequence& sequence, const std::vector<std::pair<std::string, std::string>>& members) {
    std::vector<std::pair<std::string, std::string>> merged;
    auto addUnique = [&](const std::pair<std::string, std::string>& member) {
        if(std::find(merged.begin(), merged.end(), member) == merged.end()) merged.push_back(member);
    };
    // Re-grouping a mix of already-grouped and ungrouped clips folds
    // everything into one group instead of creating overlapping ones --
    // every group any of the requested clips already belongs to gets
    // dissolved and its members pulled into the new group.
    std::set<std::string> groupIdsToDissolve;
    for(const auto& member : members) {
        if(getClip(sequence, member.first, member.second) == nullptr) continue; // stale reference -- skip rather than fail the whole call
        addUnique(member);
        if(const auto* existingGroup = getGroupForClip(sequence, member.first, member.second)) {
            groupIdsToDissolve.insert(existingGroup->id);
        }
    }
    for(const auto& group : sequence.clipGroups) {
        if(groupIdsToDissolve.count(group.id) == 0) continue;
        for(const auto& member : group.members) {
            // Groups are persisted as references. Do not carry a stale
            // reference into a newly merged group if a clip was deleted by
            // another path before the group metadata was refreshed.
            if(getClip(sequence, member.first, member.second) != nullptr) addUnique(member);
        }
    }
    // Do not dissolve an existing group when the requested selection did not
    // produce at least two live clips. In particular, a stale selection must
    // never make a valid group lose its only visible member.
    if(merged.size() < 2) {
        if(groupIdsToDissolve.size() == 1) return *groupIdsToDissolve.begin();
        return std::string();
    }
    sequence.clipGroups.erase(std::remove_if(sequence.clipGroups.begin(), sequence.clipGroups.end(), [&](const auto& group) {
        return groupIdsToDissolve.count(group.id) > 0;
    }), sequence.clipGroups.end());

    ofxOceanodeTimelineClipGroup newGroup;
    newGroup.id = sequence.makeUniqueGroupId();
    newGroup.members = std::move(merged);
    ++sequence.nextGroupNumber;
    sequence.clipGroups.push_back(std::move(newGroup));
    return sequence.clipGroups.back().id;
}

bool ofxOceanodeTimelineManager::ungroupClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId) {
    const auto it = std::find_if(sequence.clipGroups.begin(), sequence.clipGroups.end(), [&](const auto& group) {
        return std::any_of(group.members.begin(), group.members.end(), [&](const auto& member) {
            return member.first == trackId && member.second == clipId;
        });
    });
    if(it == sequence.clipGroups.end()) return false;
    sequence.clipGroups.erase(it);
    return true;
}

const ofxOceanodeTimelineClipGroup* ofxOceanodeTimelineManager::getGroupForClip(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId) const {
    for(const auto& group : sequence.clipGroups) {
        for(const auto& member : group.members) {
            if(member.first == trackId && member.second == clipId) return &group;
        }
    }
    return nullptr;
}

ofxOceanodeTimelineClip* ofxOceanodeTimelineManager::getClip(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return nullptr;
    auto it = std::find_if(track->clips.begin(), track->clips.end(), [&](auto& clip) { return clip.id == clipId; });
    return it == track->clips.end() ? nullptr : &*it;
}

const ofxOceanodeTimelineClip* ofxOceanodeTimelineManager::getClip(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId) const {
    const auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return nullptr;
    auto it = std::find_if(track->clips.begin(), track->clips.end(), [&](const auto& clip) { return clip.id == clipId; });
    return it == track->clips.end() ? nullptr : &*it;
}

std::string ofxOceanodeTimelineManager::createLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                   const std::string& requestedName,
                                                   ofxOceanodeTimelineLaneType type) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr) return std::string();
    if(type == ofxOceanodeTimelineLaneType::Wave) return std::string();
    if(const auto* owner = getTrack(sequence, trackId); owner != nullptr && (owner->isMacroTrack() || owner->isMorphTrack))
        return std::string();
    ofxOceanodeTimelineLane lane;
    lane.id = sequence.makeUniqueLaneId();
    lane.name = requestedName.empty() ? "Lane" : requestedName;
    lane.type = type;
    lane.probabilitySeed = static_cast<int>(ofRandom(1.0f, 100000.0f));
    lane.beatsPerStep = 0.25;
    lane.stepCount = std::max(1, static_cast<int>(std::llround(clip->contentDurationBeats / lane.beatsPerStep)));
    if(ofxOceanodeTimelineIsHeldValueLane(type)) {
        lane.curveInterpolation = "Step";
        lane.curvePoints = {{0.0, 0.0f}};
        // One key, white until its target's colour is known (addBoundLane).
        if(type == ofxOceanodeTimelineLaneType::Color) lane.colors = {ofFloatColor(1.0f, 1.0f, 1.0f, 1.0f)};
    } else if(type == ofxOceanodeTimelineLaneType::Curve) {
        // Sigmoid: straight until a segment's handle bends it (a neutral
        // tension is an exact line).
        lane.curveInterpolation = "Sigmoid";
        lane.curvePoints = {{0.0, 0.0f}, {clip->contentDurationBeats, 1.0f}};
        lane.curveTensions.push_back({0.5f, 1.0f});
    } else if(type == ofxOceanodeTimelineLaneType::MultiCurve) {
        lane.curveInterpolation = "Sigmoid"; // as a Curve lane
        ofxOceanodeTimelineSetMultiCurveCount(lane, 2, clip->contentDurationBeats);
    } else if(type == ofxOceanodeTimelineLaneType::MultiValue) {
        lane.multiValueRows.assign(std::max(1, lane.multiRowCount), {});
    } else if(type == ofxOceanodeTimelineLaneType::MultiGate) {
        lane.multiGateRows.assign(std::max(1, lane.multiRowCount), {});
    } else if(type == ofxOceanodeTimelineLaneType::MultiSlider) {
        lane.multiSliderValues.assign(lane.stepCount, 0.0f);
    } else if(type == ofxOceanodeTimelineLaneType::DrumGrid) {
        lane.drumRows = ofxOceanodeTimelineDrumGrid::defaultRows(4, {}, std::min(16.0, clip->contentDurationBeats));
    } else if(ofxOceanodeTimelineIsLfoLane(type)) {
        ofxOceanodeTimelineLfo::ensureControls(lane, clip->contentDurationBeats);
    }
    ++sequence.nextLaneNumber;
    clip->lanes.push_back(std::move(lane));
    return clip->lanes.back().id;
}

std::string ofxOceanodeTimelineManager::duplicateLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                       const std::string& laneId) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr) return {};
    const auto source = std::find_if(clip->lanes.begin(), clip->lanes.end(),
                                     [&](const auto& lane) { return lane.id == laneId; });
    if(source == clip->lanes.end() || source->type == ofxOceanodeTimelineLaneType::Wave ||
       source->isWaveVolume) return {};
    ofxOceanodeTimelineLane copy = *source;
    copy.id = sequence.makeUniqueLaneId();
    ofxOceanodeTimelineSyncLfoControlIds(copy);
    // Its own rolls: a copy on the source's seed would pass and fail with it.
    copy.probabilitySeed = static_cast<int>(ofRandom(1.0f, 100000.0f));
    ++sequence.nextLaneNumber;
    const auto newId = copy.id;
    clip->lanes.insert(std::next(source), std::move(copy));
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return newId;
}

bool ofxOceanodeTimelineManager::removeLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                            const std::string& laneId) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr) return false;
    if(const auto* lane = getLane(sequence, trackId, clipId, laneId)) {
        auto* engine = enginePlaying(sequence);
        if(engine != nullptr && lane->type == ofxOceanodeTimelineLaneType::Wave) engine->releaseWaveClipIfNeeded(trackId, clipId);
        if(clip->isStateCapture && engine != nullptr)
            for(const auto& bindingId : lane->bindingIds) engine->dropStateCaptureOverride(trackId, bindingId);
    }
    const auto oldSize = clip->lanes.size();
    clip->lanes.erase(std::remove_if(clip->lanes.begin(), clip->lanes.end(), [&](const auto& lane) {
        return lane.id == laneId;
    }), clip->lanes.end());
    if(clip->lanes.size() == oldSize) return false;
    invalidateSchedule();
    return true;
}

void ofxOceanodeTimelineManager::releaseWaveClipIfNeeded(const std::string& trackId, const std::string& clipId) {
    if(waveAudioProvider != nullptr) waveAudioProvider->releaseWaveClip(waveKeyPrefix + trackId, clipId);
}

bool ofxOceanodeTimelineManager::setLaneMultiRowCount(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                      const std::string& laneId, int rowCount) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr) return false;
    rowCount = ofClamp(rowCount, 1, 16);
    lane->multiRowCount = rowCount;
    // Grow/shrink in place so existing row data survives a resize -- only
    // the vector actually used by this lane's current type; the other one
    // is left alone (and picks up the new count next time the lane is
    // switched to that type, via setClipLaneType's "only if still empty"
    // initialization above).
    if(lane->type == ofxOceanodeTimelineLaneType::MultiValue) lane->multiValueRows.resize(rowCount);
    else if(lane->type == ofxOceanodeTimelineLaneType::MultiGate) lane->multiGateRows.resize(rowCount);
    return true;
}

bool ofxOceanodeTimelineManager::fitMultiCurvesToTarget(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                        const std::string& clipId, const std::string& laneId) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    const auto* clip = getClip(sequence, trackId, clipId);
    if(lane == nullptr || clip == nullptr || lane->type != ofxOceanodeTimelineLaneType::MultiCurve) return false;
    for(const auto& bindingId : lane->bindingIds) {
        const auto* binding = getBinding(sequence, trackId, bindingId);
        auto* parameter = binding == nullptr ? nullptr : resolverFor(sequence).find(binding->parameterPath);
        if(parameter == nullptr) continue;
        size_t elements = 0;
        if(binding->valueType == typeid(std::vector<float>).name())
            elements = parameter->cast<std::vector<float>>().getParameter().get().size();
        else if(binding->valueType == typeid(std::vector<int>).name())
            elements = parameter->cast<std::vector<int>>().getParameter().get().size();
        else continue;
        ofxOceanodeTimelineSetMultiCurveCount(*lane, static_cast<int>(std::max<size_t>(1, elements)), clip->contentDurationBeats);
        return true;
    }
    return false;
}

bool ofxOceanodeTimelineManager::reloadWaveform(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr) return false;
    const bool result = readWaveformCache(clip->waveFilePath, clip->waveNumChannels,
                                          clip->waveFileDurationMs, clip->waveformPeaks);
    // waveFileDurationMs is tempo-independent; waveFileDurationBeats is not.
    // Re-derive the beat-domain length at the tempo in force now and carry
    // this clip's own source range across with it, so a slice keeps pointing
    // at the same audio instead of being clamped (by normalizeWaveClipMapping
    // below) against a length measured at whatever tempo was set when the
    // file was first imported.
    if(container != nullptr && clip->waveFileDurationMs > 0.0) {
        const double bpm = std::max(1.0f, container->getTransportState().bpm);
        const double refreshedBeats = clip->waveFileDurationMs * bpm / 60000.0;
        if(clip->waveFileDurationBeats > kEpsilon) {
            const double ratio = refreshedBeats / clip->waveFileDurationBeats;
            if(std::abs(ratio - 1.0) > 1e-9) {
                clip->waveSourceStartBeat *= ratio;
                clip->contentDurationBeats *= ratio;
                // (A looping clip: each pass stays as long on the timeline.)
                clip->contentOffsetBeats *= ratio;
                clip->contentStretch /= ratio;
            }
        }
        clip->waveFileDurationBeats = refreshedBeats;
        normalizeWaveClipMapping(*clip);
    }
    return result;
}

bool ofxOceanodeTimelineManager::addBindingToLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                  const std::string& laneId, const std::string& bindingId) {
    auto* track = getTrack(sequence, trackId);
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(track == nullptr || lane == nullptr || !lane->lfoParameter.empty() ||
       getBinding(sequence, trackId, bindingId) == nullptr) return false;
    // (Given to this lane again: back on its Targets list.)
    lane->hiddenBindingIds.erase(std::remove(lane->hiddenBindingIds.begin(), lane->hiddenBindingIds.end(), bindingId),
                                 lane->hiddenBindingIds.end());
    if(std::find(lane->bindingIds.begin(), lane->bindingIds.end(), bindingId) != lane->bindingIds.end()) return true;
    // A value lane's first target sets its range to the parameter's (a curve
    // or oscillator over 0..1 would barely move most parameters). Lanes that
    // hold absolute values, notes, gates or audio have no range to set.
    const bool rangedLane = lane->type != ofxOceanodeTimelineLaneType::PianoRoll &&
                            lane->type != ofxOceanodeTimelineLaneType::DrumGrid &&
                            lane->type != ofxOceanodeTimelineLaneType::MultiGate &&
                            lane->type != ofxOceanodeTimelineLaneType::Wave &&
                            !ofxOceanodeTimelineIsHeldValueLane(lane->type);
    if(rangedLane && lane->bindingIds.empty()) {
        const auto* binding = getBinding(sequence, trackId, bindingId);
        if(auto* parameter = resolverFor(sequence).find(binding->parameterPath)) {
            float minimum = lane->valueMin, maximum = lane->valueMax;
            bool bounded = false;
            if(binding->valueType == typeid(float).name()) {
                const auto& value = parameter->cast<float>().getParameter();
                minimum = value.getMin(); maximum = value.getMax();
                bounded = std::isfinite(minimum) && std::isfinite(maximum) &&
                          minimum > std::numeric_limits<float>::lowest() * 0.5f &&
                          maximum < std::numeric_limits<float>::max() * 0.5f;
            } else if(binding->valueType == typeid(int).name()) {
                const auto& value = parameter->cast<int>().getParameter();
                minimum = static_cast<float>(value.getMin()); maximum = static_cast<float>(value.getMax());
                bounded = value.getMin() != std::numeric_limits<int>::lowest() &&
                          value.getMax() != std::numeric_limits<int>::max();
            } else if(binding->valueType == typeid(std::vector<float>).name()) {
                // Over the vector's range (its first element's).
                const auto& value = parameter->cast<std::vector<float>>().getParameter();
                const auto minimums = value.getMin(), maximums = value.getMax();
                if(!minimums.empty() && !maximums.empty()) {
                    minimum = minimums.front(); maximum = maximums.front();
                    bounded = std::isfinite(minimum) && std::isfinite(maximum) &&
                              minimum > std::numeric_limits<float>::lowest() * 0.5f &&
                              maximum < std::numeric_limits<float>::max() * 0.5f;
                }
            }
            if(bounded && maximum > minimum) {
                lane->valueMin = minimum;
                lane->valueMax = maximum;
                ofxOceanodeTimelineSyncMultiCurves(*lane);
            }
        }
    }
    lane->bindingIds.push_back(bindingId);
    // A note group's parameter brings the whole group: a piano roll holding
    // only its pitch (or only its gate) would not play, and would silence
    // the group's other lanes in the clip by writing that one parameter.
    if(ofxOceanodeTimelineLaneUsesNoteRoles(lane->type)) {
        if(const auto* group = findNoteGroupForBinding(*track, bindingId)) {
            const auto groupCopy = *group;
            syncNoteGroupLanes(*track, groupCopy, {bindingId});
            invalidateEvaluationIndexes();
            invalidateSchedule();
            return true;
        }
    }
    if(lane->type == ofxOceanodeTimelineLaneType::DrumGrid) {
        // A kit is played by its gate first; pitch is optional.
        const bool alreadyRoled = lane->pianoPitchBindingId == bindingId || lane->pianoGateBindingId == bindingId ||
                                  lane->drumDurationBindingId == bindingId || lane->drumFilterBindingId == bindingId ||
                                  lane->drumStutterBindingId == bindingId;
        if(!alreadyRoled) {
            if(lane->pianoGateBindingId.empty()) lane->pianoGateBindingId = bindingId;
            else if(lane->pianoPitchBindingId.empty()) lane->pianoPitchBindingId = bindingId;
        }
    } else if(lane->type == ofxOceanodeTimelineLaneType::PianoRoll) {
        // Only auto-assign the next open role slot when this binding hasn't
        // already been explicitly placed into one. The per-role UI combo
        // (Pitch/Gate/Velocity) sets its own role field itself BEFORE
        // calling this function, purely to make sure the binding also ends
        // up in the generic bindingIds list -- without this guard, e.g.
        // assigning "Gate" while Pitch was still empty would silently ALSO
        // assign that same binding to Pitch (the next empty slot found
        // below), corrupting the automation with a stray extra
        // contribution (the note's raw pitch number) any time a note
        // played. Only a fresh lane with no role set at all should get the
        // Pitch-then-Gate-then-Velocity auto-fill.
        const bool alreadyRoled = lane->pianoPitchBindingId == bindingId ||
            lane->pianoGateBindingId == bindingId || lane->pianoVelocityBindingId == bindingId;
        if(!alreadyRoled) {
            if(lane->pianoPitchBindingId.empty()) lane->pianoPitchBindingId = bindingId;
            else if(lane->pianoGateBindingId.empty()) lane->pianoGateBindingId = bindingId;
            else if(lane->pianoVelocityBindingId.empty()) lane->pianoVelocityBindingId = bindingId;
        }
    }
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::removeBindingFromLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                       const std::string& laneId, const std::string& bindingId) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr) return false;
    const auto oldSize = lane->bindingIds.size();
    lane->bindingIds.erase(std::remove(lane->bindingIds.begin(), lane->bindingIds.end(), bindingId), lane->bindingIds.end());
    if(lane->pianoPitchBindingId == bindingId) lane->pianoPitchBindingId.clear();
    if(lane->pianoGateBindingId == bindingId) lane->pianoGateBindingId.clear();
    if(lane->pianoVelocityBindingId == bindingId) lane->pianoVelocityBindingId.clear();
    lane->dropExpression(bindingId);
    if(lane->drumDurationBindingId == bindingId) lane->drumDurationBindingId.clear();
    if(lane->drumFilterBindingId == bindingId) lane->drumFilterBindingId.clear();
    if(lane->drumStutterBindingId == bindingId) lane->drumStutterBindingId.clear();
    const bool removed = lane->bindingIds.size() != oldSize;
    const auto* clip = getClip(sequence, trackId, clipId);
    if(removed && clip != nullptr && clip->isStateCapture)
        if(auto* engine = enginePlaying(sequence)) engine->dropStateCaptureOverride(trackId, bindingId);
    if(removed) invalidateSchedule();
    return removed;
}

bool ofxOceanodeTimelineManager::removeTargetFromLaneList(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                          const std::string& clipId, const std::string& laneId,
                                                          const std::string& bindingId) {
    auto* track = getTrack(sequence, trackId);
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(track == nullptr || lane == nullptr || getBinding(sequence, trackId, bindingId) == nullptr) return false;
    removeBindingFromLane(sequence, trackId, clipId, laneId, bindingId);
    if(std::find(lane->hiddenBindingIds.begin(), lane->hiddenBindingIds.end(), bindingId) == lane->hiddenBindingIds.end())
        lane->hiddenBindingIds.push_back(bindingId);
    // Still some lane's: one that drives it, or one that lists it to choose
    // from (a piano roll or a drum grid picks its targets by role, with no
    // list to take one off).
    auto has = [&](const std::vector<std::string>& ids) { return std::find(ids.begin(), ids.end(), bindingId) != ids.end(); };
    bool kept = std::any_of(track->noteGroups.begin(), track->noteGroups.end(),
                            [&](const auto& group) { return group.contains(bindingId); });
    for(const auto& clip : track->clips) {
        for(const auto& other : clip.lanes) {
            if(kept) break;
            const bool drives = has(other.bindingIds) || other.pianoPitchBindingId == bindingId ||
                other.pianoGateBindingId == bindingId || other.pianoVelocityBindingId == bindingId ||
                other.drumDurationBindingId == bindingId || other.drumFilterBindingId == bindingId ||
                other.drumStutterBindingId == bindingId;
            kept = drives || (!ofxOceanodeTimelineLaneUsesNoteRoles(other.type) && !has(other.hiddenBindingIds));
        }
    }
    // No lane left with it: the track lets go of the target (and the
    // parameter is no longer marked as driven by it).
    if(!kept) removeBinding(sequence, trackId, bindingId);
    return true;
}

ofxOceanodeTimelineLane* ofxOceanodeTimelineManager::getLane(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                             const std::string& laneId) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr) return nullptr;
    auto it = std::find_if(clip->lanes.begin(), clip->lanes.end(), [&](auto& lane) { return lane.id == laneId; });
    if(it != clip->lanes.end()) return &*it;
    // An LFO control sublane: "<LFO lane id>#<control>".
    const auto hash = laneId.rfind('#');
    if(hash == std::string::npos) return nullptr;
    const auto parentId = laneId.substr(0, hash), parameter = laneId.substr(hash + 1);
    for(auto& lane : clip->lanes) {
        if(lane.id != parentId || !ofxOceanodeTimelineIsLfoLane(lane.type)) continue;
        for(auto& control : lane.lfoControls)
            if(control.lfoParameter == parameter) return &control;
    }
    return nullptr;
}

const ofxOceanodeTimelineLane* ofxOceanodeTimelineManager::getLane(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                                    const std::string& laneId) const {
    // The same lookup, sublanes included.
    return const_cast<ofxOceanodeTimelineManager*>(this)->getLane(const_cast<ofxOceanodeTimelineSequence&>(sequence),
                                                                 trackId, clipId, laneId);
}

bool ofxOceanodeTimelineManager::setClipLaneType(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                 const std::string& laneId, ofxOceanodeTimelineLaneType type) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    auto* clip = getClip(sequence, trackId, clipId);
    // An LFO control sublane is part of its LFO lane, never a type of its own.
    if(lane == nullptr || !lane->lfoParameter.empty()) return false;
    // Wave is a track type, not a lane type -- createLane refuses it and
    // loading folds the old Wave-lane format onto the clip, so nothing may
    // reintroduce one here either.
    if(type == ofxOceanodeTimelineLaneType::Wave) return false;
    // A Multi Curve lane leaves as a Curve lane of its first curve (the
    // curves are kept, should it be switched back).
    if(lane->type == ofxOceanodeTimelineLaneType::MultiCurve && type != lane->type) {
        if(!lane->multiCurves.empty()) {
            lane->curvePoints = lane->multiCurves.front().curvePoints;
            lane->curveTensions = lane->multiCurves.front().curveTensions;
        }
        lane->type = ofxOceanodeTimelineLaneType::Curve;
    }
    const auto previousType = lane->type;
    if(clip != nullptr && clip->isStateCapture &&
       previousType == ofxOceanodeTimelineLaneType::Curve && type != previousType) {
        if(auto* engine = enginePlaying(sequence))
            for(const auto& bindingId : lane->bindingIds) engine->dropStateCaptureOverride(trackId, bindingId);
    }
    if(previousType == ofxOceanodeTimelineLaneType::Curve && ofxOceanodeTimelineIsHeldValueLane(type)) {
        for(auto& point : lane->curvePoints)
            point.value = lane->valueMin + point.value * (lane->valueMax - lane->valueMin);
    } else if(ofxOceanodeTimelineIsHeldValueLane(previousType) && type == ofxOceanodeTimelineLaneType::Curve) {
        const float span = lane->valueMax - lane->valueMin;
        for(auto& point : lane->curvePoints)
            point.value = std::abs(span) < 1e-9f ? 0.0f : (point.value - lane->valueMin) / span;
    }
    lane->type = type;
    if(ofxOceanodeTimelineIsHeldValueLane(type)) {
        lane->curveInterpolation = "Step";
        if(lane->curvePoints.empty()) lane->curvePoints = {{0.0, 0.0f}};
    }
    // a Colour lane's points index its colours: none carry over from, or to,
    // another type
    if((type == ofxOceanodeTimelineLaneType::Color) != (previousType == ofxOceanodeTimelineLaneType::Color)) {
        lane->curvePoints = {{0.0, 0.0f}};
        lane->curveTensions.clear();
        lane->colors.clear();
        if(type == ofxOceanodeTimelineLaneType::Color) lane->colors = {ofFloatColor(1.0f, 1.0f, 1.0f, 1.0f)};
    }
    // a dropdown holds option indices
    if(type == ofxOceanodeTimelineLaneType::Dropdown) {
        for(auto& point : lane->curvePoints) point.value = std::max(0.0f, std::round(point.value));
    }
    if(previousType == ofxOceanodeTimelineLaneType::Wave && type != ofxOceanodeTimelineLaneType::Wave)
        if(auto* engine = enginePlaying(sequence)) engine->releaseWaveClipIfNeeded(trackId, clipId);
    if(type == ofxOceanodeTimelineLaneType::PianoRoll) {
        lane->valueMin = 0.0f;
        lane->valueMax = 1.0f;
        if(lane->pianoPitchBindingId.empty() && !lane->bindingIds.empty()) lane->pianoPitchBindingId = lane->bindingIds[0];
        if(lane->pianoGateBindingId.empty() && lane->bindingIds.size() > 1) lane->pianoGateBindingId = lane->bindingIds[1];
        if(lane->pianoVelocityBindingId.empty() && lane->bindingIds.size() > 2) lane->pianoVelocityBindingId = lane->bindingIds[2];
    } else if(type == ofxOceanodeTimelineLaneType::Curve) {
        lane->curveInterpolation = "Sigmoid"; // as a new Curve lane (createLane)
        if(lane->curvePoints.empty()) {
            const double contentDuration = clip == nullptr ? 4.0 : clip->contentDurationBeats;
            lane->curvePoints = {{0.0, 0.0f}, {contentDuration, 1.0f}};
            lane->curveTensions = {{0.5f, 1.0f}};
        }
    } else if(type == ofxOceanodeTimelineLaneType::MultiCurve) {
        // A Curve lane's curve becomes the first one; nothing else carries over.
        const bool fromCurve = previousType == ofxOceanodeTimelineLaneType::Curve;
        const bool firstTime = lane->multiCurves.empty();
        if(!fromCurve) lane->curveInterpolation = "Sigmoid";
        ofxOceanodeTimelineSetMultiCurveCount(*lane, std::max<int>(2, static_cast<int>(lane->multiCurves.size())),
                                              clip == nullptr ? 4.0 : clip->contentDurationBeats);
        if(fromCurve && !lane->curvePoints.empty()) {
            lane->multiCurves.front().curvePoints = lane->curvePoints;
            lane->multiCurves.front().curveTensions = lane->curveTensions;
        }
        lane->curvePoints.clear();
        lane->curveTensions.clear();
        lane->curveScale.clear();
        ofxOceanodeTimelineSyncMultiCurves(*lane);
        // one curve per element of the vector it already drives
        if(firstTime) fitMultiCurvesToTarget(sequence, trackId, clipId, laneId);
    } else if(type == ofxOceanodeTimelineLaneType::MultiValue) {
        if(lane->multiValueRows.empty()) lane->multiValueRows.assign(std::max(1, lane->multiRowCount), {});
    } else if(type == ofxOceanodeTimelineLaneType::MultiGate) {
        if(lane->multiGateRows.empty()) lane->multiGateRows.assign(std::max(1, lane->multiRowCount), {});
    } else if(type == ofxOceanodeTimelineLaneType::MultiSlider) {
        if(lane->multiSliderValues.empty()) lane->multiSliderValues.assign(std::max(1, lane->stepCount), 0.0f);
    } else if(type == ofxOceanodeTimelineLaneType::DrumGrid) {
        // A piano lane keeps its roles; a plain lane's first target is the gate.
        if(previousType != ofxOceanodeTimelineLaneType::PianoRoll) {
            if(lane->pianoGateBindingId.empty() && !lane->bindingIds.empty()) lane->pianoGateBindingId = lane->bindingIds[0];
            if(lane->pianoPitchBindingId.empty() && lane->bindingIds.size() > 1 &&
               lane->bindingIds[1] != lane->pianoGateBindingId) lane->pianoPitchBindingId = lane->bindingIds[1];
        }
        if(lane->drumRows.empty()) {
            int voices = 0;
            std::vector<std::string> names;
            const auto* track = getTrack(sequence, trackId);
            if(track == nullptr || !drumGridInstrument(*track, *lane, voices, names) || voices <= 0) voices = 4;
            lane->drumRows = ofxOceanodeTimelineDrumGrid::defaultRows(std::max(1, voices), names,
                std::min(16.0, clip == nullptr ? 4.0 : clip->contentDurationBeats));
            lane->drumStepFollow = true;
            lane->drumSwingBeats = 0.25;
        }
        invalidateEvaluationIndexes();
    } else if(ofxOceanodeTimelineIsLfoLane(type)) {
        // Controls it had before (switched away and back) are kept.
        ofxOceanodeTimelineLfo::ensureControls(*lane, clip == nullptr ? 4.0 : clip->contentDurationBeats);
    }
    if(type != previousType) { invalidateEvaluationIndexes(); invalidateSchedule(); }
    return true;
}

bool ofxOceanodeTimelineManager::setClipTiming(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                               double startBeat, double durationBeats) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr) return false;
    const auto* track = getTrack(sequence, trackId);
    if(track != nullptr && track->isMorphTrack) {
        // A Macro Morphing Track holds its clips to its overlap rules: the
        // nearest valid timing (a move keeps the length). False, with the
        // clip left as it is, when its neighbours leave it none.
        const bool move = std::abs(std::max(1.0 / 24.0, durationBeats) - clip->durationBeats) <= 1e-9;
        if(!std::isfinite(startBeat) || !std::isfinite(durationBeats)) return false;
        double fitStart = startBeat, fitLength = durationBeats;
        bool fitted = fitMorphTiming(*track, clipId, clip->startBeat, move, fitStart, fitLength);
        if(move) {
            // Past a neighbour: among the clips where it was asked to go,
            // when it fits there at its length and that is nearer to the
            // start asked than staying on its side.
            const double asked = std::max(0.0, startBeat);
            double pastStart = startBeat, pastLength = durationBeats;
            if(fitMorphTiming(*track, clipId, asked, true, pastStart, pastLength) &&
               std::abs(pastLength - clip->durationBeats) <= 1e-9 &&
               (!fitted || std::abs(pastStart - asked) < std::abs(fitStart - asked) - 1e-9)) {
                fitStart = pastStart;
                fitLength = pastLength;
                fitted = true;
            }
        }
        if(!fitted) return false;
        startBeat = fitStart;
        durationBeats = fitLength;
    }
    const double previousStart = clip->startBeat, previousDuration = clip->durationBeats;
    clip->startBeat = std::max(0.0, startBeat);
    clip->durationBeats = std::max(1.0 / 24.0, durationBeats);
    // Resizing a Wave clip stretches its complete source over the new length.
    if(track != nullptr && track->isWaveTrack) normalizeWaveClipMapping(*clip);
    // A clip dragged while playing moves notes already queued ahead.
    if(clip->startBeat != previousStart || clip->durationBeats != previousDuration) invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::isTrackSoloed(const ofxOceanodeTimelineTrack& track) const {
    // Toggle lanes drive the solos of the timeline an engine plays only:
    // the primary asks the engine playing the track's timeline.
    if(!isEngine()) {
        const auto* engine = enginePlaying(sequenceOf(track));
        if(engine == nullptr || engine->playback.drivenSolo.empty()) return track.solo;
        const auto it = engine->playback.drivenSolo.find(PlayKey{0, track.id});
        return it == engine->playback.drivenSolo.end() ? track.solo : it->second;
    }
    if(playback.drivenSolo.empty() || &sequenceOf(track) != &playedSequence) return track.solo;
    const auto it = playback.drivenSolo.find(PlayKey{0, track.id});
    return it == playback.drivenSolo.end() ? track.solo : it->second;
}

bool ofxOceanodeTimelineManager::isTrackAudible(const ofxOceanodeTimelineTrack& track) const {
    if(isTrackMutedWithFolders(track)) return false;
    // (A Mute Track has no solo of its own: another track soloed silences
    // it as any other, and the strips it gated open again.)
    // Solo is scoped to the track's own sequence (a macro timeline's solo
    // leaves the main timeline alone, and the other way round).
    // Without any solo (the usual case) skip the walk up each track's folders.
    const auto& sequence = sequenceOf(track);
    auto computeAnySolo = [&]() {
        return std::any_of(sequence.tracks.begin(), sequence.tracks.end(),
                           [this](const auto& other) { return isTrackSoloed(other); });
    };
    bool anySolo = false;
    if(anySoloCacheActive) {
        auto found = anySoloCache.find(&sequence);
        if(found == anySoloCache.end()) found = anySoloCache.emplace(&sequence, computeAnySolo()).first;
        anySolo = found->second;
    } else anySolo = computeAnySolo();
    return !anySolo || isTrackSoloedWithFolders(track);
}

bool ofxOceanodeTimelineManager::isTrackMutedWithFolders(const ofxOceanodeTimelineTrack& track) const {
    const auto& sequence = sequenceOf(track);
    size_t steps = 0;
    for(const auto* at = &track; at != nullptr && steps <= sequence.tracks.size(); at = sequence.parentOf(*at), ++steps)
        if(at->muted) return true;
    // (Its Song's Track Switch: serviceSongControls.)
    return isTrackSwitchedOff(track);
}

bool ofxOceanodeTimelineManager::isTrackSoloedWithFolders(const ofxOceanodeTimelineTrack& track) const {
    const auto& sequence = sequenceOf(track);
    size_t steps = 0;
    for(const auto* at = &track; at != nullptr && steps <= sequence.tracks.size(); at = sequence.parentOf(*at), ++steps)
        if(isTrackSoloed(*at)) return true;
    return false;
}

float ofxOceanodeTimelineManager::trackLatencyWithFolders(const ofxOceanodeTimelineTrack& track) const {
    float total = 0.0f;
    const auto& sequence = sequenceOf(track);
    size_t steps = 0;
    for(const auto* at = &track; at != nullptr && steps <= sequence.tracks.size(); at = sequence.parentOf(*at), ++steps)
        total += at->latencyOffsetMs;
    return ofClamp(total, -kMaxTrackLatencyOffsetMs, kMaxTrackLatencyOffsetMs);
}

std::string ofxOceanodeTimelineManager::createFolder(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName,
                                                     const std::string& parentId) {
    const auto id = createTrack(sequence, requestedName.empty() ? "Folder" : requestedName);
    auto* folder = getTrack(sequence, id);
    folder->isFolder = true;
    const auto* parent = parentId.empty() ? nullptr : sequence.findTrack(parentId);
    folder->parentId = parent != nullptr && parent->isFolder ? parentId : std::string();
    sequence.normalizeFolders();
    invalidateEvaluationIndexes();
    return id;
}

bool ofxOceanodeTimelineManager::moveTrack(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                           const std::string& parentId, size_t index) {
    const std::string movedId = trackId, targetParent = parentId; // callers may pass ids that move
    auto* track = sequence.findTrack(movedId);
    if(track == nullptr) return false;
    if(!targetParent.empty()) {
        const auto* parent = sequence.findTrack(targetParent);
        if(parent == nullptr || !parent->isFolder || sequence.isWithin(targetParent, movedId)) return false;
    }
    sequence.normalizeFolders();
    // Take the track out with everything inside it.
    const size_t from = static_cast<size_t>(sequence.findTrack(movedId) - sequence.tracks.data());
    const size_t to = sequence.subtreeEnd(from);
    std::vector<ofxOceanodeTimelineTrack> block(std::make_move_iterator(sequence.tracks.begin() + from),
                                                std::make_move_iterator(sequence.tracks.begin() + to));
    sequence.tracks.erase(sequence.tracks.begin() + from, sequence.tracks.begin() + to);
    block.front().parentId = targetParent;
    // Insert before the index-th track of the new folder, or after its last one.
    std::vector<size_t> siblings;
    for(size_t i = 0; i < sequence.tracks.size(); ++i)
        if(sequence.tracks[i].parentId == targetParent) siblings.push_back(i);
    size_t insertAt;
    if(index < siblings.size()) insertAt = siblings[index];
    else if(!siblings.empty()) insertAt = sequence.subtreeEnd(siblings.back());
    else if(!targetParent.empty())
        insertAt = static_cast<size_t>(sequence.findTrack(targetParent) - sequence.tracks.data()) + 1;
    else insertAt = sequence.tracks.size();
    sequence.tracks.insert(sequence.tracks.begin() + insertAt,
                           std::make_move_iterator(block.begin()), std::make_move_iterator(block.end()));
    sequence.normalizeFolders();
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::removeFolder(ofxOceanodeTimelineSequence& sequence, const std::string& folderId, bool keepTracks) {
    const std::string removedId = folderId;
    const auto* folder = sequence.findTrack(removedId);
    if(folder == nullptr || !folder->isFolder) return false;
    const std::string outerParent = folder->parentId;
    if(keepTracks) {
        for(auto& track : sequence.tracks) if(track.parentId == removedId) track.parentId = outerParent;
    } else {
        // Innermost first, so every removal finds its track.
        std::vector<std::string> inside;
        for(const auto& track : sequence.tracks)
            if(track.id != removedId && sequence.isWithin(track.id, removedId)) inside.push_back(track.id);
        std::sort(inside.begin(), inside.end(), [&](const auto& a, const auto& b) {
            return sequence.depthOf(*sequence.findTrack(a)) > sequence.depthOf(*sequence.findTrack(b));
        });
        for(const auto& id : inside) removeTrack(sequence, id);
    }
    removeTrack(sequence, removedId);
    sequence.normalizeFolders();
    invalidateEvaluationIndexes();
    return true;
}

bool ofxOceanodeTimelineManager::setTrackMuted(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, bool muted) {
    auto* track = getTrack(sequence, trackId);
    // (A Marker Track plays nothing: no mute.)
    if(track == nullptr || track->isMarkerTrack || track->muted == muted) return false;
    track->muted = muted;
    refreshPlaybackEnablement();
    return true;
}

bool ofxOceanodeTimelineManager::setTrackLatencyOffset(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, float milliseconds) {
    auto* track = getTrack(sequence, trackId);
    const float clamped = ofClamp(milliseconds, -kMaxTrackLatencyOffsetMs, kMaxTrackLatencyOffsetMs);
    if(track == nullptr || track->latencyOffsetMs == clamped) return false;
    track->latencyOffsetMs = clamped;
    // Events already handed over carry the old offset: schedule them again.
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setTrackSolo(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, bool solo) {
    auto* track = getTrack(sequence, trackId);
    // (A Marker Track plays nothing: its solo would silence every other track.
    // A Mute Track's neither: it only silences.)
    if(track == nullptr || track->isMarkerTrack || track->isMuteTrack || track->isFxTrack) return false;
    // Setting it by hand replaces what a Toggle lane drove, until a lane
    // drives it again (on the engine playing the timeline).
    bool wasDriven = false;
    if(isEngine()) wasDriven = isPlayedSequence(sequence) && playback.drivenSolo.erase(PlayKey{0, trackId}) > 0;
    else if(auto* engine = enginePlaying(sequence)) wasDriven = engine->playback.drivenSolo.erase(PlayKey{0, trackId}) > 0;
    if(track->solo == solo && !wasDriven) return false;
    track->solo = solo;
    refreshPlaybackEnablement();
    return true;
}

bool ofxOceanodeTimelineManager::setLaneDrivesTrackSolo(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                      const std::string& laneId, bool drives) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr || lane->drivesTrackSolo == drives) return false;
    lane->drivesTrackSolo = drives;
    if(drives && container != nullptr) {
        if(isEngine()) applyLaneTrackSolos(playState().beatPosition);
        else if(auto* engine = syncedEnginePlaying(sequence)) engine->applyLaneTrackSolos(engine->playState().beatPosition);
    }
    refreshPlaybackEnablement();
    return true;
}

bool ofxOceanodeTimelineManager::setLaneTargetProbability(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                        const std::string& laneId, const std::string& parameterPath,
                                                        float probability) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr) return false;
    probability = ofClamp(probability, 0.0f, 1.0f);
    const auto it = lane->targetProbability.find(parameterPath);
    const float current = it == lane->targetProbability.end() ? 1.0f : it->second;
    if(current == probability) return false;
    if(probability >= 1.0f) lane->targetProbability.erase(it);
    else lane->targetProbability[parameterPath] = probability;
    refreshPlaybackEnablement();
    return true;
}

bool ofxOceanodeTimelineManager::applyLaneTrackSolos(double beat) {
    if(!isEngine()) return false; // playback state: an engine's, on its copy
    bool changed = false;
    // Mutes and solos set by hand are the user listening: a lane can't solo
    // a track they muted, or one their solo of another track leaves out.
    const bool handSolo = std::any_of(playedSequence.tracks.begin(), playedSequence.tracks.end(),
                                      [](const auto& track) { return track.solo; });
    for(auto& track : playedSequence.tracks) {
        if(track.isWaveTrack) continue;
        // Folders count: a solo set on a folder is the user's for all inside.
        const auto soloedByHand = [&](const ofxOceanodeTimelineTrack& at) {
            size_t steps = 0;
            for(const auto* t = &at; t != nullptr && steps <= playedSequence.tracks.size(); t = playedSequence.parentOf(*t), ++steps)
                if(t->solo) return true;
            return false;
        };
        if(isTrackMutedWithFolders(track) || (handSolo && !soloedByHand(track))) {
            const bool wasSoloed = isTrackSoloed(track);
            playback.drivenSolo.erase(PlayKey{0, track.id});
            if(isTrackSoloed(track) != wasSoloed) changed = true;
            continue;
        }
        bool driven = false, on = false;
        for(const auto& clip : track.clips) {
            if(clip.muted || !clipCoversBeat(clip, beat)) continue;
            for(const auto& lane : clip.lanes) {
                if(!lane.drivesTrackSolo || lane.type != ofxOceanodeTimelineLaneType::MultiGate ||
                   !laneAudible(clip, lane)) continue;
                driven = true;
                // A clip its chance roll left out rests: the solo is off.
                if(ofxOceanodeTimelineClipSilenced(&playedSequence, track, clip, playContext) || ofxOceanodeTimelineLaneChanceSilenced(lane, playContext) || lane.multiGateRows.empty() ||
                   !ofxOceanodeTimelineLaneCoversBeat(clip, lane, beat)) continue;
                const double sourceBeat = ofxOceanodeTimelineClipTime::timelineToSourceBeat(clip, beat);
                on = on || evaluateMultiGateRow(lane.multiGateRows.front(), sourceBeat, 0.0,
                    clip.repeatContent ? ofxOceanodeTimelineClipTime::sourceDuration(clip) : 0.0);
            }
        }
        if(!driven) continue;
        // Playback state, not the track's saved solo.
        if(isTrackSoloed(track) != on) changed = true;
        playback.drivenSolo[PlayKey{0, track.id}] = on;
    }
    return changed;
}

bool ofxOceanodeTimelineManager::setLaneMuted(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                            const std::string& laneId, bool muted) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr || lane->muted == muted) return false;
    lane->muted = muted;
    refreshPlaybackEnablement();
    return true;
}

bool ofxOceanodeTimelineManager::setLaneSolo(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                           const std::string& laneId, bool solo) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr || lane->solo == solo) return false;
    lane->solo = solo;
    refreshPlaybackEnablement();
    return true;
}

bool ofxOceanodeTimelineManager::setClipChance(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, float chance) {
    auto* clip = getClip(sequence, trackId, clipId);
    chance = ofClamp(chance, 0.0f, 1.0f);
    // (A Macro Morphing Track's clips always play.)
    if(const auto* track = getTrack(sequence, trackId); track != nullptr && track->isMorphTrack) chance = 1.0f;
    if(clip == nullptr || clip->chance == chance) return false;
    clip->chance = chance;
    // Set by hand, a linked clip follows no one any more; the clips that
    // follow this one take its chance (they share its roll).
    clip->chanceLink.clear();
    for(auto& other : sequence.tracks)
        for(auto& follower : other.clips)
            if(follower.chanceLink == clipId) follower.chance = chance;
    // The roll reads the clip's chance, so it changes now; follow the
    // transport's pass as the next update would.
    if(container != nullptr) playContext = playContextFor(container->getTransportState());
    refreshPlaybackEnablement();
    return true;
}

bool ofxOceanodeTimelineManager::setClipChanceLink(const std::string& trackId, const std::string& clipId, const std::string& leaderClipId) {
    return setClipChanceLink(editSequence(), trackId, clipId, leaderClipId);
}

bool ofxOceanodeTimelineManager::setClipChanceLink(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                   const std::string& clipId, const std::string& leaderClipId) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr || leaderClipId == clipId) return false;
    const ofxOceanodeTimelineClip* leader = nullptr;
    for(const auto& track : sequence.tracks)
        for(const auto& other : track.clips) if(!leaderClipId.empty() && other.id == leaderClipId) leader = &other;
    if(!leaderClipId.empty() && (leader == nullptr || !leader->chanceLink.empty())) return false;   // (no chains)
    if(clip->chanceLink == leaderClipId) return false;
    clip->chanceLink = leaderClipId;
    if(leader != nullptr) clip->chance = leader->chance;
    // Clips that followed this one follow its leader now (or roll on their own).
    for(auto& track : sequence.tracks)
        for(auto& other : track.clips)
            if(other.chanceLink == clipId) { other.chanceLink = leaderClipId; if(leader != nullptr) other.chance = leader->chance; }
    if(container != nullptr) playContext = playContextFor(container->getTransportState());
    refreshPlaybackEnablement();
    return true;
}

bool ofxOceanodeTimelineManager::setLaneChance(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
        const std::string& clipId, const std::string& laneId, float chance) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr || !std::isfinite(chance)) return false;
    chance = ofClamp(chance, 0.0f, 1.0f);
    if(lane->chance == chance) return false;
    lane->chance = chance;
    if(container != nullptr) playContext = playContextFor(container->getTransportState());
    refreshPlaybackEnablement();
    return true;
}

bool ofxOceanodeTimelineManager::setLaneChance(const std::string& trackId, const std::string& clipId,
        const std::string& laneId, float chance) {
    return setLaneChance(editSequence(), trackId, clipId, laneId, chance);
}

bool ofxOceanodeTimelineManager::setClipMuted(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId, bool muted) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr || clip->muted == muted) return false;
    clip->muted = muted;
    refreshPlaybackEnablement();
    return true;
}

int ofxOceanodeTimelineManager::getPattern(const TimelineRef& ref) {
    const auto* sequence = timelineFor(ref);
    return sequence == nullptr ? -1 : sequence->pattern;
}

bool ofxOceanodeTimelineManager::setPattern(const TimelineRef& ref, int pattern) {
    auto* sequence = timelineFor(ref);
    return sequence != nullptr && setPattern(*sequence, pattern);
}

bool ofxOceanodeTimelineManager::setPattern(ofxOceanodeTimelineSequence& sequence, int pattern) {
    pattern = std::clamp(pattern, 0, ofxOceanodeTimelineSequence::kMaxPatterns - 1);
    if(pattern == sequence.pattern) return false;
    // What the clips going aside hold in the engine, as removeClip lets go of it.
    if(auto* engine = enginePlaying(sequence)) {
        for(const auto& track : sequence.tracks)
            for(const auto& clip : track.clips) {
                engine->releaseWaveClipIfNeeded(track.id, clip.id);
                if(!clip.isStateCapture) continue;
                for(const auto& lane : clip.lanes)
                    for(const auto& bindingId : lane.bindingIds) {
                        engine->dropStateCaptureOverride(track.id, bindingId);
                        if(const auto* binding = getBinding(sequence, track.id, bindingId))
                            engine->stateCaptureLastAppliedValues.erase(absolutePathOf(sequence, binding->parameterPath));
                    }
            }
    }
    sequence.switchPattern(pattern);
    // Heard at once: the engines follow, release what no longer plays (the
    // old pattern's gates) and requeue.
    refreshPlaybackEnablement();
    return true;
}

void ofxOceanodeTimelineManager::refreshPlaybackEnablement() {
    invalidateEvaluationIndexes();
    if(!isEngine()) {
        // Heard at once, as before the next pass: each engine's copy
        // follows the change, and the engine releases what it no longer
        // plays (a muted lane's gates...).
        for(auto& player : players)
            if(player->engine != nullptr) {
                syncPlayer(*player);
                player->engine->refreshPlaybackEnablement();
            }
        return;
    }
    if(container != nullptr) {
        const auto transport = playState();
        collectActiveValues(playContext, transport.beatPosition, transport.isPlaying, false, activeAutomationValues);
        ++activeValuesRevision;
        updatePianoGateOwnership(transport.isPlaying);
    }
    // Correct queued events against the updated playback state.
    invalidateSchedule();
    applyAutomation();
}

namespace {
// Trim growing a clip's content: a step grid loops its own pattern through
// its content, so the added time would play the pattern again. The grid
// becomes one pattern as long as the new content: what played up to the old
// end (its repeats unrolled) stays, the added time is empty.
void extendGridLanesForTrim(ofxOceanodeTimelineClip& clip, double oldContent, double newContent) {
    if(newContent <= oldContent + 1e-9) return;
    for(auto& lane : clip.lanes) {
        const double cell = std::max(1.0 / 24.0, lane.beatsPerStep);
        if(lane.type == ofxOceanodeTimelineLaneType::Step) {
            const double period = std::max(cell, lane.stepCount * cell);
            if(period >= newContent - 1e-9) continue;
            const int cells = std::max(1, static_cast<int>(std::ceil(newContent / cell - 1e-9)));
            const double newPeriod = cells * cell;
            std::vector<ofxOceanodeTimelineStep> steps;
            for(double base = 0.0; base < oldContent - 1e-9; base += period)
                for(const auto& step : lane.step.steps) {
                    if(step.startBeat >= period - 1e-9) continue;
                    const double start = base + std::max(0.0, step.startBeat);
                    if(base > 0.0 && start >= oldContent - 1e-9) continue;
                    auto piece = step;
                    piece.startBeat = start;
                    if(base > 0.0 && step.durationBeats > 1e-9)
                        piece.durationBeats = std::min(step.durationBeats, oldContent - start);
                    steps.push_back(piece);
                }
            // Hits hidden past the pattern stay hidden past the new one.
            for(const auto& step : lane.step.steps)
                if(step.startBeat >= newPeriod - 1e-9) steps.push_back(step);
            lane.step.steps = std::move(steps);
            lane.step.sortSteps();
            lane.stepCount = cells;
        } else if(lane.type == ofxOceanodeTimelineLaneType::MultiSlider) {
            const int count = std::max(1, lane.stepCount);
            if(count * cell >= newContent - 1e-9) continue;
            const int cells = std::max(1, static_cast<int>(std::ceil(newContent / cell - 1e-9)));
            const int played = std::max(count, static_cast<int>(std::ceil(oldContent / cell - 1e-9)));
            std::vector<float> values(static_cast<size_t>(cells), 0.0f);
            for(int i = 0; i < std::min(cells, played); ++i) {
                const size_t index = static_cast<size_t>(i % count);
                values[static_cast<size_t>(i)] = index < lane.multiSliderValues.size() ? lane.multiSliderValues[index] : 0.0f;
            }
            lane.multiSliderValues = std::move(values);
            lane.stepCount = cells;
        } else if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid) {
            const double length = std::min(newContent, ofxOceanodeTimelineDrumGrid::kMaxLength);
            for(auto& row : lane.drumRows) {
                const double period = std::max(ofxOceanodeTimelineDrumGrid::kMinLength, row.length);
                if(period >= length - 1e-9) continue;
                std::vector<ofxOceanodeTimelineDrumStep> steps;
                for(double base = 0.0; base < oldContent - 1e-9; base += period)
                    for(const auto& step : row.steps) {
                        if(ofxOceanodeTimelineDrumGrid::stepHidden(row, step)) continue;
                        const double at = base + step.beat;
                        if(at >= length - 1e-9 || (base > 0.0 && at >= oldContent - 1e-9)) continue;
                        auto copy = step;
                        copy.beat = at;
                        steps.push_back(copy);
                    }
                for(const auto& step : row.steps)
                    if(step.beat >= length - 1e-9) steps.push_back(step);
                row.steps = std::move(steps);
                row.length = length;
                ofxOceanodeTimelineDrumGrid::normalizeRow(row);
            }
        }
    }
}
} // namespace

namespace {
// Stretch scales the clip as it plays now (longer = slower), keeping
// what it shows and its repeats; it never refits the whole source,
// which sped up a clip showing less than its content (a macro clip
// over part of its macro's timeline). The clip already has its new length:
// source, ratio and previousDuration are what it had before.
void stretchClipContent(ofxOceanodeTimelineManager& manager, ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                        ofxOceanodeTimelineClip& clip, double source, double ratio, double previousDuration) {
    const double scale = clip.durationBeats / previousDuration;
    clip.contentStretch = std::max(1.0 / 1024.0, ratio * scale);
    manager.setClipContentDuration(sequence, trackId, clip.id, source, clip.repeatContent);
    // Lanes' in and out points stretch with what they frame.
    for(auto& lane : clip.lanes) {
        lane.windowInBeats *= scale;
        if(lane.windowOutBeats >= 0.0) lane.windowOutBeats *= scale;
    }
}
} // namespace

namespace {
// ---- Hiding and showing a clip's start --------------------------------------
// A Trim of a clip's start takes the content before the new start out of the
// clip's lanes and keeps it (ofxOceanodeTimelineClip::hiddenStart). Each
// helper comes as a pair: hide...Start cuts at source beat `cut` (the lane
// keeps what follows, moved to start at 0; `head` what was before), and
// join...Start puts a head `length` beats long back in front. A join undoes
// its hide exactly while the content at the cut is still as the hide left it.

// A curve: the points before the cut go to the head, with one tension per
// point (the last is the tension of the segment the cut went through). When
// the curve had no point on the cut, the lane gets one there (the value the
// curve had); when it had, the head ends on a copy of it.
void hideCurveStart(ofxOceanodeTimelineLane& curve, ofxOceanodeTimelineLane& head, double cut) {
    head.curvePoints.clear();
    head.curveTensions.clear();
    auto& points = curve.curvePoints;
    auto& tensions = curve.curveTensions;
    if(points.empty() || curve.curveInterpolation == "Value") return;
    const size_t count = points.size();
    tensions.resize(count - 1); // one per segment (a missing one is neutral)
    size_t k = 0;
    while(k < count && points[k].beat < cut - kEpsilon) ++k;
    if(k == 0) {
        for(auto& point : points) point.beat -= cut;
        return;
    }
    const bool pointOnCut = k < count && points[k].beat <= cut + kEpsilon;
    head.curvePoints.assign(points.begin(), points.begin() + static_cast<std::ptrdiff_t>(k));
    const size_t headTensions = std::min(k, tensions.size());
    head.curveTensions.assign(tensions.begin(), tensions.begin() + static_cast<std::ptrdiff_t>(headTensions));
    head.curveTensions.resize(k);
    std::vector<ofxOceanodeTimelineCurvePoint> rest;
    std::vector<ofxOceanodeTimelineCurveTension> restTensions;
    if(pointOnCut) {
        head.curvePoints.push_back(points[k]);
    } else {
        const float value = ofxOceanodeTimelineCurve::valueAtBeat(points, tensions, curve.curveInterpolation, cut, points.front().value);
        rest.push_back({cut, value});
        if(k < count)
            restTensions.push_back(ofxOceanodeTimelineCurve::fitSegmentShape(points, tensions, curve.curveInterpolation, cut, points[k].beat));
    }
    rest.insert(rest.end(), points.begin() + static_cast<std::ptrdiff_t>(k), points.end());
    restTensions.insert(restTensions.end(), tensions.begin() + static_cast<std::ptrdiff_t>(headTensions), tensions.end());
    for(auto& point : rest) point.beat -= cut;
    points = std::move(rest);
    tensions = std::move(restTensions);
    tensions.resize(points.empty() ? 0 : points.size() - 1);
}

void joinCurveStart(ofxOceanodeTimelineLane& curve, const ofxOceanodeTimelineLane& head, double length) {
    auto& points = curve.curvePoints;
    auto& tensions = curve.curveTensions;
    for(auto& point : points) point.beat += length;
    if(head.curvePoints.empty() || curve.curveInterpolation == "Value") return;
    tensions.resize(points.empty() ? 0 : points.size() - 1);
    auto headPoints = head.curvePoints;
    auto headTensions = head.curveTensions;
    const bool startsOnCut = !points.empty() && points.front().beat <= length + kEpsilon;
    if(headPoints.back().beat >= length - kEpsilon) {
        // The curve had a point on the cut: the head ends on its copy.
        headTensions.resize(headPoints.size() - 1);
        if(startsOnCut) headPoints.pop_back();              // the lane still has the point itself
        else if(!points.empty()) headTensions.push_back({}); // it was moved away: the copy stands in
    } else {
        headTensions.resize(headPoints.size());
        if(startsOnCut) {
            // The point the cut added goes, when the curve from the head's
            // last point to the next one still passes through it.
            std::vector<ofxOceanodeTimelineCurvePoint> span{headPoints.back()};
            std::vector<ofxOceanodeTimelineCurveTension> spanTension;
            if(points.size() > 1) {
                span.push_back(points[1]);
                spanTension.push_back(headTensions.back());
            }
            const float expected = ofxOceanodeTimelineCurve::valueAtBeat(span, spanTension, curve.curveInterpolation, length, span.front().value);
            if(std::abs(points.front().value - expected) <= 1e-4f) {
                points.erase(points.begin());
                if(!tensions.empty()) tensions.erase(tensions.begin());
            }
        }
    }
    headPoints.insert(headPoints.end(), points.begin(), points.end());
    headTensions.insert(headTensions.end(), tensions.begin(), tensions.end());
    points = std::move(headPoints);
    tensions = std::move(headTensions);
    tensions.resize(points.empty() ? 0 : points.size() - 1);
}

// Whether a part left in the lane can be the rest of an event of the head.
inline bool sameEventKey(const ofxOceanodeTimelinePianoNote& a, const ofxOceanodeTimelinePianoNote& b) { return a.pitch == b.pitch; }
template<typename Event> bool sameEventKey(const Event&, const Event&) { return true; }

// Events (notes, blocks): the head keeps, as written, those that start
// before the cut; one that goes on past it leaves that part in the lane.
template<typename Event>
void hideEventsStart(std::vector<Event>& events, std::vector<Event>& head, double cut) {
    head.clear();
    std::vector<Event> rest;
    for(const auto& event : events) {
        if(event.startBeat >= cut - 1e-6) {
            rest.push_back(event);
            rest.back().startBeat = std::max(0.0, event.startBeat - cut);
            continue;
        }
        head.push_back(event);
        const double end = event.startBeat + event.durationBeats;
        if(end <= cut + 1e-6) continue;
        Event piece = event;
        piece.startBeat = 0.0;
        piece.durationBeats = end - cut;
        rest.push_back(piece);
    }
    events = std::move(rest);
}

template<typename Event>
void joinEventsStart(std::vector<Event>& events, const std::vector<Event>& head, double length) {
    std::vector<Event> joined;
    std::vector<uint8_t> used(events.size(), 0);
    for(const auto& original : head) {
        const double end = original.startBeat + original.durationBeats;
        if(end <= length + 1e-6) {
            joined.push_back(original);
            continue;
        }
        // It went on past the cut: with the part left in the lane, when that
        // is still as the cut left it, it is one event again (the part's own
        // other values kept); else only its part in the head comes back.
        size_t match = events.size();
        for(size_t i = 0; i < events.size() && match == events.size(); ++i)
            if(!used[i] && std::abs(events[i].startBeat) <= 1e-6 &&
               std::abs(events[i].durationBeats - (end - length)) <= 1e-6 && sameEventKey(events[i], original)) match = i;
        if(match < events.size()) {
            used[match] = 1;
            Event whole = events[match];
            whole.startBeat = original.startBeat;
            whole.durationBeats = original.durationBeats;
            joined.push_back(whole);
        } else {
            Event piece = original;
            piece.durationBeats = length - original.startBeat;
            joined.push_back(piece);
        }
    }
    for(size_t i = 0; i < events.size(); ++i) {
        if(used[i]) continue;
        joined.push_back(events[i]);
        joined.back().startBeat += length;
    }
    std::stable_sort(joined.begin(), joined.end(), [](const auto& a, const auto& b) { return a.startBeat < b.startBeat; });
    events = std::move(joined);
}

// Pattern lanes (Step, Multi Slider, Drum Grid) repeat their pattern inside
// the content: the pattern turns to start that far into it, as at a cut
// (cutClipContent), and turns back. A step the turn splits in two is kept
// whole in the head's steps, to be one step again.
void hideGridStart(ofxOceanodeTimelineLane& lane, ofxOceanodeTimelineLane& head, double cut) {
    const double cell = std::max(1.0 / 24.0, lane.beatsPerStep);
    const double pattern = std::max(cell, lane.stepCount * cell);
    const double shift = positiveModulo(cut, pattern);
    head.step.steps.clear();
    if(!lane.step.steps.empty() && shift > kEpsilon) {
        const auto steps = lane.step.steps;
        lane.step.steps.clear();
        for(const auto& step : steps) {
            const double duration = step.durationBeats > kEpsilon ? step.durationBeats : cell;
            const double start = step.startBeat;
            const double end = start + duration;
            auto addStep = [&](double s, double d, bool whole) {
                if(d <= 1e-6) return;
                auto piece = step;
                piece.startBeat = s;
                if(!whole) piece.durationBeats = d; // a whole step keeps "one cell" (0) as is
                lane.step.steps.push_back(piece);
            };
            if(start >= shift - kEpsilon) addStep(start - shift, duration, true);
            else if(end > shift + kEpsilon) {
                addStep(0.0, end - shift, false);
                addStep(start - shift + pattern, shift - start, false);
                head.step.steps.push_back(step);
            } else addStep(start - shift + pattern, duration, true);
        }
        lane.step.sortSteps();
    }
    if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid && cut > kEpsilon) {
        for(auto& row : lane.drumRows) {
            const double rowShift = positiveModulo(cut, row.length);
            for(auto& step : row.steps)
                if(!ofxOceanodeTimelineDrumGrid::stepHidden(row, step)) step.beat = positiveModulo(step.beat - rowShift, row.length);
            ofxOceanodeTimelineDrumGrid::normalizeRow(row);
        }
    }
    if(lane.type == ofxOceanodeTimelineLaneType::MultiSlider && !lane.multiSliderValues.empty()) {
        const int count = static_cast<int>(lane.multiSliderValues.size());
        const int shiftCells = static_cast<int>(std::llround(shift / cell)) % std::max(1, count);
        std::rotate(lane.multiSliderValues.begin(), lane.multiSliderValues.begin() + shiftCells, lane.multiSliderValues.end());
    }
}

void joinGridStart(ofxOceanodeTimelineLane& lane, const ofxOceanodeTimelineLane& head, double length) {
    const double cell = std::max(1.0 / 24.0, lane.beatsPerStep);
    const double pattern = std::max(cell, lane.stepCount * cell);
    const double shift = positiveModulo(length, pattern);
    auto& steps = lane.step.steps;
    if(!steps.empty() && shift > kEpsilon) {
        for(auto& step : steps) {
            // (The steps the turn had moved to the pattern's end come back to its start.)
            const bool wrapped = step.startBeat >= pattern - shift - kEpsilon && step.startBeat < pattern - kEpsilon;
            step.startBeat = std::max(0.0, step.startBeat + shift - (wrapped ? pattern : 0.0));
        }
        for(const auto& original : head.step.steps) {
            const double duration = original.durationBeats > kEpsilon ? original.durationBeats : cell;
            const double end = original.startBeat + duration;
            size_t first = steps.size(), second = steps.size();
            for(size_t i = 0; i < steps.size(); ++i) {
                if(first == steps.size() && std::abs(steps[i].startBeat - original.startBeat) <= 1e-6 &&
                   std::abs(steps[i].durationBeats - (shift - original.startBeat)) <= 1e-6) first = i;
                else if(second == steps.size() && std::abs(steps[i].startBeat - shift) <= 1e-6 &&
                        std::abs(steps[i].durationBeats - (end - shift)) <= 1e-6) second = i;
            }
            if(first == steps.size() || second == steps.size()) continue;
            steps[first].durationBeats = original.durationBeats;
            steps.erase(steps.begin() + static_cast<std::ptrdiff_t>(second));
        }
        lane.step.sortSteps();
    }
    if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid && length > kEpsilon) {
        for(auto& row : lane.drumRows) {
            const double rowShift = positiveModulo(length, row.length);
            for(auto& step : row.steps)
                if(!ofxOceanodeTimelineDrumGrid::stepHidden(row, step)) step.beat = positiveModulo(step.beat + rowShift, row.length);
            ofxOceanodeTimelineDrumGrid::normalizeRow(row);
        }
    }
    if(lane.type == ofxOceanodeTimelineLaneType::MultiSlider && !lane.multiSliderValues.empty()) {
        const int count = static_cast<int>(lane.multiSliderValues.size());
        const int shiftCells = static_cast<int>(std::llround(shift / cell)) % std::max(1, count);
        std::rotate(lane.multiSliderValues.begin(), lane.multiSliderValues.end() - shiftCells, lane.multiSliderValues.end());
    }
}

// An LFO restarts its phase at the start of its content: the cycles it ran
// over the hidden part go into (and come back out of) its phase offset.
void shiftLfoPhase(ofxOceanodeTimelineLane& lane, double cycles, bool forward) {
    const float phase = static_cast<float>(cycles - std::floor(cycles));
    auto wrap = [&](float value) { float v = forward ? value + phase : value - phase; return v - std::floor(v); };
    for(auto& control : lane.lfoControls) {
        if(control.lfoParameter != "phaseOffset") continue;
        if(control.curveInterpolation == "Value") control.lfoValue = wrap(control.lfoValue);
        else for(auto& point : control.curvePoints) point.value = wrap(point.value);
    }
}

// ---- A Wave clip's slice ----------------------------------------------------
// The slice is [waveSourceStartBeat, + contentDurationBeats) of the file. An
// edge of the clip plays one end of it: the start plays the low end (the high
// one when the clip is reversed). Moves that end by sourceDelta beats (more
// than 0 hides sound, less shows it, as far as the file goes). Returns what
// it moved by.
double moveWaveSliceEnd(ofxOceanodeTimelineClip& clip, bool clipStart, double sourceDelta) {
    const double minimum = 1.0 / 24.0;
    double& sliceStart = clip.waveSourceStartBeat;
    double& sliceLength = clip.contentDurationBeats;
    sourceDelta = std::min(sourceDelta, sliceLength - minimum);
    if(clipStart != clip.waveReverse) {
        sourceDelta = std::max(sourceDelta, -std::max(0.0, sliceStart));
        sliceStart += sourceDelta;
    } else if(clip.waveFileDurationBeats > 0.0) {
        sourceDelta = std::max(sourceDelta, -std::max(0.0, clip.waveFileDurationBeats - sliceStart - sliceLength));
    }
    sliceLength -= sourceDelta;
    return sourceDelta;
}

// resizeClipEnd for a Wave clip. source and stretch are the clip's before the
// edit (its slice length and its timeline beats per source beat). (Trim comes
// here for a clip that shows no repeats: one that does keeps them.)
void resizeWaveClipEnd(ofxOceanodeTimelineClip& clip, double duration, ofxOceanodeTimelineEndEdit operation,
                       double source, double stretch, double previousDuration) {
    if(operation == ofxOceanodeTimelineEndEdit::Repeat) {
        // The slice loops at the speed it plays at now.
        if(!clip.repeatContent) {
            clip.contentStretch = stretch;
            clip.contentOffsetBeats = 0.0;
            clip.repeatContent = true;
        }
        clip.durationBeats = duration;
    } else if(operation == ofxOceanodeTimelineEndEdit::Trim) {
        // The speed stays: the end shows more or less of the file.
        // (One set to loop that shows a single pass or less: a one-shot.)
        clip.repeatContent = false;
        const double moved = moveWaveSliceEnd(clip, false, source - duration / stretch);
        clip.durationBeats = std::max(1.0 / 24.0, (source - moved) * stretch);
    } else {
        // The slice (every repeat of it) over the new length: its speed changes.
        if(clip.repeatContent) clip.contentStretch = std::max(1.0 / 1024.0, stretch * duration / previousDuration);
        clip.durationBeats = duration;
    }
    normalizeWaveClipMapping(clip);
}
} // namespace

void ofxOceanodeTimelineManager::hideClipStart(ofxOceanodeTimelineClip& clip, double sourceBeats) const {
    const double content = ofxOceanodeTimelineClipTime::sourceDuration(clip);
    const double cut = std::min(sourceBeats, content - 1.0 / 24.0);
    if(!(cut > 1e-9)) return;
    const double stretch = ofxOceanodeTimelineClipTime::effectiveStretch(clip);
    const double moved = cut * stretch;
    // The head starts as a copy: each lane keeps its settings and, below,
    // only the content before the cut.
    auto head = std::make_shared<ofxOceanodeTimelineClip>(clip);
    head->hiddenStart.reset();
    head->startBeat = 0.0;
    head->contentDurationBeats = cut;
    head->durationBeats = moved;
    head->repeatContent = false;
    head->contentOffsetBeats = 0.0;
    head->contentStretch = stretch;
    for(size_t index = 0; index < clip.lanes.size() && index < head->lanes.size(); ++index) {
        auto& lane = clip.lanes[index];
        auto& headLane = head->lanes[index];
        if(lane.type == ofxOceanodeTimelineLaneType::Curve || ofxOceanodeTimelineIsHeldValueLane(lane.type))
            hideCurveStart(lane, headLane, cut);
        for(size_t curve = 0; curve < lane.multiCurves.size() && curve < headLane.multiCurves.size(); ++curve)
            hideCurveStart(lane.multiCurves[curve], headLane.multiCurves[curve], cut);
        if(!lane.pianoChanceCurve.empty() && !headLane.pianoChanceCurve.empty())
            hideCurveStart(lane.pianoChanceCurve.front(), headLane.pianoChanceCurve.front(), cut);
        if(ofxOceanodeTimelineIsLfoLane(lane.type)) {
            const double cycles = ofxOceanodeTimelineLfo::cyclesAt(lane, cut);
            for(size_t control = 0; control < lane.lfoControls.size() && control < headLane.lfoControls.size(); ++control)
                hideCurveStart(lane.lfoControls[control], headLane.lfoControls[control], cut);
            shiftLfoPhase(lane, cycles, true);
        }
        hideEventsStart(lane.pianoNotes, headLane.pianoNotes, cut);
        hideEventsStart(lane.pianoSourceNotes, headLane.pianoSourceNotes, cut);
        for(size_t curve = 0; curve < lane.pianoToolCurves.size() && curve < headLane.pianoToolCurves.size(); ++curve)
            hideCurveStart(lane.pianoToolCurves[curve], headLane.pianoToolCurves[curve], cut);
        for(size_t row = 0; row < lane.multiValueRows.size() && row < headLane.multiValueRows.size(); ++row)
            hideEventsStart(lane.multiValueRows[row], headLane.multiValueRows[row], cut);
        for(size_t row = 0; row < lane.multiGateRows.size() && row < headLane.multiGateRows.size(); ++row)
            hideEventsStart(lane.multiGateRows[row], headLane.multiGateRows[row], cut);
        hideGridStart(lane, headLane, cut);
        // In and out points stay where they are on the timeline (the head's
        // lane keeps them as they were, counted from the old start).
        if(ofxOceanodeTimelineLaneHasWindow(lane)) {
            lane.windowInBeats = std::max(0.0, lane.windowInBeats - moved);
            if(lane.windowOutBeats >= 0.0) lane.windowOutBeats = std::max(0.0, lane.windowOutBeats - moved);
        }
    }
    // A Global Track's keyframes before the cut.
    if(!clip.globalKeyframes.empty()) {
        head->globalKeyframes.clear();
        std::vector<ofxOceanodeTimelineGlobalKeyframe> rest;
        for(const auto& keyframe : clip.globalKeyframes) {
            if(keyframe.beat < cut - kEpsilon) {
                head->globalKeyframes.push_back(keyframe);
                continue;
            }
            rest.push_back(keyframe);
            rest.back().beat = std::max(0.0, keyframe.beat - cut);
        }
        clip.globalKeyframes = std::move(rest);
    }
    clip.contentDurationBeats = content - cut;
    clip.durationBeats = std::max(1.0 / 24.0, clip.durationBeats - moved);
    clip.contentStretch = stretch;
    clip.hiddenStart = std::move(head);
}

void ofxOceanodeTimelineManager::joinHiddenStart(ofxOceanodeTimelineClip& clip) const {
    const std::shared_ptr<const ofxOceanodeTimelineClip> head = clip.hiddenStart;
    clip.hiddenStart.reset();
    if(head == nullptr) return;
    const double length = head->contentDurationBeats;
    if(!(length > 1e-9)) return;
    const double stretch = ofxOceanodeTimelineClipTime::effectiveStretch(clip);
    const double moved = length * stretch;
    // A lane made since the hide has no part in the head: its content just
    // moves on, as when a clip's start is extended with empty time.
    const ofxOceanodeTimelineLane none{};
    const std::vector<ofxOceanodeTimelineValueRegion> noValues;
    const std::vector<ofxOceanodeTimelineGateRegion> noGates;
    // A copy of the clip (duplicated, pasted, imported) has new lane ids and
    // the head of the one it was copied from: its lanes match by position.
    const bool copied = std::none_of(head->lanes.begin(), head->lanes.end(), [&](const auto& other) {
        return std::any_of(clip.lanes.begin(), clip.lanes.end(), [&](const auto& lane) { return lane.id == other.id; });
    });
    for(size_t laneIndex = 0; laneIndex < clip.lanes.size(); ++laneIndex) {
        auto& lane = clip.lanes[laneIndex];
        auto found = std::find_if(head->lanes.begin(), head->lanes.end(), [&](const auto& other) {
            return other.id == lane.id && other.type == lane.type;
        });
        if(found == head->lanes.end() && copied && laneIndex < head->lanes.size() && head->lanes[laneIndex].type == lane.type)
            found = head->lanes.begin() + static_cast<std::ptrdiff_t>(laneIndex);
        const bool known = found != head->lanes.end();
        const ofxOceanodeTimelineLane& headLane = known ? *found : none;
        auto headCurve = [&](const std::vector<ofxOceanodeTimelineLane>& curves, size_t index) -> const ofxOceanodeTimelineLane& {
            return index < curves.size() ? curves[index] : none;
        };
        if(lane.type == ofxOceanodeTimelineLaneType::Curve || ofxOceanodeTimelineIsHeldValueLane(lane.type))
            joinCurveStart(lane, headLane, length);
        for(size_t curve = 0; curve < lane.multiCurves.size(); ++curve)
            joinCurveStart(lane.multiCurves[curve], headCurve(headLane.multiCurves, curve), length);
        if(!lane.pianoChanceCurve.empty())
            joinCurveStart(lane.pianoChanceCurve.front(), headCurve(headLane.pianoChanceCurve, 0), length);
        if(ofxOceanodeTimelineIsLfoLane(lane.type)) {
            // Every control but the phase offset first: the cycles run over
            // the head are read from them.
            auto headControl = [&](size_t index) -> const ofxOceanodeTimelineLane& {
                const auto& control = headCurve(headLane.lfoControls, index);
                return control.lfoParameter == lane.lfoControls[index].lfoParameter ? control : none;
            };
            for(size_t control = 0; control < lane.lfoControls.size(); ++control)
                if(lane.lfoControls[control].lfoParameter != "phaseOffset")
                    joinCurveStart(lane.lfoControls[control], headControl(control), length);
            shiftLfoPhase(lane, ofxOceanodeTimelineLfo::cyclesAt(lane, length), false);
            for(size_t control = 0; control < lane.lfoControls.size(); ++control)
                if(lane.lfoControls[control].lfoParameter == "phaseOffset")
                    joinCurveStart(lane.lfoControls[control], headControl(control), length);
        }
        joinEventsStart(lane.pianoNotes, headLane.pianoNotes, length);
        joinEventsStart(lane.pianoSourceNotes, headLane.pianoSourceNotes, length);
        for(size_t curve = 0; curve < lane.pianoToolCurves.size(); ++curve)
            joinCurveStart(lane.pianoToolCurves[curve], headCurve(headLane.pianoToolCurves, curve), length);
        for(size_t row = 0; row < lane.multiValueRows.size(); ++row)
            joinEventsStart(lane.multiValueRows[row],
                            row < headLane.multiValueRows.size() ? headLane.multiValueRows[row] : noValues, length);
        for(size_t row = 0; row < lane.multiGateRows.size(); ++row)
            joinEventsStart(lane.multiGateRows[row],
                            row < headLane.multiGateRows.size() ? headLane.multiGateRows[row] : noGates, length);
        if(known) joinGridStart(lane, headLane, length);
        // In and out points: as they were before the hide when it is what
        // set them; else they stay where they are on the timeline.
        if(known && ofxOceanodeTimelineLaneHasWindow(headLane)) {
            const double hiddenIn = std::max(0.0, headLane.windowInBeats - moved);
            lane.windowInBeats = std::abs(lane.windowInBeats - hiddenIn) <= 1e-9 ? headLane.windowInBeats
                : lane.windowInBeats > 1e-9 ? lane.windowInBeats + moved : lane.windowInBeats;
            if(lane.windowOutBeats >= 0.0) {
                const double hiddenOut = headLane.windowOutBeats >= 0.0 ? std::max(0.0, headLane.windowOutBeats - moved) : -1.0;
                lane.windowOutBeats = std::abs(lane.windowOutBeats - hiddenOut) <= 1e-9 ? headLane.windowOutBeats
                    : lane.windowOutBeats + moved;
            }
        } else if(ofxOceanodeTimelineLaneHasWindow(lane)) {
            if(lane.windowInBeats > 1e-9) lane.windowInBeats += moved;
            if(lane.windowOutBeats >= 0.0) lane.windowOutBeats += moved;
        }
    }
    if(!clip.globalKeyframes.empty() || !head->globalKeyframes.empty()) {
        auto keyframes = head->globalKeyframes;
        for(const auto& keyframe : clip.globalKeyframes) {
            keyframes.push_back(keyframe);
            keyframes.back().beat += length;
        }
        clip.globalKeyframes = std::move(keyframes);
    }
    clip.contentDurationBeats = ofxOceanodeTimelineClipTime::sourceDuration(clip) + length;
    clip.durationBeats += moved;
    clip.contentStretch = stretch;
}

bool ofxOceanodeTimelineManager::stretchClipStart(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                  double newStartBeat) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr || !std::isfinite(newStartBeat)) return false;
    const double source = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
    const double ratio = ofxOceanodeTimelineClipTime::effectiveStretch(*clip);
    const double previousDuration = std::max(1.0 / 24.0, clip->durationBeats);
    // The end stays where it is: the content, laid from the start, scales
    // about it.
    const double end = clip->startBeat + clip->durationBeats;
    newStartBeat = std::max(0.0, std::min(newStartBeat, end - 1.0 / 24.0));
    // (A Macro Morphing Track may hold the clip back for its neighbours.)
    if(!setClipTiming(sequence, trackId, clipId, newStartBeat, end - newStartBeat)) return false;
    const auto* track = getTrack(sequence, trackId);
    // Audio stretches its whole slice (setClipTiming has done it), or every
    // repeat of a looping one.
    if(track == nullptr || !track->isWaveTrack) stretchClipContent(*this, sequence, trackId, *clip, source, ratio, previousDuration);
    else if(clip->repeatContent) clip->contentStretch = std::max(1.0 / 1024.0, ratio * clip->durationBeats / previousDuration);
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::stretchClipStart(const std::string& trackId, const std::string& clipId, double newStartBeat) {
    return stretchClipStart(editSequence(), trackId, clipId, newStartBeat);
}

bool ofxOceanodeTimelineManager::resizeClipStart(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                 double newStartBeat, ofxOceanodeTimelineEndEdit operation) {
    if(operation == ofxOceanodeTimelineEndEdit::Stretch) return stretchClipStart(sequence, trackId, clipId, newStartBeat);
    auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || clip == nullptr || !std::isfinite(newStartBeat)) return false;
    // A Macro Morphing Track holds its clips to its overlap rules, and they
    // have no content of their own: they grow and shrink by repeats.
    if(track->isMorphTrack) return trimClipStart(sequence, trackId, clipId, newStartBeat);
    // A macro clip's content is its macro's timeline, which a trim cannot
    // take out of it: its start moves through that timeline, as with Repeat.
    // And a clip that shows repeats keeps them: Trim shows more or fewer.
    if(track->isMacroTrack() || ofxOceanodeTimelineClipTime::showsRepeats(*clip)) operation = ofxOceanodeTimelineEndEdit::Repeat;
    const double minimum = 1.0 / 24.0;
    const double end = clip->startBeat + clip->durationBeats;
    newStartBeat = std::max(0.0, std::min(newStartBeat, end - minimum));
    if(std::abs(newStartBeat - clip->startBeat) <= 1e-9) return false;
    const double ratio = ofxOceanodeTimelineClipTime::effectiveStretch(*clip);

    if(operation == ofxOceanodeTimelineEndEdit::Repeat) {
        // The content keeps playing where it is: the clip starts earlier or
        // later in its cycle.
        if(!clip->repeatContent) {
            clip->contentStretch = ratio;
            clip->repeatContent = true;
        }
        const double source = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
        double offset = positiveModulo(ofxOceanodeTimelineClipTime::contentOffset(*clip) + (newStartBeat - clip->startBeat) / ratio, source);
        if(offset >= source - 1e-9) offset = 0.0;
        clip->contentOffsetBeats = offset;
        clip->startBeat = newStartBeat;
        clip->durationBeats = end - newStartBeat;
        if(track->isWaveTrack) normalizeWaveClipMapping(*clip);
    } else if(track->isWaveTrack) {
        // The speed stays: the start shows more or less of the file.
        // (One set to loop that shows a single pass or less: a one-shot.)
        clip->repeatContent = false;
        const double moved = moveWaveSliceEnd(*clip, true, (newStartBeat - clip->startBeat) / ratio);
        clip->startBeat = std::max(0.0, clip->startBeat + moved * ratio);
        clip->durationBeats = std::max(minimum, end - clip->startBeat);
        normalizeWaveClipMapping(*clip);
    } else {
        // (Content turned inside the clip is laid from where it plays first.)
        bakeContentOffset(*clip);
        // A clip set to repeat that shows a single pass or less has no
        // repeats to keep: a one-shot of what it shows, as the end's Trim
        // makes it (the rest of its content stays beyond its end).
        if(clip->repeatContent) {
            const double source = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
            setClipContentDuration(sequence, trackId, clipId, clip->durationBeats / ratio, false);
            extendGridLanesForTrim(*clip, source, ofxOceanodeTimelineClipTime::sourceDuration(*clip));
        }
        clip->contentStretch = ratio;
        const double hidden = clip->hiddenStart != nullptr ? std::max(0.0, clip->hiddenStart->contentDurationBeats) : 0.0;
        // Source beats hidden once the start is where it is asked to be.
        const double target = hidden + (newStartBeat - clip->startBeat) / ratio;
        // From the whole content each time: what was hidden comes back, then
        // what is to be hidden goes.
        joinHiddenStart(*clip);
        clip->startBeat = std::max(0.0, end - clip->durationBeats);
        if(target > 1e-9) {
            hideClipStart(*clip, target);
            clip->startBeat = std::max(0.0, end - clip->durationBeats);
        } else if(target < -1e-9) {
            // Out past everything hidden: empty time (whole cells of a grid lane).
            extendClipStart(sequence, trackId, clipId, newStartBeat);
            clip = getClip(sequence, trackId, clipId);
            if(clip == nullptr) return false;
        }
    }
    std::sort(track->clips.begin(), track->clips.end(), [](const auto& a, const auto& b) {
        if(std::abs(a.startBeat - b.startBeat) > 1e-9) return a.startBeat < b.startBeat;
        return a.id < b.id;
    });
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::resizeClipStart(const std::string& trackId, const std::string& clipId, double newStartBeat,
                                                 ofxOceanodeTimelineEndEdit operation) {
    return resizeClipStart(editSequence(), trackId, clipId, newStartBeat, operation);
}

bool ofxOceanodeTimelineManager::resizeClipEnd(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                               double duration, ofxOceanodeTimelineEndEdit operation) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr || !std::isfinite(duration)) return false;
    const double source = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
    const double ratio = ofxOceanodeTimelineClipTime::effectiveStretch(*clip);
    const double previousDuration = std::max(1.0 / 24.0, clip->durationBeats);
    duration = std::max(1.0 / 24.0, duration);
    // A clip that shows repeats keeps them: Trim shows more or fewer. (One
    // set to repeat that shows a single pass or less has none to keep.)
    if(operation == ofxOceanodeTimelineEndEdit::Trim && ofxOceanodeTimelineClipTime::showsRepeats(*clip))
        operation = ofxOceanodeTimelineEndEdit::Repeat;
    const auto* track = getTrack(sequence, trackId);
    if(track != nullptr && track->isWaveTrack) {
        // Audio: the slice of the file is what the three tools change.
        resizeWaveClipEnd(*clip, duration, operation, source, ratio, previousDuration);
        invalidateEvaluationIndexes();
        invalidateSchedule();
        return true;
    }
    if(!setClipTiming(sequence, trackId, clipId, clip->startBeat, duration)) return false;
    // (A Macro Morphing Track may have held the end back for the clip's neighbours.)
    if(track != nullptr && track->isMorphTrack) duration = clip->durationBeats;
    if(operation == ofxOceanodeTimelineEndEdit::Repeat) {
        clip->contentStretch = ratio;
        setClipContentDuration(sequence, trackId, clipId, source, true);
    } else if(operation == ofxOceanodeTimelineEndEdit::Trim) {
        setClipContentDuration(sequence, trackId, clipId, duration / ratio, false);
        if(track != nullptr && !track->isMorphTrack)
            extendGridLanesForTrim(*clip, source, ofxOceanodeTimelineClipTime::sourceDuration(*clip));
    } else {
        stretchClipContent(*this, sequence, trackId, *clip, source, ratio, previousDuration);
    }
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setClipContentDuration(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                         double contentDurationBeats, bool repeatContent) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr) return false;
    // A new content length re-lays the content: start it where it plays from.
    if(std::abs(std::max(1.0 / 24.0, contentDurationBeats) - clip->contentDurationBeats) > 1e-9) bakeContentOffset(*clip);
    clip->contentDurationBeats = std::max(1.0 / 24.0, contentDurationBeats);
    clip->repeatContent = repeatContent;
    const auto* track = getTrack(sequence, trackId);
    if(track != nullptr && track->isWaveTrack) {
        // A Wave clip's content is its slice of the file: kept inside it.
        normalizeWaveClipMapping(*clip);
        return true;
    }
    // A non-repeating clip always maps its complete source duration over its
    // visible duration. Mirror that effective ratio here so switching it to
    // repetition later preserves the exact stretch the user was seeing.
    if(!repeatContent) {
        clip->contentStretch = std::max(1.0 / 1024.0,
            clip->durationBeats / clip->contentDurationBeats);
    }
    return true;
}

bool ofxOceanodeTimelineManager::setPianoLaneNotes(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                  const std::string& clipId, const std::string& laneId,
                                                  std::vector<ofxOceanodeTimelinePianoNote> notes, double lengthBeats) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr || lane->type != ofxOceanodeTimelineLaneType::PianoRoll) return false;
    double end = std::isfinite(lengthBeats) ? std::max(0.0, lengthBeats) : 0.0;
    int low = 127, high = 0;
    for(auto& note : notes) {
        note.startBeat = std::isfinite(note.startBeat) ? std::max(0.0, note.startBeat) : 0.0;
        note.durationBeats = std::isfinite(note.durationBeats) ? std::max(1.0 / 960.0, note.durationBeats) : 0.25;
        note.pitch = std::clamp(note.pitch, 0, 127);
        note.velocity = std::clamp(note.velocity, 0.0f, 1.0f);
        end = std::max(end, note.startBeat + note.durationBeats);
        low = std::min(low, note.pitch);
        high = std::max(high, note.pitch);
    }
    std::stable_sort(notes.begin(), notes.end(), [](const auto& a, const auto& b) {
        if(a.startBeat != b.startBeat) return a.startBeat < b.startBeat;
        return a.pitch < b.pitch;
    });
    // The clip first: a new length re-lays its content, which the notes then go into as written.
    const double source = ofxOceanodeTimelineClipTime::sourceDuration(*getClip(sequence, trackId, clipId));
    if(end > source + 1e-6) {
        const double bar = std::max(1.0 / 24.0, getBeatsPerBar());
        const double needed = std::ceil(end / bar - 1e-6) * bar;
        const auto* clip = getClip(sequence, trackId, clipId);
        const double ratio = ofxOceanodeTimelineClipTime::effectiveStretch(*clip);
        // The clip's end goes no further than the track's next clip.
        double room = std::numeric_limits<double>::infinity();
        if(const auto* track = getTrack(sequence, trackId))
            for(const auto& other : track->clips)
                if(other.id != clipId && other.startBeat > clip->startBeat + 1e-9)
                    room = std::min(room, other.startBeat - clip->startBeat);
        const double visible = std::min(needed * ratio, room);
        if(clip->repeatContent) {
            setClipContentDuration(sequence, trackId, clipId, needed, true);
            clip = getClip(sequence, trackId, clipId);
            if(clip != nullptr && clip->durationBeats < visible - 1e-6)
                resizeClipEnd(sequence, trackId, clipId, visible, ofxOceanodeTimelineEndEdit::Repeat);
        } else if(clip->durationBeats < visible - 1e-6) {
            resizeClipEnd(sequence, trackId, clipId, visible, ofxOceanodeTimelineEndEdit::Trim);
        }
        lane = getLane(sequence, trackId, clipId, laneId);
        if(lane == nullptr) return false;
    }
    if(!notes.empty()) {
        lane->pianoLowPitch = std::min(lane->pianoLowPitch, low);
        lane->pianoHighPitch = std::max(lane->pianoHighPitch, high);
    }
    lane->pianoNotes = std::move(notes);
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setClipContentOffset(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                      const std::string& clipId, double offsetBeats) {
    const auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    // (A Wave clip has an offset only while it loops: where in its slice.)
    if(track == nullptr || clip == nullptr || (track->isWaveTrack && !clip->repeatContent) || !std::isfinite(offsetBeats)) return false;
    double offset = positiveModulo(offsetBeats, ofxOceanodeTimelineClipTime::sourceDuration(*clip));
    if(offset >= ofxOceanodeTimelineClipTime::sourceDuration(*clip) - 1e-9) offset = 0.0;
    if(std::abs(offset - clip->contentOffsetBeats) <= 1e-9) return false;
    clip->contentOffsetBeats = offset;
    invalidateEvaluationIndexes();
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::consolidateClipContent(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                        const std::string& clipId) {
    auto* clip = getClip(sequence, trackId, clipId);
    const auto* track = getTrack(sequence, trackId);
    if(clip == nullptr || track == nullptr) return false;
    bakeContentOffset(*clip);
    bool changed = false;

    // The content is laid out as the clip plays it: a repeating clip's
    // repeats become content of their own, one pass after the other, so each
    // can be edited apart, and a stretched clip's content is scaled to play
    // at 1x. The clip then plays the same, one content beat per timeline beat.
    // (A Macro clip's content is its timeline's, Wave clips stretch audio,
    // and an LFO's speed lives in its frequency values: a clip with an LFO
    // lane keeps its stretch.)
    const double playedStretch = ofxOceanodeTimelineClipTime::effectiveStretch(*clip);
    const bool bakeStretch = !ofxOceanodeTimelineClipHasLfoLane(*clip) && std::abs(playedStretch - 1.0) > 1e-9;
    if((clip->repeatContent || bakeStretch) &&
       !track->isWaveTrack && !track->isMacroTrack() && !track->isMorphTrack) {
        ClipLayout layout;
        layout.stretch = bakeStretch ? playedStretch : 1.0;
        layout.length = clip->durationBeats / playedStretch * layout.stretch;
        layout.content = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
        const double total = std::max(1.0 / 24.0, layout.length);
        bool refused = false;
        std::vector<ofxOceanodeTimelineLane> lanes;
        lanes.reserve(clip->lanes.size());
        for(const auto& lane : clip->lanes) {
            lanes.push_back(layOutClipLane(lane, layout, total, refused));
            fillUncoveredSliderCells(lanes.back());
        }
        // (A Drum Grid pattern cannot be that long: the clip stays as it is.)
        if(!refused) {
            clip->lanes = std::move(lanes);
            if(!clip->globalKeyframes.empty()) {
                std::vector<ofxOceanodeTimelineGlobalKeyframe> keyframes;
                layout.forEachRepeat([&](double base, double to) {
                    for(const auto& keyframe : clip->globalKeyframes) {
                        if(keyframe.beat >= to - kEpsilon) continue;
                        auto copy = keyframe;
                        copy.beat = layout.toMerged(base + keyframe.beat);
                        keyframes.push_back(copy);
                    }
                });
                clip->globalKeyframes = std::move(keyframes);
            }
            clip->contentDurationBeats = total;
            clip->repeatContent = false;
            clip->contentStretch = std::max(1.0 / 1024.0, clip->durationBeats / total);
            changed = true;
        }
    }

    // A pattern lane (Step, Multi Slider, Drum Grid) shorter than its content
    // loops through it: its passes become one pattern as long as the content,
    // each editable apart. (A Drum Grid row cannot be longer than
    // kMaxLength: such a lane keeps looping.)
    if(!clip->repeatContent && !track->isWaveTrack && !track->isMacroTrack() && !track->isMorphTrack) {
        ClipLayout layout;
        layout.content = layout.length = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
        auto loops = [&](const ofxOceanodeTimelineLane& lane) {
            const double cell = std::max(1.0 / 24.0, lane.beatsPerStep);
            if(lane.type == ofxOceanodeTimelineLaneType::Step || lane.type == ofxOceanodeTimelineLaneType::MultiSlider)
                return std::max(1, lane.stepCount) * cell < layout.content - kEpsilon;
            if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid)
                return std::any_of(lane.drumRows.begin(), lane.drumRows.end(), [&](const auto& row) {
                    return std::max(ofxOceanodeTimelineDrumGrid::kMinLength, row.length) < layout.content - kEpsilon;
                });
            return false;
        };
        for(auto& lane : clip->lanes) {
            if(!loops(lane)) continue;
            bool refused = false;
            auto unrolled = layOutClipLane(lane, layout, layout.content, refused);
            if(refused) continue;
            fillUncoveredSliderCells(unrolled);
            lane = std::move(unrolled);
            changed = true;
        }
    }

    const double oldSourceDuration = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
    const bool croppedRepeat = clip->repeatContent &&
        clip->durationBeats < ofxOceanodeTimelineClipTime::cycleDuration(*clip) - kEpsilon;
    const double visibleSourceDuration = croppedRepeat
        ? clip->durationBeats / ofxOceanodeTimelineClipTime::stretch(*clip)
        : oldSourceDuration;
    const double contentEnd = std::max(1.0 / 24.0, visibleSourceDuration);

    // Points past the new end go; the value the curve had there stays as its
    // last point.
    auto trimCurve = [&](ofxOceanodeTimelineLane& lane) {
        std::stable_sort(lane.curvePoints.begin(), lane.curvePoints.end(),
            [](const auto& a, const auto& b) { return a.beat < b.beat; });
        std::string boundaryValue;
        const bool hasBoundaryValue = evaluateCurve(lane, contentEnd, boundaryValue);
        const auto firstHidden = std::upper_bound(lane.curvePoints.begin(), lane.curvePoints.end(), contentEnd + kEpsilon,
            [](double beat, const auto& point) { return beat < point.beat; });
        const bool removedPoints = firstHidden != lane.curvePoints.end();
        if(removedPoints) {
            lane.curvePoints.erase(firstHidden, lane.curvePoints.end());
            changed = true;
        }
        if(removedPoints && hasBoundaryValue &&
           (lane.curvePoints.empty() || lane.curvePoints.back().beat < contentEnd - kEpsilon)) {
            if(lane.curvePoints.empty() && contentEnd > kEpsilon)
                lane.curvePoints.push_back({0.0, ofToFloat(boundaryValue)});
            lane.curvePoints.push_back({contentEnd, ofToFloat(boundaryValue)});
        }
        lane.curveTensions.resize(lane.curvePoints.empty() ? 0 : lane.curvePoints.size() - 1);
    };
    for(auto& lane : clip->lanes) {
        if(lane.type == ofxOceanodeTimelineLaneType::Step) {
            const auto oldSize = lane.step.steps.size();
            lane.step.steps.erase(std::remove_if(lane.step.steps.begin(), lane.step.steps.end(),
                [&](const auto& step) { return step.startBeat >= contentEnd - kEpsilon; }),
                lane.step.steps.end());
            changed |= lane.step.steps.size() != oldSize;
            for(auto& step : lane.step.steps) {
                if(step.durationBeats > kEpsilon && step.startBeat + step.durationBeats > contentEnd) {
                    step.durationBeats = std::max(0.0, contentEnd - step.startBeat);
                    changed = true;
                }
            }
            const double stepLength = std::max(1.0 / 24.0, lane.beatsPerStep);
            const int consolidatedSteps = std::max(1, static_cast<int>(std::ceil(contentEnd / stepLength)));
            if(lane.stepCount > consolidatedSteps) {
                lane.stepCount = consolidatedSteps;
                changed = true;
            }
        } else if(lane.type == ofxOceanodeTimelineLaneType::PianoRoll) {
            for(auto& curve : lane.pianoChanceCurve) trimCurve(curve);
            for(auto& curve : lane.pianoToolCurves) trimCurve(curve);
            lane.pianoSourceNotes.erase(std::remove_if(lane.pianoSourceNotes.begin(), lane.pianoSourceNotes.end(),
                [&](const auto& note) { return note.startBeat >= contentEnd - kEpsilon; }), lane.pianoSourceNotes.end());
            for(auto& note : lane.pianoSourceNotes)
                note.durationBeats = std::min(note.durationBeats, std::max(kEpsilon, contentEnd - note.startBeat));
            const auto oldSize = lane.pianoNotes.size();
            lane.pianoNotes.erase(std::remove_if(lane.pianoNotes.begin(), lane.pianoNotes.end(),
                [&](const auto& note) { return note.startBeat >= contentEnd - kEpsilon; }),
                lane.pianoNotes.end());
            changed |= lane.pianoNotes.size() != oldSize;
            for(auto& note : lane.pianoNotes) {
                const double maximumDuration = std::max(kEpsilon, contentEnd - note.startBeat);
                if(note.durationBeats > maximumDuration) {
                    note.durationBeats = maximumDuration;
                    changed = true;
                }
            }
        } else if(lane.type == ofxOceanodeTimelineLaneType::MultiValue ||
                  lane.type == ofxOceanodeTimelineLaneType::MultiGate) {
            // Blocks live in source beats like steps and notes do, so they
            // get the same treatment: drop the ones that start past the new
            // end, crop the one straddling it.
            auto trimRows = [&](auto& rows) {
                for(auto& row : rows) {
                    const auto oldSize = row.size();
                    row.erase(std::remove_if(row.begin(), row.end(),
                        [&](const auto& region) { return region.startBeat >= contentEnd - kEpsilon; }),
                        row.end());
                    changed |= row.size() != oldSize;
                    for(auto& region : row) {
                        const double maximumDuration = std::max(kEpsilon, contentEnd - region.startBeat);
                        if(region.durationBeats > maximumDuration) {
                            region.durationBeats = maximumDuration;
                            changed = true;
                        }
                    }
                }
            };
            if(lane.type == ofxOceanodeTimelineLaneType::MultiValue) trimRows(lane.multiValueRows);
            else trimRows(lane.multiGateRows);
        } else if(lane.type == ofxOceanodeTimelineLaneType::DrumGrid) {
            // Patterns repeat inside the content: nothing lies past its end.
        } else if(lane.type == ofxOceanodeTimelineLaneType::MultiSlider) {
            // A dense grid has no per-cell start to test: shortening it is
            // shortening the grid, exactly as the Step branch does.
            const double cellLength = std::max(1.0 / 24.0, lane.beatsPerStep);
            const int consolidatedSteps = std::max(1, static_cast<int>(std::ceil(contentEnd / cellLength)));
            if(lane.stepCount > consolidatedSteps) {
                lane.stepCount = consolidatedSteps;
                changed = true;
            }
            if(static_cast<int>(lane.multiSliderValues.size()) != lane.stepCount) {
                lane.multiSliderValues.resize(static_cast<size_t>(std::max(1, lane.stepCount)), 0.0f);
                changed = true;
            }
        } else if(lane.type == ofxOceanodeTimelineLaneType::MultiCurve) {
            for(auto& curve : lane.multiCurves) trimCurve(curve);
        } else {
            trimCurve(lane);
        }
    }

    if(croppedRepeat || std::abs(clip->contentDurationBeats - contentEnd) > kEpsilon) {
        clip->contentDurationBeats = contentEnd;
        // A repeating clip stays repeating: its cycle becomes the part it
        // showed, at the same stretch, so it plays the same and extending it
        // later repeats the consolidated content.
        if(!clip->repeatContent)
            clip->contentStretch = std::max(1.0 / 1024.0,
                clip->durationBeats / clip->contentDurationBeats);
        changed = true;
    }
    return changed;
}

bool ofxOceanodeTimelineManager::setClipNumber(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                              const std::string& laneId, double beat, float value) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr || !ofxOceanodeTimelineIsHeldValueLane(lane->type) ||
       !std::isfinite(beat) || !std::isfinite(value) || beat < 0.0) return false;
    auto it = std::lower_bound(lane->curvePoints.begin(), lane->curvePoints.end(), beat,
        [](const auto& point, double b) { return point.beat < b; });
    if(it != lane->curvePoints.end() && std::abs(it->beat - beat) < kEpsilon) it->value = value;
    else lane->curvePoints.insert(it, {beat, value});
    lane->curveTensions.resize(lane->curvePoints.empty() ? 0 : lane->curvePoints.size() - 1);
    invalidateSchedule();
    return true;
}

bool ofxOceanodeTimelineManager::setClipStep(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                             const std::string& laneId, double startBeat,
                                             const std::string& value, double durationBeats) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr || lane->type != ofxOceanodeTimelineLaneType::Step) return false;
    lane->step.setStep(startBeat, value, durationBeats);
    return true;
}

bool ofxOceanodeTimelineManager::removeClipStep(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& clipId,
                                                const std::string& laneId, double startBeat) {
    auto* lane = getLane(sequence, trackId, clipId, laneId);
    if(lane == nullptr || lane->type != ofxOceanodeTimelineLaneType::Step) return false;
    return lane->step.removeStep(startBeat);
}

ofxOceanodeTimelineParameterBinding* ofxOceanodeTimelineManager::getBinding(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId) {
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return nullptr;
    if(evaluationIndexesValid) {
        const auto trackIndex = trackEvaluationIndexes.find(track);
        if(trackIndex != trackEvaluationIndexes.end()) {
            const auto cached = trackIndex->second.bindingById.find(bindingId);
            if(cached != trackIndex->second.bindingById.end())
                return cached->second;
        }
    }
    auto it = std::find_if(track->bindings.begin(), track->bindings.end(), [&](auto& binding) { return binding.id == bindingId; });
    return it == track->bindings.end() ? nullptr : &*it;
}

ofxOceanodeNodeModel* ofxOceanodeTimelineManager::pianoPitchNode(const std::string& trackId, const ofxOceanodeTimelineLane& lane) const {
    return pianoPitchNode(editSequence(), trackId, lane);
}

ofxOceanodeNodeModel* ofxOceanodeTimelineManager::pianoPitchNode(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                                 const ofxOceanodeTimelineLane& lane) const {
    if(lane.pianoPitchBindingId.empty()) return nullptr;
    const auto* binding = getBinding(sequence, trackId, lane.pianoPitchBindingId);
    auto* parameter = binding == nullptr ? nullptr : findParameterCached(absolutePathOf(sequence, binding->parameterPath));
    auto* node = parameter == nullptr ? nullptr : parameter->getNodeModel();
    // Notes that go through a node first (a channel's Timeline Piano Roll):
    // the synth behind it applies Global Pitch, so the roll shows its pitches.
    if(node != nullptr)
        if(auto* provider = ofxOceanodeTimelineAudioGraph::provider())
            if(auto* sound = provider->soundSource(*node)) node = sound;
    return node;
}

const ofxOceanodeTimelineParameterBinding* ofxOceanodeTimelineManager::getBinding(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId, const std::string& bindingId) const {
    const auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return nullptr;
    if(evaluationIndexesValid) {
        const auto trackIndex = trackEvaluationIndexes.find(track);
        if(trackIndex != trackEvaluationIndexes.end()) {
            const auto cached = trackIndex->second.bindingById.find(bindingId);
            if(cached != trackIndex->second.bindingById.end()) return cached->second;
        }
    }
    auto it = std::find_if(track->bindings.begin(), track->bindings.end(), [&](const auto& binding) { return binding.id == bindingId; });
    return it == track->bindings.end() ? nullptr : &*it;
}

void ofxOceanodeTimelineManager::setBpmAutomationEnabled(bool enabled) {
    bpmAutomationEnabled = enabled;
    if(enabled && bpmAutomationPoints.empty()) {
        const float currentBpm = container == nullptr ? 120.0f : container->getTransportState().bpm;
        bpmAutomationPoints.push_back({0.0, ofClamp(currentBpm, bpmMinimum, bpmMaximum)});
    }
}

void ofxOceanodeTimelineManager::setBpmRange(float minimum, float maximum) {
    bpmMinimum = std::max(1.0f, std::min(minimum, maximum));
    bpmMaximum = std::max(bpmMinimum + 1.0f, std::max(minimum, maximum));
    for(auto& point : bpmAutomationPoints) point.value = ofClamp(point.value, bpmMinimum, bpmMaximum);
}

float ofxOceanodeTimelineManager::evaluateBpm(double beat, float fallbackBpm) const {
    if(!bpmAutomationEnabled || bpmAutomationPoints.empty()) return std::max(1.0f, fallbackBpm);
    const auto& points = bpmAutomationPoints;
    beat = std::max(0.0, beat);
    if(beat <= points.front().beat) return ofClamp(points.front().value, bpmMinimum, bpmMaximum);
    if(beat >= points.back().beat) return ofClamp(points.back().value, bpmMinimum, bpmMaximum);
    const auto mode = curveInterpolationMode(bpmInterpolation);
    for(size_t i = 1; i < points.size(); ++i) {
        if(beat > points[i].beat) continue;
        const double span = std::max(kEpsilon, points[i].beat - points[i - 1].beat);
        const float t = static_cast<float>(ofClamp((beat - points[i - 1].beat) / span, 0.0, 1.0));
        const auto tension = i - 1 < bpmCurveTensions.size() ? bpmCurveTensions[i - 1] : ofxOceanodeTimelineCurveTension{};
        return ofClamp(ofLerp(points[i - 1].value, points[i].value, curveSegmentShape(t, mode, tension)), bpmMinimum, bpmMaximum);
    }
    return std::max(1.0f, fallbackBpm);
}

void ofxOceanodeTimelineManager::setBpmInterpolation(const std::string& interpolation) {
    bpmInterpolation = interpolation;
    // Topology/shape changes should not retain hidden shaping state from a
    // different mode, mirroring resetCurveTensions() for a lane's curve.
    bpmCurveTensions.assign(bpmAutomationPoints.empty() ? 0 : bpmAutomationPoints.size() - 1,
                            ofxOceanodeTimelineCurveTension{});
}

double ofxOceanodeTimelineManager::tempoSegmentSeconds(size_t i, double fraction) const {
    // Elapsed time under a segment is the integral of 60/bpm(x) over its
    // length. That has a closed form only when bpm(x) is linear in x; Step
    // holds at the start value the whole way and jumps at the very boundary
    // (an instant, so it contributes nothing extra); Log/Exp and Sigmoid have
    // no closed form for this, so they're integrated numerically with a fixed
    // Simpson's rule -- the shapes are smooth and bounded, so this is far more
    // precise than the pixel/ruler math this feeds needs.
    const auto& points = bpmAutomationPoints;
    const double segmentStart = std::max(0.0, points[i - 1].beat);
    const double segmentDuration = std::max(segmentStart, points[i].beat) - segmentStart;
    fraction = ofClamp(fraction, 0.0, 1.0);
    if(segmentDuration <= kEpsilon || fraction <= 0.0) return 0.0;
    const double startBpm = std::max(1.0, static_cast<double>(ofClamp(points[i - 1].value, bpmMinimum, bpmMaximum)));
    const double endBpm = std::max(1.0, static_cast<double>(ofClamp(points[i].value, bpmMinimum, bpmMaximum)));
    const auto mode = curveInterpolationMode(bpmInterpolation);
    if(mode == CurveInterpolationMode::Step) return segmentDuration * fraction * 60.0 / startBpm;
    if(mode == CurveInterpolationMode::Linear) {
        const double duration = segmentDuration * fraction;
        const double partialEndBpm = startBpm + (endBpm - startBpm) * fraction;
        const double slope = (partialEndBpm - startBpm) / duration;
        return std::abs(slope) <= kEpsilon ? duration * 60.0 / startBpm
                                           : 60.0 * std::log(partialEndBpm / startBpm) / slope;
    }
    const auto tension = i - 1 < bpmCurveTensions.size() ? bpmCurveTensions[i - 1] : ofxOceanodeTimelineCurveTension{};
    constexpr int steps = 64;
    const double h = fraction / steps;
    auto integrand = [&](double x) {
        const float shaped = curveSegmentShape(static_cast<float>(x), mode, tension);
        return 60.0 / std::max(1.0, startBpm + (endBpm - startBpm) * static_cast<double>(shaped));
    };
    double sum = integrand(0.0) + integrand(fraction);
    for(int k = 1; k < steps; ++k) sum += integrand(k * h) * (k % 2 == 0 ? 2.0 : 4.0);
    return segmentDuration * (h / 3.0) * sum;
}

bool ofxOceanodeTimelineManager::refreshTempoCache() const {
    if(!bpmAutomationEnabled || bpmAutomationPoints.empty()) return false;
    // Seconds at every point, cached: conversions run dozens of times per
    // frame and curved segments are integrated numerically. The editor writes
    // the points in place, so the map is fingerprinted (a few words per point)
    // rather than tracked.
    const auto& points = bpmAutomationPoints;
    ChangeHash hash;
    hash.add(points.size());
    for(const auto& point : points) { hash.add(point.beat); hash.add(point.value); }
    hash.add(bpmCurveTensions.size());
    for(const auto& tension : bpmCurveTensions) { hash.add(tension.inflection); hash.add(tension.steepness); }
    hash.add(bpmMinimum); hash.add(bpmMaximum); hash.add(bpmInterpolation);
    if(tempoSecondsCacheValid && tempoSecondsCacheSignature == hash.result() && tempoSecondsAtPoint.size() == points.size())
        return true;
    const double firstBeat = std::max(0.0, points.front().beat);
    tempoSecondsAtPoint.assign(points.size(), 0.0);
    tempoSecondsAtPoint[0] = firstBeat * 60.0 / static_cast<double>(ofClamp(points.front().value, bpmMinimum, bpmMaximum));
    for(size_t i = 1; i < points.size(); ++i)
        tempoSecondsAtPoint[i] = tempoSecondsAtPoint[i - 1] + tempoSegmentSeconds(i, 1.0);
    tempoSecondsCacheSignature = hash.result();
    tempoSecondsCacheValid = true;
    return true;
}

double ofxOceanodeTimelineManager::beatToSeconds(double beat, float fallbackBpm) const {
    beat = std::max(0.0, beat);
    if(!refreshTempoCache()) return beat * 60.0 / std::max(1.0f, fallbackBpm);
    const auto& points = bpmAutomationPoints;
    const double firstBeat = std::max(0.0, points.front().beat);
    if(beat <= firstBeat)
        return beat * 60.0 / static_cast<double>(ofClamp(points.front().value, bpmMinimum, bpmMaximum));
    const double lastBeat = std::max(0.0, points.back().beat);
    if(beat >= lastBeat)
        return tempoSecondsAtPoint.back() + (beat - lastBeat) * 60.0 /
               static_cast<double>(ofClamp(points.back().value, bpmMinimum, bpmMaximum));
    // First point past the beat (points are kept sorted by beat).
    const auto upper = std::upper_bound(points.begin(), points.end(), beat,
                                        [](double b, const auto& point) { return b < point.beat; });
    const size_t i = std::max<size_t>(1, static_cast<size_t>(upper - points.begin()));
    const double segmentStart = std::max(0.0, points[i - 1].beat);
    const double segmentDuration = std::max(segmentStart, points[i].beat) - segmentStart;
    if(segmentDuration <= kEpsilon || beat <= segmentStart) return tempoSecondsAtPoint[i - 1];
    return tempoSecondsAtPoint[i - 1] + tempoSegmentSeconds(i, (beat - segmentStart) / segmentDuration);
}

double ofxOceanodeTimelineManager::secondsToBeat(double seconds, float fallbackBpm) const {
    seconds = std::max(0.0, seconds);
    if(!refreshTempoCache()) return seconds * std::max(1.0f, fallbackBpm) / 60.0;
    const auto& points = bpmAutomationPoints;
    const double firstBpm = static_cast<double>(ofClamp(points.front().value, bpmMinimum, bpmMaximum));
    if(seconds <= tempoSecondsAtPoint.front()) return seconds * firstBpm / 60.0;
    if(seconds >= tempoSecondsAtPoint.back())
        return std::max(0.0, points.back().beat) + (seconds - tempoSecondsAtPoint.back()) *
               static_cast<double>(ofClamp(points.back().value, bpmMinimum, bpmMaximum)) / 60.0;
    // The segment whose cached span holds the time.
    const size_t i = std::max<size_t>(1, static_cast<size_t>(
        std::upper_bound(tempoSecondsAtPoint.begin(), tempoSecondsAtPoint.end(), seconds) - tempoSecondsAtPoint.begin()));
    const double segmentStart = std::max(0.0, points[i - 1].beat);
    const double segmentDuration = std::max(segmentStart, points[i].beat) - segmentStart;
    const double into = seconds - tempoSecondsAtPoint[i - 1];
    if(segmentDuration <= kEpsilon) return segmentStart;
    const double startBpm = std::max(1.0, static_cast<double>(ofClamp(points[i - 1].value, bpmMinimum, bpmMaximum)));
    const double endBpm = std::max(1.0, static_cast<double>(ofClamp(points[i].value, bpmMinimum, bpmMaximum)));
    const auto mode = curveInterpolationMode(bpmInterpolation);
    if(mode == CurveInterpolationMode::Step)
        return segmentStart + std::min(segmentDuration, into * startBpm / 60.0);
    if(mode == CurveInterpolationMode::Linear) {
        // bpm(x) = b0 + k x  =>  t(x) = 60 ln(bpm(x) / b0) / k  =>  x = b0 (e^(k t / 60) - 1) / k
        const double slope = (endBpm - startBpm) / segmentDuration;
        const double x = std::abs(slope) <= kEpsilon ? into * startBpm / 60.0
                                                     : startBpm * std::expm1(slope * into / 60.0) / slope;
        return segmentStart + ofClamp(x, 0.0, segmentDuration);
    }
    // Curved: Newton on the segment fraction (d seconds / d fraction is just
    // duration * 60 / bpm there), kept inside a shrinking bracket.
    const auto tension = i - 1 < bpmCurveTensions.size() ? bpmCurveTensions[i - 1] : ofxOceanodeTimelineCurveTension{};
    const double total = tempoSecondsAtPoint[i] - tempoSecondsAtPoint[i - 1];
    double low = 0.0, high = 1.0;
    double x = total > 0.0 ? ofClamp(into / total, 0.0, 1.0) : 0.0;
    for(int iteration = 0; iteration < 24; ++iteration) {
        const double error = tempoSegmentSeconds(i, x) - into;
        if(std::abs(error) <= 1e-10) break;
        if(error < 0.0) low = x; else high = x;
        const float shaped = curveSegmentShape(static_cast<float>(x), mode, tension);
        const double bpm = std::max(1.0, startBpm + (endBpm - startBpm) * static_cast<double>(shaped));
        double next = x - error / (segmentDuration * 60.0 / bpm);
        if(!(next > low && next < high)) next = (low + high) * 0.5;
        if(std::abs(next - x) <= 1e-12) { x = next; break; }
        x = next;
    }
    return segmentStart + x * segmentDuration;
}
// ---- Tempo LFOs ----

void ofxOceanodeTimelineManager::setTempoLfos(const ofxOceanodeTimelineTempoLive& live) {
    bpmLive = live;
    ofxOceanodeTimelineTempoLfoTools::clamp(bpmLive);
}

void ofxOceanodeTimelineManager::dropTempoCurve() {
    if(liveTempoCurve == nullptr) return;
    if(const auto transport = liveTempoTransport.lock(); transport != nullptr && transport->getTempoCurve() == liveTempoCurve)
        transport->setTempoCurve(nullptr);
    liveTempoCurve.reset();
    liveBpmSent = 0.0f;
}

void ofxOceanodeTimelineManager::updateTempoCurve() {
    namespace tools = ofxOceanodeTimelineTempoLfoTools;
    // What was handed ahead went by another tempo (every engine's, when it
    // is the root transport's: invalidateSchedule leaves them out mid-pass).
    const auto replan = [&] {
        invalidateSchedule();
        if(!isEngine()) for(auto& player : players) if(player->engine != nullptr) player->engine->invalidateSchedule();
    };
    // The root transport's is the primary's to set; an engine's, on a
    // transport of its own (a free timeline's).
    const auto transport = playTransport();
    const bool owns = transport != nullptr && (isEngine() ? !engineSharesRoot && transport->isDerived() : !transport->isDerived());
    const auto plain = [&] {
        const bool had = liveTempoCurve != nullptr;
        dropTempoCurve();
        if(had) replan();
    };
    const bool lfos = tools::active(bpmLive);
    // The written lane alone needs no curve, but over the root transport, which
    // runs on past the loop: with a loop on, the lane repeats with it.
    const bool mayRepeat = !isEngine() && bpmAutomationPoints.size() > 1;
    if(!owns || !bpmAutomationEnabled || bpmAutomationPoints.empty() || (!lfos && !mayRepeat) || (!isEngine() && transport->hasExternalClock())) {
        plain();
        return;
    }
    auto curve = std::make_shared<tools::TempoLfoCurve>();
    curve->points = bpmAutomationPoints;
    curve->tensions = bpmCurveTensions;
    curve->interpolation = bpmInterpolation;
    curve->laneMinimum = bpmMinimum;
    curve->laneMaximum = bpmMaximum;
    curve->settings = bpmLive;
    curve->salt = clipChanceSalt;
    const auto state = transport->getState();
    if(isEngine()) {
        curve->loopEnabled = loopEnabled && !loopsSuspended();
        curve->loop = {loopStartBeat, loopEndBeat};
    } else if(!loopsSuspended()) {
        // The loop of the timeline the lane is drawn over: the root canvas's
        // first one on the global transport.
        for(const auto& listed : allTimelines()) {
            const auto ref = normalizedRef(listed);
            const auto* sequence = ref.canvas.empty() ? findTimeline(ref) : nullptr;
            if(sequence == nullptr || clockSourceOf(ref) != ClockSource::Global) continue;
            // As its engine wraps it (not made yet: as it will).
            const auto* player = playerFor(ref);
            ofxOceanodeTransport::LoopView view;
            if(player != nullptr && player->engine != nullptr && player->engine->hasAdoptedPlaySettings) view = player->engine->loopView();
            else {
                view.enabled = sequence->play.loopEnabled;
                view.startBeat = sequence->play.loopStartBeat;
                view.endBeat = sequence->play.loopEndBeat;
            }
            curve->loopEnabled = view.enabled;
            curve->loop = {view.startBeat, view.endBeat};
            curve->anchored = view.anchored;
            curve->runningAnchor = view.clockBeat;
            curve->beatAnchor = view.localBeat;
            curve->passAnchor = view.pass;
            break;
        }
    }
    if(!lfos && !(curve->loopEnabled && curve->loop.length() > 0.0)) { plain(); return; }
    const auto* before = dynamic_cast<const tools::TempoLfoCurve*>(liveTempoCurve.get());
    bool keep = before != nullptr && curve->same(*before) && transport->getTempoCurve() == liveTempoCurve;
    if(isEngine()) {
        // A transport that loops itself: where its beats are on the running
        // ones now. The mapping kept while it still says so.
        const auto agrees = [&](const tools::TempoLfoCurve& c) {
            const auto p = c.place(state.runningBeat);
            return p.pass == state.loopCount && std::abs(p.beat - state.beatPosition) < 1e-6;
        };
        keep = keep && agrees(*before);
        if(!keep && !agrees(*curve)) {
            curve->anchored = true;
            curve->runningAnchor = state.runningBeat;
            curve->beatAnchor = state.beatPosition;
            curve->passAnchor = state.loopCount;
        }
    } else keep = keep && curve->anchored == before->anchored && curve->runningAnchor == before->runningAnchor &&
                  curve->beatAnchor == before->beatAnchor && curve->passAnchor == before->passAnchor;
    if(keep) return;
    liveTempoCurve = curve;
    liveTempoTransport = transport;
    transport->setTempoCurve(liveTempoCurve);
    replan();
}

bool ofxOceanodeTimelineManager::liveBpmAt(const TimelineRef& given, double beat, float& bpm) const {
    namespace tools = ofxOceanodeTimelineTempoLfoTools;
    if(isEngine()) return false;
    const auto transport = transportFor(given);
    if(transport == nullptr) return false;
    const auto state = transport->getState();
    const auto* curve = dynamic_cast<const tools::TempoLfoCurve*>(state.tempoCurve.get());
    if(curve == nullptr || !tools::active(curve->settings)) return false;
    bpm = static_cast<float>(curve->inEffect(beat, curve->place(state.runningBeat).pass, state.generation));
    return true;
}

namespace {

void sortMarkers(std::vector<ofxOceanodeTimelineMarker>& markers) {
    std::stable_sort(markers.begin(), markers.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
}
} // namespace

std::string ofxOceanodeTimelineManager::addMarker(double beat, const std::string& name) {
    ofxOceanodeTimelineMarker marker;
    uint64_t number = markers.size() + 1;
    do {
        marker.id = ofxOceanodeTimelineSequence::makeId("timeline_marker", number++);
    } while(std::any_of(markers.begin(), markers.end(), [&](const auto& m) { return m.id == marker.id; }));
    marker.beat = std::max(0.0, beat);
    marker.name = name.empty() ? "Marker " + ofToString(markers.size() + 1) : name;
    markers.push_back(marker);
    sortMarkers(markers);
    return marker.id;
}

bool ofxOceanodeTimelineManager::removeMarker(const std::string& markerId) {
    const auto oldSize = markers.size();
    markers.erase(std::remove_if(markers.begin(), markers.end(), [&](const auto& m) { return m.id == markerId; }), markers.end());
    return markers.size() != oldSize;
}

bool ofxOceanodeTimelineManager::moveMarker(const std::string& markerId, double beat) {
    for(auto& marker : markers) {
        if(marker.id != markerId) continue;
        marker.beat = std::max(0.0, beat);
        sortMarkers(markers);
        return true;
    }
    return false;
}

bool ofxOceanodeTimelineManager::renameMarker(const std::string& markerId, const std::string& name) {
    if(name.empty()) return false;
    for(auto& marker : markers) if(marker.id == markerId) { marker.name = name; return true; }
    return false;
}

const ofxOceanodeTimelineMarker* ofxOceanodeTimelineManager::getMarker(const std::string& markerId) const {
    for(const auto& marker : markers) if(marker.id == markerId) return &marker;
    return nullptr;
}

// The loop reaches the transport side on the next pass (evaluateAutomation
// hands a derived transport its loop, and wraps the root's position itself).
void ofxOceanodeTimelineManager::setLoopEnabled(bool enabled) {
    if(loopEnabled == enabled) return;
    preserveLoopPlayhead();
    loopEnabled = enabled;
    hasEvaluatedTransportBeat = false;
    invalidateSchedule();
}

void ofxOceanodeTimelineManager::setLoopRange(double startBeat, double endBeat) {
    const double minimumLength = 1.0 / 24.0;
    startBeat = std::max(0.0, std::min(startBeat, endBeat - minimumLength));
    endBeat = std::max(startBeat + minimumLength, endBeat);
    if(loopStartBeat == startBeat && loopEndBeat == endBeat) return;
    preserveLoopPlayhead();
    loopStartBeat = startBeat;
    loopEndBeat = endBeat;
    hasEvaluatedTransportBeat = false;
    // Events past the old boundary belong to a loop that no longer exists.
    invalidateSchedule();
}

void ofxOceanodeTimelineManager::update() {
    beginParameterCache();
    evaluateAutomation();
    // The primary's engines applied their values in their pass above; the
    // host applies them again (applyAutomation) once the nodes ran.
    if(isEngine()) applyAutomation();
    else refreshPlayOffsets(); // the editors draw notes where they sound
    endParameterCache();
    closeSourceSignatures();
}

void ofxOceanodeTimelineManager::beginParameterCache() {
    ++parameterCachePass;
    parameterCacheActive = true;
    evaluationHashedThisPass = false;
    anySoloCache.clear();
    anySoloCacheActive = true;
}

void ofxOceanodeTimelineManager::endParameterCache() {
    parameterCacheActive = false;
    evaluationHashedThisPass = false;
    anySoloCacheActive = false;
    anySoloCache.clear();
}

ofxOceanodeAbstractParameter* ofxOceanodeTimelineManager::findAutomatedTarget(const std::string& path) {
    // (A path that is found, the usual case, costs what findParameterCached does.)
    if(!missingTargets.empty()) {
        const auto missing = missingTargets.find(path);
        if(missing != missingTargets.end()) {
            const uint64_t frame = static_cast<uint64_t>(ofGetFrameNum());
            const uint64_t generation = nodeGraphGeneration();
            if(frame < missing->second.retryFrame && generation == missing->second.generation) return nullptr;
            auto* parameter = findParameterCached(path);
            if(parameter != nullptr) missingTargets.erase(missing);
            else missing->second = {frame + kMissingTargetRetryFrames, generation};
            return parameter;
        }
    }
    auto* parameter = findParameterCached(path);
    if(parameter == nullptr)
        missingTargets[path] = {static_cast<uint64_t>(ofGetFrameNum()) + kMissingTargetRetryFrames, nodeGraphGeneration()};
    return parameter;
}

bool ofxOceanodeTimelineManager::stillInGroup(const CachedParameter& cached) {
    // Alive (the caller checked): its name can be read. A renamed parameter
    // (MixerPro track names, macro pins) is looked up again under the path.
    if(cached.parameter->getName() != cached.name) return false;
    if(cached.model == nullptr) return true; // (only its lifetime is known)
    auto& group = cached.model->getParameterGroup();
    return cached.index < group.size() && &group.get(cached.index) == static_cast<ofAbstractParameter*>(cached.parameter);
}

ofxOceanodeAbstractParameter* ofxOceanodeTimelineManager::findParameterCached(const std::string& path) const {
    if(container == nullptr) return nullptr;
    // An engine's paths are absolute, like its primary's: share its cache.
    if(primary != nullptr) return primary->findParameterCached(path);
    const uint64_t generation = nodeGraphGeneration();
    if(generation != parameterCacheGeneration) {
        parameterCache.clear();
        parameterCacheGeneration = generation;
    }
    const uint64_t frame = static_cast<uint64_t>(ofGetFrameNum());
    const auto it = parameterCache.find(path);
    if(it != parameterCache.end()) {
        const auto& cached = it->second;
        if(cached.parameter == nullptr) {
            // A miss holds for the pass only, as before: the apply path has
            // its own 30-frame retry (findAutomatedTarget), and the scheduler
            // and GUI must find a parameter a node just added to itself.
            if(parameterCacheActive && cached.pass == parameterCachePass) return nullptr;
        } else if(cached.tracked ? !cached.alive.expired() && stillInGroup(cached)
                                 : parameterCacheActive && cached.pass == parameterCachePass) {
            return cached.parameter;
        }
    }
    CachedParameter entry;
    entry.parameter = container->findTimelineParameter(path, entry.alive);
    entry.tracked = !entry.alive.expired();
    if(entry.parameter != nullptr) entry.name = entry.parameter->getName();
    if(entry.tracked && (entry.model = entry.parameter->getNodeModel()) != nullptr) {
        auto& group = entry.model->getParameterGroup();
        entry.index = group.size();
        for(size_t i = 0; i < group.size(); ++i)
            if(&group.get(i) == static_cast<ofAbstractParameter*>(entry.parameter)) { entry.index = i; break; }
    }
    entry.pass = parameterCachePass;
    entry.retryFrame = frame + kMissingTargetRetryFrames;
    auto* parameter = entry.parameter;
    // Outside a pass only what can be kept is kept, as before.
    if(parameter == nullptr || entry.tracked || parameterCacheActive) parameterCache[path] = std::move(entry);
    return parameter;
}

// Release a piano gate once when playback or its final unmuted clip goes away.
// Keeping zeros in the ordinary stopped evaluation would fight live keyboards.
void ofxOceanodeTimelineManager::updatePianoGateOwnership(bool isPlaying) {
    std::unordered_set<std::string> next;
    if(isPlaying) for(const auto* binding : zeroWhenInactiveBindingsCache)
        if(!binding->bypass) next.insert(binding->parameterPath);
    for(const auto& entry : bindingsByPathCache)
        if(playingPianoGatePaths.count(entry.first) > 0 &&
           std::any_of(entry.second.begin(), entry.second.end(), [](const auto* binding) {
               return !binding->bypass && binding->hasLiveOverride;
           })) next.insert(entry.first);
    releasedPianoGatePaths.clear();
    for(const auto& path : playingPianoGatePaths) {
        if(next.count(path) > 0) continue;
        releasedPianoGatePaths.push_back(path);
        if(activeAutomationValues.count(path) == 0) {
            activeAutomationValues[path].emplace_back(ofxOceanodeTimelineAutomationMode::Replace, "0");
            ++activeValuesRevision;
        }
    }
    if(isPlaying) restedGatePaths.clear();
    else for(const auto* binding : zeroWhenInactiveBindingsCache) {
        if(binding->bypass || !restedGatePaths.insert(binding->parameterPath).second) continue;
        const auto& path = binding->parameterPath;
        if(next.count(path) > 0 ||
           std::find(releasedPianoGatePaths.begin(), releasedPianoGatePaths.end(), path) != releasedPianoGatePaths.end()) continue;
        releasedPianoGatePaths.push_back(path);
        if(activeAutomationValues.count(path) == 0) {
            activeAutomationValues[path].emplace_back(ofxOceanodeTimelineAutomationMode::Replace, "0");
            ++activeValuesRevision;
        }
    }
    playingPianoGatePaths = std::move(next);
}
namespace {

// Gives group groupId of track a kit role's binding (a copy of `binding`, or
// the track's own binding of that parameter) and its Drum Grid lanes the
// role, when the group never had one. Returns true when it changed.
bool adoptGroupKitRole(ofxOceanodeTimelineTrack& track, const std::string& groupId, const KitRole& role,
                       const ofxOceanodeTimelineParameterBinding& binding) {
    auto group = std::find_if(track.noteGroups.begin(), track.noteGroups.end(), [&](const auto& g) { return g.id == groupId; });
    if(group == track.noteGroups.end() || (*group).*role.decided || !((*group).*role.group).empty()) return false;
    std::string id;
    for(const auto& existing : track.bindings) if(existing.parameterPath == binding.parameterPath) id = existing.id;
    if(id.empty()) {
        if(std::any_of(track.bindings.begin(), track.bindings.end(), [&](const auto& b) { return b.id == binding.id; })) return false;
        track.bindings.push_back(binding);
        id = binding.id;
    }
    // A binding belongs to one group only.
    for(const auto& other : track.noteGroups) if(other.id != groupId && other.contains(id)) return false;
    if(group->contains(id)) return false;
    const auto oldMembers = group->members();
    (*group).*role.group = id;
    (*group).*role.decided = true;
    for(auto& clip : track.clips) {
        for(auto& lane : clip.lanes) {
            if(lane.type != ofxOceanodeTimelineLaneType::DrumGrid || !(lane.*role.lane).empty()) continue;
            const bool uses = std::any_of(lane.bindingIds.begin(), lane.bindingIds.end(), [&](const auto& laneBinding) {
                return std::find(oldMembers.begin(), oldMembers.end(), laneBinding) != oldMembers.end();
            });
            if(!uses) continue;
            lane.*role.lane = id;
            if(std::find(lane.bindingIds.begin(), lane.bindingIds.end(), id) == lane.bindingIds.end()) lane.bindingIds.push_back(id);
        }
    }
    return true;
}
} // namespace

void ofxOceanodeTimelineManager::adoptInstrumentDurations() {
    if(container == nullptr || replayingTimelineEdit) return;
    // Called after the indexes are current: when the model changed since the
    // last adoption, else every few frames (an instrument node may appear).
    const uint64_t frame = ofGetFrameNum();
    // What changed: an engine's indexes follow its copy; the primary's the
    // scratch, so it watches the root canvas's timelines themselves.
    uint64_t signature = evaluationIndexesSignature;
    if(!isEngine()) {
        ChangeHash hash;
        for(const auto& timeline : rootTimelines.timelines) hash.word(sourceSequenceSignature(*timeline));
        signature = hash.result();
    }
    if(adoptedInstrumentsSignature == signature && frame >= adoptedInstrumentsFrame &&
       frame < adoptedInstrumentsFrame + 15) return;
    adoptedInstrumentsSignature = signature;
    adoptedInstrumentsFrame = frame;
    struct Adoption { std::string trackId, groupId; const KitRole* role; ofxOceanodeTimelineParameterBinding binding; };
    // An engine: the copy it plays. The primary: the root canvas's timelines
    // (their paths are from the root; a macro's are adopted by its engine,
    // on its copy, whose paths are absolute).
    std::vector<ofxOceanodeTimelineSequence*> sequences;
    if(isEngine()) sequences.push_back(&playedSequence);
    else for(auto& timeline : rootTimelines.timelines) sequences.push_back(timeline.get());
    bool any = false;
    for(auto* sequence : sequences) {
        std::vector<Adoption> adopted;
        for(size_t trackIndex = 0; trackIndex < sequence->tracks.size(); ++trackIndex) {
            if(sequence->tracks[trackIndex].isWaveTrack) continue;
            for(size_t groupIndex = 0; groupIndex < sequence->tracks[trackIndex].noteGroups.size(); ++groupIndex) {
                for(const KitRole* role : {&kDurationRole, &kFilterRole, &kStutterRole}) {
                    auto& track = sequence->tracks[trackIndex];
                    const auto group = track.noteGroups[groupIndex];
                    if(group.*role->decided || !(group.*role->group).empty()) continue;
                    // The instrument behind the group's gate (or pitch).
                    ofxOceanodeAbstractParameter* input = nullptr;
                    for(const auto* id : {&group.gateBindingId, &group.pitchBindingId}) {
                        const auto* roleBinding = bindingInTrack(track, *id);
                        auto* parameter = roleBinding == nullptr ? nullptr : findParameterCached(roleBinding->parameterPath);
                        auto* model = parameter == nullptr ? nullptr : parameter->getNodeModel();
                        ofxOceanodeTimelineInstrument instrument;
                        if(model == nullptr || !model->getTimelineInstrument(instrument)) continue;
                        if(instrument.gate != parameter && instrument.pitch != parameter) continue;
                        input = role == &kDurationRole ? instrument.duration
                              : role == &kFilterRole ? instrument.filter : instrument.stutter;
                        break;
                    }
                    if(input == nullptr) continue;
                    const std::string path = container->getTimelineParameterPath(*input);
                    std::string bindingId;
                    for(const auto& binding : track.bindings) if(binding.parameterPath == path) bindingId = binding.id;
                    if(bindingId.empty()) bindingId = addBinding(*sequence, track.id, *input);
                    auto& liveTrack = sequence->tracks[trackIndex];
                    const auto* binding = bindingInTrack(liveTrack, bindingId);
                    if(binding == nullptr) continue;
                    const auto copy = *binding;
                    if(adoptGroupKitRole(liveTrack, group.id, *role, copy)) {
                        normalizeNoteGroups(liveTrack);
                        adopted.push_back({liveTrack.id, group.id, role, copy});
                    }
                }
            }
        }
        if(adopted.empty()) continue;
        any = true;
        if(isEngine()) continue;
        // Not an edit of its own: the timeline's undo/redo snapshots (and an
        // open gesture's starting point) get the same role, so history
        // neither records it nor sees an unrecorded change and gives up.
        auto patch = [&](SequenceSnapshot& snapshot) {
            for(const auto& adoption : adopted)
                for(size_t index = 0; index < snapshot.tracks.size(); ++index) {
                    auto& track = snapshot.tracks[index];
                    if(track.id != adoption.trackId || !adoptGroupKitRole(track, adoption.groupId, *adoption.role, adoption.binding)) continue;
                    normalizeNoteGroups(track);
                    if(snapshot.data.contains("tracks") && index < snapshot.data["tracks"].size())
                        snapshot.data["tracks"][index] = trackToJson(track, snapshot.pattern);
                }
        };
        const auto history = sequenceHistories.find(sequence);
        if(history == sequenceHistories.end()) continue;
        for(auto* stack : {&history->second.undo, &history->second.redo})
            for(auto& step : *stack) { patch(step.first); patch(step.second); }
        if(history->second.pending) patch(*history->second.pending);
    }
    if(!any) return;
    invalidateEvaluationIndexes();
    invalidateSchedule();
}

void ofxOceanodeTimelineManager::evaluateAutomation() {
    if(container == nullptr) return;
    ++evaluationCount; // (a Global Track pass after this one is a new pass: applyGlobalTracks)
    updateTempoCurve(); // before the engines read the transport and look ahead along it
    // Timelines playing on their own first: the main timeline then applies
    // over them on any path both drive.
    if(!isEngine()) {
        sourceSignatures.clear();
        sourceSignaturesOpen = true;
        // Each Macro Morphing Track's engine is told its scene first (a
        // source that is not live loads here), so the timelines of its
        // sources play in this pass; it updates once they have written.
        presentMorphScenes();
        updatePlayers();
        updateMorphEngines();
        updateTimeSources();
        publishLoopViews();
        if(metronome) {
            // It follows its timeline: that one's transport (a new one when
            // its clock source changed) and meter; gone with the timeline.
            const auto transport = transportFor(metronomeRef);
            if(transport == nullptr) metronome.reset();
            else if(transport != metronome->getTransport()) {
                metronome.reset();
                setMetronomeEnabled(true, metronomeRef);
            }
            if(metronome) {
                const auto* sequence = findTimeline(metronomeRef);
                if(sequence != nullptr && !followsGlobalTransport(*sequence))
                    metronome->setMeter(sequence->play.timeSignatureNumerator, sequence->play.timeSignatureDenominator);
                else metronome->setMeter(timeSignatureNumerator, timeSignatureDenominator);
            }
        }
    }
    // Track/binding/clip storage may have changed through the editor since
    // the previous update. Rebuild only then, and share the indexes across the
    // frame evaluation, scheduler probes and both applyAutomation passes.
    ensureEvaluationIndexes();
    adoptInstrumentDurations(); // may edit the model: it invalidates the indexes then
    ensureEvaluationIndexes();
    loopWrappedThisFrame = false;
    auto transport = playState();
    // Following an external clock (MIDI clock): the master owns the root's
    // position, tempo and looping (a timeline playing on its own keeps its own).
    const auto ownerTransportPtr = playTransport();
    const bool externalClock = (!isEngine() || engineSharesRoot) && ownerTransportPtr != nullptr && ownerTransportPtr->hasExternalClock();

    // A transport of the timeline's own (derived) owns its loop: it wraps
    // exactly at the loop end, keeping the overshoot. The root transport is
    // never looped: it runs on, and a manager playing on it (an engine
    // linked to the global transport) wraps the position into its own loop
    // itself (playState), so each such timeline loops on its own, under an
    // external clock too. The meter is the root's default timeline's to set.
    if(auto ownerTransport = playTransport()) {
        if(ownerTransport->isDerived()) ownerTransport->setLoop(loopEnabled && !loopsSuspended(), loopStartBeat, loopEndBeat);
        if(!engineSharesRoot) ownerTransport->setBeatsPerBar(getBeatsPerBar());
        transport = playState();
    }

    // A stopped state-capture curve must still be editable from the node GUI.
    // The GUI writes after update(), so compare the value found at the start of
    // the next update with the last value automation itself applied. A mismatch
    // becomes a live override and is committed/cleared by the next capture.
    // (Playback state: an engine's, on its copy.)
    if(!isEngine()) {
    } else if(transport.isPlaying) {
        if(!stateCaptureManualOverrideKeys.empty()) {
            for(auto& track : playedSequence.tracks) {
                for(auto& binding : track.bindings) {
                    const std::string key = track.id + "\x1f" + binding.id;
                    if(stateCaptureManualOverrideKeys.count(key) == 0) continue;
                    binding.hasLiveOverride = false;
                    binding.liveOverrideValue.clear();
                }
            }
            stateCaptureManualOverrideKeys.clear();
        }
    } else {
        std::unordered_set<std::string> checkedBindings;
        for(auto& track : playedSequence.tracks) {
            if(!isTrackAudible(track)) continue;
            for(const auto& clip : track.clips) {
                if(clip.muted || !clip.isStateCapture ||
                   transport.beatPosition < clip.startBeat - kEpsilon ||
                   transport.beatPosition >= clip.startBeat + clip.durationBeats - kEpsilon) continue;
                for(const auto& lane : clip.lanes) {
                    if(!laneAudible(clip, lane) || lane.type != ofxOceanodeTimelineLaneType::Curve) continue;
                    for(const auto& bindingId : lane.bindingIds) {
                        const std::string key = track.id + "\x1f" + bindingId;
                        if(!checkedBindings.insert(key).second) continue;
                        auto* binding = getBinding(track.id, bindingId);
                        if(binding == nullptr) continue;
                        // A piano-key preview (or another explicit caller of
                        // setLiveOverride) owns its override lifetime. Do not
                        // adopt and later clear it as a state-capture edit.
                        if(binding->hasLiveOverride &&
                           stateCaptureManualOverrideKeys.count(key) == 0) continue;
                        auto* parameter = findParameterCached(binding->parameterPath);
                        const auto previous = stateCaptureLastAppliedValues.find(binding->parameterPath);
                        if(parameter == nullptr || previous == stateCaptureLastAppliedValues.end()) continue;
                        const std::string current = parameterValueForAutomation(*parameter);
                        if(current == previous->second) continue;
                        binding->hasLiveOverride = true;
                        binding->liveOverrideValue = current;
                        stateCaptureManualOverrideKeys.insert(key);
                    }
                }
            }
        }
    }
    if(hasSeenLoopCount && transport.loopCount != lastSeenLoopCount) loopWrappedThisFrame = true;
    lastSeenLoopCount = transport.loopCount;
    hasSeenLoopCount = true;
    scheduleUsesTempoMap = !externalClock;
    {
        // Retrigger gap: at least 10 ms and 1.2 frames of playback, so the
        // per-frame path always samples the gate-off between repeated notes.
        const double frameSeconds = std::max(1.0 / 240.0, static_cast<double>(ofGetLastFrameTime()));
        const double beatsPerSecond = std::max(1.0f, transport.bpm) / 60.0;
        const double target = ofClamp(std::max(0.010, 1.2 * frameSeconds) * beatsPerSecond, 1.0 / 192.0, 0.25);
        // Once playback has queued events, keep their gate boundaries stable.
        // Even a large GUI frame-time fluctuation must not invalidate them:
        // correction sends would close a future note 1 ms after it opens, then
        // reschedule that same note on the next frame. Repeated fluctuations
        // turn one note into a burst of on/off events and late corrections.
        // The frame-driven path can still adapt, as can the next scheduling
        // run after stopping or an explicit content/transport edit.
        const bool schedulingInFlight = schedulingEnabled && transport.isPlaying &&
                                        !scheduledPaths.empty();
        // Scheduled lanes only need two or three control blocks of gate-off.
        const double scheduledTarget = std::max(1.0 / 1920.0, 0.003 * beatsPerSecond);
        if(!schedulingInFlight && (std::abs(target - retriggerGapBeats) > 0.25 * retriggerGapBeats ||
           std::abs(scheduledTarget - scheduledRetriggerGapBeats) > 0.25 * scheduledRetriggerGapBeats)) {
            retriggerGapBeats = target;
            scheduledRetriggerGapBeats = scheduledTarget;
            invalidateSchedule();
        }
        // A stall raises the scheduling window at once; it shrinks back over
        // a few seconds of short frames.
        const double rawFrameSeconds = std::min(0.5, static_cast<double>(ofGetLastFrameTime()));
        frameIntervalPeakSeconds = std::max(rawFrameSeconds,
            frameIntervalPeakSeconds * std::pow(0.5, std::max(0.0, rawFrameSeconds) / 2.0));
    }
    // Decide which paths are scheduled before evaluating this frame: their
    // lanes retrigger with the short gap, in the frame value and in the
    // events handed ahead alike.
    // A timeline about to start at a timestamped instant within the window
    // is scheduled from that instant, so its first events are exact too;
    // one about to stop is scheduled no further than its stop.
    auto schedulingTransport = transport;
    scheduleHorizonUs = 0;
    if(isEngine() && transport.driverMode != TransportDriverMode::FrameStep) {
        double at = 0.0;
        bool starts = false;
        if(engineTransport->nextPendingAction(at, starts)) {
            const uint64_t dueUs = engineTransport->steadyUsAtClock(at);
            const uint64_t nowUs = ofxOceanodeScheduling::steadyNowUs();
            const uint64_t windowUs = static_cast<uint64_t>(effectiveSchedulingLookaheadMs() * 1000.0);
            if(starts && !transport.isPlaying && dueUs > nowUs && dueUs - nowUs <= windowUs) {
                schedulingTransport.isPlaying = true;
                schedulingTransport.steadyTimeUs = dueUs;
            } else if(!starts && transport.isPlaying) {
                scheduleHorizonUs = dueUs;
            }
        }
    }
    schedulablePathsThisFrame.clear();
    if(schedulingEnabled && schedulingTransport.isPlaying && schedulingTransport.driverMode != TransportDriverMode::FrameStep)
        schedulablePathsThisFrame = selectSchedulablePaths();
    {
        std::unordered_set<std::string> fast(schedulablePathsThisFrame.begin(), schedulablePathsThisFrame.end());
        if(fast != fastRetriggerPaths) {
            fastRetriggerPaths = std::move(fast);
            // Events already queued used the other gap.
            if(!scheduledPaths.empty()) invalidateSchedule();
        }
    }
    // Only finish curves during continuous forward playback. A seek, a loop
    // wrap or a stopped preview must not replay endpoints across the gap.
    const double previousCurveBeat = hasEvaluatedTransportBeat && transport.isPlaying &&
        playContext.generation == transport.generation && !loopWrappedThisFrame &&
        transport.beatPosition >= lastEvaluatedTransportBeat
        ? lastEvaluatedTransportBeat : std::numeric_limits<double>::quiet_NaN();
    // Playback starting, a seek, a loop wrap: curves not under the playhead
    // take the value the timeline implies there (once; manual control of the
    // gap resumes after), instead of keeping whatever the parameter had.
    const bool chaseCurveGaps = transport.isPlaying &&
        (!playingAtLastEvaluation || std::isnan(previousCurveBeat));
    playingAtLastEvaluation = transport.isPlaying;
    lastEvaluatedTransportBeat = transport.beatPosition;
    hasEvaluatedTransportBeat = true;

    if(engineSharesRoot) {
        // The global transport's tempo is the root's default timeline's to
        // set (its tempo lane is known here to look ahead along it).
    } else if(liveTempoCurve != nullptr && transport.tempoCurve == liveTempoCurve) {
        // The transport runs along the lane and its LFOs itself: the nodes
        // (free phasors, tempo-synced delays) are told where it is.
        if(!isEngine() && std::abs(transport.bpm - liveBpmSent) > 0.001f) {
            container->setBpm(transport.bpm);
            liveBpmSent = transport.bpm;
        }
    } else if(bpmAutomationEnabled && !externalClock) { // an external clock sets the tempo
        const float automatedBpm = evaluateBpm(transport.beatPosition, transport.bpm);
        if(std::abs(automatedBpm - transport.bpm) > 0.001f) {
            if(isEngine()) engineTransport->setBpm(automatedBpm);
            else container->setBpm(automatedBpm);
            transport.bpm = automatedBpm;
        }
    } else if(isEngine()) {
        // Its own fixed tempo, or a ratio of the clock's.
        const float rootBpm = container->getRootTransport() != nullptr ? container->getRootTransport()->getState().bpm : engineBpm;
        const float wanted = engineFollowsClockTempo ? rootBpm * engineTempoRatio : engineBpm;
        if(std::abs(wanted - transport.bpm) > 0.0001f) {
            engineTransport->setBpm(wanted);
            transport.bpm = wanted;
        }
    }

    playContext = playContextFor(transport);
    // Toggle lanes bound to their track's solo decide, before anything reads
    // which tracks are audible this frame.
    if(applyLaneTrackSolos(transport.beatPosition)) {
        anySoloCache.clear();
        invalidateEvaluationIndexes();
        ensureEvaluationIndexes();
        invalidateSchedule();
    }
    // Drifted notes start again from the written ones on the next play.
    if(!transport.isPlaying && !playback.pianoDrift.empty()) playback.clearRolls();
    collectActiveValues(playContext, transport.beatPosition, transport.isPlaying, true, activeAutomationValues,
                        nullptr, nullptr, previousCurveBeat, chaseCurveGaps);
    ++activeValuesRevision;
    updatePianoGateOwnership(transport.isPlaying);
    releaseSilencedRests(transport);
    updateMacroGating(transport);
    if(!isEngine()) updateClipTransports(transport);
    computeFrameStepBackdates(transport, previousCurveBeat);

    // Hand the discrete events of the coming window to any backend that can
    // execute them at an exact instant. Everything below still runs exactly
    // as before for this frame's own position.
    runScheduler(schedulingTransport, loopWrappedThisFrame);

    // Wave tracks never touch the automation binding map. They are reported
    // through the optional audio backend as clip sources instead.
    if(waveAudioProvider != nullptr) {
        // The tempo a clip's voice reads at until the next frame: along a
        // tempo curve, the mean over that span, so it stays with the playhead.
        float waveBpm = transport.bpm;
        if(transport.tempoCurve != nullptr) {
            const double step = ofGetTargetFrameRate() > 0.0f ? 1.0 / ofGetTargetFrameRate() : 1.0 / 60.0;
            const double span = ofClamp(transport.driverMode == TransportDriverMode::FrameStep ? step : static_cast<double>(ofGetLastFrameTime()), 1.0 / 240.0, 0.1);
            waveBpm = static_cast<float>(transport.beatsIn(span) * 60.0 / span);
        }
        // Every Wave clip of `sequence`, as (trackKeyPrefix + track id, clip
        // id + voiceSuffix), read through `map`; `playing` false reports
        // them all inactive (a placed timeline no clip plays right now).
        const auto reportWaveClips = [&](const ofxOceanodeTimelineSequence& sequence, const ofxOceanodeTimelineTimeMap& map,
                                         const ofxOceanodeTimelinePlayContext& context, const std::string& trackKeyPrefix,
                                         const std::string& voiceSuffix, bool playing, bool restarted,
                                         std::set<std::pair<std::string, std::string>>* reported) {
            const double beat = map.toSequence(transport.beatPosition);
            for(const auto& track : sequence.tracks) {
                if(!track.isWaveTrack) continue;
                const std::string waveKey = trackKeyPrefix + track.id;
                const bool trackAudible = playing && isTrackAudible(track);
                for(const auto& clip : track.clips) {
                    const std::string voiceClipId = clip.id + voiceSuffix;
                    if(reported != nullptr) reported->insert({waveKey, voiceClipId});
                    // A Wave clip that does not repeat maps its complete slice
                    // linearly over the visible clip, whatever the cached
                    // contentStretch says; a looping one plays the slice again
                    // and again at contentStretch. Position and rate are derived
                    // from the same ratio so the synth's audio-rate read head
                    // reaches the end exactly when the playhead reaches the clip end.
                    const double visibleDuration = std::max(1.0 / 24.0, clip.durationBeats);
                    const double sourceDuration = std::max(1.0 / 24.0, clip.contentDurationBeats);
                    const bool looping = clip.repeatContent;
                    const double sourcePerBeat = looping ? 1.0 / ofxOceanodeTimelineClipTime::stretch(clip)
                                                         : sourceDuration / visibleDuration;
                    // Source beats the whole clip plays (every repeat counted).
                    const double playedDuration = looping ? visibleDuration * sourcePerBeat : sourceDuration;
                    // Read faster where the sequence plays faster (its map's ratio).
                    const double sourcePerTimelineBeat = sourcePerBeat / map.ratio;
                    const double localBeat = beat - clip.startBeat;
                    const bool active = playing && trackAudible && !clip.muted && !waveClipHeldBack(context, sequence, track, clip) && localBeat >= -kEpsilon && localBeat < visibleDuration - kEpsilon;
                    const double waveSourceBeat = active
                        ? ofClamp(localBeat * sourcePerBeat, 0.0, playedDuration) : 0.0;
                    const float volume = ofClamp(evaluateWaveClipVolume(track, clip, beat), 0.0f, 4.0f);
                    // wavePlaybackRate is a user multiplier; the stretch ratio is
                    // applied here once and nowhere else.
                    const float clipPlaybackRate = ofClamp(
                        static_cast<float>(clip.wavePlaybackRate * sourcePerTimelineBeat),
                        0.01f, 16.0f);
                    waveAudioProvider->setWaveClipTimestretch(waveKey, voiceClipId, clip.waveTimestretch);
                    waveAudioProvider->setWaveClipRepeat(waveKey, voiceClipId, looping ? playedDuration : 0.0,
                                                         looping ? ofxOceanodeTimelineClipTime::contentOffset(clip) : 0.0);
                    waveAudioProvider->setWaveClipFilter(waveKey, voiceClipId, std::max(0, std::min(3, track.waveFilterType)),
                        ofxOceanodeTimelineWaveFilter::cutoffHz(ofxOceanodeTimelineWaveFilter::cutoffAt(track, beat)),
                        ofxOceanodeTimelineWaveFilter::resonanceAt(track, beat));
                    waveAudioProvider->updateWaveClip(waveKey, voiceClipId, clip.waveFilePath, clip.waveGain * clip.waveNormalizeGain,
                                                      volume, clip.waveNumChannels, waveSourceBeat,
                                                      clip.contentDurationBeats,
                                                      clip.waveSourceStartBeat,
                                                      std::max(1.0 / 24.0,
                                                               clip.waveFileDurationBeats > 0.0
                                                                   ? clip.waveFileDurationBeats
                                                                   : clip.waveFileDurationMs * transport.bpm / 60000.0),
                                                      clipPlaybackRate, clip.waveReverse, waveBpm,
                                                      transport.isPlaying, active,
                                                      loopWrappedThisFrame || restarted);
                }
            }
        };
        const auto placements = playedSequences(playContext, transport.beatPosition, transport.beatPosition);
        // The played timeline itself.
        reportWaveClips(playedSequence, {}, playContext, waveKeyPrefix, std::string(), true, false, nullptr);
        // The timelines it places. Each is reported under its own timeline's
        // track key (the key the node playing that track selects it by) and
        // with a clip id of this engine's, apart from the voices that
        // timeline plays with alone, or placed by another one. Every frame,
        // like a track's own clips: inactive while no clip plays the
        // timeline, so the backend has the voice (and its file) before the
        // playhead enters a placing clip and stops it as it stops any clip.
        // Where several placements play one timeline at once the first one
        // found sounds, as the value walk takes them. Not reported: the
        // mirrored copies of reversed clips (they leave Wave clips as
        // written) and a Macro Morphing Track's sources.
        std::set<std::pair<std::string, std::string>> reportedNow;
        std::map<const ofxOceanodeTimelineSequence*, double> windowsNow;
        for(const auto& played : playedMacros) {
            if(played.reversed || !played.morphSource.empty() || played.sequence == nullptr) continue;
            const auto& sequence = *played.sequence;
            if(std::none_of(sequence.tracks.begin(), sequence.tracks.end(),
                            [](const auto& track) { return track.isWaveTrack; })) continue;
            const PlayedSequence* placement = nullptr;
            for(const auto& candidate : placements)
                if(candidate.sequence == &sequence && candidate.instanceKey != 0) { placement = &candidate; break; }
            const std::string trackKeyPrefix =
                timeSourceId({played.canvas, sequence.timelineId.empty() ? played.timeline : sequence.timelineId}) + "|";
            // A new repeat of the placing clip (or another placing clip)
            // starts the timeline again: the voice takes its position at once.
            bool restarted = false;
            if(placement != nullptr) {
                const auto before = placedWaveWindows.find(&sequence);
                restarted = before != placedWaveWindows.end() && std::abs(before->second - placement->windowFrom) > kEpsilon;
                windowsNow[&sequence] = placement->windowFrom;
            }
            reportWaveClips(sequence, placement != nullptr ? placement->map : ofxOceanodeTimelineTimeMap{},
                            placement != nullptr ? placement->contextFrom(playContext) : playContext,
                            trackKeyPrefix, "@" + waveKeyPrefix, placement != nullptr, restarted, &reportedNow);
        }
        // A voice no longer reported: its clip, track or placed timeline is gone.
        for(const auto& voice : placedWaveVoices)
            if(reportedNow.count(voice) == 0) waveAudioProvider->releaseWaveClip(voice.first, voice.second);
        placedWaveVoices.swap(reportedNow);
        placedWaveWindows.swap(windowsNow);
    }
}

void ofxOceanodeTimelineManager::applyAutomation() {
    if(container == nullptr) return;
    refreshPlayOffsets();
    if(!evaluationIndexesValid) rebuildEvaluationIndexes();
    const auto& activeValues = activeAutomationValues;
    for(const auto& path : orderedAutomationPaths()) {
        auto& bindings = bindingsByPathCache.at(path);
        // (A path not found waits before it is looked up again: findAutomatedTarget.)
        auto* parameter = findAutomatedTarget(path);
        ofxOceanodeTimelineParameterBinding* defaultBinding = nullptr;
        for(auto* binding : bindings) {
            binding->missingTarget = parameter == nullptr;
            if(!binding->bypass && defaultBinding == nullptr) defaultBinding = binding;
        }
        if(parameter == nullptr) continue;
        parameter->setTimelined(defaultBinding != nullptr);
        if(defaultBinding == nullptr) continue;

        std::string value;
        if(!computeParameterValue(bindings, activeValues, parameter, value)) {
            stateCaptureLastAppliedValues.erase(path);
            continue;
        }
        if(!value.empty()) {
            // A scheduled path's backend already received this value with its
            // exact instant. The parameter, its GUI and the node graph are
            // still updated here, on the frame the playhead reaches it, but the
            // backend must not send it a second time -- an untimed duplicate
            // would arrive late and, for a trigger parameter, fire twice.
            // (Nothing is set, nor notified, when the value is already there.)
            ofxOceanodeScheduling::ScopedBackendSuppression suppression(
                scheduledBackendPaths.count(path) > 0);
#ifdef OFXOCEANODE_HAS_SCHEDULING_BACKDATE
            // Frame-stepped: stamped where inside the frame it changed
            const auto backdateIt = frameStepBackdates.find(path);
            ofxOceanodeScheduling::ScopedFrameBackdate backdate(
                backdateIt == frameStepBackdates.end() ? 0.0 : backdateIt->second);
#endif
            // A value lane's write may be reshaped (a MacroMixer morph blends
            // it in); a scheduled path's never is, or the parameter and the
            // backend, which already has the raw value, would disagree.
            const auto lane = defaultBinding->laneType;
            const bool continuous = scheduledBackendPaths.count(path) == 0 &&
                (lane == ofxOceanodeTimelineLaneType::Curve || lane == ofxOceanodeTimelineLaneType::MultiCurve ||
                 lane == ofxOceanodeTimelineLaneType::Number ||
                 lane == ofxOceanodeTimelineLaneType::MultiValue || lane == ofxOceanodeTimelineLaneType::MultiSlider);
            applyAutomationValue(*parameter, value, defaultBinding->valueType, continuous);
        }
        // Only state-capture curves compare against it (GUI edits while stopped).
        if(stateCapturePathsCache.count(path) > 0)
            stateCaptureLastAppliedValues[path] = parameterValueForAutomation(*parameter);
    }
    // Global Tracks last, and only where no binding above drives the path.
    if(isEngine()) applyGlobalTracks();
    // The primary applies through its engines (the host calls this again
    // after the nodes ran, to assert the values over what they wrote). A
    // dependent timeline previewing (played by hand) is heard over the
    // timelines placing it, playing or stopped at a clip of it: its values
    // land after theirs.
    if(!isEngine()) {
        for(auto& player : players)
            if(player->source != ClockSource::Dependent && player->ranLastFrame && !player->awaitingSync && player->engine != nullptr)
                player->engine->applyAutomation();
        for(auto& player : players)
            if(player->source == ClockSource::Dependent && player->ranLastFrame && !player->awaitingSync && player->engine != nullptr)
                player->engine->applyAutomation();
    }
    // A gate released this frame whose binding is no longer active -- bypassed,
    // or gone with an undo or a load -- has nothing above to close it. Close it
    // once, at its own width, and leave it alone afterwards.
    for(const auto& path : releasedPianoGatePaths) {
        const auto bindingsIt = bindingsByPathCache.find(path);
        if(bindingsIt != bindingsByPathCache.end() &&
           std::any_of(bindingsIt->second.begin(), bindingsIt->second.end(),
                       [](const auto* binding) { return !binding->bypass; })) continue;
        auto* parameter = findParameterCached(path);
        if(parameter == nullptr) continue;
        const std::string type = parameter->valueType();
        applyAutomationValue(*parameter, broadcastScalarNumericVectorValue(*parameter, "0", type), type);
    }
    // The host's pass after the nodes ran ends the update (see sourceSequenceSignature).
    if(!isEngine() && !parameterCacheActive) closeSourceSignatures();
}

// ---- Marker Track ---------------------------------------------------------

ofxOceanodeTimelineTrack* ofxOceanodeTimelineManager::markerTrackOf(ofxOceanodeTimelineSequence& sequence) {
    for(auto& track : sequence.tracks)
        if(track.isMarkerTrack) return &track;
    return nullptr;
}

const ofxOceanodeTimelineTrack* ofxOceanodeTimelineManager::markerTrackOf(const ofxOceanodeTimelineSequence& sequence) {
    for(const auto& track : sequence.tracks)
        if(track.isMarkerTrack) return &track;
    return nullptr;
}

std::string ofxOceanodeTimelineManager::createMarkerTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName) {
    if(!isLiveSequence(sequence)) return std::string();
    if(const auto* existing = markerTrackOf(static_cast<const ofxOceanodeTimelineSequence&>(sequence))) return existing->id;
    const auto trackId = createTrack(sequence, requestedName);
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return std::string();
    track->isMarkerTrack = true;
    track->color = ofColor(150, 150, 165, 255);
    return trackId;
}

namespace {
ofxOceanodeTimelineTrack* markerTrackById(ofxOceanodeTimelineManager& manager, ofxOceanodeTimelineSequence& sequence,
                                          const std::string& trackId) {
    auto* track = manager.getTrack(sequence, trackId);
    return track != nullptr && track->isMarkerTrack ? track : nullptr;
}
void sortTrackMarkers(ofxOceanodeTimelineTrack& track) {
    // Stable: two markers on one beat keep the order they had.
    std::stable_sort(track.trackMarkers.begin(), track.trackMarkers.end(),
                     [](const auto& a, const auto& b) { return a.beat < b.beat; });
}
} // namespace

int ofxOceanodeTimelineManager::addTrackMarker(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, double beat) {
    auto* track = markerTrackById(*this, sequence, trackId);
    if(track == nullptr || !std::isfinite(beat)) return -1;
    int uid = 0;
    for(const auto& marker : track->trackMarkers) uid = std::max(uid, marker.uid + 1);
    ofxOceanodeTimelineTrackMarker marker;
    marker.uid = uid;
    marker.beat = std::max(0.0, beat);
    // (The default colour, the same for every new marker: ofxOceanodeTimelineTrackMarker.)
    // (The flag already shows its number, which changes as markers move.)
    marker.title = "Marker";
    track->trackMarkers.push_back(marker);
    sortTrackMarkers(*track);
    return uid;
}

bool ofxOceanodeTimelineManager::removeTrackMarker(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, int uid) {
    auto* track = markerTrackById(*this, sequence, trackId);
    if(track == nullptr) return false;
    const auto before = track->trackMarkers.size();
    track->trackMarkers.erase(std::remove_if(track->trackMarkers.begin(), track->trackMarkers.end(),
                                             [&](const auto& marker) { return marker.uid == uid; }),
                              track->trackMarkers.end());
    return track->trackMarkers.size() != before;
}

int ofxOceanodeTimelineManager::moveTrackMarker(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, int uid, double beat) {
    auto* track = markerTrackById(*this, sequence, trackId);
    if(track == nullptr || !std::isfinite(beat)) return -1;
    auto* marker = const_cast<ofxOceanodeTimelineTrackMarker*>(findTrackMarker(*track, uid));
    if(marker == nullptr) return -1;
    marker->beat = std::max(0.0, beat);
    sortTrackMarkers(*track);
    int index = -1;
    findTrackMarker(*track, uid, &index);
    return index;
}

bool ofxOceanodeTimelineManager::moveTrackMarkers(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                  const std::vector<int>& uids, int anchorUid, double beat) {
    auto* track = markerTrackById(*this, sequence, trackId);
    if(track == nullptr || uids.empty() || !std::isfinite(beat)) return false;
    const auto* anchor = findTrackMarker(*track, anchorUid);
    if(anchor == nullptr) return false;
    std::vector<ofxOceanodeTimelineTrackMarker*> moved;
    moved.reserve(uids.size());
    double first = std::numeric_limits<double>::max();
    for(const int uid : uids) {
        auto* marker = const_cast<ofxOceanodeTimelineTrackMarker*>(findTrackMarker(*track, uid));
        if(marker == nullptr) return false;
        moved.push_back(marker);
        first = std::min(first, marker->beat);
    }
    // The whole group stays at or after beat 0.
    const double delta = std::max(std::max(0.0, beat) - anchor->beat, -std::max(0.0, first));
    if(std::abs(delta) < 1e-9) return false;
    for(auto* marker : moved) marker->beat = std::max(0.0, marker->beat + delta);
    sortTrackMarkers(*track);
    return true;
}

bool ofxOceanodeTimelineManager::setTrackMarkerText(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, int uid,
                                                     const std::string& title, const std::string& description) {
    auto* track = markerTrackById(*this, sequence, trackId);
    auto* marker = track == nullptr ? nullptr : const_cast<ofxOceanodeTimelineTrackMarker*>(findTrackMarker(*track, uid));
    if(marker == nullptr) return false;
    marker->title = title;
    marker->description = description;
    return true;
}

bool ofxOceanodeTimelineManager::setTrackMarkerColor(ofxOceanodeTimelineSequence& sequence, const std::string& trackId, int uid,
                                                      const ofColor& color) {
    auto* track = markerTrackById(*this, sequence, trackId);
    auto* marker = track == nullptr ? nullptr : const_cast<ofxOceanodeTimelineTrackMarker*>(findTrackMarker(*track, uid));
    if(marker == nullptr) return false;
    marker->color = color;
    return true;
}

const ofxOceanodeTimelineTrackMarker* ofxOceanodeTimelineManager::findTrackMarker(const ofxOceanodeTimelineTrack& track, int uid, int* index) {
    for(size_t i = 0; i < track.trackMarkers.size(); ++i)
        if(track.trackMarkers[i].uid == uid) {
            if(index != nullptr) *index = static_cast<int>(i);
            return &track.trackMarkers[i];
        }
    if(index != nullptr) *index = -1;
    return nullptr;
}

bool ofxOceanodeTimelineManager::trackMarkerBeat(const ofxOceanodeTimelineSequence& sequence, int index, double& beat) {
    const auto* track = markerTrackOf(sequence);
    if(track == nullptr || index < 0 || index >= static_cast<int>(track->trackMarkers.size())) return false;
    beat = track->trackMarkers[static_cast<size_t>(index)].beat;
    return true;
}

// ---- Global Track ---------------------------------------------------------

const ofxOceanodeTimelineTrack* ofxOceanodeTimelineManager::globalTrackOf(const ofxOceanodeTimelineSequence& sequence) {
    for(const auto& track : sequence.tracks)
        if(track.isGlobalTrack) return &track;
    return nullptr;
}

std::string ofxOceanodeTimelineManager::createGlobalTrack(ofxOceanodeTimelineSequence& sequence, const std::string& requestedName) {
    if(!isLiveSequence(sequence)) return std::string();
    if(const auto* existing = globalTrackOf(sequence)) return existing->id;
    const auto trackId = createTrack(sequence, requestedName);
    auto* track = getTrack(sequence, trackId);
    if(track == nullptr) return std::string();
    track->isGlobalTrack = true;
    track->color = ofColor(236, 196, 72, 255);
    // One clip, played once: it grows as keyframes are added past its end.
    const auto clipId = createClip(sequence, trackId, "Global", 0.0, 16.0);
    if(auto* clip = getClip(sequence, trackId, clipId)) clip->repeatContent = false;
    return trackId;
}

int ofxOceanodeTimelineManager::addGlobalKeyframe(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                   const std::string& clipId, double timelineBeat) {
    auto* track = getTrack(sequence, trackId);
    auto* base = resolverFor(sequence).base;
    if(track == nullptr || !track->isGlobalTrack || base == nullptr || !isLiveSequence(sequence) ||
       !std::isfinite(timelineBeat)) return 0;
    timelineBeat = std::max(0.0, timelineBeat);

    // The clip: the one asked for, else the one at the beat, else the nearest.
    ofxOceanodeTimelineClip* clip = clipId.empty() ? nullptr : getClip(sequence, trackId, clipId);
    if(clip == nullptr) {
        double nearest = std::numeric_limits<double>::max();
        for(auto& candidate : track->clips) {
            const double end = candidate.startBeat + candidate.durationBeats;
            const double distance = timelineBeat < candidate.startBeat ? candidate.startBeat - timelineBeat
                                  : timelineBeat > end ? timelineBeat - end : 0.0;
            if(distance < nearest) { nearest = distance; clip = &candidate; }
        }
    }
    if(clip == nullptr) {
        const auto made = createClip(sequence, trackId, "Global", timelineBeat, 16.0);
        clip = getClip(sequence, trackId, made);
        if(clip == nullptr) return 0;
        clip->repeatContent = false;
    }

    // Where in the clip's content. A clip playing its content once, as
    // written, grows to a beat outside it; a stretched, repeated or offset
    // one only takes keyframes inside it.
    const double content = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
    const bool plain = !isClipStretched(*clip) && !clip->reversed &&
                       ofxOceanodeTimelineClipTime::contentOffset(*clip) <= 0.0 &&
                       clip->durationBeats <= content + 1e-6;
    double sourceBeat = 0.0;
    if(plain) {
        sourceBeat = timelineBeat - clip->startBeat;
        if(sourceBeat < 0.0) {
            const double shift = -sourceBeat;
            clip->startBeat = timelineBeat;
            clip->durationBeats += shift;
            clip->contentDurationBeats = content + shift;
            for(auto& keyframe : clip->globalKeyframes) keyframe.beat += shift;
            sourceBeat = 0.0;
        } else if(sourceBeat > clip->durationBeats) {
            clip->durationBeats = sourceBeat;
            clip->contentDurationBeats = std::max(content, sourceBeat);
            if(!clip->repeatContent) clip->contentDurationBeats = clip->durationBeats;
        }
    } else {
        if(timelineBeat < clip->startBeat - kEpsilon || timelineBeat >= clip->startBeat + clip->durationBeats) return 0;
        sourceBeat = ofxOceanodeTimelineClipTime::timelineToSourceBeat(*clip, timelineBeat);
    }

    // Every parameter a snapshot can hold, in this canvas and the macros in
    // it, except those something else already decides: an incoming
    // connection, or a track of any timeline.
    auto values = std::make_shared<std::map<std::string, std::string>>();
    std::unordered_set<ofxOceanodeAbstractParameter*> bound;
    collectBoundParameters(bound);
    captureGlobalValues(*base, bound, *values);
    if(values->empty()) return 0;
    const int captured = static_cast<int>(values->size());

    // A keyframe already there is overwritten.
    ofxOceanodeTimelineGlobalKeyframe keyframe;
    keyframe.beat = sourceBeat;
    keyframe.values = std::move(values);
    keyframe.stamp = ofxOceanodeTimelineGlobalKeyframe::nextStamp();
    auto& keyframes = clip->globalKeyframes;
    const auto existing = std::find_if(keyframes.begin(), keyframes.end(), [&](const auto& other) {
        return std::abs(other.beat - sourceBeat) < 1.0 / 960.0;
    });
    if(existing != keyframes.end()) {
        keyframe.ease = existing->ease; // the same place: its easing stays
        *existing = std::move(keyframe);
    }
    else keyframes.insert(std::upper_bound(keyframes.begin(), keyframes.end(), sourceBeat,
                              [](double beat, const auto& other) { return beat < other.beat; }), std::move(keyframe));
    invalidateEvaluationIndexes();
    return captured;
}

bool ofxOceanodeTimelineManager::removeGlobalKeyframe(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                       const std::string& clipId, size_t index) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr || index >= clip->globalKeyframes.size()) return false;
    clip->globalKeyframes.erase(clip->globalKeyframes.begin() + static_cast<std::ptrdiff_t>(index));
    invalidateEvaluationIndexes();
    return true;
}

bool ofxOceanodeTimelineManager::setGlobalKeyframeEase(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                        const std::string& clipId, size_t index,
                                                        const ofxOceanodeTimelineCurveTension& ease) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr || index >= clip->globalKeyframes.size()) return false;
    auto& keyframe = clip->globalKeyframes[index];
    ofxOceanodeTimelineCurveTension next;
    next.inflection = std::isfinite(ease.inflection) ? ofClamp(ease.inflection, 0.01f, 0.99f) : 0.5f;
    next.steepness = std::isfinite(ease.steepness) ? ofClamp(ease.steepness, 0.1f, 10.0f) : 1.0f;
    if(keyframe.ease.inflection == next.inflection && keyframe.ease.steepness == next.steepness) return false;
    keyframe.ease = next;
    keyframe.stamp = ofxOceanodeTimelineGlobalKeyframe::nextStamp();
    invalidateEvaluationIndexes();
    return true;
}

int ofxOceanodeTimelineManager::moveGlobalKeyframe(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                    const std::string& clipId, size_t index, double timelineBeat) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr || index >= clip->globalKeyframes.size() || !std::isfinite(timelineBeat)) return -1;
    const double end = clip->startBeat + clip->durationBeats;
    timelineBeat = std::max(clip->startBeat, std::min(timelineBeat, end));
    // The clip's end is its content's end when it plays once; a repeating
    // clip's wraps to its start, so stay just inside.
    double sourceBeat = ofxOceanodeTimelineClipTime::timelineToSourceBeat(*clip, std::min(timelineBeat, end - 1e-6));
    if(timelineBeat >= end - 1e-6 && !clip->repeatContent && ofxOceanodeTimelineClipTime::contentOffset(*clip) <= 0.0)
        sourceBeat = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
    auto& keyframes = clip->globalKeyframes;
    auto moved = keyframes[index];
    if(std::abs(moved.beat - sourceBeat) < 1e-9) return static_cast<int>(index);
    moved.beat = sourceBeat;
    moved.stamp = ofxOceanodeTimelineGlobalKeyframe::nextStamp();
    keyframes.erase(keyframes.begin() + static_cast<std::ptrdiff_t>(index));
    const auto at = std::upper_bound(keyframes.begin(), keyframes.end(), sourceBeat,
                                     [](double beat, const auto& other) { return beat < other.beat; });
    const int newIndex = static_cast<int>(at - keyframes.begin());
    keyframes.insert(at, std::move(moved));
    invalidateEvaluationIndexes();
    return newIndex;
}

std::vector<int> ofxOceanodeTimelineManager::moveGlobalKeyframes(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                                  const std::string& clipId, const std::vector<size_t>& indexes,
                                                                  size_t anchorIndex, double timelineBeat) {
    std::vector<int> result;
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr || indexes.empty() || anchorIndex >= clip->globalKeyframes.size() || !std::isfinite(timelineBeat)) return result;
    auto& keyframes = clip->globalKeyframes;
    for(const size_t index : indexes)
        if(index >= keyframes.size()) return result;
    // Where the anchor goes (see moveGlobalKeyframe), then how far that is.
    const double end = clip->startBeat + clip->durationBeats;
    timelineBeat = std::max(clip->startBeat, std::min(timelineBeat, end));
    const double content = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
    double sourceBeat = ofxOceanodeTimelineClipTime::timelineToSourceBeat(*clip, std::min(timelineBeat, end - 1e-6));
    if(timelineBeat >= end - 1e-6 && !clip->repeatContent && ofxOceanodeTimelineClipTime::contentOffset(*clip) <= 0.0)
        sourceBeat = content;
    double first = keyframes[indexes.front()].beat, last = first;
    for(const size_t index : indexes) {
        first = std::min(first, keyframes[index].beat);
        last = std::max(last, keyframes[index].beat);
    }
    // The whole group stays inside the content.
    double delta = sourceBeat - keyframes[anchorIndex].beat;
    delta = std::min(delta, std::max(0.0, content - last));
    delta = std::max(delta, -std::max(0.0, first));
    result.reserve(indexes.size());
    if(std::abs(delta) < 1e-9) {
        for(const size_t index : indexes) result.push_back(static_cast<int>(index));
        return result;
    }
    std::vector<uint64_t> stamps;
    stamps.reserve(indexes.size());
    for(const size_t index : indexes) {
        auto& keyframe = keyframes[index];
        keyframe.beat += delta;
        keyframe.stamp = ofxOceanodeTimelineGlobalKeyframe::nextStamp();
        stamps.push_back(keyframe.stamp);
    }
    std::stable_sort(keyframes.begin(), keyframes.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    for(const uint64_t stamp : stamps) {
        const auto at = std::find_if(keyframes.begin(), keyframes.end(), [&](const auto& keyframe) { return keyframe.stamp == stamp; });
        result.push_back(static_cast<int>(at - keyframes.begin()));
    }
    invalidateEvaluationIndexes();
    return result;
}

int ofxOceanodeTimelineManager::removeGlobalKeyframes(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                       const std::string& clipId, std::vector<size_t> indexes) {
    auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr) return 0;
    // From the last one, so the indexes before it stay what they were.
    std::sort(indexes.begin(), indexes.end(), std::greater<size_t>());
    indexes.erase(std::unique(indexes.begin(), indexes.end()), indexes.end());
    int removed = 0;
    for(const size_t index : indexes) {
        if(index >= clip->globalKeyframes.size()) continue;
        clip->globalKeyframes.erase(clip->globalKeyframes.begin() + static_cast<std::ptrdiff_t>(index));
        ++removed;
    }
    if(removed > 0) invalidateEvaluationIndexes();
    return removed;
}

int ofxOceanodeTimelineManager::copyGlobalKeyframes(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                     const std::string& clipId, const std::vector<size_t>& indexes) {
    const auto* clip = getClip(sequence, trackId, clipId);
    if(clip == nullptr) return 0;
    std::vector<ofxOceanodeTimelineGlobalKeyframe> keyframes;
    for(const size_t index : indexes)
        if(index < clip->globalKeyframes.size()) keyframes.push_back(clip->globalKeyframes[index]);
    if(keyframes.empty()) return 0; // (the clipboard keeps what it had)
    std::stable_sort(keyframes.begin(), keyframes.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    copiedGlobalKeys = std::move(keyframes);
    copied = TrackClipboard{}; // one thing copied at a time: Cmd+V pastes the latest
    return static_cast<int>(copiedGlobalKeys.size());
}

std::vector<int> ofxOceanodeTimelineManager::pasteGlobalKeyframes(ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                                   const std::string& clipId, double timelineBeat) {
    std::vector<int> pasted;
    auto* track = getTrack(sequence, trackId);
    auto* clip = getClip(sequence, trackId, clipId);
    if(track == nullptr || !track->isGlobalTrack || clip == nullptr || copiedGlobalKeys.empty() ||
       !std::isfinite(timelineBeat)) return pasted;
    timelineBeat = std::max(clip->startBeat, timelineBeat);

    // Where the earliest one goes in the clip's content (see addGlobalKeyframe).
    const double content = ofxOceanodeTimelineClipTime::sourceDuration(*clip);
    const bool plain = !isClipStretched(*clip) && !clip->reversed &&
                       ofxOceanodeTimelineClipTime::contentOffset(*clip) <= 0.0 &&
                       clip->durationBeats <= content + 1e-6;
    const double span = copiedGlobalKeys.back().beat - copiedGlobalKeys.front().beat;
    double firstBeat = 0.0;
    double limit = content; // no keyframe past it
    if(plain) {
        firstBeat = timelineBeat - clip->startBeat;
        const double lastBeat = firstBeat + span;
        if(lastBeat > clip->durationBeats) {
            clip->durationBeats = lastBeat;
            clip->contentDurationBeats = std::max(content, lastBeat);
            if(!clip->repeatContent) clip->contentDurationBeats = clip->durationBeats;
        }
        limit = std::max(content, lastBeat);
    } else {
        if(timelineBeat >= clip->startBeat + clip->durationBeats) return pasted;
        firstBeat = ofxOceanodeTimelineClipTime::timelineToSourceBeat(*clip, timelineBeat);
    }

    auto& keyframes = clip->globalKeyframes;
    std::vector<uint64_t> stamps;
    for(const auto& source : copiedGlobalKeys) {
        ofxOceanodeTimelineGlobalKeyframe keyframe = source; // (the values' map is shared: it is never edited in place)
        keyframe.beat = firstBeat + (source.beat - copiedGlobalKeys.front().beat);
        if(keyframe.beat > limit + 1e-6) continue;
        keyframe.stamp = ofxOceanodeTimelineGlobalKeyframe::nextStamp();
        stamps.push_back(keyframe.stamp);
        const double beat = keyframe.beat;
        const auto existing = std::find_if(keyframes.begin(), keyframes.end(), [&](const auto& other) {
            return std::abs(other.beat - beat) < 1.0 / 960.0;
        });
        if(existing != keyframes.end()) *existing = std::move(keyframe);
        else keyframes.insert(std::upper_bound(keyframes.begin(), keyframes.end(), beat,
                                  [](double at, const auto& other) { return at < other.beat; }), std::move(keyframe));
    }
    for(size_t index = 0; index < keyframes.size(); ++index)
        if(std::find(stamps.begin(), stamps.end(), keyframes[index].stamp) != stamps.end())
            pasted.push_back(static_cast<int>(index));
    if(!stamps.empty()) invalidateEvaluationIndexes();
    return pasted;
}

// One channel per path whose value is not the same in every keyframe of a
// global clip that has it: the others are never written.
void ofxOceanodeTimelineManager::rebuildGlobalChannels() {
    globalChannelsCache.clear();
    globalChannelsValid = true;
    ++globalChannelsBuild;
    // The played timeline, then the copies of the timelines its clips place
    // (forward and mirrored), outer ones first as collectMacroSources finds
    // them: applyGlobalTracks gives a parameter to the first that moves it.
    std::vector<const ofxOceanodeTimelineSequence*> sequences{&playedSequence};
    for(const auto& played : playedMacros) sequences.push_back(played.sequence.get());
    for(const auto* sequence : sequences) for(const auto& track : sequence->tracks) {
        if(!track.isGlobalTrack) continue;
        for(const auto& clip : track.clips) {
            const size_t count = clip.globalKeyframes.size();
            if(count < 2) continue;
            GlobalClipChannels entry;
            entry.sequence = sequence;
            entry.track = &track;
            entry.clip = &clip;
            std::map<std::string, std::vector<const std::string*>> byPath;
            for(size_t index = 0; index < count; ++index) {
                const auto& keyframe = clip.globalKeyframes[index];
                entry.beats.push_back(keyframe.beat);
                entry.eases.push_back(keyframe.ease);
                if(!keyframe.values) continue;
                for(const auto& value : *keyframe.values) {
                    auto& texts = byPath[value.first];
                    if(texts.empty()) texts.assign(count, nullptr);
                    texts[index] = &value.second;
                }
            }
            for(auto& path : byPath) {
                const std::string* first = nullptr;
                bool differs = false;
                for(const auto* text : path.second) {
                    if(text == nullptr) continue;
                    if(first == nullptr) first = text;
                    else if(*text != *first) { differs = true; break; }
                }
                if(!differs) continue;
                GlobalChannel channel;
                channel.path = path.first;
                channel.texts = std::move(path.second);
                entry.channels.push_back(std::move(channel));
            }
            if(!entry.channels.empty()) globalChannelsCache.push_back(std::move(entry));
        }
    }
}

void ofxOceanodeTimelineManager::noteGlobalMoving(const std::string& path, const ofColor& color) {
    const uint64_t frame = static_cast<uint64_t>(ofGetFrameNum());
    if(globalMovingFrame != frame) {
        globalMovingColors.clear();
        globalMovingFrame = frame;
    }
    globalMovingColors.emplace(path, color);
}

void ofxOceanodeTimelineManager::applyGlobalTracks() {
    if(container == nullptr) return;
    if(!globalChannelsValid) rebuildGlobalChannels();
    // The engine outlives a preset load when the next preset's timeline has
    // the same id: what it last wrote says nothing about the loaded values.
    const uint64_t loads = ofxOceanodeTimelineGlobalKeyframe::loadCount().load();
    if(loads != globalLoadCountSeen) {
        globalLastApplied.clear();
        globalLoadCountSeen = loads;
    }
    if(globalChannelsCache.empty()) { globalPlacementSeen.clear(); return; }
    const double playheadBeat = playState().beatPosition;
    // A repeat of the last pass with the same inputs writes nothing (each
    // write is checked against what the track last wrote): skip it, unless a
    // channel had an automation filter then (a morph blending it in, whose
    // value moves on every pass). See GlobalPassKey.
    {
        const GlobalPassKey key{evaluationCount, playheadBeat, nodeGraphGeneration(),
                                ofxOceanodeAbstractParameter::automationFilterGeneration(), globalChannelsBuild, loads};
        if(globalPassDone && !globalPassFiltered && key == globalPassKey) return;
        globalPassKey = key;
        globalPassDone = true;
        globalPassFiltered = false;
    }
    // A placed timeline's Global Track plays where a clip places the
    // timeline, in the timeline's own beats (through the clip's repeats,
    // stretch, offset and reverse). One placement per timeline, the first
    // found (the outer, upper one), as collectActiveValues takes them.
    struct PlacedAt { double beat = 0.0; bool started = false; };
    std::unordered_map<const ofxOceanodeTimelineSequence*, PlacedAt> placedAt;
    const bool anyPlaced = std::any_of(globalChannelsCache.begin(), globalChannelsCache.end(),
                                       [&](const auto& entry) { return entry.sequence != &playedSequence; });
    if(anyPlaced) {
        std::unordered_map<std::string, uint64_t> seen;
        for(const auto& placement : playedSequences(playContext, playheadBeat, playheadBeat)) {
            const auto* played = playedMacroOf(*placement.sequence);
            if(played == nullptr) continue; // the played timeline itself
            // The macro clip and the repeat of it playing the timeline.
            const uint64_t id = (placement.instanceKey * 0x9e3779b97f4a7c15ULL) ^ placement.passMix;
            const std::string key = timeSourceId({played->canvas, played->timeline});
            if(!seen.emplace(key, id).second) continue;
            const auto before = globalPlacementSeen.find(key);
            placedAt.emplace(placement.sequence, PlacedAt{placement.map.toSequence(playheadBeat),
                                                          before == globalPlacementSeen.end() || before->second != id});
        }
        globalPlacementSeen = std::move(seen);
    } else globalPlacementSeen.clear();
    // The paths a Global Track already moves at this beat: where a placed
    // timeline's and one of a timeline around it hold the same parameter,
    // the outer one has it (the cache has the outer ones first).
    std::unordered_set<std::string_view> moved;
    const uint64_t frameNumber = static_cast<uint64_t>(ofGetFrameNum());
    const uint64_t nodeGeneration = nodeGraphGeneration();
    static const std::string floatType = typeid(float).name(), intType = typeid(int).name();
    static const std::string floatVectorType = typeid(std::vector<float>).name(), intVectorType = typeid(std::vector<int>).name();
    for(auto& entry : globalChannelsCache) {
        const auto& clip = *entry.clip;
        double beat = playheadBeat;
        if(entry.sequence != &playedSequence) {
            const auto placed = placedAt.find(entry.sequence);
            if(placed == placedAt.end()) continue; // no clip plays its timeline here
            beat = placed->second.beat;
            // Another clip (or repeat) playing it starts: what the track
            // last wrote says nothing about the values now.
            if(placed->second.started)
                for(const auto& channel : entry.channels) globalLastApplied.erase(channel.path);
        }
        if(clip.muted || !isTrackAudible(*entry.track)) continue;
        if(beat < clip.startBeat - kEpsilon || beat >= clip.startBeat + clip.durationBeats) continue;
        const double sourceBeat = ofxOceanodeTimelineClipTime::timelineToSourceBeat(clip, beat);
        const auto& beats = entry.beats;
        const int count = static_cast<int>(beats.size());
        // The keyframes around the playhead: before <= playhead < after.
        const int after = static_cast<int>(std::upper_bound(beats.begin(), beats.end(), sourceBeat) - beats.begin());
        const int before = after - 1;
        // How far along the transition between them, shaped by its easing.
        float eased = 0.0f;
        if(before >= 0 && after < count) {
            const double span = beats[static_cast<size_t>(after)] - beats[static_cast<size_t>(before)];
            const float linear = span <= kEpsilon ? 0.0f
                : static_cast<float>(std::max(0.0, std::min(1.0, (sourceBeat - beats[static_cast<size_t>(before)]) / span)));
            const auto& ease = entry.eases[static_cast<size_t>(before)];
            eased = ofxOceanodeTimelineCurve::sigmoidFlex(linear, ease.inflection, ease.steepness);
        }
        bool colorResolved = false;
        ofColor movingColor;
        // The keyframe the playhead rests on, if any (a seek to one may land
        // a hair before it).
        const double keyframeReach = 1e-3;
        const int onKeyframe = before >= 0 && std::abs(sourceBeat - beats[static_cast<size_t>(before)]) < keyframeReach ? before
                             : after < count && std::abs(beats[static_cast<size_t>(after)] - sourceBeat) < keyframeReach ? after : -1;
        for(auto& channel : entry.channels) {
            // Explicit automation wins, on this timeline or an outer one.
            if(bindingsByPathCache.count(channel.path) > 0) continue;
            if(pathDrivenElsewhere && pathDrivenElsewhere(channel.path)) continue;
            // A parameter not found waits (see kMissingTargetRetryFrames); a
            // node made or deleted since may be it, so that ends the wait.
            if(frameNumber < channel.retryFrame && nodeGeneration == channel.retryGeneration) continue;
            auto* parameter = findParameterCached(channel.path);
            if(parameter == nullptr) {
                channel.retryFrame = frameNumber + kMissingTargetRetryFrames;
                channel.retryGeneration = nodeGeneration;
                // What was written to it went with it: the parameter found
                // again (its node made anew) is written even if the value
                // has not moved since.
                globalLastApplied.erase(channel.path);
                continue;
            }
            if(parameter != channel.foundParameter) {
                // Another parameter than last time (its node made anew): what
                // was written went with the old one.
                globalLastApplied.erase(channel.path);
                channel.foundParameter = parameter;
            }
            if(parameter->hasInConnection()) continue;
            const std::string type = parameter->valueType();
            if(channel.kind == 0) {
                // Only controls are written: a keyframe made before the
                // capture followed this rule may hold other values.
                const auto control = globalControlOf(*parameter);
                // Numbers interpolate, lists of any length included; a
                // dropdown's options, a parameter its node switches, and
                // everything else, hold.
                const bool scalar = type == floatType || type == intType;
                bool numeric = control.control && !control.discrete &&
                               (scalar || type == floatVectorType || type == intVectorType) &&
                               ofxOceanodeTimelineDropdownOptions(*parameter).empty();
                if(numeric) {
                    channel.numbers.assign(channel.texts.size(), {});
                    for(size_t index = 0; index < channel.texts.size() && numeric; ++index) {
                        if(channel.texts[index] == nullptr) continue;
                        auto& numbers = channel.numbers[index];
                        automationText::forEachToken(*channel.texts[index], [&](const char* begin, const char* end) {
                            numbers.push_back(static_cast<float>(automationText::parse(begin, end)));
                        });
                        if(numbers.empty()) numeric = false;
                    }
                }
                if(!numeric) channel.numbers.clear();
                channel.logarithmic = control.logarithmic;
                channel.kind = !control.control ? 3 : numeric ? 1 : 2;
            }
            if(channel.kind == 3) continue;
            // The nearest keyframes holding this parameter, each side.
            int a = std::min(before, count - 1), b = std::max(after, 0);
            while(a >= 0 && channel.texts[static_cast<size_t>(a)] == nullptr) --a;
            while(b < count && channel.texts[static_cast<size_t>(b)] == nullptr) ++b;
            if(a < 0 && b >= count) continue;
            if(a < 0) a = b;       // before its first keyframe: held
            if(b >= count) b = a;  // after its last
            // (Only kept while placed timelines have Global Tracks too.)
            if(anyPlaced && !moved.insert(channel.path).second) continue;
            auto& last = globalLastApplied[channel.path];
            if(channel.kind == 1) {
                const auto& from = channel.numbers[static_cast<size_t>(a)];
                const auto& to = channel.numbers[static_cast<size_t>(b)];
                const double span = beats[static_cast<size_t>(b)] - beats[static_cast<size_t>(a)];
                // (A parameter some keyframes in between lack crosses them in a straight line.)
                const float t = a == b || span <= kEpsilon ? 0.0f
                    : a == before && b == after ? eased
                    : static_cast<float>(std::max(0.0, std::min(1.0, (sourceBeat - beats[static_cast<size_t>(a)]) / span)));
                // Shown on its node. Between two keyframes: what differs
                // between them. On a keyframe: what the transition leaving it
                // moves, in the track's colour, and what the one that arrived
                // at it moved, a quarter darker (leaving wins for both).
                if(primary != nullptr) {
                    bool leaving = false, arrived = false;
                    const auto& texts = channel.texts;
                    if(onKeyframe >= 0 && texts[static_cast<size_t>(onKeyframe)] != nullptr) {
                        const auto& here = channel.numbers[static_cast<size_t>(onKeyframe)];
                        int next = onKeyframe + 1, previous = onKeyframe - 1;
                        while(next < count && texts[static_cast<size_t>(next)] == nullptr) ++next;
                        while(previous >= 0 && texts[static_cast<size_t>(previous)] == nullptr) --previous;
                        leaving = next < count && channel.numbers[static_cast<size_t>(next)] != here;
                        arrived = previous >= 0 && channel.numbers[static_cast<size_t>(previous)] != here;
                    } else leaving = t > 0.0f && t < 1.0f && from != to;
                    if(leaving || arrived) {
                        // In the colour the track has now: this copy's is the one
                        // it had when last rebuilt (a colour is not content).
                        if(!colorResolved) {
                            colorResolved = true;
                            movingColor = entry.track->color;
                            // (A placed timeline's track: in the timeline it is kept in.)
                            const auto* placedCopy = playedMacroOf(*entry.sequence);
                            const TimelineRef sourceRef = placedCopy == nullptr ? engineRef
                                : TimelineRef{placedCopy->canvas, placedCopy->timeline};
                            if(const auto* source = primary->timelineFor(sourceRef))
                                for(const auto& track : source->tracks)
                                    if(track.id == entry.track->id) { movingColor = track.color; break; }
                        }
                        ofColor shown = movingColor;
                        if(!leaving) {
                            shown.r = static_cast<unsigned char>(shown.r * 0.75f);
                            shown.g = static_cast<unsigned char>(shown.g * 0.75f);
                            shown.b = static_cast<unsigned char>(shown.b * 0.75f);
                        }
                        primary->noteGlobalMoving(channel.path, shown);
                    }
                }
                std::vector<float> value = t <= 0.0f ? from
                    : blendGlobalNumbers(from, to, t, type == intType || type == intVectorType, channel.logarithmic);
                if(value.empty()) continue;
                // A MacroMixer morph blends the track in through the
                // parameter's automation filter: what the filter returns
                // moves with the morph, so the track writes on every pass
                // while one is set, and once more after it is gone to land
                // on its own value.
                const bool blending = parameter->hasAutomationFilter();
                if(blending) globalPassFiltered = true; // (repeats of this pass must run)
                if(!blending && !last.blended && last.numbers == value) continue;
                ofxOceanodeAbstractParameter::AutomationWriteScope writing(*parameter);
                if(type == floatType) {
                    auto& typed = parameter->cast<float>();
                    auto& target = typed.getParameter();
                    const float next = typed.filterAutomationValue(value[0]);
                    if(target.get() != next) target.set(next);
                } else if(type == intType) {
                    auto& typed = parameter->cast<int>();
                    auto& target = typed.getParameter();
                    const int next = typed.filterAutomationValue(static_cast<int>(std::lround(value[0])));
                    if(target.get() != next) target.set(next);
                } else if(type == floatVectorType) {
                    auto& typed = parameter->cast<std::vector<float>>();
                    auto& target = typed.getParameter();
                    const auto next = typed.filterAutomationValue(value);
                    if(target.get() != next) target.set(next);
                } else {
                    auto& typed = parameter->cast<std::vector<int>>();
                    auto& target = typed.getParameter();
                    std::vector<int> rounded(value.size());
                    for(size_t i = 0; i < value.size(); ++i) rounded[i] = static_cast<int>(std::lround(value[i]));
                    const auto next = typed.filterAutomationValue(rounded);
                    if(target.get() != next) target.set(next);
                }
                last.numbers = std::move(value);
                last.text.clear();
                last.blended = blending;
            } else {
                // Held: the keyframe before the playhead (the first one, ahead of it).
                const std::string& text = *channel.texts[static_cast<size_t>(a)];
                if(last.numbers.empty() && last.text == text) continue;
                applyAutomationValue(*parameter, text, type);
                last.numbers.clear();
                last.text = text;
                last.blended = false;
            }
        }
    }
}

void ofxOceanodeTimelineManager::setLiveOverride(const std::string& trackId, const std::string& bindingId, const std::string& value) {
    if(!isEngine()) {
        // Playback state: the engine playing the edit target's (noted here
        // until it plays, so it comes up with the override).
        if(auto* engine = syncedEngine(editTarget)) engine->setLiveOverride(trackId, bindingId, value);
        else if(!editTarget.timeline.empty()) noteLiveOverride(editTarget, trackId, bindingId, value);
        return;
    }
    if(auto* binding = getBinding(trackId, bindingId)) {
        stateCaptureManualOverrideKeys.erase(trackId + "\x1f" + bindingId);
        binding->hasLiveOverride = true;
        binding->liveOverrideValue = value;
        // Kept by the primary, to come back after a rebuild of this copy.
        if(isEngine()) primary->noteLiveOverride(engineRef, trackId, bindingId, value);
    }
}

void ofxOceanodeTimelineManager::setLiveOverride(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                 const std::string& bindingId, const std::string& value) {
    if(auto* engine = syncedEnginePlaying(sequence)) engine->setLiveOverride(trackId, bindingId, value);
    else if(!isEngine()) {
        TimelineRef ref;
        if(refOf(sequence, ref)) noteLiveOverride(ref, trackId, bindingId, value);
    }
}

void ofxOceanodeTimelineManager::clearLiveOverride(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                   const std::string& bindingId) {
    if(auto* engine = enginePlaying(sequence)) engine->clearLiveOverride(trackId, bindingId);
    else if(!isEngine()) {
        // No engine yet (or no longer): nothing to come back.
        TimelineRef ref;
        if(refOf(sequence, ref)) forgetLiveOverride(ref, trackId, bindingId);
    }
}

void ofxOceanodeTimelineManager::setPianoKeyPreview(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                    const std::string& clipId, const std::string& laneId, int pitch) {
    if(auto* engine = syncedEnginePlaying(sequence)) engine->setPianoKeyPreview(trackId, clipId, laneId, pitch);
}

void ofxOceanodeTimelineManager::setPianoChordPreview(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                      const std::string& clipId, const std::string& laneId, const std::vector<int>& pitches) {
    if(auto* engine = syncedEnginePlaying(sequence)) engine->setPianoChordPreview(trackId, clipId, laneId, pitches);
}

void ofxOceanodeTimelineManager::clearPianoKeyPreview(const ofxOceanodeTimelineSequence& sequence, const std::string& trackId,
                                                      const std::string& clipId, const std::string& laneId) {
    if(auto* engine = enginePlaying(sequence)) engine->clearPianoKeyPreview(trackId, clipId, laneId);
}

void ofxOceanodeTimelineManager::dropStateCaptureOverride(const std::string& trackId, const std::string& bindingId) {
    if(stateCaptureManualOverrideKeys.erase(trackId + "\x1f" + bindingId) == 0) return;
    if(auto* binding = getBinding(trackId, bindingId)) {
        binding->hasLiveOverride = false;
        binding->liveOverrideValue.clear();
    }
}

void ofxOceanodeTimelineManager::noteStateCaptured(const std::string& absolutePath, const std::string& value) {
    stateCaptureLastAppliedValues[absolutePath] = value;
}

// A path as a sequence keeps it (relative to its canvas), from the root.
std::string ofxOceanodeTimelineManager::absolutePathOf(const ofxOceanodeTimelineSequence& sequence, const std::string& path) const {
    if(sequence.base == nullptr || sequence.base == container) return path;
    return absolutePathIn(sequence.base->getCanvasID(), path);
}

void ofxOceanodeTimelineManager::setPianoKeyPreview(const std::string& trackId, const std::string& clipId,
                                                    const std::string& laneId, int pitch) {
    setPianoChordPreview(trackId, clipId, laneId, std::vector<int>{pitch});
}

void ofxOceanodeTimelineManager::setPianoChordPreview(const std::string& trackId, const std::string& clipId,
                                                      const std::string& laneId, const std::vector<int>& pitches) {
    if(!isEngine()) {
        // Sounded by the engine playing the edit target.
        if(auto* engine = syncedEngine(editTarget)) engine->setPianoChordPreview(trackId, clipId, laneId, pitches);
        return;
    }
    if(pitches.empty()) return;
    const auto* track = getTrack(trackId);
    const auto* clip = getClip(trackId, clipId);
    const auto* lane = getLane(trackId, clipId, laneId);
    if(track == nullptr || clip == nullptr || lane == nullptr) return;
    ofxOceanodeTimelinePianoVoicing voicing;
    computeLaneVoicing(*track, *clip, *lane, voicing);
    // The slot each key sounds in: a kit's pad, else one voice per key.
    std::vector<int> slots;
    for(size_t i = 0; i < pitches.size(); ++i) {
        const int slot = voicing.kit ? pitches[i] - kKitBaseNote : static_cast<int>(i);
        if(slot < 0 || (voicing.kit && slot >= voicing.outputWidth)) continue;
        slots.push_back(slot);
    }
    if(slots.empty()) return;
    const int highestSlot = *std::max_element(slots.begin(), slots.end());
    // An instrument of one voice takes one value, spread to all its channels
    // (as playback writes it): two would leave the second channel silent.
    const bool oneVoice = voicing.instrument && !voicing.kit && voicing.outputWidth <= 1 && highestSlot == 0;
    auto width = [&](const ofxOceanodeTimelineParameterBinding& binding) {
        if(oneVoice) return static_cast<size_t>(1);
        size_t size = static_cast<size_t>(std::max({voicing.outputWidth, highestSlot + 1, 2}));
        if(auto* parameter = findParameterCached(binding.parameterPath)) {
            if(binding.valueType == typeid(std::vector<float>).name())
                size = std::max(size, parameter->cast<std::vector<float>>().getParameter().get().size());
            else if(binding.valueType == typeid(std::vector<int>).name())
                size = std::max(size, parameter->cast<std::vector<int>>().getParameter().get().size());
        }
        return size;
    };
    auto isVector = [](const std::string& type) {
        return type == typeid(std::vector<float>).name() || type == typeid(std::vector<int>).name() ||
               type == typeid(std::vector<bool>).name();
    };
    // A chord needs a voice per key on both gate and pitch; otherwise only the
    // first key (the one grabbed) sounds, as a single key does.
    const auto* gate = getBinding(trackId, lane->pianoGateBindingId);
    const auto* pitchBinding = voicing.kit ? nullptr : getBinding(trackId, lane->pianoPitchBindingId);
    const bool polyphonic = voicing.kit || (gate != nullptr && isVector(gate->valueType) &&
        (pitchBinding == nullptr || isVector(pitchBinding->valueType)));
    if(!polyphonic) slots.resize(1);
    if(gate != nullptr) {
        const bool level = voicing.instrument && lane->pianoVelocityBindingId.empty() &&
            (gate->valueType == typeid(float).name() || gate->valueType == typeid(std::vector<float>).name());
        const std::string on = level ? automationText::formatFloat(lane->pianoDefaultVelocity) : std::string("1");
        std::string value = on;
        if(isVector(gate->valueType)) {
            std::vector<std::string> gateSlots(width(*gate), "0");
            for(int slot : slots) if(slot < static_cast<int>(gateSlots.size())) gateSlots[slot] = on;
            value = joinAutomationValues(gateSlots);
        }
        setLiveOverride(trackId, gate->id, value);
        playingPianoGatePaths.insert(gate->parameterPath);
    }
    if(pitchBinding != nullptr) {
        if(slots.size() == 1) {
            setLiveOverride(trackId, pitchBinding->id, automationText::formatInt(pitches.front()));   // a scalar: broadcast to every voice
        } else {
            // Voices past the chord keep its last key (their gates stay closed).
            std::vector<std::string> pitchSlots(width(*pitchBinding), automationText::formatInt(pitches[slots.size() - 1]));
            for(size_t i = 0; i < slots.size() && slots[i] < static_cast<int>(pitchSlots.size()); ++i)
                pitchSlots[slots[i]] = automationText::formatInt(pitches[i]);
            setLiveOverride(trackId, pitchBinding->id, joinAutomationValues(pitchSlots));
        }
    }
}

void ofxOceanodeTimelineManager::clearPianoKeyPreview(const std::string& trackId, const std::string& clipId,
                                                      const std::string& laneId) {
    if(!isEngine()) {
        if(auto* engine = engineFor(editTarget)) engine->clearPianoKeyPreview(trackId, clipId, laneId);
        return;
    }
    const auto* lane = getLane(trackId, clipId, laneId);
    if(lane == nullptr) return;
    if(!lane->pianoGateBindingId.empty()) clearLiveOverride(trackId, lane->pianoGateBindingId);
    if(!lane->pianoPitchBindingId.empty()) clearLiveOverride(trackId, lane->pianoPitchBindingId);
}

void ofxOceanodeTimelineManager::clearLiveOverride(const std::string& trackId, const std::string& bindingId) {
    if(!isEngine()) {
        if(!editTarget.timeline.empty()) forgetLiveOverride(editTarget, trackId, bindingId);
        if(auto* engine = engineFor(editTarget)) engine->clearLiveOverride(trackId, bindingId);
        return;
    }
    primary->forgetLiveOverride(engineRef, trackId, bindingId);
    if(auto* binding = getBinding(trackId, bindingId)) {
        stateCaptureManualOverrideKeys.erase(trackId + "\x1f" + bindingId);
        binding->hasLiveOverride = false;
        binding->liveOverrideValue.clear();
    }
}

void ofxOceanodeTimelineManager::clear() {
    forgetChannelMemo();   // (what the frame found belongs to the project before)
    reharmonizeGates.clear();
    // A new project: no keyboard voices held over its tracks.
    if(!isEngine()) {
        ofxOceanodeTimelineLiveOverlay::voices().clear();
        liveTracks.clear();
        liveHeld.clear();
        takes.clear();
    }
    if(!replayingTimelineEdit) clearTimelineHistory();
    // A paste not answered yet was into the patch going away.
    pendingClipboardPaste = {};
    clipboardPasteRequested = false;
    // Correct anything already queued on a backend while the bindings that
    // know the right values still exist (afterwards a queued gate-on would
    // play with nothing to turn it off).
    invalidateSchedule();
    for(const auto& timeline : rootTimelines.timelines)
        for(const auto& track : timeline->tracks) clearTimelineFlag(track);
    for(const auto& track : playedSequence.tracks) clearTimelineFlag(track);
    liveOverrides.clear();
    lastDriverForPath.clear();
    endParameterCache();
    // The root canvas's timelines (an engine: its copy); the macros' stay.
    // Their engines hold the content going away until their next update:
    // they write nothing more of it (over what a preset load just set).
    for(auto& player : players)
        if(player->ref.canvas.empty()) player->awaitingSync = true;
    // Their Macro Morphing Tracks' engines go with them (the sources stop).
    releaseMorphEngines(true);
    rootTimelines = {};
    playedSequence.tracks.clear();
    invalidateEvaluationIndexes();
    playedSequence.clipGroups.clear();
    playedSequence.play = {};
    // Only the root's: a preset's macros load their timelines (and arm them to
    // play on load) before its root timelines are read, and those stay.
    for(auto it = playOnLoadPending.begin(); it != playOnLoadPending.end();)
        it = normalizedRef(*it).canvas.empty() ? playOnLoadPending.erase(it) : std::next(it);
    timelineWindows.clear();
    placedTimelines.clear();
    placedTimelinesValid = false;
    legacyFreeTimelines.clear();
    legacyClipFollowTimelines.clear();
    markers.clear();
    viewState = {};
    playOnPresetLoad = false;
    projectChannels = 2;
    timebase = ofxOceanodeTimelineTimebase::Beats;
    playedSequence.nextTrackNumber = 1;
    playedSequence.nextBindingNumber = 1;
    playedSequence.nextClipNumber = 1;
    playedSequence.nextLaneNumber = 1;
    playedSequence.nextGroupNumber = 1;
    pendingParameterLanes.clear();
    pendingTrackRenameId.clear();
    pendingTrackRenameRef = {};
    pendingTrackRenameIsNew = false;
    pendingNoteGroupSetupParameter = nullptr;
    pendingNoteGroupSetupRef = {};
    activeAutomationValues.clear();
    ++activeValuesRevision;
    combinedValues.clear();
    // playingPianoGatePaths survives: a gate held open by the content being
    // replaced (an undo, a preset load) is released on the next update.
    stateCaptureLastAppliedValues.clear();
    stateCaptureManualOverrideKeys.clear();
    invalidateSchedule();
    bpmAutomationEnabled = false;
    bpmLaneCollapsed = true;
    bpmLaneVisible = false;
    bpmMinimum = 20.0f;
    bpmMaximum = 300.0f;
    bpmAutomationPoints.clear();
    bpmCurveTensions.clear();
    bpmInterpolation = "Linear";
    bpmWander = {};
    bpmLive = {};
    loopEnabled = false;
    loopStartBeat = 0.0;
    loopEndBeat = 4.0;
    hasEvaluatedTransportBeat = false;
    lastEvaluatedTransportBeat = 0.0;
    timeSignatureNumerator = 4;
    timeSignatureDenominator = 4;
    masterGridBeats = 0.25;
}

void ofxOceanodeTimelineManager::setMasterGridBeats(double beats) {
    masterGridBeats = std::isfinite(beats) ? ofClamp(beats, 0.0, 16.0) : 0.25;
}

void ofxOceanodeTimelineManager::retimeForBpmChange(float oldBpm, float newBpm) {
    if(timebase != ofxOceanodeTimelineTimebase::Time ||
       oldBpm <= 0.0f || newBpm <= 0.0f) return;
    const double scale = static_cast<double>(newBpm) / static_cast<double>(oldBpm);
    if(!std::isfinite(scale) || scale <= 0.0 || std::abs(scale - 1.0) <= kEpsilon) return;

    // These values live directly in global timeline-beat space (the loop:
    // the one this manager plays with; each timeline's own is retimed below).
    for(auto& marker : markers) marker.beat *= scale;
    for(auto& point : bpmAutomationPoints) point.beat *= scale;
    loopStartBeat *= scale;
    loopEndBeat = std::max(loopStartBeat + 1.0 / 24.0, loopEndBeat * scale);

    // Every timeline in global beat space: the ones following the global
    // transport (a free timeline keeps its own tempo; a dependent one its
    // host's beats). An engine's copy: the one it plays.
    auto retime = [&](ofxOceanodeTimelineSequence& sequence) {
        sequence.play.loopStartBeat *= scale;
        sequence.play.loopEndBeat = std::max(sequence.play.loopStartBeat + 1.0 / 24.0, sequence.play.loopEndBeat * scale);
        for(auto& track : sequence.tracks) {
            for(auto& point : track.waveVolumePoints) point.beat *= scale;
            for(auto& point : track.waveFilterCutoffPoints) point.beat *= scale;
            for(auto& point : track.waveFilterResonancePoints) point.beat *= scale;
            for(auto& clip : track.clips) {
                clip.startBeat *= scale;
                clip.durationBeats = std::max(1.0 / 24.0, clip.durationBeats * scale);
                for(auto& lane : clip.lanes) {
                    lane.windowInBeats *= scale;
                    if(lane.windowOutBeats >= 0.0) lane.windowOutBeats *= scale;
                }
                clip.waveFadeInBeats *= scale;
                clip.waveFadeOutBeats *= scale;
                // Local lane data remains untouched. Scaling the local-to-global
                // mapping is enough to preserve the absolute time of every step,
                // note, curve point, LFO cycle and audio sample inside the clip.
                clip.contentStretch = std::max(1.0 / 1024.0, clip.contentStretch * scale);
                if(track.isWaveTrack) normalizeWaveClipMapping(clip);
            }
        }
    };
    if(isEngine() || container == nullptr) retime(editSequence());
    else
        for(const auto& ref : allTimelines())
            if(auto* sequence = timelineFor(ref); sequence != nullptr && followsGlobalTransport(*sequence)) retime(*sequence);

    retriggerGapBeats = ofClamp(retriggerGapBeats * scale, 1.0 / 192.0, 0.25);
    tempoSecondsCacheValid = false;
    hasEvaluatedTransportBeat = false;
    invalidateEvaluationIndexes();
    invalidateSchedule();
}

void ofxOceanodeTimelineManager::setTimeSignature(int numerator, int denominator) {
    const double previousBeatsPerBar = getBeatsPerBar();
    timeSignatureNumerator = std::max(1, numerator);
    timeSignatureDenominator = std::max(1, denominator);
    // A loop never switched on, still one bar long, follows the new meter:
    // the one this manager plays with, and each timeline's own on the
    // timelines in this meter (linked to the global transport).
    auto followBar = [&](bool enabled, double startBeat, double& endBeat) {
        if(!enabled && std::abs(startBeat) <= kEpsilon && std::abs(endBeat - previousBeatsPerBar) <= kEpsilon)
            endBeat = getBeatsPerBar();
    };
    followBar(loopEnabled, loopStartBeat, loopEndBeat);
    if(!isEngine() && container != nullptr)
        for(const auto& ref : allTimelines())
            if(auto* sequence = timelineFor(ref); sequence != nullptr && followsGlobalTransport(*sequence))
                followBar(sequence->play.loopEnabled, sequence->play.loopStartBeat, sequence->play.loopEndBeat);
}


// ---------------------------------------------------------------------------
// The same editing operations on the main timeline
// ---------------------------------------------------------------------------

std::string ofxOceanodeTimelineManager::createTrack(const std::string& requestedName) {
    return createTrack(editSequence(), requestedName);
}

std::string ofxOceanodeTimelineManager::createMorphTrack(const std::string& requestedName) {
    return createMorphTrack(editSequence(), requestedName);
}

std::string ofxOceanodeTimelineManager::createMorphClip(const std::string& trackId, const std::string& sourceId,
                                                        double startBeat, double durationBeats) {
    return createMorphClip(editSequence(), trackId, sourceId, startBeat, durationBeats);
}

std::string ofxOceanodeTimelineManager::appendMorphClip(const std::string& trackId, const std::string& sourceId,
                                                        double durationBeats, double overlapSeconds) {
    return appendMorphClip(editSequence(), trackId, sourceId, durationBeats, overlapSeconds);
}

std::string ofxOceanodeTimelineManager::insertTrackCopy(ofxOceanodeTimelineTrack copy, const std::string& name, size_t index) {
    return insertTrackCopy(editSequence(), copy, name, index);
}

std::string ofxOceanodeTimelineManager::duplicateTrack(const std::string& trackId) {
    return duplicateTrack(editSequence(), trackId);
}

std::vector<std::pair<std::string, std::string>> ofxOceanodeTimelineManager::breakClipLanesIntoTracks(const std::string& trackId, const std::string& clipId) {
    return breakClipLanesIntoTracks(editSequence(), trackId, clipId);
}

std::string ofxOceanodeTimelineManager::createWaveTrack(const std::string& requestedName) {
    return createWaveTrack(editSequence(), requestedName);
}

std::string ofxOceanodeTimelineManager::createWaveVolumeLane(const std::string& trackId, const std::string& clipId) {
    return createWaveVolumeLane(editSequence(), trackId, clipId);
}

std::vector<ofxOceanodeTimelineCurvePoint>& ofxOceanodeTimelineManager::getWaveTrackVolumePoints(const std::string& trackId) {
    return getWaveTrackVolumePoints(editSequence(), trackId);
}

const std::vector<ofxOceanodeTimelineCurvePoint>& ofxOceanodeTimelineManager::getWaveTrackVolumePoints(const std::string& trackId) const {
    return getWaveTrackVolumePoints(editSequence(), trackId);
}

bool ofxOceanodeTimelineManager::addWaveTrackVolumePoint(const std::string& trackId, double beat, float value) {
    return addWaveTrackVolumePoint(editSequence(), trackId, beat, value);
}

bool ofxOceanodeTimelineManager::removeWaveTrackVolumePoint(const std::string& trackId, double beat, double epsilon) {
    return removeWaveTrackVolumePoint(editSequence(), trackId, beat, epsilon);
}

bool ofxOceanodeTimelineManager::renameTrack(const std::string& trackId, const std::string& requestedName) {
    return renameTrack(editSequence(), trackId, requestedName);
}

bool ofxOceanodeTimelineManager::removeTrack(const std::string& trackId) {
    return removeTrack(editSequence(), trackId);
}

ofxOceanodeTimelineTrack* ofxOceanodeTimelineManager::getTrack(const std::string& trackId) {
    return getTrack(editSequence(), trackId);
}

const ofxOceanodeTimelineTrack* ofxOceanodeTimelineManager::getTrack(const std::string& trackId) const {
    return getTrack(editSequence(), trackId);
}

std::string ofxOceanodeTimelineManager::addBinding(const std::string& trackId, ofxOceanodeAbstractParameter& parameter, ofxOceanodeTimelineAutomationMode mode) {
    return addBinding(editSequence(), trackId, parameter, mode);
}

bool ofxOceanodeTimelineManager::bindClipTarget(const std::string& trackId, const std::string& clipId, const std::string& laneId, const std::string& path, ofxOceanodeTimelineTargetRole role) {
    return bindClipTarget(editSequence(), trackId, clipId, laneId, path, role);
}

bool ofxOceanodeTimelineManager::moveBinding(const std::string& trackId, const std::string& bindingId, int newIndex) {
    return moveBinding(editSequence(), trackId, bindingId, newIndex);
}

bool ofxOceanodeTimelineManager::setBindingOrder(const std::string& trackId, const std::vector<std::string>& orderedBindingIds) {
    return setBindingOrder(editSequence(), trackId, orderedBindingIds);
}

ofxOceanodeTimelineNoteGroup* ofxOceanodeTimelineManager::getNoteGroup(const std::string& trackId, const std::string& groupId) {
    return getNoteGroup(editSequence(), trackId, groupId);
}

std::string ofxOceanodeTimelineManager::createNoteGroup(const std::string& trackId, const std::string& name, const std::string& pitchBindingId, const std::string& gateBindingId, const std::string& velocityBindingId) {
    return createNoteGroup(editSequence(), trackId, name, pitchBindingId, gateBindingId, velocityBindingId);
}

bool ofxOceanodeTimelineManager::setNoteGroupRoles(const std::string& trackId, const std::string& groupId, const std::string& pitchBindingId, const std::string& gateBindingId, const std::string& velocityBindingId) {
    return setNoteGroupRoles(editSequence(), trackId, groupId, pitchBindingId, gateBindingId, velocityBindingId);
}

bool ofxOceanodeTimelineManager::setNoteGroupKitRole(const std::string& trackId, const std::string& groupId, const std::string& bindingId, int which) {
    return setNoteGroupKitRole(editSequence(), trackId, groupId, bindingId, which);
}

bool ofxOceanodeTimelineManager::removeNoteGroup(const std::string& trackId, const std::string& groupId, bool removeBindings) {
    return removeNoteGroup(editSequence(), trackId, groupId, removeBindings);
}

std::string ofxOceanodeTimelineManager::createNoteGroupClip(const std::string& trackId, const std::string& groupId, const std::string& requestedName, double startBeat, double durationBeats, std::string* laneIdOut, ofxOceanodeTimelineLaneType laneType) {
    return createNoteGroupClip(editSequence(), trackId, groupId, requestedName, startBeat, durationBeats, laneIdOut, laneType);
}

int ofxOceanodeTimelineManager::retargetParameterPaths(const std::map<std::string, std::string>& oldToNew) {
    return retargetParameterPaths(editSequence(), oldToNew);
}

bool ofxOceanodeTimelineManager::removeBinding(const std::string& trackId, const std::string& bindingId) {
    return removeBinding(editSequence(), trackId, bindingId);
}

bool ofxOceanodeTimelineManager::setBindingMode(const std::string& trackId, const std::string& bindingId, ofxOceanodeTimelineAutomationMode mode) {
    return setBindingMode(editSequence(), trackId, bindingId, mode);
}

bool ofxOceanodeTimelineManager::setBindingClamp(const std::string& trackId, const std::string& bindingId, bool clampToParameterRange) {
    return setBindingClamp(editSequence(), trackId, bindingId, clampToParameterRange);
}

int ofxOceanodeTimelineManager::captureStateAsCurvePoints(const std::string& trackId, const std::string& bindingId, double timelineBeat) {
    return captureStateAsCurvePoints(editSequence(), trackId, bindingId, timelineBeat);
}

std::string ofxOceanodeTimelineManager::createClip(const std::string& trackId, const std::string& requestedName, double startBeat, double durationBeats) {
    return createClip(editSequence(), trackId, requestedName, startBeat, durationBeats);
}


std::string ofxOceanodeTimelineManager::splitClip(const std::string& trackId, const std::string& clipId, double timelineBeat) {
    return splitClip(editSequence(), trackId, clipId, timelineBeat);
}

std::string ofxOceanodeTimelineManager::duplicateClip(const std::string& srcTrackId, const std::string& clipId, const std::string& dstTrackId, double newStartBeat, const std::string& srcLaneId, const std::string& dstBindingId) {
    return duplicateClip(editSequence(), srcTrackId, clipId, dstTrackId, newStartBeat, srcLaneId, dstBindingId);
}

int ofxOceanodeTimelineManager::separateStateCaptureClip(const std::string& trackId, const std::string& clipId) {
    return separateStateCaptureClip(editSequence(), trackId, clipId);
}

bool ofxOceanodeTimelineManager::trimClipStart(const std::string& trackId, const std::string& clipId, double newStartBeat) {
    return trimClipStart(editSequence(), trackId, clipId, newStartBeat);
}

bool ofxOceanodeTimelineManager::extendClipStart(const std::string& trackId, const std::string& clipId, double newStartBeat) {
    return extendClipStart(editSequence(), trackId, clipId, newStartBeat);
}

bool ofxOceanodeTimelineManager::renameClip(const std::string& trackId, const std::string& clipId, const std::string& requestedName) {
    return renameClip(editSequence(), trackId, clipId, requestedName);
}

bool ofxOceanodeTimelineManager::moveClipToTrack(const std::string& srcTrackId, const std::string& clipId, const std::string& dstTrackId) {
    return moveClipToTrack(editSequence(), srcTrackId, clipId, dstTrackId);
}

bool ofxOceanodeTimelineManager::removeClip(const std::string& trackId, const std::string& clipId) {
    return removeClip(editSequence(), trackId, clipId);
}

void ofxOceanodeTimelineManager::removeClipFromGroups(const std::string& trackId, const std::string& clipId) {
    return removeClipFromGroups(editSequence(), trackId, clipId);
}

std::string ofxOceanodeTimelineManager::groupClips(const std::vector<std::pair<std::string, std::string>>& members) {
    return groupClips(editSequence(), members);
}

bool ofxOceanodeTimelineManager::ungroupClip(const std::string& trackId, const std::string& clipId) {
    return ungroupClip(editSequence(), trackId, clipId);
}

const ofxOceanodeTimelineClipGroup* ofxOceanodeTimelineManager::getGroupForClip(const std::string& trackId, const std::string& clipId) const {
    return getGroupForClip(editSequence(), trackId, clipId);
}

ofxOceanodeTimelineClip* ofxOceanodeTimelineManager::getClip(const std::string& trackId, const std::string& clipId) {
    return getClip(editSequence(), trackId, clipId);
}

const ofxOceanodeTimelineClip* ofxOceanodeTimelineManager::getClip(const std::string& trackId, const std::string& clipId) const {
    return getClip(editSequence(), trackId, clipId);
}

std::string ofxOceanodeTimelineManager::createLane(const std::string& trackId, const std::string& clipId, const std::string& requestedName, ofxOceanodeTimelineLaneType type) {
    return createLane(editSequence(), trackId, clipId, requestedName, type);
}

std::string ofxOceanodeTimelineManager::duplicateLane(const std::string& trackId, const std::string& clipId, const std::string& laneId) {
    return duplicateLane(editSequence(), trackId, clipId, laneId);
}

bool ofxOceanodeTimelineManager::removeLane(const std::string& trackId, const std::string& clipId, const std::string& laneId) {
    return removeLane(editSequence(), trackId, clipId, laneId);
}

bool ofxOceanodeTimelineManager::setLaneMultiRowCount(const std::string& trackId, const std::string& clipId, const std::string& laneId, int rowCount) {
    return setLaneMultiRowCount(editSequence(), trackId, clipId, laneId, rowCount);
}

bool ofxOceanodeTimelineManager::reloadWaveform(const std::string& trackId, const std::string& clipId) {
    return reloadWaveform(editSequence(), trackId, clipId);
}

bool ofxOceanodeTimelineManager::addBindingToLane(const std::string& trackId, const std::string& clipId, const std::string& laneId, const std::string& bindingId) {
    return addBindingToLane(editSequence(), trackId, clipId, laneId, bindingId);
}

bool ofxOceanodeTimelineManager::removeBindingFromLane(const std::string& trackId, const std::string& clipId, const std::string& laneId, const std::string& bindingId) {
    return removeBindingFromLane(editSequence(), trackId, clipId, laneId, bindingId);
}

ofxOceanodeTimelineLane* ofxOceanodeTimelineManager::getLane(const std::string& trackId, const std::string& clipId, const std::string& laneId) {
    return getLane(editSequence(), trackId, clipId, laneId);
}

const ofxOceanodeTimelineLane* ofxOceanodeTimelineManager::getLane(const std::string& trackId, const std::string& clipId, const std::string& laneId) const {
    return getLane(editSequence(), trackId, clipId, laneId);
}

bool ofxOceanodeTimelineManager::setClipLaneType(const std::string& trackId, const std::string& clipId, const std::string& laneId, ofxOceanodeTimelineLaneType type) {
    return setClipLaneType(editSequence(), trackId, clipId, laneId, type);
}

bool ofxOceanodeTimelineManager::setClipTiming(const std::string& trackId, const std::string& clipId, double startBeat, double durationBeats) {
    return setClipTiming(editSequence(), trackId, clipId, startBeat, durationBeats);
}

bool ofxOceanodeTimelineManager::setTrackMuted(const std::string& trackId, bool muted) {
    return setTrackMuted(editSequence(), trackId, muted);
}

bool ofxOceanodeTimelineManager::setTrackLatencyOffset(const std::string& trackId, float milliseconds) {
    return setTrackLatencyOffset(editSequence(), trackId, milliseconds);
}

bool ofxOceanodeTimelineManager::setTrackSolo(const std::string& trackId, bool solo) {
    return setTrackSolo(editSequence(), trackId, solo);
}

bool ofxOceanodeTimelineManager::setLaneDrivesTrackSolo(const std::string& trackId, const std::string& clipId, const std::string& laneId, bool drives) {
    return setLaneDrivesTrackSolo(editSequence(), trackId, clipId, laneId, drives);
}

bool ofxOceanodeTimelineManager::setLaneTargetProbability(const std::string& trackId, const std::string& clipId, const std::string& laneId, const std::string& parameterPath, float probability) {
    return setLaneTargetProbability(editSequence(), trackId, clipId, laneId, parameterPath, probability);
}

bool ofxOceanodeTimelineManager::setLaneMuted(const std::string& trackId, const std::string& clipId, const std::string& laneId, bool muted) {
    return setLaneMuted(editSequence(), trackId, clipId, laneId, muted);
}

bool ofxOceanodeTimelineManager::setLaneSolo(const std::string& trackId, const std::string& clipId, const std::string& laneId, bool solo) {
    return setLaneSolo(editSequence(), trackId, clipId, laneId, solo);
}

bool ofxOceanodeTimelineManager::setClipChance(const std::string& trackId, const std::string& clipId, float chance) {
    return setClipChance(editSequence(), trackId, clipId, chance);
}

bool ofxOceanodeTimelineManager::setClipMuted(const std::string& trackId, const std::string& clipId, bool muted) {
    return setClipMuted(editSequence(), trackId, clipId, muted);
}

bool ofxOceanodeTimelineManager::resizeClipEnd(const std::string& trackId, const std::string& clipId, double duration, ofxOceanodeTimelineEndEdit operation) {
    return resizeClipEnd(editSequence(), trackId, clipId, duration, operation);
}

bool ofxOceanodeTimelineManager::setClipContentDuration(const std::string& trackId, const std::string& clipId, double contentDurationBeats, bool repeatContent) {
    return setClipContentDuration(editSequence(), trackId, clipId, contentDurationBeats, repeatContent);
}

bool ofxOceanodeTimelineManager::consolidateClipContent(const std::string& trackId, const std::string& clipId) {
    return consolidateClipContent(editSequence(), trackId, clipId);
}

bool ofxOceanodeTimelineManager::setClipNumber(const std::string& trackId, const std::string& clipId, const std::string& laneId, double beat, float value) {
    return setClipNumber(editSequence(), trackId, clipId, laneId, beat, value);
}

bool ofxOceanodeTimelineManager::setClipStep(const std::string& trackId, const std::string& clipId, const std::string& laneId, double startBeat, const std::string& value, double durationBeats) {
    return setClipStep(editSequence(), trackId, clipId, laneId, startBeat, value, durationBeats);
}

bool ofxOceanodeTimelineManager::removeClipStep(const std::string& trackId, const std::string& clipId, const std::string& laneId, double startBeat) {
    return removeClipStep(editSequence(), trackId, clipId, laneId, startBeat);
}

ofxOceanodeTimelineParameterBinding* ofxOceanodeTimelineManager::getBinding(const std::string& trackId, const std::string& bindingId) {
    return getBinding(editSequence(), trackId, bindingId);
}

const ofxOceanodeTimelineParameterBinding* ofxOceanodeTimelineManager::getBinding(const std::string& trackId, const std::string& bindingId) const {
    return getBinding(editSequence(), trackId, bindingId);
}

bool ofxOceanodeTimelineManager::setClipContentOffset(const std::string& trackId, const std::string& clipId, double offsetBeats) {
    return setClipContentOffset(editSequence(), trackId, clipId, offsetBeats);
}

std::string ofxOceanodeTimelineManager::createFolder(const std::string& requestedName, const std::string& parentId) {
    return createFolder(editSequence(), requestedName, parentId);
}

bool ofxOceanodeTimelineManager::moveTrack(const std::string& trackId, const std::string& parentId, size_t index) {
    return moveTrack(editSequence(), trackId, parentId, index);
}

bool ofxOceanodeTimelineManager::removeFolder(const std::string& folderId, bool keepTracks) {
    return removeFolder(editSequence(), folderId, keepTracks);
}

std::string ofxOceanodeTimelineManager::mergeClips(const std::string& trackId, const std::string& firstClipId,
                                                   const std::string& secondClipId) {
    return mergeClips(editSequence(), trackId, firstClipId, secondClipId);
}

std::string ofxOceanodeTimelineManager::mergeClips(const std::string& trackId, const std::vector<std::string>& clipIds) {
    return mergeClips(editSequence(), trackId, clipIds);
}
