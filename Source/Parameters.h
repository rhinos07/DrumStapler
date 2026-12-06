#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

// Parameter IDs and layout for DrumStapler.
// Sample layers use the prefix "L1_", "L2_", "L3_". The synth layer uses "S_".
namespace ds
{
constexpr int numSampleLayers = 3;
constexpr int numChannels = numSampleLayers + 1;   // sample layers + synth layer
constexpr int synthChannel = numSampleLayers;
constexpr int maxVoices = 16;
// Extra voices that only finish the 5 ms fade of a stolen voice, so that the new hit can start at once.
constexpr int stealFadeVoices = 4;

namespace ids
{
    // Per channel (prefix with channelPrefix(i)); valid for sample layers and the synth
    inline const juce::String mute      { "mute" };
    inline const juce::String solo      { "solo" };
    inline const juce::String filterOn  { "fon" };
    inline const juce::String lowCut    { "hp" };
    inline const juce::String lowRes    { "hpres" };
    inline const juce::String highCut   { "lp" };
    inline const juce::String highRes   { "lpres" };
    inline const juce::String filterSlope { "fslope" };   // 12 / 24 / 48 dB per octave
    // Sends to the delay (Stacker: send A) and the room (send B), the control position of Stacker
    // (gain stacker::sendGain, 1 = 0 dB)
    inline const juce::String sendDelay { "senda" };
    inline const juce::String sendRoom  { "sendb" };

    // Insert effects per channel: 2-band EQ and Clip Filter
    inline const juce::String eqOn      { "eqon" };
    inline const juce::String eq1Mode   { "eq1mode" };
    inline const juce::String eq1Freq   { "eq1f" };
    inline const juce::String eq1Gain   { "eq1g" };
    inline const juce::String eq1Q      { "eq1q" };
    inline const juce::String eq2Mode   { "eq2mode" };
    inline const juce::String eq2Freq   { "eq2f" };
    inline const juce::String eq2Gain   { "eq2g" };
    inline const juce::String eq2Q      { "eq2q" };
    inline const juce::String clipOn    { "clon" };
    inline const juce::String clipDrive { "cldrive" };
    inline const juce::String clipModel { "clmodel" };
    inline const juce::String clipFilterMode { "clfmode" };
    inline const juce::String clipCutoff { "clf" };
    inline const juce::String clipRes   { "clres" };
    inline const juce::String clipPost  { "clpost" };
    inline const juce::String clipMix   { "clmix" };
    // Flanger per channel (Stacker: "Zero Flanger")
    inline const juce::String flOn       { "flon" };
    inline const juce::String flMode     { "flmode" };     // Normal / Through-Zero
    inline const juce::String flDelay    { "fldelay" };    // ms
    inline const juce::String flDepth    { "fldepth" };    // 0..1, 1 = 25 ms
    inline const juce::String flShape    { "flshape" };
    inline const juce::String flPeriod   { "flperiod" };   // s, without sync
    inline const juce::String flSync     { "flsync" };
    inline const juce::String flNote     { "flnote" };     // note value with sync
    inline const juce::String flTriplet  { "fltrip" };
    inline const juce::String flRetrig   { "flretrig" };
    inline const juce::String flPhase    { "flphase" };    // start phase with retrigger
    inline const juce::String flFeedback { "flfb" };
    inline const juce::String flNegative { "flneg" };      // feedback with inverted sign
    inline const juce::String flMix      { "flmix" };
    // Mod Shift per channel (Stacker: ring modulator)
    inline const juce::String msOn      { "mson" };
    inline const juce::String msMode    { "msmode" };     // Ring / Shift Up
    inline const juce::String msSource  { "mssrc" };      // Freq (the frequency control) / Note
    inline const juce::String msFreq    { "msfreq" };     // Hz
    inline const juce::String msNote    { "msnote" };     // MIDI note of the carrier
    inline const juce::String msMix     { "msmix" };
    // Digitize per channel (Stacker: LoFi); the controls as stored by Stacker, 0..1
    inline const juce::String dgOn      { "dgon" };
    inline const juce::String dgBits    { "dgbits" };     // grid 0.5 (e^(2x) - 1) / (e^2 - 1)
    inline const juce::String dgRate    { "dgrate" };     // hold length (table), 1 = one value per note
    inline const juce::String dgNoise   { "dgnoise" };
    inline const juce::String dgMix     { "dgmix" };

