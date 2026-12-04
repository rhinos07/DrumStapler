#include "Parameters.h"
#include "StackerCalibration.h"

namespace ds
{
juce::String layerPrefix (int layerIndex) { return "L" + juce::String (layerIndex + 1) + "_"; }
juce::String layerId (int layerIndex, const juce::String& id) { return layerPrefix (layerIndex) + id; }

juce::String channelPrefix (int channel) { return channel == synthChannel ? juce::String ("S_") : layerPrefix (channel); }
juce::String channelId (int channel, const juce::String& id) { return channelPrefix (channel) + id; }
juce::String macroId (int macro) { return "MAC_" + juce::String (macro + 1); }
juce::String returnId (int ret, const juce::String& id) { return (ret == 0 ? "DL_" : "RM_") + id; }
juce::String returnName (int ret) { return ret == 0 ? "Delay Return" : "Room Return"; }
juce::StringArray noiseModeNames()  { return { "Off", "Low Pass", "Band Pass", "High Pass" }; }
juce::StringArray filterSlopeNames() { return { "12 dB", "24 dB", "48 dB" }; }
juce::StringArray eqModeNames()     { return { "Low Shelf", "High Shelf", "Peak" }; }
juce::StringArray clipModelNames()  { return { "Tube", "Soft Clip", "Fold" }; }
juce::StringArray clipFilterModeNames() { return { "Off", "Low Pass", "Band Pass", "High Pass" }; }
// The 22 note values of the Stacker delay (calibration, package 40), short to long.
juce::StringArray stereoModeNames() { return { "Stereo", "Swap", "Mono L", "Mono R" }; }
juce::StringArray flangerModeNames()  { return { "Normal", "Through-Zero" }; }
juce::StringArray flangerShapeNames() { return { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "Random" }; }
// The 11 note values of the flanger sync (calibration, package 57), short to long.
juce::StringArray modShiftModeNames()   { return { "Ring", "Shift Up" }; }
juce::StringArray modShiftSourceNames() { return { "Freq", "Note" }; }
juce::StringArray flangerNoteNames()  { return { "1/128", "1/64", "1/32", "1/16", "1/8", "1/4", "1/2", "1 bar", "2 bars", "3 bars", "4 bars" }; }

juce::StringArray delayModeNames() { return { "Fade", "Count" }; }
juce::StringArray impulseHighPassNames() { return { "Off", "252 Hz", "813 Hz" }; }
juce::StringArray impulseTuneNames() { return { "Half", "Normal", "Double" }; }

juce::StringArray delaySyncNames()
{
    return { "1/128T", "1/128", "1/128D", "1/64T", "1/64", "1/64D", "1/32T", "1/32", "1/32D", "1/16T", "1/16",
             "1/16D", "1/8T", "1/8", "1/8D", "1/4T", "1/4", "1/4D", "1/2T", "1/2", "1/2D", "1/1T" };
}

double delaySyncBeats (int index) { return stacker::delaySyncQuarters (index); }

namespace
{
    using Range = juce::NormalisableRange<float>;

    Range skewed (float min, float max, float centre, float step = 0.0f)
    {
        Range r (min, max, step);
        r.setSkewForCentre (centre);
        return r;
    }

