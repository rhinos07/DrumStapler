#pragma once

#include "DrumVoice.h"
#include "EditorViewState.h"
#include "FxChain.h"
#include "Modulation.h"
#include "Parameters.h"
#include "SampleData.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>
#include <map>
#include <optional>

namespace ds
{
// One note of a Stacker import: what the import does not convert or only approximates.
// 'channel' is set where the note is made; it is never read from the text.
struct ImportNote
{
    enum class Kind { notConverted, approximated, missingFile };
    static constexpr int general = -1, delay = 4, impulse = 5;     // other values: channels 0..3

    int channel = general;
    Kind kind = Kind::notConverted;
    juce::String text;
};
} // namespace ds

class DrumStaplerProcessor : public juce::AudioProcessor,
                            public juce::ChangeBroadcaster,
                            private juce::Timer,
                            private juce::AsyncUpdater,
                            private juce::AudioProcessorValueTreeState::Listener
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
    // The tail a host renders after the end of a clip (Freeze, Bounce), from the effects of the last block: see
    // tailSecondsFor(). Lock-free, any thread.
    double getTailLengthSeconds() const override { return hostTailSeconds.load(); }
    // Issue #70: a conservative tail for these settings: 0.5 s for the hit itself, plus the ring of the channel
    // flangers (feedback down to -80 dB, at most 10 s as in the voice), plus the longer of the two returns: Count
    // echoes x (time + modulation), the feedback echoes down to -80 dB, the room impulse or the reverb's decay to
    // -80 dB. At least 2 s, at most 120 s. Not included: samples longer than the tail, endless loops and held
    // notes, which sound as long as the clip holds them.
    double tailSecondsFor (const ds::FxSettings& s) const;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // Samples (call from the message thread). Loading or removing a sample also ends a missing reference (relink).
    bool loadSampleIntoLayer (int layer, const juce::File& file, juce::String* error = nullptr);
    void clearLayer (int layer);
    ds::SampleDataPtr getLayerSample (int layer) const;

    // A sample or impulse response that a restored state names but that could not be opened. The reference stays
    // in the state (getStateInformation) until media is loaded or removed on that slot, so saving does not erase it.
    struct MissingMedia
    {
        juce::String reference;    // the path as saved
        bool ambiguous = false;    // the library has several files of that name; none was picked
        bool isMissing() const noexcept { return reference.isNotEmpty(); }
    };
    MissingMedia getMissingSample (int layer) const;
    MissingMedia getMissingImpulse() const;
    bool hasMissingMedia() const;

    // Multi-point amp and pitch envelopes. They are part of the state, not host parameters.
    ds::EnvelopeSet getEnvelopes() const;
    // Tempo of the host as last seen by the audio thread (120 BPM without one), limited to 20..400.
    double getTempo() const noexcept { return juce::jlimit (20.0, 400.0, currentBpm.load()); }
    void setEnvelopes (const ds::EnvelopeSet& set);

    // Macro assignments and macro names. They are part of the state, not host parameters.
    ds::ModSlots getModSlots() const;
    void setModSlots (const ds::ModSlots& slots);
    juce::String getMacroName (int macro) const;
    void setMacroName (int macro, const juce::String& name);

    // What the editor shows. Only in memory, not part of the state (message thread only).
    ds::EditorViewState& getEditorViewState() noexcept
    {
        JUCE_ASSERT_MESSAGE_THREAD
        return editorViewState;
    }

    // Impulse response for the room (call from the message thread)
    bool loadImpulse (const juce::File& file);
    juce::File getImpulseFile() const;

    // Folder of the old sample library; used as start folder in the browser.
    juce::File getLibraryFolder() const;
    void setLibraryFolder (const juce::File& folder);

    // Plays one hit from the editor (pad button).
    // PLAY works like a key: the note starts on press and gets its note-off on release (it counts with Gate on).
    void triggerAudition (int velocity) { pendingAudition.store (juce::jlimit (1, 127, velocity)); }
    void releaseAudition() { pendingAuditionOff.store (true); }

    // Preset files (XML)
    bool savePresetFile (const juce::File& file);
    bool loadPresetFile (const juce::File& file);
    static juce::StringArray getFactoryPresetNames();
    bool loadFactoryPreset (const juce::String& name);
    struct PresetSelection
    {
        juce::String name { "Default" };
        juce::String filePath;
        bool factory = false;
    };
    PresetSelection getPresetSelection() const;
    juce::String getPresetName() const { return getPresetSelection().name; }

    // Sample Magic Stacker presets (.sk). The import is an approximation; 'notes' lists what was
    // not converted. loadPresetFile() calls this for files with the extension .sk.
    bool importStackerPreset (const juce::File& file, std::vector<ds::ImportNote>& notes);
    bool importStackerPreset (const juce::File& file, juce::StringArray& notes);

    // Notes of the last Stacker import. They are cleared when a DrumStapler preset or a project
    // (setStateInformation) is loaded; then hasImportStatus() is false. The notes are not saved.
    juce::StringArray getLastImportNotes() const;
    std::vector<ds::ImportNote> getLastImportNoteRecords() const;
    bool hasImportStatus() const;

    // Root folder of the Stacker installation (contains "AudioFiles" and "Presets").
    juce::File getStackerFolder() const;
    void setStackerFolder (const juce::File& folder);
    static juce::File getPresetFolder();

    // Meters: peak level since the last call (resets the value). Thread safe.
    float takeChannelPeak (int channel) { return channelPeaks[(size_t) channel].exchange (0.0f); }
    float takeOutputPeak (int side) { return outputPeaks[(size_t) side].exchange (0.0f); }

    // Envelope of the last hit (output after FX), 'scopeBins' values over 'scopeSeconds'.
    static constexpr int scopeBins = 200;
    static constexpr double scopeSeconds = 1.0;
    float getScopeBin (int index) const { return scope[(size_t) index].load(); }

    // Renders one hit offline. Without a fixed duration, stop after the voices and effects fall silent.
    // With 'source' the render keeps the samples that source has in memory, even if their files are gone since.
    // 'complete' is false when the render lacks media of the sound: a missing sample or impulse response.
    static juce::AudioBuffer<float> renderHitOffline (const juce::MemoryBlock& state, double sampleRate,
                                                      std::optional<double> maxSeconds, int velocity, double bpm = 120.0,
                                                      const DrumStaplerProcessor* source = nullptr, bool* complete = nullptr);
    static bool writeWavFile (const juce::AudioBuffer<float>& buffer, double sampleRate, const juce::File& file);

    juce::AudioProcessorValueTreeState apvts;

