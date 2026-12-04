#include "SampleData.h"

namespace ds
{
bool isSupportedAudioFile (const juce::File& file)
{
    return file.existsAsFile()
        && file.hasFileExtension ("wav;aif;aiff;flac;ogg");
}

SampleDataPtr loadSampleFile (juce::AudioFormatManager& formats, const juce::File& file, double maxSeconds)
{
    if (! isSupportedAudioFile (file))
        return nullptr;

    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0)
        return nullptr;

    auto data = std::make_shared<SampleData>();
    data->file = file;
    data->sampleRate = reader->sampleRate;

    const auto maxFrames = (juce::int64) (maxSeconds * reader->sampleRate);
    const auto frames = (int) juce::jmin (reader->lengthInSamples, maxFrames);
    const auto channels = (int) juce::jlimit (1u, 2u, reader->numChannels);

    data->buffer.setSize (channels, frames);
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