    void addFloat (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                   const juce::String& id, const juce::String& name,
                   Range range, float def, const juce::String& label = {})
    {
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { id, 1 }, name, range, def,
            juce::AudioParameterFloatAttributes().withLabel (label)));
    }

    // A send: the control position of Stacker, shown as its gain in dB.
    void addSend (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                  const juce::String& id, const juce::String& name)
    {
        auto toText = [] (float x, int)
        {
            const double g = stacker::sendGain ((double) x);
            return g <= 1.0e-6 ? juce::String ("-inf dB") : juce::String (juce::Decibels::gainToDecibels (g), 1) + " dB";
        };
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { id, 1 }, name, Range (0.0f, 1.0f, 0.0f), 1.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction (toText)));
    }

    void addBool (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                  const juce::String& id, const juce::String& name, bool def)
    {
        layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 1 }, name, def));
    }

    void addChoice (juce::AudioProcessorValueTreeState::ParameterLayout& layout,
                    const juce::String& id, const juce::String& name,
                    const juce::StringArray& choices, int def)
    {
        layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { id, 1 }, name, choices, def));
    }
}

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    for (int ch = 0; ch < numChannels; ++ch)
    {
        const auto n = ch == synthChannel ? juce::String ("Synth ") : "Layer " + juce::String (ch + 1) + " ";
        addBool  (layout, channelId (ch, ids::mute),     n + "Mute", false);
        addBool  (layout, channelId (ch, ids::solo),     n + "Solo", false);
        addSend  (layout, channelId (ch, ids::sendDelay), n + "Delay Send");
        addSend  (layout, channelId (ch, ids::sendRoom),  n + "Room Send");
        addBool  (layout, channelId (ch, ids::filterOn), n + "Filter On", false);
        addFloat (layout, channelId (ch, ids::lowCut),   n + "Low Cut", skewed (20.0f, 20000.0f, 500.0f), 20.0f, "Hz");
        addFloat (layout, channelId (ch, ids::lowRes),   n + "Low Cut Res", skewed (0.3f, 10.0f, 1.0f), 0.707f);
        addFloat (layout, channelId (ch, ids::highCut),  n + "High Cut", skewed (20.0f, 20000.0f, 2000.0f), 20000.0f, "Hz");
        addFloat (layout, channelId (ch, ids::highRes),  n + "High Cut Res", skewed (0.3f, 10.0f, 1.0f), 0.707f);
        // Slope of both cuts: 1, 2 or 4 Butterworth stages (calibration B7). The resonance acts only with 12 dB.
        addChoice (layout, channelId (ch, ids::filterSlope), n + "Filter Slope", filterSlopeNames(), 0);

        addBool   (layout, channelId (ch, ids::eqOn),    n + "EQ On", false);
        addChoice (layout, channelId (ch, ids::eq1Mode), n + "EQ 1 Type", eqModeNames(), 0);
        addFloat  (layout, channelId (ch, ids::eq1Freq), n + "EQ 1 Freq", skewed (20.0f, 20000.0f, 640.0f), 100.0f, "Hz");
        // EQ gain and Q cover the range of Stacker (calibration, decision E1): +/-15.6 dB in steps of 0.01 dB,
        // Q from 0.03. Defaults, the upper end of Q and its centre 1 stay the same.
        addFloat  (layout, channelId (ch, ids::eq1Gain), n + "EQ 1 Gain", Range (-15.6f, 15.6f, 0.01f), 0.0f, "dB");
        addFloat  (layout, channelId (ch, ids::eq1Q),    n + "EQ 1 Q", skewed (0.03f, 8.0f, 1.0f), 1.0f);
        addChoice (layout, channelId (ch, ids::eq2Mode), n + "EQ 2 Type", eqModeNames(), 1);
        addFloat  (layout, channelId (ch, ids::eq2Freq), n + "EQ 2 Freq", skewed (20.0f, 20000.0f, 640.0f), 5000.0f, "Hz");
        addFloat  (layout, channelId (ch, ids::eq2Gain), n + "EQ 2 Gain", Range (-15.6f, 15.6f, 0.01f), 0.0f, "dB");
        addFloat  (layout, channelId (ch, ids::eq2Q),    n + "EQ 2 Q", skewed (0.03f, 8.0f, 1.0f), 1.0f);

        addBool   (layout, channelId (ch, ids::clipOn),         n + "Clip On", false);
        addFloat  (layout, channelId (ch, ids::clipDrive),      n + "Clip Drive", Range (0.0f, 1.0f, 0.01f), 0.0f);
        addChoice (layout, channelId (ch, ids::clipModel),      n + "Clip Model", clipModelNames(), 0);
        addChoice (layout, channelId (ch, ids::clipFilterMode), n + "Clip Filter", clipFilterModeNames(), 0);
        addFloat  (layout, channelId (ch, ids::clipCutoff),     n + "Clip Cutoff", skewed (20.0f, 20000.0f, 640.0f), 2000.0f, "Hz");
        addFloat  (layout, channelId (ch, ids::clipRes),        n + "Clip Resonance", skewed (0.3f, 10.0f, 1.0f), 0.707f);
        addBool   (layout, channelId (ch, ids::clipPost),       n + "Clip Filter Post", false);
        addFloat  (layout, channelId (ch, ids::clipMix),        n + "Clip Mix", Range (0.0f, 1.0f, 0.01f), 1.0f);

        // Flanger (calibration, packages 50 to 60). Defaults as in Stacker, except Retrigger (on: the same
        // movement on every hit).
        addBool   (layout, channelId (ch, ids::flOn),       n + "Flanger On", false);
        addChoice (layout, channelId (ch, ids::flMode),     n + "Flanger Mode", flangerModeNames(), 0);
        addFloat  (layout, channelId (ch, ids::flDelay),    n + "Flanger Delay", skewed (0.0f, 25.0f, 1.0f), 1.0f, "ms");
        addFloat  (layout, channelId (ch, ids::flDepth),    n + "Flanger Depth", Range (0.0f, 1.0f, 0.0f), 0.1f);
        addChoice (layout, channelId (ch, ids::flShape),    n + "Flanger Shape", flangerShapeNames(), 0);
        addFloat  (layout, channelId (ch, ids::flPeriod),   n + "Flanger Period", skewed (0.05f, 60.0f, 1.128273f), 1.128273f, "s");
        addBool   (layout, channelId (ch, ids::flSync),     n + "Flanger Sync", false);
        addChoice (layout, channelId (ch, ids::flNote),     n + "Flanger Note", flangerNoteNames(), 5);
        addBool   (layout, channelId (ch, ids::flTriplet),  n + "Flanger Triplet", false);
        addBool   (layout, channelId (ch, ids::flRetrig),   n + "Flanger Retrigger", true);
        addFloat  (layout, channelId (ch, ids::flPhase),    n + "Flanger Phase", Range (0.0f, 1.0f, 0.0f), 0.0f);
        addFloat  (layout, channelId (ch, ids::flFeedback), n + "Flanger Feedback", Range (0.0f, 1.0f, 0.0f), 0.5f);
        addBool   (layout, channelId (ch, ids::flNegative), n + "Flanger Negative", false);
        addFloat  (layout, channelId (ch, ids::flMix),      n + "Flanger Mix", Range (0.0f, 1.0f, 0.0f), 0.5f);

        // Mod Shift (calibration, packages 45 to 51). Defaults as in Stacker.
        addBool   (layout, channelId (ch, ids::msOn),     n + "Mod Shift On", false);
        addChoice (layout, channelId (ch, ids::msMode),   n + "Mod Shift Mode", modShiftModeNames(), 0);
        addChoice (layout, channelId (ch, ids::msSource), n + "Mod Shift Source", modShiftSourceNames(), 0);
        addFloat  (layout, channelId (ch, ids::msFreq),   n + "Mod Shift Freq", skewed (0.0f, 10000.0f, 500.0f), 500.0f, "Hz");
        addFloat  (layout, channelId (ch, ids::msNote),   n + "Mod Shift Note", Range (0.0f, 127.0f, 1.0f), 60.0f);
        addFloat  (layout, channelId (ch, ids::msMix),    n + "Mod Shift Mix", Range (0.0f, 1.0f, 0.0f), 0.5f);

        // Digitize (calibration, packages 43, 44, 74, 76). Defaults as in Stacker.
        addBool   (layout, channelId (ch, ids::dgOn),    n + "Digitize On", false);
        addFloat  (layout, channelId (ch, ids::dgBits),  n + "Digitize Bits", Range (0.0f, 1.0f, 0.0f), 0.0f);
        addFloat  (layout, channelId (ch, ids::dgRate),  n + "Digitize Rate", Range (0.0f, 1.0f, 0.0f), 0.0f);
        addFloat  (layout, channelId (ch, ids::dgNoise), n + "Digitize Noise", Range (0.0f, 1.0f, 0.0f), 0.0f);
        addFloat  (layout, channelId (ch, ids::dgMix),   n + "Digitize Mix", Range (0.0f, 1.0f, 0.0f), 1.0f);
    }

    for (int i = 0; i < numSampleLayers; ++i)
    {
        const auto n = "Layer " + juce::String (i + 1) + " ";
        addFloat  (layout, layerId (i, ids::gain),       n + "Gain", Range (-60.0f, 12.0f, 0.1f), 0.0f, "dB");
        addFloat  (layout, layerId (i, ids::pan),        n + "Pan", Range (-1.0f, 1.0f, 0.01f), 0.0f);
        addFloat  (layout, layerId (i, ids::tune),       n + "Tune", Range (-24.0f, 24.0f, 1.0f), 0.0f, "st");
        addFloat  (layout, layerId (i, ids::fine),       n + "Fine", Range (-100.0f, 100.0f, 1.0f), 0.0f, "ct");
        addFloat  (layout, layerId (i, ids::start),      n + "Start", skewed (0.0f, 10000.0f, 100.0f), 0.0f, "ms");   // Stacker: a fraction of the whole sample
        addFloat  (layout, layerId (i, ids::offset),     n + "Offset", skewed (0.0f, 100.0f, 15.0f), 0.0f, "ms");
        addFloat  (layout, layerId (i, ids::offsetBeats), n + "Offset Sync", skewed (0.0f, 4.0f, 0.5f), 0.0f, "beats");
        addBool   (layout, layerId (i, ids::normalise),  n + "Normalise", false);
        addFloat  (layout, layerId (i, ids::attack),     n + "Attack", skewed (0.0f, 100.0f, 10.0f), 0.0f, "ms");
        addFloat  (layout, layerId (i, ids::hold),       n + "Hold", skewed (0.0f, 3000.0f, 200.0f), 3000.0f, "ms");
        addFloat  (layout, layerId (i, ids::decay),      n + "Decay", skewed (1.0f, 5000.0f, 400.0f), 1000.0f, "ms");
        addBool   (layout, layerId (i, ids::reverse),    n + "Reverse", false);
        // End point and loop, as in Stacker: positions in % of the whole file. The loop jumps back to the start.
        addFloat  (layout, layerId (i, ids::end),        n + "End", Range (0.0f, 100.0f, 0.0f), 100.0f, "%");
        addBool   (layout, layerId (i, ids::loopOn),     n + "Loop", false);
        addFloat  (layout, layerId (i, ids::loopEnd),    n + "Loop End", Range (0.0f, 100.0f, 0.0f), 50.0f, "%");
        layout.add (std::make_unique<juce::AudioParameterFloat> (
            juce::ParameterID { layerId (i, ids::loopRepeats), 1 }, n + "Repeats", Range (0.0f, 100.0f, 1.0f), 0.0f,
            juce::AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int)
            {
                const int k = juce::roundToInt (v);
                return k == 0 ? juce::String ("Endless") : juce::String (k);
            })));
        addFloat  (layout, layerId (i, ids::velSens),    n + "Velocity", Range (0.0f, 1.0f, 0.01f), 0.7f);

        // Stereo tools, as in Stacker. The sample delay acts without a switch.
        addBool   (layout, layerId (i, ids::stereoOn),    n + "Stereo On", false);
        addChoice (layout, layerId (i, ids::stereoMode),  n + "Stereo Mode", stereoModeNames(), 0);
        addBool   (layout, layerId (i, ids::phaseLeft),   n + "Phase Left", false);
        addBool   (layout, layerId (i, ids::phaseRight),  n + "Phase Right", false);
        addBool   (layout, layerId (i, ids::widthOn),     n + "Width On", false);
        addFloat  (layout, layerId (i, ids::width),       n + "Width", Range (0.0f, 1.0f, 0.0f), 0.5f);
        addFloat  (layout, layerId (i, ids::monoFreq),    n + "Mono Below", skewed (20.0f, 20000.0f, 300.0f), 20.0f, "Hz");
        addFloat  (layout, layerId (i, ids::sampleDelay), n + "Sample Delay", Range (-10000.0f, 10000.0f, 1.0f), 0.0f, "smp");
    }

    addBool   (layout, ids::synOn,         "Synth On", false);
    addFloat  (layout, ids::synGain,       "Synth Gain", Range (-60.0f, 12.0f, 0.1f), -6.0f, "dB");
    addFloat  (layout, ids::synPan,        "Synth Pan", Range (-1.0f, 1.0f, 0.01f), 0.0f);
    addFloat  (layout, ids::synTune,       "Synth Tune", Range (-24.0f, 24.0f, 1.0f), 0.0f, "st");
    addFloat  (layout, ids::synWave,       "Synth Wave", Range (0.0f, 1.0f), 0.5f);   // 0 triangle, 0.5 sine, 1 square
    addFloat  (layout, ids::synStartFreq,  "Synth Start Freq", skewed (20.0f, 2000.0f, 200.0f), 220.0f, "Hz");
    addFloat  (layout, ids::synEndFreq,    "Synth End Freq", skewed (20.0f, 500.0f, 60.0f), 50.0f, "Hz");
    addFloat  (layout, ids::synPitchDecay, "Synth Pitch Decay", skewed (1.0f, 500.0f, 40.0f), 40.0f, "ms");
    addFloat  (layout, ids::synAttack,     "Synth Attack", skewed (0.0f, 50.0f, 5.0f), 0.0f, "ms");
    addFloat  (layout, ids::synDecay,      "Synth Decay", skewed (10.0f, 3000.0f, 300.0f), 400.0f, "ms");
    addFloat  (layout, ids::synNoise,      "Synth Noise", Range (0.0f, 1.0f, 0.01f), 0.0f);
    addFloat  (layout, ids::synNoiseDecay, "Synth Noise Decay", skewed (1.0f, 1000.0f, 100.0f), 120.0f, "ms");
    addFloat  (layout, ids::synNoiseTone,  "Synth Noise Tone", skewed (20.0f, 22000.0f, 1062.4f), 4000.0f, "Hz");   // the range of Stacker
    addChoice (layout, ids::synNoiseMode,  "Synth Noise Filter", noiseModeNames(), 2);
    addFloat  (layout, ids::synNoiseRes,    "Synth Noise Resonance", Range (0.0f, 1.0f, 0.001f), 0.0f);
    addFloat  (layout, ids::synNoiseColour, "Synth Noise Colour", Range (0.0f, 1.0f, 0.001f), 0.0f);
    addFloat  (layout, ids::synNoiseWidth,  "Synth Noise Width", Range (0.0f, 1.0f, 0.001f), 0.0f);
    addFloat  (layout, ids::synOsc,        "Synth Osc Level", Range (0.0f, 1.0f, 0.01f), 1.0f);
    addFloat  (layout, ids::synClick,      "Synth Click", Range (0.0f, 1.0f, 0.01f), 0.2f);
    addFloat  (layout, ids::synDrive,      "Synth Drive", Range (0.0f, 1.0f, 0.01f), 0.1f);
    addFloat  (layout, ids::synVelSens,    "Synth Velocity", Range (0.0f, 1.0f, 0.01f), 0.7f);
    addFloat  (layout, ids::synOffset,     "Synth Offset", skewed (0.0f, 100.0f, 15.0f), 0.0f, "ms");
    addFloat  (layout, ids::synOffsetBeats, "Synth Offset Sync", skewed (0.0f, 4.0f, 0.5f), 0.0f, "beats");

    addBool  (layout, ids::scSync,   "Scatter Sync", false);
    addFloat (layout, ids::scTime,   "Scatter Time", skewed (0.0f, 100.0f, 15.0f), 0.0f, "ms");
    addFloat (layout, ids::scGain,   "Scatter Level", Range (0.0f, 12.0f, 0.1f), 0.0f, "dB");
    addFloat (layout, ids::scPitch,  "Scatter Pitch", Range (0.0f, 100.0f, 1.0f), 0.0f, "ct");
    addFloat (layout, ids::scSpread, "Scatter Spread", Range (0.0f, 1.0f, 0.01f), 0.0f);

    addFloat (layout, ids::fxDrive,      "Drive", Range (0.0f, 1.0f, 0.01f), 0.0f);
    addFloat (layout, ids::fxDriveMix,   "Drive Mix", Range (0.0f, 1.0f, 0.01f), 1.0f);
    addFloat (layout, ids::fxLow,        "EQ Low", Range (-12.0f, 12.0f, 0.1f), 0.0f, "dB");
    addFloat (layout, ids::fxMid,        "EQ Mid", Range (-12.0f, 12.0f, 0.1f), 0.0f, "dB");
    addFloat (layout, ids::fxMidFreq,    "EQ Mid Freq", skewed (200.0f, 8000.0f, 1200.0f), 1000.0f, "Hz");
    addFloat (layout, ids::fxHigh,       "EQ High", Range (-12.0f, 12.0f, 0.1f), 0.0f, "dB");
    addFloat (layout, ids::fxCompThr,    "Comp Threshold", Range (-60.0f, 0.0f, 0.1f), 0.0f, "dB");
    addFloat (layout, ids::fxCompRatio,  "Comp Ratio", skewed (1.0f, 20.0f, 4.0f), 4.0f, ":1");
    addFloat (layout, ids::fxCompAtk,    "Comp Attack", skewed (0.1f, 100.0f, 10.0f), 10.0f, "ms");
    addFloat (layout, ids::fxCompRel,    "Comp Release", skewed (10.0f, 1000.0f, 120.0f), 120.0f, "ms");
    addFloat (layout, ids::fxCompMakeup, "Comp Makeup", Range (0.0f, 24.0f, 0.1f), 0.0f, "dB");
    addFloat (layout, ids::fxCompMix,    "Comp Mix", Range (0.0f, 1.0f, 0.01f), 1.0f);

    // Delay time: a note value of the host tempo (Sync on) or free in ms (Sync off), as in Stacker.
    addBool   (layout, ids::pDelaySyncOn, "Delay Sync", true);
    addChoice (layout, ids::pDelaySync, "Delay Time", delaySyncNames(), 10);
    addFloat  (layout, ids::pDelayFree, "Delay Time Free", skewed (0.0f, 1000.0f, 120.0f), 119.2f, "ms");   // no step: 0.01 ms is half a sample
    addFloat  (layout, ids::pDelayFb,   "Delay Feedback", Range (0.0f, 1.0f, 0.0f), 0.3f);
    addChoice (layout, ids::pDelayMode, "Delay Mode", delayModeNames(), 0);
    addFloat  (layout, ids::pDelayEchoes, "Delay Echoes", Range (1.0f, 20.0f, 1.0f), 10.0f);
    // Width: the echos alternate between right and left (the first one is louder on the right), as in Stacker.
    addFloat  (layout, ids::pDelayWidth, "Delay Width", Range (0.0f, 1.0f, 0.0f), 0.0f);
    addFloat  (layout, ids::pDelayTone, "Delay Tone", skewed (500.0f, 20000.0f, 4000.0f), 6000.0f, "Hz");
    // Count mode: a level ramp over the echoes (stacker::delayShapeFactor); 0.5 keeps them all at the full level.
    addFloat  (layout, ids::pDelayShape, "Delay Shape", Range (0.0f, 1.0f, 0.0f), 0.5f);
    // Modulation of the delay time: depth and rate as the controls of Stacker (stacker::delayModHubSeconds, delayModRateHz).
    addFloat  (layout, ids::pDelayModDepth, "Delay Mod Depth", Range (0.0f, 1.0f, 0.0f), 0.0f);
    layout.add (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { ids::pDelayModRate, 1 }, "Delay Mod Rate", Range (0.0f, 1.0f, 0.0f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction ([] (float x, int)
        {
            const double hz = stacker::delayModRateHz (x);
            return juce::String (hz, hz < 9.995 ? 2 : 1) + " Hz";
        })));
    addFloat  (layout, ids::pDelayMix,  "Delay Mix", Range (0.0f, 1.0f, 0.0f), 0.0f);
    addFloat  (layout, ids::pDuck,      "Pump Duck", Range (0.0f, 1.0f, 0.01f), 0.5f);
    addFloat  (layout, ids::pDuckRel,   "Pump Release", skewed (10.0f, 1000.0f, 150.0f), 150.0f, "ms");
    addFloat  (layout, ids::pRoomSize,  "Room Size", Range (0.0f, 1.0f, 0.01f), 0.3f);
    addFloat  (layout, ids::pRoomDamp,  "Room Damping", Range (0.0f, 1.0f, 0.01f), 0.5f);
    // Room Mix is the level of the return (Stacker: fader of channel 6; above 0 dB it is limited to 1).
    addFloat  (layout, ids::pRoomMix,   "Room Mix", Range (0.0f, 1.0f, 0.0f), 0.0f);
    addChoice (layout, ids::pRoomHiPass, "Room High Pass", impulseHighPassNames(), 0);
    addChoice (layout, ids::pRoomTune,   "Room Tune", impulseTuneNames(), 1);
    addFloat  (layout, ids::pRoomStart,  "Room Start", Range (0.0f, 1.0f, 0.0f), 0.0f);
    addFloat  (layout, ids::pRoomEnd,    "Room End", Range (0.0f, 1.0f, 0.0f), 1.0f);

    for (int m = 0; m < 4; ++m)
        addFloat (layout, macroId (m), "Macro " + juce::String (m + 1), Range (0.0f, 1.0f, 0.001f), 0.0f);

    addFloat (layout, ids::outGain,  "Output", Range (-36.0f, 12.0f, 0.1f), 0.0f, "dB");
    addBool  (layout, ids::choke,    "Choke", true);
    addBool  (layout, ids::gate,     "Gate", false);   // note-off fades all voices out in 50 ms
    addBool  (layout, ids::keyTrack, "Key Track", false);
    layout.add (std::make_unique<juce::AudioParameterInt> (juce::ParameterID { ids::rootNote, 1 }, "Root Note", 0, 127, 60));

    // At the end, so that the order of the older parameters does not change.
    for (int ch = 0; ch < numChannels; ++ch)
        addBool (layout, channelId (ch, ids::channelKeyTrack),
                 (ch == synthChannel ? juce::String ("Synth ") : "Layer " + juce::String (ch + 1) + " ") + "Key Track", false);

    // Return channels of the delay and the room (Stacker: channels 5 and 6): filter and EQ band 1 as on the layers,
    // and the depth and loop of the pump (its envelope is part of the state, see EnvelopeSet::pump).
    for (int r = 0; r < 2; ++r)
    {
        const auto n = returnName (r) + " ";
        addBool   (layout, returnId (r, ids::filterOn), n + "Filter On", false);
        addFloat  (layout, returnId (r, ids::lowCut),   n + "Low Cut", skewed (20.0f, 20000.0f, 500.0f), 20.0f, "Hz");
        addFloat  (layout, returnId (r, ids::lowRes),   n + "Low Cut Res", skewed (0.3f, 10.0f, 1.0f), 0.707f);
        addFloat  (layout, returnId (r, ids::highCut),  n + "High Cut", skewed (20.0f, 20000.0f, 2000.0f), 20000.0f, "Hz");
        addFloat  (layout, returnId (r, ids::highRes),  n + "High Cut Res", skewed (0.3f, 10.0f, 1.0f), 0.707f);
        addChoice (layout, returnId (r, ids::filterSlope), n + "Filter Slope", filterSlopeNames(), 0);
        addBool   (layout, returnId (r, ids::eqOn),    n + "EQ On", false);
        addChoice (layout, returnId (r, ids::eq1Mode), n + "EQ Type", eqModeNames(), 2);
        addFloat  (layout, returnId (r, ids::eq1Freq), n + "EQ Freq", skewed (20.0f, 20000.0f, 640.0f), 1000.0f, "Hz");
        addFloat  (layout, returnId (r, ids::eq1Gain), n + "EQ Gain", Range (-15.6f, 15.6f, 0.01f), 0.0f, "dB");
        addFloat  (layout, returnId (r, ids::eq1Q),    n + "EQ Q", skewed (0.03f, 8.0f, 1.0f), 1.0f);
        addFloat  (layout, returnId (r, ids::pumpDepth), n + "Pump Depth", Range (0.0f, 1.0f, 0.0f), 0.0f);
        addBool   (layout, returnId (r, ids::pumpLoop),  n + "Pump Loop", false);
    }

    return layout;
}
} // namespace ds