#if DRUMSTAPLER_HEADLESS_TEST
    // Only in the test program: fixed random values, so that two renders are equal sample by sample.
    // Each note gets the same noise seed. It does not depend on how many random values the rest
    // of the code uses.
    void setTestSeed (juce::int64 seed)
    {
        random.setSeed (seed);
        testVoiceSeed = (juce::uint32) seed;
        useTestSeed = true;
    }
    // Only in the test program: the tempo that a host would give (without a host: 120 BPM).
    void setTestBpm (double bpm) { currentBpm = bpm; }
    // Only in the test program: length of the impulse that the room convolution uses. Before the loaded impulse
    // is taken over, the convolution has its start impulse of 1 sample.
    int getTestImpulseSize() const { return fx.currentImpulseSize(); }
    int getTestEchoHistorySize() const { return fx.echoHistorySamples(); }
    void runTestPendingUpdates() { handleUpdateNowIfNeeded(); }
#endif

    // Settings of the master effects from the current parameters (takes the envelope lock: not for the audio thread)
    ds::FxSettings readFxSettings() const;
    // Drive, EQ and compressor of the master from the parameters alone; no lock (for the editor).
    ds::FxSettings readMasterFxSettings() const;

private:
    void timerCallback() override;
    void handleNoteOn (int note, int velocity);
    void buildVoiceSetup (int note, int velocity, ds::VoiceSetup& setup);
    // The audio thread works on its own copy of the envelopes and mod slots. It takes a new copy at the start of a
    // block only if the lock is free, so it never waits for the message thread (else it keeps the last copy).
    void refreshAudioSnapshot (bool wait);
    ds::FxSettings buildFxSettings (const ds::ModSlots& slots, const std::array<ds::PumpEnvelope, ds::numReturns>& pumps) const;
    void renderVoices (juce::AudioBuffer<float>& buffer, int start, int num);
    double flangerPeriodSeconds (int channel) const;
    // Free-running movement of each channel's flanger, in periods. VERIFIED (packages 58 to 60): without
    // Retrigger the movement runs from the start of processing, only while the flanger is on, and ignores the
    // song position and the transport.
    std::array<double, ds::numChannels> flangerClock {};
    double modShiftCarrierHz (int channel) const;
    // Takes the memory of the delay's echo count mode when a preset uses it (message thread).
    void updateEchoHistory();
    // Switching the delay to Count takes the echo memory at once: on the message thread directly, from other
    // threads (host automation, audio) through the async updater, so the audio thread never allocates.
    // Room Tune, Start and End reshape the impulse the same way, at once and never on the audio thread in real time.
    // Offline the audio thread applies the shape itself at the start of a block (processBlock), so a render is
    // the same each time.
    void parameterChanged (const juce::String& parameterID, float newValue) override;
    void handleAsyncUpdate() override;
    std::atomic<bool> impulseShapeChanged { false };
    std::atomic<double> hostTailSeconds { 2.0 };
