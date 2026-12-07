#include "SampleData.h"
#include "BinaryData.h"
#include <algorithm>
#include <iterator>
#include <new>

namespace ds
{
bool isSupportedAudioFile (const juce::File& file)
{
    return file.existsAsFile()
        && file.hasFileExtension ("wav;aif;aiff;flac;ogg");
}

namespace
{
std::shared_ptr<SampleData> readSample (std::unique_ptr<juce::AudioFormatReader> reader, double maxSeconds,
                                        juce::String* error = nullptr)
{
    auto fail = [error] (const juce::String& why) -> std::shared_ptr<SampleData>
    {
        if (error != nullptr)
            *error = why;
        return nullptr;
    };
    if (reader == nullptr)
        return fail ("The file is not a readable audio file.");
    if (reader->lengthInSamples <= 0)
        return fail ("The file contains no audio.");
    // The header decides the buffer size: an implausible rate means a damaged or foreign file.
    if (! (reader->sampleRate >= minSampleFileRate && reader->sampleRate <= maxSampleFileRate))
        return fail ("The file claims a sample rate of " + juce::String (reader->sampleRate, 0)
                     + " Hz; only " + juce::String (minSampleFileRate, 0) + " to " + juce::String (maxSampleFileRate, 0)
                     + " Hz can be loaded.");

    auto data = std::make_shared<SampleData>();
    data->sampleRate = reader->sampleRate;

    const auto maxFrames = juce::jmin (maxSampleFrames, (juce::int64) (juce::jmax (0.0, maxSeconds) * reader->sampleRate));
    const auto frames = (int) juce::jlimit ((juce::int64) 1, maxSampleFrames, juce::jmin (reader->lengthInSamples, maxFrames));
    const auto channels = (int) juce::jlimit (1u, 2u, reader->numChannels);

    try
    {
        data->buffer.setSize (channels, frames);
    }
    catch (const std::bad_alloc&)
    {
        return fail ("Not enough memory to load the file.");
    }
    // A header that claims more audio than the file holds reads as silence after the real end.
    reader->read (&data->buffer, 0, frames, 0, true, channels > 1);

    for (int ch = 0; ch < channels; ++ch)
        data->peak = juce::jmax (data->peak, data->buffer.getMagnitude (ch, 0, frames));

    // Peaks for the waveform display
    constexpr int numBins = 256;
    data->peaks.assign (numBins, 0.0f);
    for (int bin = 0; bin < numBins; ++bin)
    {
        const int s0 = (int) ((juce::int64) bin * frames / numBins);
        const int s1 = juce::jmax (s0 + 1, (int) ((juce::int64) (bin + 1) * frames / numBins));
        float peak = 0.0f;
        for (int ch = 0; ch < channels; ++ch)
        {
            const auto range = data->buffer.findMinMax (ch, s0, juce::jmin (s1, frames) - s0);
            peak = juce::jmax (peak, std::abs (range.getStart()), std::abs (range.getEnd()));
        }
        data->peaks[(size_t) bin] = juce::jmin (1.0f, peak);
    }

    return data;
}
}

SampleDataPtr loadSampleFile (juce::AudioFormatManager& formats, const juce::File& file, double maxSeconds,
                              juce::String* error)
{
    if (! isSupportedAudioFile (file))
    {
        if (error != nullptr)
            *error = file.existsAsFile() ? "Only WAV, AIFF, FLAC and OGG files can be loaded." : "The file does not exist.";
        return nullptr;
    }

    auto data = readSample (std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (file)), maxSeconds, error);
    if (data != nullptr)
        data->file = file;
    return data;
}

SampleDataPtr loadFactorySample (juce::AudioFormatManager& formats, const juce::String& id)
{
    static const char* const sampleIds[] { "kick_attack", "snare_body", "clap_burst", "hat_metal", "rim_click", "shaker" };
    if (std::none_of (std::begin (sampleIds), std::end (sampleIds), [&] (const char* entry) { return id == entry; }))
        return nullptr;

    int size = 0;
    const auto* wav = BinaryData::getNamedResource ((id + "_wav").toRawUTF8(), size);
    if (wav == nullptr)
        return nullptr;

    auto input = std::make_unique<juce::MemoryInputStream> (wav, (size_t) size, false);
    auto data = readSample (std::unique_ptr<juce::AudioFormatReader> (formats.createReaderFor (std::move (input))), 30.0);
    if (data != nullptr)
        data->factoryId = id;
    return data;
}

juce::Array<juce::File> listAudioFilesInFolder (const juce::File& folder)
{
    juce::Array<juce::File> result;
    if (! folder.isDirectory())
        return result;

    for (const auto& entry : juce::RangedDirectoryIterator (folder, false, "*", juce::File::findFiles))
        if (isSupportedAudioFile (entry.getFile()))
            result.add (entry.getFile());

    struct NaturalOrder
    {
        static int compareElements (const juce::File& a, const juce::File& b)
        {
            return a.getFileName().compareNatural (b.getFileName());
        }
    } sorter;
    result.sort (sorter);
    return result;
}
} // namespace ds