    // Key tracking per channel. A channel follows the note if this or the switch for all
    // channels (keyTrack) is on.
    inline const juce::String channelKeyTrack { "keytrack" };

    // Per sample layer (prefix with layerPrefix(i))
    inline const juce::String gain      { "gain" };
    inline const juce::String pan       { "pan" };
    inline const juce::String tune      { "tune" };
    inline const juce::String fine      { "fine" };
    inline const juce::String start     { "start" };
    inline const juce::String offset    { "offset" };
    inline const juce::String offsetBeats { "offbeats" };   // offset with Scatter Sync, in beats of the host tempo
    inline const juce::String normalise { "normalise" };      // the peak of the whole file to 0 dBFS
    inline const juce::String attack    { "attack" };
    inline const juce::String hold      { "hold" };
    inline const juce::String decay     { "decay" };
    inline const juce::String reverse   { "reverse" };
    inline const juce::String end       { "end" };        // end point in % of the whole file (Stacker: SampleEndPhase)
    inline const juce::String loopOn    { "loop" };       // loop mode (Stacker: SampleLoopMode)
    inline const juce::String loopEnd   { "loopend" };    // loop end in % of the whole file (SampleLoopEndPhase)
    inline const juce::String loopRepeats { "repeats" };  // jumps back to the start, 0 = endless (SampleLoopRepeats)
    inline const juce::String velSens   { "vel" };
    // Stereo tools per sample layer (Stacker: Matrix, Phase, Width with mono limit, Sample Delay)
    inline const juce::String stereoOn    { "ston" };
    inline const juce::String stereoMode  { "stmode" };
    inline const juce::String phaseLeft   { "phl" };
    inline const juce::String phaseRight  { "phr" };
    inline const juce::String widthOn     { "won" };
    inline const juce::String width       { "width" };
    inline const juce::String monoFreq    { "monof" };
    inline const juce::String sampleDelay { "sdelay" };

    // Synth layer
    inline const juce::String synOn         { "S_on" };
    inline const juce::String synGain       { "S_gain" };
    inline const juce::String synPan        { "S_pan" };
    inline const juce::String synTune       { "S_tune" };
    inline const juce::String synWave       { "S_wavepos" };   // 0..1; "S_wave" was the old choice of three shapes
    inline const juce::String synStartFreq  { "S_fstart" };
    inline const juce::String synEndFreq    { "S_fend" };
    inline const juce::String synPitchDecay { "S_pdecay" };
    inline const juce::String synAttack     { "S_attack" };
    inline const juce::String synDecay      { "S_decay" };
    inline const juce::String synNoise      { "S_noise" };
    inline const juce::String synNoiseDecay { "S_ndecay" };
    inline const juce::String synNoiseTone  { "S_ntone" };
    inline const juce::String synNoiseMode  { "S_nmode" };
    inline const juce::String synNoiseRes    { "S_nres" };
    inline const juce::String synNoiseColour { "S_ncolour" };
    inline const juce::String synNoiseWidth  { "S_nwidth" };
    inline const juce::String synOsc        { "S_osc" };
    inline const juce::String synClick      { "S_click" };
    inline const juce::String synDrive      { "S_drive" };
    inline const juce::String synVelSens    { "S_vel" };
    inline const juce::String synOffset     { "S_offset" };
    inline const juce::String synOffsetBeats { "S_offbeats" };

    // Scatter (random time, level and pitch displacement per layer and hit)
    inline const juce::String scTime  { "SC_time" };
    inline const juce::String scSync  { "SC_sync" };        // the fixed offsets in beats of the host tempo
    inline const juce::String scGain  { "SC_gain" };
    inline const juce::String scPitch { "SC_pitch" };
    inline const juce::String scSpread{ "SC_spread" };

    // FX
    inline const juce::String fxDrive     { "FX_drive" };
    inline const juce::String fxDriveMix  { "FX_drivemix" };
    inline const juce::String fxLow       { "FX_low" };
    inline const juce::String fxMid       { "FX_mid" };
    inline const juce::String fxMidFreq   { "FX_midfreq" };
    inline const juce::String fxHigh      { "FX_high" };
    inline const juce::String fxCompThr   { "FX_cthr" };
    inline const juce::String fxCompRatio { "FX_cratio" };
    inline const juce::String fxCompAtk   { "FX_catk" };
    inline const juce::String fxCompRel   { "FX_crel" };
    inline const juce::String fxCompMakeup{ "FX_cmakeup" };
    inline const juce::String fxCompMix   { "FX_cmix" };