public:
    void setNonRealtime (bool isNonRealtime) noexcept override;
private:
    // Free-running carrier of each channel's Mod Shift, in cycles. VERIFIED (ERGEBNIS-OFFEN-28 and -51, 16
    // recordings within 0.5 degrees): the sine carrier runs from the start of processing and does not restart
    // with a note. ESTIMATE as for the flanger: it runs only while Mod Shift is on.
    std::array<double, ds::numChannels> modShiftClock {};
    // Samples since the start of processing: the hold grid of Digitize (Stacker counts from there).
    std::int64_t sampleClock = 0;
    void updateMetersAndScope (const juce::AudioBuffer<float>& buffer, int numSamples);
    void storeSample (int layer, ds::SampleDataPtr data);
    // The file of a saved path: the path itself, else a file of that name in the library folder. With several
    // such files the one in a folder of the same name wins; if that does not decide, none is picked (ambiguous).
    juce::File resolveFile (const juce::String& path, bool& ambiguous) const;
    void setMissingSample (int layer, MissingMedia missing);
    void setMissingImpulse (MissingMedia missing);
    juce::File resolveStackerPath (const juce::String& path) const;
    juce::File findAudioByName (const juce::String& normalisedPath) const;
    void resetAllParameters();
    void setParamValue (const juce::String& id, float value);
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

    mutable juce::CriticalSection impulseFileLock;
    mutable juce::CriticalSection missingLock;
    std::array<MissingMedia, ds::numSampleLayers> missingSamples;
    MissingMedia missingImpulse;
    juce::File impulseFile;
    // Macro names and folders: written by state restore (any thread) and the editor, read by both.
    mutable juce::CriticalSection namesLock;
    juce::File libraryFolder;                   // guarded by namesLock
    juce::File stackerFolder;                   // guarded by namesLock

    // Audio files below the library and Stacker folders by lower-case file name (built on demand).
    mutable std::map<juce::String, juce::Array<juce::File>> audioIndex;
    mutable bool audioIndexValid = false;

    mutable juce::SpinLock envelopeLock;
    ds::EnvelopeSet envelopes;
    ds::ModSlots modSlots;                      // guarded by envelopeLock
    juce::uint32 envelopeVersion = 1;           // guarded by envelopeLock; counts every change
    ds::EnvelopeSet audioEnvelopes;             // audio thread only
    ds::ModSlots audioModSlots;                 // audio thread only
    juce::uint32 audioEnvelopeVersion = 0;      // audio thread only
    std::array<juce::String, ds::numMacros> macroNames { "Macro 1", "Macro 2", "Macro 3", "Macro 4" };   // guarded by namesLock

    // maxVoices sound at once; the extra voices only fade out the ones that were stolen.
    std::array<ds::DrumVoice, ds::maxVoices + ds::stealFadeVoices> voices;
    juce::uint64 voiceCounter = 0;
    juce::Random random;
#if DRUMSTAPLER_HEADLESS_TEST
    juce::uint32 testVoiceSeed = 0;
    bool useTestSeed = false;
#endif
    ds::FxChain fx;
    double currentSampleRate = 44100.0;
    int preparedBlockSize = 512;
    juce::AudioBuffer<float> sendBuffer { 4, 512 };   // sends of all voices: 0, 1 = delay; 2, 3 = room
    ds::ImpulseShape impulseShapeFromParams() const;
    std::atomic<double> currentBpm { 120.0 };   // tempo of the host; 120 without one
    std::atomic<int> pendingAudition { 0 };
    std::atomic<bool> pendingAuditionOff { false };

    std::array<float, ds::numChannels> blockPeaks {};
    std::array<std::atomic<float>, ds::numChannels> channelPeaks {};
    std::array<std::atomic<float>, 2> outputPeaks {};
    std::array<std::atomic<float>, scopeBins> scope {};
    int scopePos = -1;          // samples since the last hit; -1 = not recording
    bool scopeRestart = false;

    ds::EditorViewState editorViewState;
    mutable juce::CriticalSection presetSelectionLock;
    PresetSelection presetSelection;
    void setPresetSelection (PresetSelection);
    juce::CriticalSection importNotesLock;
    std::vector<ds::ImportNote> lastImportNotes;
    bool importStatus = false;          // true after a Stacker import
    void clearImportStatus();

    std::unique_ptr<juce::PropertiesFile> settings;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DrumStaplerProcessor)
};
