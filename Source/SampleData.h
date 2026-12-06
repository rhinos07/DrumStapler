#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <memory>
#include <vector>

namespace ds
{
// Immutable sample data. It is shared between the message thread and the audio thread.
struct SampleData
{
    juce::AudioBuffer<float> buffer;   // 1 or 2 channels
    double sampleRate = 44100.0;
    juce::File file;
    juce::String factoryId;           // stable identifier of a bundled sample
    std::vector<float> peaks;          // absolute peak per display bin, range 0..1
    float peak = 0.0f;                 // absolute peak of the whole file (Normalise)

    int numFrames() const { return buffer.getNumSamples(); }
    juce::String displayName() const
    {
        return factoryId.isEmpty() ? file.getFileNameWithoutExtension() : factoryId.replaceCharacter ('_', ' ');
    }
};

using SampleDataPtr = std::shared_ptr<const SampleData>;

// Limits for every load, independent of what the file header claims.
constexpr double minSampleFileRate = 1000.0;
constexpr double maxSampleFileRate = 768000.0;
constexpr juce::int64 maxSampleFrames = 30 * 384000;   // 30 s at 384 kHz, about 88 MB in stereo

// Loads a WAV/AIFF/FLAC/OGG file. Returns nullptr if the file cannot be read; error, if given, then says why.
// Files longer than maxSeconds (or maxSampleFrames) are truncated.
SampleDataPtr loadSampleFile (juce::AudioFormatManager& formats, const juce::File& file, double maxSeconds = 30.0,
                              juce::String* error = nullptr);
SampleDataPtr loadFactorySample (juce::AudioFormatManager& formats, const juce::String& id);

// Returns the audio files in the folder, sorted by name.
juce::Array<juce::File> listAudioFilesInFolder (const juce::File& folder);

bool isSupportedAudioFile (const juce::File& file);
} // namespace ds