    // Pump (ducked delay and short impulse room)
    inline const juce::String pDelaySync { "P_dsync" };
    inline const juce::String pDelaySyncOn { "P_dsyncon" };
    inline const juce::String pDelayFree { "P_dfree" };
    inline const juce::String pDelayFb   { "P_dfb" };
    inline const juce::String pDelayMode { "P_dmode" };     // Fade (echoes fade with the feedback) / Count (N echoes at full level)
    inline const juce::String pDelayEchoes { "P_dechoes" }; // 1 to 20, for Count
    inline const juce::String pDelayWidth { "P_dwidth" };
    inline const juce::String pDelayShape { "P_dshape" };        // Count mode: level ramp over the echoes (0.5 = flat)
    inline const juce::String pDelayModDepth { "P_dmoddepth" };   // the control position of Stacker
    inline const juce::String pDelayModRate { "P_dmodrate" };     // the control position of Stacker, shown in Hz
    inline const juce::String pDelayTone { "P_dtone" };
    inline const juce::String pDelayMix  { "P_dmix" };
    inline const juce::String pDuck      { "P_duck" };
    inline const juce::String pDuckRel   { "P_duckrel" };
    inline const juce::String pRoomSize  { "P_rsize" };
    inline const juce::String pRoomDamp  { "P_rdamp" };
    inline const juce::String pRoomMix   { "P_rmix" };
    // Impulse response: high pass, speed, start and end (Stacker: ReverbHiPass, ReverbTune, Reverb Start/EndPhase)
    inline const juce::String pRoomHiPass { "P_rhp" };
    inline const juce::String pRoomTune   { "P_rtune" };
    inline const juce::String pRoomStart  { "P_rstart" };
    inline const juce::String pRoomEnd    { "P_rend" };
    // Return channels (prefix with returnId): filter and EQ band 1 use the channel IDs above (filterOn, lowCut,
    // lowRes, highCut, highRes, filterSlope, eqOn, eq1Mode, eq1Freq, eq1Gain, eq1Q), the pump has these two.
    inline const juce::String pumpDepth { "pump" };
    inline const juce::String pumpLoop  { "pumploop" };

    // Macros (the assignments are part of the state, see Modulation.h)
    inline const juce::String macro1 { "MAC_1" };
    inline const juce::String macro2 { "MAC_2" };
    inline const juce::String macro3 { "MAC_3" };
    inline const juce::String macro4 { "MAC_4" };

    // Master
    inline const juce::String outGain  { "M_out" };
    inline const juce::String choke    { "M_choke" };
    inline const juce::String gate     { "M_gate" };
    inline const juce::String keyTrack { "M_keytrack" };
    inline const juce::String rootNote { "M_root" };
}

juce::String layerPrefix (int layerIndex);                        // 0 -> "L1_"
juce::String layerId (int layerIndex, const juce::String& id);    // 0, "gain" -> "L1_gain"
juce::String channelPrefix (int channel);                         // 0..2 -> "L1_".."L3_", 3 -> "S_"
juce::String channelId (int channel, const juce::String& id);
juce::String macroId (int macro);                                  // 0 -> "MAC_1"
juce::String returnId (int ret, const juce::String& id);          // 0, "fon" -> "DL_fon" (delay), 1 -> "RM_fon" (room)
juce::String returnName (int ret);                                 // "Delay Return", "Room Return"

juce::StringArray filterSlopeNames();
juce::StringArray eqModeNames();
juce::StringArray noiseModeNames();
juce::StringArray clipModelNames();
juce::StringArray clipFilterModeNames();
juce::StringArray delaySyncNames();
juce::StringArray delayModeNames();
juce::StringArray impulseHighPassNames();
juce::StringArray impulseTuneNames();
juce::StringArray stereoModeNames();
juce::StringArray flangerModeNames();
juce::StringArray flangerShapeNames();
juce::StringArray flangerNoteNames();
juce::StringArray modShiftModeNames();
juce::StringArray modShiftSourceNames();
double delaySyncBeats (int index);

juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
} // namespace ds
