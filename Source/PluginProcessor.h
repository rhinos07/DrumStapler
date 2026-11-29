#pragma once

#include "DrumVoice.h"
#include "FxChain.h"
#include "Parameters.h"
#include "SampleData.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

class DrumStaplerProcessor : public juce::AudioProcessor,
                            public juce::ChangeBroadcaster,
                            private juce::Timer
{
public:
    DrumStaplerProcessor();
    ~DrumStaplerProcessor() override;

    // AudioProcessor
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "DrumStapler"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // Samples (call from the message thread)
    bool loadSampleIntoLayer (int layer, const juce::File& file);
    void clearLayer (int layer);
    ds::SampleDataPtr getLayerSample (int layer) const;

    // Impulse response for the room (call from the message thread)
    bool loadImpulse (const juce::File& file);
    juce::File getImpulseFile() const { return impulseFile; }

    // Folder of the old sample library; used as start folder in the browser.
    juce::File getLibraryFolder() const { return libraryFolder; }
    void setLibraryFolder (const juce::File& folder);

    // Plays one hit from the editor (pad button).
    void triggerAudition (int velocity) { pendingAudition.store (juce::jlimit (1, 127, velocity)); }

    // Preset files (XML)
    bool savePresetFile (const juce::File& file);
    bool loadPresetFile (const juce::File& file);

    // Renders one hit offline with a copy of the given state.
    static juce::AudioBuffer<float> renderHitOffline (const juce::MemoryBlock& state, double sampleRate,
                                                      double maxSeconds, int velocity);
    static bool writeWavFile (const juce::AudioBuffer<float>& buffer, double sampleRate, const juce::File& file);

    juce::AudioProcessorValueTreeState apvts;

private:
    void timerCallback() override;
    void handleNoteOn (int note, int velocity);
    void buildVoiceSetup (int note, int velocity, ds::VoiceSetup& setup);
    ds::FxSettings readFxSettings() const;
    void renderVoices (juce::AudioBuffer<float>& buffer, int start, int num);
    void storeSample (int layer, ds::SampleDataPtr data);
    juce::File resolveFile (const juce::String& path) const;
    float param (const juce::String& id) const;

    juce::AudioFormatManager formatManager;

    struct SampleSlot
    {
        mutable juce::SpinLock lock;
        ds::SampleDataPtr data;
    };
    std::array<SampleSlot, ds::numSampleLayers> slots;
    std::vector<ds::SampleDataPtr> graveyard;   // old samples; released on the message thread
    juce::CriticalSection graveyardLock;

    juce::File impulseFile;
    juce::File libraryFolder;

    std::array<ds::DrumVoice, ds::maxVoices> voices;
    juce::uint64 voiceCounter = 0;
    juce::Random random;
    ds::FxChain fx;
    double currentSampleRate = 44100.0;
    int preparedBlockSize = 512;
    double currentBpm = 120.0;
    std::atomic<int> pendingAudition { 0 };

    std::unique_ptr<juce::PropertiesFile> settings;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumStaplerProcessor)
};
