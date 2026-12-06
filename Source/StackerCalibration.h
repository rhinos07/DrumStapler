#pragma once

#include "TubeCurveTable.h"
#include "CurveShape.h"
#include <algorithm>
#include <array>
#include <cmath>

// Conversion of the normalised values (0..1) in Stacker presets to physical units.
// This is the only place for these conversions. Each function states if it is VERIFIED (and for what)
// or an ESTIMATE. The measurements of Stacker 1.0.1 are in stacker-messung/MESSPLAN.md; the work
// order for them is KALIBRIERUNG-AUFTRAG-MAC.md.
namespace ds::stacker
{
inline float clamp01 (float x) { return std::clamp (x, 0.0f, 1.0f); }

// VERIFIED. Total length of an amp or pitch envelope: 50 ms .. 10 s.
// Matches the display for four values within 1.5 %; the default 0.358801 gives 500.0 ms.
// 'GlobalLength': the factor on all times of the amp envelopes (samples and synth), 0.1 at 0, 1 at 0.5, 10 at 1,
// linear in each half. VERIFIED (ERGEBNIS-OFFEN-66, GL1 to GL6, GL10).
inline double globalLengthFactor (float x)
{
    const double v = (double) clamp01 (x);
    return v <= 0.5 ? 0.1 + 0.9 * 2.0 * v : 1.0 + 9.0 * (2.0 * v - 1.0);
}

// 'GlobalTune': whole semitones, 24 (x - 0.5). VERIFIED (GN1 to GN10: +12, -12, +6; 0.483 and 0.505 give 0).
// ESTIMATE: rounded to the nearest (rounding and truncation towards 0 differ only outside 0.479 to 0.521).
inline int globalTuneSemitones (float x) { return (int) std::lround (24.0 * ((double) clamp01 (x) - 0.5)); }

// Scatter with tempo sync: the range in beats from 'ScatterDivision'. VERIFIED (SB2 to SB8): 0.025 -> 0.5 beats,
// 0.5 -> 2, 1 -> 4. ESTIMATE: linear between these points (the other values are not measured).
inline double scatterSyncRangeBeats (float division)
{
    const double d = (double) clamp01 (division);
    if (d <= 0.025)
        return 0.5;
    if (d <= 0.5)
        return 0.5 + (d - 0.025) / (0.5 - 0.025) * 1.5;
    return 2.0 + (d - 0.5) / 0.5 * 2.0;
}

inline float envelopeMs (float x)
{
    constexpr float k = 4.5f;
    return 50.0f + 9950.0f * std::expm1 (k * clamp01 (x)) / std::expm1 (k);
}

// VERIFIED. Number of envelope points from 'EndPoint' (EndPoint * 7 = number of segments).
inline int envelopePoints (float endPoint)
{
    return std::clamp ((int) std::lround (clamp01 (endPoint) * 7.0f) + 1, 1, 8);
}

// VERIFIED (pitch, 30 of 30 points and 16 random envelopes). Warp of an envelope: each position
// (also the last one) becomes S (Time, 4 Skew). A missing 'Skew' counts as 0.5.
inline float envelopeWarp (float time, float skew) { return expShape (clamp01 (time), 4.0f * clamp01 (skew)); }

// VERIFIED. Level of a pitch envelope point of a sample layer: round (72 (Level - 0.5)) semitones,
// -36 to +36. Stacker rounds the exact middle between two semitones in no fixed way; this does not.
inline float samplePitchEnvSemitones (float level)
{
    return (float) std::lround (72.0 * ((double) clamp01 (level) - 0.5));
}

// Internal reference of the synth pitch: 'synEndFreq' of an import. The original has no fixed root
// pitch; the pitch envelope sets the frequency directly (synthPitchEnvSemitones). Do not change.
constexpr float synthBaseHz = 55.0f;

// VERIFIED (30 of 30 points). Level of a pitch envelope point of the synth: f = 20 * 1000^Level, the
// note below it (rounded down), plus the transpose in whole semitones, then whole Hz (rounded down).
// Returns semitones relative to synthBaseHz without the transpose, which DrumStapler adds itself.
inline float synthPitchEnvSemitones (float level, int tune)
{
    const double f = 20.0 * std::pow (1000.0, (double) clamp01 (level));
    const double note = std::floor (69.0 + 12.0 * std::log2 (f / 440.0) + 1.0e-6) + tune;
    const double hz = std::max (1.0, std::floor (440.0 * std::exp2 ((note - 69.0) / 12.0) + 1.0e-6));
    return (float) (12.0 * std::log2 (hz / (double) synthBaseHz) - tune);
}

// Gain g of an amp envelope point (0..1). The table is measured on S1 (VERIFIED for these values);
// between the values y = 0.999 g + 0.001 is interpolated in log y (ESTIMATE), and level 0 gives
// g = 0 (ESTIMATE). Not checked for the synth (ESTIMATE).
inline float ampEnvGain (float level)
{
    static constexpr std::array<double, 16> lv { 0.0, 0.02, 0.05, 0.10, 0.20, 0.25, 0.30, 0.40,
                                                 0.50, 0.60, 0.70, 0.75, 0.80, 0.90, 0.95, 1.0 };
    static constexpr std::array<double, 16> g  { 0.0, 0.000382, 0.001208, 0.003613, 0.016028, 0.029115, 0.049460, 0.120295,
                                                 0.239669, 0.402273, 0.584919, 0.674289, 0.757849, 0.898903, 0.954428, 1.0 };
    const double x = (double) clamp01 (level);
    for (size_t i = 1; i < lv.size(); ++i)
    {
        if (x <= lv[i])
        {
            const double t = (x - lv[i - 1]) / (lv[i] - lv[i - 1]);
            const double ya = 0.999 * g[i - 1] + 0.001, yb = 0.999 * g[i] + 0.001;
            const double y = ya * std::pow (yb / ya, t);
            return (float) std::clamp ((y - 0.001) / 0.999, 0.0, 1.0);
        }
    }
    return 1.0f;
}

// VERIFIED. Transpose: 0.5 = 0, 0 and 1 = -/+ 24 semitones. Shown for S1 to S3 and SY (0.558 gives
// 2.78, the display rounds to 3); measured as audio for the synth (110 and 1760 Hz).
inline float transposeSemitones (float x) { return (clamp01 (x) - 0.5f) * 48.0f; }

// ESTIMATE. Logarithmic frequency: 0 -> 20 Hz, 1 -> 20 kHz. Still used for the Clip Filter cutoff,
// the noise filter and the delay low pass, which are not measured or not released yet.
inline float frequencyHz (float x) { return 20.0f * std::pow (1000.0f, clamp01 (x)); }

// ESTIMATE. Resonance: 0 -> Q 0.707 (no peak), 1 -> Q 8. Still used for the Clip Filter.
inline float resonanceQ (float x) { return 0.707f + clamp01 (x) * 7.3f; }

// VERIFIED. Frequency of the layer filters (LowCut and HighCut): 20 + 19980 S(x, 6) Hz.
// 101 displayed values for each control on S1; with type Rez the -3 dB point is within 0.4 %.
inline float filterFrequencyHz (float x) { return 20.0f + 19980.0f * expShape (clamp01 (x), 6.0f); }

// The inverse of filterFrequencyHz: the control position 0..1 of a frequency (limited to 20 Hz .. 20 kHz).
inline double filterFrequencyPosition (double hz)
{
    const double f = std::clamp (hz, 20.0, 20000.0);
    return std::clamp (std::log1p ((f - 20.0) / 19980.0 * std::expm1 (6.0)) / 6.0, 0.0, 1.0);
}

// A macro on LowCut or HighCut moves the stored control position, not the frequency: position + shift,
// limited to 0..1, then filterFrequencyHz. Without a shift the frequency stays exactly as it is.
// VERIFIED for LowCut (8 random values, UNI and BI, within 0.14 %, and the lower end) and for both with
// s = 1 (package 28: S1 Filter Low and High, bit-identical with the control). Several slots on a target add.
inline float modulatedFilterHz (float hz, float shift)
{
    const float f = std::clamp (hz, 20.0f, 20000.0f);
    if (shift == 0.0f)
        return f;
    return filterFrequencyHz ((float) std::clamp (filterFrequencyPosition (f) + (double) shift, 0.0, 1.0));
}

// VERIFIED for S1 and the synth oscillator (20 values each, 0.0000 dB): velocity curve of Stacker,
// 0.001 + 0.999 S(v, 2) with v = velocity / 127. ESTIMATE for the noise and with the velocity switch off.
// DrumStapler mixes it with the velocity amount: gain = 1 - amount (1 - curve).
inline float velocityCurve (float v) { return (float) (0.001 + 0.999 * expShape ((double) clamp01 (v), 2.0)); }

// Resonance of the layer filters: Q 0.7071 + 49.2929 S(x, 6).
// VERIFIED for LowCut with type Rez (7 positions, Q 0.707 to 50). ESTIMATE for HighCut (only 0.5 measured).
inline float filterResonanceQ (float x) { return 0.7071f + 49.2929f * expShape (clamp01 (x), 6.0f); }

// VERIFIED. Frequency of the EQ bands: 20 + 21980 S(x, 6) Hz. 101 displayed values for both bands on S1.
inline float eqFrequencyHz (float x) { return 20.0f + 21980.0f * expShape (clamp01 (x), 6.0f); }

// The inverse of eqFrequencyHz: the control position 0..1 of a frequency (limited to 20 Hz .. 22 kHz).
inline double eqFrequencyPosition (double hz)
{
    const double f = std::clamp (hz, 20.0, 22000.0);
    return std::clamp (std::log1p ((f - 20.0) / 21980.0 * std::expm1 (6.0)) / 6.0, 0.0, 1.0);
}

// A macro on the EQ frequency moves the control position: position + shift, limited to 0..1, then
// eqFrequencyHz. VERIFIED (packages 36 and 37: s = 1 on both bands of S1 and on the returns; Stacker lands
// about -40 dB next to the control value, s = 0.99). Without a shift the frequency stays exactly as it is.
inline float modulatedEqFrequencyHz (float hz, float shift)
{
    if (shift == 0.0f)
        return hz;
    return eqFrequencyHz ((float) std::clamp (eqFrequencyPosition ((double) hz) + (double) shift, 0.0, 1.0));
}

// VERIFIED. Channel fader: straight lines in dB between the points below. 97 displayed values from
// 0.04 on S1 and SY, 3 audio measurements on S1. Below 0.04 Stacker falls to -200 dB; DrumStapler
// treats -60 dB as silent, so 0 to 0.04 give -60 dB.
inline float channelFaderDb (float x)
{
    static constexpr std::array<float, 7> pos { 0.04f, 0.16f, 0.28f, 0.4f, 0.52f, 0.76f, 1.0f };
    static constexpr std::array<float, 7> db  { -60.0f, -40.0f, -30.0f, -20.0f, -10.0f, 0.0f, 10.0f };
    x = clamp01 (x);
    if (x <= pos[0])
        return db[0];
    for (size_t i = 1; i < pos.size(); ++i)
        if (x <= pos[i])
            return db[i - 1] + (db[i] - db[i - 1]) * (x - pos[i - 1]) / (pos[i] - pos[i - 1]);
    return db.back();
}

// VERIFIED. Master fader: gain = S(x, 4); the maximum is 0 dB and 0.76 gives -8.60 dB. 101 displayed
// values and 2 audio measurements. 0 gives -200 dB (the import limits it to the range of the control).
inline float masterFaderDb (float x)
{
    const double gain = expShape ((double) clamp01 (x), 4.0);
    return gain > 1.0e-10 ? (float) (20.0 * std::log10 (gain)) : -200.0f;
}

// EQ gain: d = 2x - 1; factor 1 + 5d for d >= 0, else 1 + 5d / 6; dB = 20 log10 (factor). So +/-15.56 dB
// with a bend in the centre; the manual says 12 dB (wrong). VERIFIED for peak (band 1 with 12 positions,
// band 2 only the maximum); for high shelf only the maximum. ESTIMATE for low shelf (the same formula).
inline float eqGainDb (float x)
{
    const double d = 2.0 * (double) clamp01 (x) - 1.0;
    const double factor = d >= 0.0 ? 1.0 + 5.0 * d : 1.0 + 5.0 * d / 6.0;
    return (float) (20.0 * std::log10 (factor));
}

// The inverse of eqGainDb: the stored value 0..1 of a gain in dB (limited to the range of Stacker).
inline double eqGainPosition (double db)
{
    const double factor = std::pow (10.0, db / 20.0);
    const double d = factor >= 1.0 ? (factor - 1.0) / 5.0 : (factor - 1.0) * 6.0 / 5.0;
    return std::clamp ((d + 1.0) * 0.5, 0.0, 1.0);
}

// A macro on EQ gain moves the stored value by 0.5 x depth x source, summed over all slots on the target and
// then limited to 0..1; then eqGainDb. 'shift' is the sum of depth (-1..1) x source (UNI: macro, BI: 2 macro - 1).
// VERIFIED (MQ1 to MQ10, X7, MS1 to MS4: peak bands 1 and 2, UNI and BI, the limit, two slots; MH1 to MH3: low
// shelf), within 0.001 dB. Without a shift the gain stays exactly as it is.
inline float modulatedEqGainDb (float db, float shift)
{
    if (shift == 0.0f)
        return db;
    return eqGainDb ((float) std::clamp (eqGainPosition ((double) db) + 0.5 * (double) shift, 0.0, 1.0));
}

// EQ Q of the peak: bandwidth B = 10 - 9.75 x octaves, Q = 1 / (2 sinh (ln 2 / 2 * B)).
// VERIFIED within about 0.3 % at 1062 Hz with 5 positions (measured 0.0312, 0.0730, 0.1740, 0.4655,
// 5.746). The shelves use another Q of the same control, see eqShelfQ.
inline float eqQ (float x)
{
    const double octaves = 10.0 - 9.75 * (double) clamp01 (x);
    return (float) (1.0 / (2.0 * std::sinh (std::log (2.0) / 2.0 * octaves)));
}

// Q of the shelves for the stored Q of the peak (eqQ): the same control position x, but bandwidth
// B = 7.6 - 7.125 x octaves, Q = 1 / (2 sinh (ln 2 / 2 * B)), used in the shelf of the Audio EQ Cookbook.
// So Q 0.072 / 0.263 / 3.02 at x = 0 / 0.5 / 1. VERIFIED (QS1 to QS12: low and high shelf, gain 0 to 1, Q 0,
// 0.5 and 1): high shelf within 0.001 dB from 20 Hz to 20 kHz, low shelf within 0.02 dB (0.2 dB at the peak of
// Q 1). Half of the gain lies at the band frequency, cut and boost are mirror images.
inline double eqShelfQ (double peakQ)
{
    const double ln2half = std::log (2.0) / 2.0;
    const double peakOctaves = std::asinh (1.0 / (2.0 * std::max (peakQ, 1.0e-3))) / ln2half;
    const double x = (10.0 - peakOctaves) / 9.75;
    const double octaves = std::max (0.05, 7.6 - 7.125 * x);
    return 1.0 / (2.0 * std::sinh (ln2half * octaves));
}

// VERIFIED. EQ type: 3 steps in the order low shelf, high shelf, peak (2 is the Stacker default).
// Menu of Stacker 1.0.1; Q8 raises the lows, Q9 the highs.
inline int eqMode (float x) { return std::clamp ((int) std::lround (clamp01 (x) * 2.0f), 0, 2); }

// Filter of the Clip Filter: 4 steps. The result is a ClipFilterMode (off, low, band, high pass).
// VERIFIED. Off, LP, HP, BP are the steps 0 to 3: menu of Stacker 1.0.1, and measured with the model
// Drive at drive 0 (RBJ filters of second order, 7 settings each).
inline int clipFilterMode (float x)
{
    const int step = (int) std::lround (clamp01 (x) * 3.0f);
    return step == 2 ? 3 : step == 3 ? 2 : step;
}

// ESTIMATE. Distortion model: the presets use 11 values; the names of the Stacker models are not
// known. The range is split into three parts: tube, soft clip, fold. Only 'DistMode' 0 is measured as the tube
// (tubeCurve); the other values keep the estimated curves.
inline int clipModel (float x) { return std::clamp ((int) (clamp01 (x) * 2.999f), 0, 2); }

// Clip Filter, model 0 (tube). VERIFIED (ramp recordings C8 to C12, 100 Hz from 0 to full scale, drive 0 to 1;
// checked at 1 kHz on MW7, BG11, RF1: fundamental and level within 0.6 dB, H2 to H4 within 2 dB):
// - a first-order high pass at 11.5 Hz before the curve and one at 36.5 Hz after it (the fundamental at 100 Hz
//   leads by 26.6 degrees at every drive; with the two the curve has the least spread);
// - a static, strongly asymmetric curve (positive half limited near +0.13 at drive 1, negative to about -1.3,
//   slightly falling back at full scale). It also acts at drive 0 (about -2.6 dB, low even harmonics).
// The curve is a table per measured drive (TubeCurveTable.h), straight between the drives.
constexpr double tubePreHighPassHz = 11.5;
constexpr double tubePostHighPassHz = 36.5;
inline float tubeCurve (float drive, float x)
{
    const float d = clamp01 (drive) * (float) (tubeCurveDrives - 1);
    const int i = std::min ((int) d, tubeCurveDrives - 2);
    const float fd = d - (float) i;
    const float p = (std::clamp (x, -1.0f, 1.0f) + 1.0f) * 0.5f * (float) (tubeCurvePoints - 1);
    const int j = std::min ((int) p, tubeCurvePoints - 2);
    const float fp = p - (float) j;
    auto at = [j, fp] (const float* row) { return row[j] + (row[j + 1] - row[j]) * fp; };
    const float a = at (tubeCurveTable[i]), b = at (tubeCurveTable[i + 1]);
    return a + (b - a) * fd;
}

// Waveform of the synth. VERIFIED (WF0 to WF48 at 440 Hz, W1 to W5 at 65 Hz): Stacker adds odd harmonics in
// sine phase. Left of the centre (x < 0.5) a triangle series, (-1)^k / h^2 for h = 2k + 1; from the centre on a
// square series, 1 / h. The fundamental has the same level for every position. The control sets the number of
// harmonics H, counted in harmonics and not in Hz: H = 1 + 254 (e^(8d) - 1) / (e^4 - 1), d = |x - 0.5|, at most 255.
// Harmonic h has the weight clamp ((H - h + 2) / 2, 0, 1), so the last one fades in. Harmonics at or above half
// the sample rate are left out; this makes the ends flat (at 440 Hz: x <= 0.1875 and x >= 0.8125).
inline double synthWaveHarmonics (float x)
{
    const double d = std::abs ((double) clamp01 (x) - 0.5);
    return 1.0 + 254.0 * std::expm1 (8.0 * d) / std::expm1 (4.0);
}

// VERIFIED (WS, WG, WM, WP, 142 recordings): a macro adds 254 S harmonics, S = sum of the slots; limited to 1 to 255.
// The side (triangle or square) stays the side of the control.
inline double modulatedSynthWaveHarmonics (float x, float sum)
{
    return std::clamp (synthWaveHarmonics (x) + 254.0 * (double) sum, 1.0, 255.0);
}

inline bool synthWaveIsSquare (float x) { return clamp01 (x) >= 0.5f; }

// Gains of the odd harmonics 1 to 255: square 1/h, triangle (-1)^k / h^2 with h = 2k + 1.
struct SynthWaveGains
{
    std::array<double, 256> square {}, triangle {};
    SynthWaveGains()
    {
        for (int h = 1; h < 256; h += 2)
        {
            square[(size_t) h] = 1.0 / (double) h;
            triangle[(size_t) h] = (((h >> 1) & 1) != 0 ? -1.0 : 1.0) / ((double) h * (double) h);
        }
    }
};
inline const SynthWaveGains synthWaveGains;

// One sample of the synth waveform at 'phase' (0..1) for the fundamental 'freq' in Hz: the odd harmonics up to
// H + 1 and below half the sample rate. The sines come from four recurrences side by side,
// sin ((h + 8) t) = 2 cos (8t) sin (h t) - sin ((h - 8) t), so they do not wait on each other (same result, about
// three times faster than one chain at 255 harmonics).
inline float synthWaveSample (double phase, double freq, double harmonics, bool square, double sampleRate)
{
    constexpr double twoPi = 6.283185307179586;
    constexpr int chains = 4;
    const double t = twoPi * phase;
    const double s1 = std::sin (t);
    if (harmonics < 1.0001)
        return (float) s1;
    // Highest odd harmonic: weight above 0 (h < H + 2) and h freq < sampleRate / 2.
    int top = std::min ((int) std::ceil (harmonics + 2.0) - 1, 255);
    if (freq > 0.0)
        top = std::min (top, (int) std::ceil (0.5 * sampleRate / freq) - 1);
    const double* gain = square ? synthWaveGains.square.data() : synthWaveGains.triangle.data();

    // Chain k holds sin (h t) for h = 1 + 2k + 8m; it starts with sin ((2k + 1) t) and sin ((2k - 7) t).
    const double c2 = 2.0 * std::cos (2.0 * t);
    const double c8 = 2.0 * std::cos (2.0 * chains * t);
    double current[chains], previous[chains], acc[chains];
    current[0] = s1;
    current[1] = c2 * s1 + s1;
    for (int k = 2; k < chains; ++k)
        current[k] = c2 * current[k - 1] - current[k - 2];
    for (int k = 0; k < chains; ++k)
    {
        previous[k] = -current[chains - 1 - k];
        acc[k] = 0.0;
    }

    // Harmonics up to H have the weight 1.
    const int full = std::min (top, (int) harmonics);
    int base = 1;
    for (; base + 2 * (chains - 1) <= full; base += 2 * chains)
        for (int k = 0; k < chains; ++k)
        {
            acc[k] += gain[base + 2 * k] * current[k];
            const double next = c8 * current[k] - previous[k];
            previous[k] = current[k];
            current[k] = next;
        }
    double sum = (acc[0] + acc[1]) + (acc[2] + acc[3]);

    // The rest with the weight clamp ((H - h + 2) / 2, 0, 1).
    for (int k = 0, h = base; h <= top; h += 2, ++k)
    {
        if (k == chains)
        {
            k = 0;
            for (int j = 0; j < chains; ++j)
            {
                const double next = c8 * current[j] - previous[j];
                previous[j] = current[j];
                current[j] = next;
            }
        }
        sum += std::min (1.0, 0.5 * (harmonics - (double) h + 2.0)) * gain[h] * current[k];
    }
    return (float) sum;
}

// Gate ('GlobalGate' 1). VERIFIED (ERGEBNIS-OFFEN-58 to -61, GT, GE, GK, GC, GR, GQ, GS): every note-off starts the gate
// for all voices that sound. It lasts N = 50 ms at every sample rate; then the voice is silent.
// The amp envelope stops: its value E_s on the 60 dB curve f(E) = (1000^E - 1) / 999 at the start of the gate goes
// linearly to 0 over N. A sample layer also gets the output fade 1000^(-(n + 1) / N); without an amp envelope only
// that fade. The synth oscillator takes the envelope squared and has no output fade: [f(E_s (1 - n/N)) / f(E_s)]^2.
inline int gateSamples (double sampleRate) { return std::max (1, (int) std::lround (0.05 * sampleRate)); }
inline double gateLevelCurve (double e) { return (std::pow (1000.0, e) - 1.0) / 999.0; }
inline double gateEnvelopeValue (double gain) { return std::log10 (1.0 + 999.0 * std::clamp (gain, 0.0, 1.0)) / 3.0; }
inline double gateOutputFade (int n, int length) { return std::pow (1000.0, -(double) (n + 1) / (double) length); }
// f(E_s (1 - n/N)) / f(E_s): the envelope part of the gate, 1 at n = 0.
inline double gateEnvelopeFade (double e, int n, int length)
{
    const double start = gateLevelCurve (e);
    return start > 1.0e-12 ? gateLevelCurve (e * (1.0 - (double) n / (double) length)) / start : 0.0;
}

// VERIFIED. Noise filter of the synth: the steps 0 to 3 are Off, LP, HP, BP (menu of Stacker 1.0.1
// and N2 to N4). Off is no filter (NF12).
// VERIFIED (101 displayed values, NG2 to NG5 and NF1 to NF5): frequency 20 + 21980 S(x, 6) Hz; -3 dB there
// with Q 0, at every sample rate.
inline float noiseFilterHz (float x) { return 20.0f + 21980.0f * expShape (clamp01 (x), 6.0f); }

// Noise envelope ('FXBPMEnv1'). VERIFIED (NV1 to NV6, ND1 to ND20, NT1 to NT6, NS1, NR9): 'Division' has 11
// steps, k = floor (10 x). The length in beats of the host tempo is 2/3 x 2^(k - 5) for k = 0..8, 8 for k = 9 and
// 32/3 for k = 10, at every sample rate. 'Triplet', 'Dot', 'Loop', 'AmpDepth', 'LowDepth' and 'HighDepth' have no
// effect (ND21, ND22, NV11, NV12, NL1 to NL5).
inline int noiseDivisionStep (float x) { return std::clamp ((int) std::floor (clamp01 (x) * 10.0f + 1.0e-4f), 0, 10); }

inline double noiseEnvelopeBeats (int step)
{
    const int k = std::clamp (step, 0, 10);
    if (k == 9)
        return 8.0;
    if (k == 10)
        return 32.0 / 3.0;
    return 2.0 / 3.0 * std::exp2 ((double) (k - 5));
}

// Delay time with Sync on: 22 steps, step = floor (21 x) (only x = 1 gives step 21). VERIFIED (package 40:
// every border between two 1/32 measuring points, at 120 and 90 BPM). The steps are note values of the host
// tempo, in quarter notes: each value straight, dotted (1.5 x) and triplet (4/3 x). Measured as echo spacing.
inline int delaySyncStep (float x) { return std::clamp ((int) std::floor (clamp01 (x) * 21.0f + 1.0e-4f), 0, 21); }

// 'DelayTriplet' and 'DelayDotted' off: a triplet step plays the straight note it is the triplet of (2/3 of the
// next step, so the next step), a dotted step the straight note it dots (1.5 x the step before, so that step).
// VERIFIED for Triplet off (DP5: 0.3 = step 6, 1/12 quarter, plays 1/8 = step 7); on a straight step both have no
// effect (DP1 to DP4). ESTIMATE for Dotted off (not measured) and for step 21 (8/3, the triplet of a whole note
// that has no step: it stays). Default.sk has both on, so all measurements of the steps (package 40) had them on.
inline int delaySyncStepWithFlags (int step, bool triplet, bool dotted)
{
    const int s = std::clamp (step, 0, 21);
    const int kind = s == 0 ? 2 : (s - 1) % 3;        // 0 straight, 1 dotted, 2 triplet
    if (kind == 2 && ! triplet)
        return std::min (s + 1, 21);
    if (kind == 1 && ! dotted)
        return s - 1;
    return s;
}

inline double delaySyncQuarters (int step)
{
    static const double quarters[] = { 1.0 / 48.0, 1.0 / 32.0, 3.0 / 64.0, 1.0 / 24.0, 1.0 / 16.0, 3.0 / 32.0, 1.0 / 12.0,
                                       1.0 / 8.0, 3.0 / 16.0, 1.0 / 6.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 3.0, 1.0 / 2.0,
                                       3.0 / 4.0, 2.0 / 3.0, 1.0, 3.0 / 2.0, 4.0 / 3.0, 2.0, 3.0, 8.0 / 3.0 };
    return quarters[std::clamp (step, 0, 21)];
}

// Delay time with Sync off: 1000 ms (e^(4x) - 1) / (e^4 - 1); 0 gives an echo after 4000 ms (see modulatedDelaySeconds). VERIFIED (package 39: 16
// values within 0.01 ms). It does not follow the tempo (package 40b).
inline double delayFreeMs (float x) { return 1000.0 * std::expm1 (4.0 * (double) clamp01 (x)) / std::expm1 (4.0); }

// Delay feedback from 'DelayLength' in 'DelayMode' 0: the factor per pass, g = (0.999 x)^0.42. Stacker also
// scales the first echo with it, so echo k has the level g^k. VERIFIED (ERGEBNIS-OFFEN-49: ten values from 0.02
// to 1 within 1e-7; the same law as the flanger feedback).
// Level of the first echo for feedback 1 (the mix of DrumStapler is send x return x feedback x this).
// VERIFIED on average (DT1 to DT16: median within 0.1 dB). The peak varies by about +/-1 dB with the delay time:
// both read the exact delay with a 4-point Catmull-Rom interpolation (FxChain, fade mode).
constexpr float delayEchoLevel = 1.0f;

inline float delayFeedback (float length)
{
    return (float) std::pow (0.999 * (double) clamp01 (length), 0.42);
}

// 'DelayMode' 1: 'DelayLength' is the number of echoes, 1 + floor (19 x), each at the full level (factor 1),
// then silence. VERIFIED (ERGEBNIS-OFFEN-46, -48, -49: 19 values).
inline int delayEchoCount (float length) { return std::clamp (1 + (int) std::floor (19.0 * (double) clamp01 (length)), 1, 20); }

// Delay modulation (ERGEBNIS-OFFEN-66): the delay of each pass is the set time + H / 2 (1 + sin (2 pi f t)), a sine
// that runs freely from the start of the plugin, the same on both sides. VERIFIED (MD3 to MD8, MD14, MD15): the rate
// is 0.01 Hz + 9.99 Hz (e^(3 r) - 1) / (e^3 - 1), also with Sync and at any tempo.
inline double delayModRateHz (float rate) { return 0.01 + 9.99 * std::expm1 (3.0 * (double) clamp01 (rate)) / std::expm1 (3.0); }

// Swing H (peak to peak) in seconds. VERIFIED (MD9 to MD13): 25 ms x depth in 'DelayMode' 1, independent of the
// time. VERIFIED (MD19, MD20): 62.5 ms x depth in 'DelayMode' 0; ESTIMATE: only the mode sets it (measured at Length
// 0.25 and 0.475).
inline double delayModHubSeconds (float depth, bool echoCountMode)
{
    return (echoCountMode ? 0.025 : 0.0625) * (double) clamp01 (depth);
}

// 'DelayShape' in 'DelayMode' 1: a linear level ramp over the N echoes. VERIFIED (ERGEBNIS-OFFEN-66, DH1 to DH6,
// each echo within 0.01 dB): echo k of N has 1 - c k / N (shape < 0.5, falling) or 1 - c (1 - k / N) (shape > 0.5,
// rising), c = (e^(-4 u) - 1) / (e^-4 - 1) with u = |2 shape - 1|. Shape 0.5: all echoes at the full level.
inline float delayShapeFactor (float shape, int k, int n)
{
    const double u = std::abs (2.0 * (double) clamp01 (shape) - 1.0);
    const double c = std::expm1 (-4.0 * u) / std::expm1 (-4.0);
    const double x = (double) k / (double) std::max (1, n);
    return (float) (shape < 0.5f ? 1.0 - c * x : 1.0 - c * (1.0 - x));
}

// Names of the steps as note values (T = triplet; 1/1 = one bar of 4 beats).
inline const char* noiseDivisionName (int step)
{
    static const char* names[] = { "1/128T", "1/64T", "1/32T", "1/16T", "1/8T", "1/4T", "1/2T", "1/1T", "2/1T", "2/1", "4/1T" };
    return names[std::clamp (step, 0, 10)];
}

// Control position of a noise filter frequency (the inverse of noiseFilterHz).
inline double noiseFilterPosition (double hz)
{
    const double f = std::clamp (hz, 20.0, 22000.0);
    return std::clamp (std::log1p ((f - 20.0) / 21980.0 * std::expm1 (6.0)) / 6.0, 0.0, 1.0);
}

// A macro on the noise filter moves the control position: position + shift, limited to 0..1, then
// noiseFilterHz. VERIFIED (MW3: s = 1, limited). Without a shift the frequency stays exactly as it is.
inline float modulatedNoiseFilterHz (float hz, float shift)
{
    if (shift == 0.0f)
        return hz;
    return noiseFilterHz ((float) std::clamp (noiseFilterPosition ((double) hz) + (double) shift, 0.0, 1.0));
}

// Macro strength s of the noise width: the control moves by 2 x depth x source, then limited to 0..1
// (VERIFIED, MW5). Colour, drive, click, Clip Drive and Clip Mix move by 1 x (MW1, MW2, MW4, MW7, MW8).
constexpr float modNoiseWidthStrength = 2.0f;

// VERIFIED (NF6): with Q 0 the noise filter is a state variable filter with Q 0.7071; its band pass is not
// normalised (-3 dB in the centre), as the band pass of juce::dsp::StateVariableTPTFilter with this Q.
constexpr float noiseFilterQ = 0.7071f;

// VERIFIED (NQ1 to NQ15, NF1, NF2, NF7 to NF9, NR8): Q control 0..1 -> Q of the filter,
// 0.7071 + 0.128 (e^(5.92 x) - 1), within 0.08 dB, for every type, frequency and sample rate. 1 = 48.2.
inline float noiseFilterResonance (float x)
{
    return noiseFilterQ + 0.128f * (std::exp (5.92f * clamp01 (x)) - 1.0f);
}

// VERIFIED (NE1, NC1 to NC6, NH1 to NH20, N5, N6): COLOUR is a sample and hold of the same noise. Held
// samples at 48 kHz for 28 values; between them interpolated in ln (ESTIMATE). The hold is fixed in time
// (NR2 to NR6): samples = floor (rate x T), with T = (held at 48 kHz + 0.5) / 48 ms (ESTIMATE within the
// measured range; NR3 gives 42 at 44.1 kHz, this 41). Colour 1 = 10 ms. Returns 1 (no hold) for colour 0.
inline int noiseColourHoldSamples (float x, double sampleRate)
{
    static constexpr std::array<std::pair<float, float>, 29> table {{
        { 0.0f, 1.0f }, { 0.001f, 2.0f }, { 0.02f, 2.0f }, { 0.04f, 2.0f }, { 0.057f, 2.0f }, { 0.06f, 2.0f },
        { 0.08f, 3.0f }, { 0.09f, 3.0f }, { 0.1f, 3.0f }, { 0.12f, 3.0f }, { 0.15f, 4.0f }, { 0.173f, 4.0f },
        { 0.2f, 4.0f }, { 0.25f, 6.0f }, { 0.3f, 7.0f }, { 0.35f, 9.0f }, { 0.4f, 11.0f }, { 0.45f, 14.0f },
        { 0.5f, 17.0f }, { 0.55f, 22.0f }, { 0.6f, 27.0f }, { 0.65f, 35.0f }, { 0.7f, 45.0f }, { 0.75f, 59.0f },
        { 0.8f, 79.0f }, { 0.85f, 110.0f }, { 0.9f, 159.0f }, { 0.95f, 252.0f }, { 1.0f, 480.0f } }};
    const float c = clamp01 (x);
    if (c <= 0.0f)
        return 1;
    float held = table.back().second;
    for (size_t i = 1; i < table.size(); ++i)
        if (c <= table[i].first)
        {
            const auto [x0, h0] = table[i - 1];
            const auto [x1, h1] = table[i];
            const float u = (c - x0) / (x1 - x0);
            held = std::exp (std::log (h0) + u * (std::log (h1) - std::log (h0)));
            break;
        }
    held = std::max (held, 2.0f);   // every colour above 0 holds at least 2 samples at 48 kHz (NC1)
    return std::max (1, (int) std::floor (sampleRate * (held + 0.5) / 48000.0));
}

// VERIFIED (FT7, FT8, FQ1 to FQ4): the Q of the layer filters acts only with the type Rez ('FilterBandSlope'
// 1). The types 12, 24 and 48 dB are Butterworth stages; 12 dB is the same as Rez with Q 0 (FT1, FT4).
inline bool filterSlopeIsRez (float slope) { return std::lround (clamp01 (slope) * 3.0f) == 3; }

// VERIFIED (FT1 to FT6). 'FilterBandSlope' 0 / 1 / 2 / 3 (stored x 3) = 12 / 24 / 48 dB / Rez. Returns the index
// of filterSlopeNames() (12, 24, 48 dB); Rez plays as 12 dB with its Q.
inline int filterSlopeIndex (float slope)
{
    const auto step = std::lround (clamp01 (slope) * 3.0f);
    return step == 1 ? 1 : step == 2 ? 2 : 0;
}
inline int noiseFilterStep (float x) { return std::clamp ((int) std::lround (clamp01 (x) * 3.0f), 0, 3); }

// Index of noiseModeNames() (Off, Low Pass, Band Pass, High Pass) for a step.
inline int noiseFilterMode (float x)
{
    switch (noiseFilterStep (x))
    {
        case 1:  return 1;      // LP
        case 2:  return 3;      // HP
        case 3:  return 2;      // BP
        default: return 0;      // Off
    }
}

// Modulation matrix.
// VERIFIED. The source number is round (Source * 10); 4 to 7 are the macros 1 to 4. Stacker 1.0.1
// does not convert older values (shown with Default.sk). Other sources give -1.
inline int modMacroIndex (float source)
{
    const int s = (int) std::lround (clamp01 (source) * 10.0f);
    return s >= 4 && s <= 7 ? s - 4 : -1;
}

// VERIFIED (ERGEBNIS-OFFEN-62, HK12 to HK20): source index round (10 x) 0..3 is mod envelope 1..4 (also 1/6 = 3 and 1/3 = 4).
inline int modEnvelopeIndex (float source)
{
    const int s = (int) std::lround (clamp01 (source) * 10.0f);
    return s >= 0 && s <= 3 ? s : -1;
}

// Target number ('Target' * 27) and channel ('Layer' * 5; 3 = synth).
inline int modTargetIndex (float target) { return (int) std::lround (clamp01 (target) * 27.0f); }
inline int modChannel (float layer) { return (int) std::lround (clamp01 (layer) * 5.0f); }

// ESTIMATE. 'Depth' 0.5 = none; 0 and 1 = the full range of the parameter down and up.
inline float modAmount (float depth) { return (clamp01 (depth) - 0.5f) * 2.0f; }

// Stacker moves the tune by 24 semitones x depth x macro (VERIFIED for S1, also with 8 random values;
// ESTIMATE for S2, S3 and the synth). In DrumStapler, amount 1 on ModTarget::tune is 48 semitones,
// so the import halves the amount for this target.
constexpr float modTuneAmountScale = 0.5f;

// Macros on times act on the time, not on the control (ERGEBNIS-OFFEN-21, -23, -24, -25, -52, -53), with
// S = sum of depth x macro:
// - Flanger Delay: + 99.8 ms S (beyond the control's 25 ms; ESTIMATE: DrumStapler stops at 125 ms).
// - Flanger Depth: sweep + 25.1 ms S, between 0 and the sweep of the control at 1 (VERIFIED, packages 38 and 71).
// - Delay Time: echo distance + 250 ms S, also with Sync (not in note steps); at most 4000 ms (VERIFIED,
//   packages 39, 40, 71, 72). At or below 0 the echo comes after the full 4000 ms (VERIFIED, DTM6: -5.8 ms gives
//   echoes at 4000 and 8000 ms with the normal factor; DT0: the control at 0 without a macro does the same).
constexpr double modFlangerDelayMs = 99.8;
constexpr double modFlangerDepthMs = 25.1;
constexpr double modDelayTimeSeconds = 0.25;
inline double modulatedDelaySeconds (double seconds, float sum)
{
    const double t = seconds + modDelayTimeSeconds * (double) sum;
    return t <= 0.0 ? 4.0 : std::min (t, 4.0);
}
// Flanger Mix and Feedback: the control plus S (Mix VERIFIED bit-identical, package 32; Feedback ESTIMATE,
// within -56 dB). Delay Length ('DelayMode' 0): S is added after the scaling, g = (0.999 x + S)^0.42, and the base
// is limited to 0.9999 (VERIFIED, FBM1 and FBM2 within 1e-8; the upper limit from FBM2 only, below 0 not measured).
// DrumStapler keeps the feedback g, so Length comes back from g = (0.999 x)^0.42.
// Sample start ('SampleStartPhase', target 2 on a sample layer): the sum S moves the start along the rest of the way,
// x' = x + S (1 - x) for S > 0 and x' = x + S x for S < 0 (VERIFIED, ERGEBNIS-OFFEN-9: ST2, ST3, ST6 to ST8, ST10,
// BG6B/C to 1 ms; ERGEBNIS-OFFEN-10: two slots are added first). Stacker does not limit S; |S| > 1 gives invalid
// values there (SS3). ESTIMATE: DrumStapler keeps the result between 0 and 1.
inline double modulatedStartFraction (double x, float sum)
{
    x = std::clamp (x, 0.0, 1.0);
    const double s = (double) sum;
    return std::clamp (s >= 0.0 ? x + s * (1.0 - x) : x + s * x, 0.0, 1.0);
}
// Macro on the loop end (Stacker target 3 of a sample layer), VERIFIED (ERGEBNIS-OFFEN-10, -11, LM1 to LM6, LX11,
// LX12): upwards E + m (1 - S) without a limit (beyond 1 the file is silent until the jump), downwards
// E + m (E - S); S is the sample start, all as fractions of the whole file, m the sum of the slots.
inline double modulatedLoopEnd (double end, double start, float sum)
{
    const double m = (double) sum;
    return m >= 0.0 ? end + m * (1.0 - start) : end + m * (end - start);
}
inline float delayLengthFromFeedback (float g) { return clamp01 ((float) (std::pow ((double) clamp01 (g), 1.0 / 0.42) / 0.999)); }
inline float modulatedDelayFeedback (float length, float sum)
{
    return (float) std::pow (std::clamp (0.999 * (double) clamp01 (length) + (double) sum, 0.0, 0.9999), 0.42);
}
// The highest feedback Stacker reaches (the macro limit above, 0.9999^0.42 = 0.999958). The Feedback control of
// DrumStapler goes to 1; the loop never gets above this, so echoes always decay (issue #85). Imports reach at most
// 0.999^0.42 = 0.99958 and are not changed.
inline float maxDelayFeedback() { return (float) std::pow (0.9999, 0.42); }

// VERIFIED. Scatter time range: 10 + 990 S(x, 4.5); 6 displayed values (the unit is not shown, the
// manual says 1,000 ms). The default 0.378664 gives 60 ms. ESTIMATE: the offset of a layer is
// 'ScatterPos' x this range.
inline float scatterRangeMs (float timeRange) { return 10.0f + 990.0f * expShape (clamp01 (timeRange), 4.5f); }

// Drive of the synth (measured on DR1 to DR5, 440 Hz, see phase0/cal-step6/README.md). Order in Stacker:
// oscillator + click -> amp envelope -> drive -> SynthAmp -> fader; the noise does not go through it.
// The drive is a waveshaper on k x, with x in full scale (oscillator 1 at envelope 1) and
// k = max (1, K u), u = the gain of the synth amp envelope. So the drive does nothing while K u <= 1.
// K: VERIFIED for drive 0.25 / 0.5 / 0.75 / 1, straight between them and to K = 1 at drive 0 (ESTIMATE).
inline float synthDrivePreGain (float drive)
{
    static constexpr std::array<float, 5> k { 1.0f, 1.79f, 2.87f, 3.53f, 3.93f };
    const float x = clamp01 (drive) * 4.0f;
    const int i = std::min (3, (int) x);
    return k[(size_t) i] + (k[(size_t) i + 1] - k[(size_t) i]) * (x - (float) i);
}

// The waveshaper: odd, table in steps of 0.1 from 0 to 4 (VERIFIED, all four drive values on one curve,
// RMS error 0.003 of full scale), straight between the values. Above 4 it holds the last value (ESTIMATE).
inline float synthDriveShape (float v)
{
    static constexpr std::array<float, 41> y {
        0.0000f, 0.0999f, 0.1985f, 0.2944f, 0.3859f, 0.4717f, 0.5516f, 0.6250f, 0.6913f, 0.7503f,
        0.8021f, 0.8468f, 0.8848f, 0.9166f, 0.9424f, 0.9630f, 0.9788f, 0.9903f, 0.9979f, 1.0022f,
        1.0036f, 1.0025f, 0.9993f, 0.9941f, 0.9873f, 0.9793f, 0.9706f, 0.9604f, 0.9496f, 0.9390f,
        0.9267f, 0.9150f, 0.9031f, 0.8893f, 0.8783f, 0.8635f, 0.8539f, 0.8390f, 0.8294f, 0.8123f,
        0.7990f };
    const float a = std::min (std::abs (v), 4.0f) * 10.0f;
    const int i = std::min (39, (int) a);
    const float out = y[(size_t) i] + (y[(size_t) i + 1] - y[(size_t) i]) * (a - (float) i);
    return v < 0.0f ? -out : out;
}
// VERIFIED (SA1 to SA11, P3, G1, NE5 to NE7; see ERGEBNIS-OFFEN-1): 'SynthAmp' and 'SynthNoiseAmp' are gains
// (e^(4x) - 1) / (e^4 - 1), on 0.005 dB. 0 is silent. 'SynthAmp' sits after the drive and before the fader and
// acts on oscillator + click.
inline float synthAmpGain (float x)
{
    static const float norm = 1.0f / (std::exp (4.0f) - 1.0f);
    return (std::exp (4.0f * clamp01 (x)) - 1.0f) * norm;
}

// VERIFIED (NE1, NF1 to NF12, N2 to N5, NW4): gain of the noise with 'SynthNoiseAmp' 1, relative to the white
// noise of the synth voice. Measured with the noise filter off (unfiltered); the same level fits every filter type.
// ESTIMATE: 'SynthAmp' does not act on the noise (the noise has its own level; not measured together).
constexpr float synthNoiseLevel = 0.7020f;

//==============================================================================
// Stereo tools of a sample layer (calibration, packages 47a to 49c, ERGEBNIS-OFFEN-29 and -30). Order in the
// layer: ... layer filter -> Matrix -> Phase -> Width with mono limit -> Sample Delay -> Pan, fader.

// VERIFIED: 'StereoMode' 0 / 0.333 / 0.667 / 1 = Stereo / swapped / Mono L (both sides = L) / Mono R.
inline int stereoModeIndex (float x) { return std::clamp ((int) std::lround (3.0f * x), 0, 3); }

// VERIFIED: Width over mid M = (L + R) / 2 and side S = (L - R) / 2. Up to 0.5: M x 1, S x 2w. Above: M x 2 (1 - w),
// S x (1 + (2w - 1) 10^(6/20)), both exactly linear (16 points, on 1e-5).
inline float stereoWidthMid (float w)  { w = clamp01 (w); return w <= 0.5f ? 1.0f : 2.0f * (1.0f - w); }
inline float stereoWidthSide (float w) { w = clamp01 (w); return w <= 0.5f ? 2.0f * w : 1.0f + (2.0f * w - 1.0f) * 1.9952623f; }

// VERIFIED: mono limit of the width, f = 20 + 19980 (e^(7x) - 1) / (e^7 - 1) Hz (as displayed). Below it the
// side is removed (2nd order Butterworth high pass on S) and the mid gets s / 2 more (low pass on M).
inline float monoFrequencyHz (float x) { return 20.0f + 19980.0f * std::expm1 (7.0f * clamp01 (x)) / std::expm1 (7.0f); }

// VERIFIED: 'SampleDelay' v = 2x - 1: floor (10000 (e^(4|v|) - 1) / (e^4 - 1)) samples at any sample rate;
// v < 0 delays the left side, v > 0 the right side. Returned with the sign of v.
inline int sampleDelaySamples (float x)
{
    const float v = 2.0f * clamp01 (x) - 1.0f;
    const int n = (int) std::floor (10000.0 * std::expm1 (4.0 * std::abs ((double) v)) / std::expm1 (4.0));
    return v < 0.0f ? -n : n;
}

// VERIFIED (package 7, MP1 to MP6): pan is a linear balance. The centre is 0 dB on both sides; the other side
// falls to 2 (1 - x) or 2 x of its level and is silent at the end. p = 2x - 1 (-1 = left).
// Pan with a macro or mod envelope (target 1 on a sample layer): the sum S adds to the pan (-1..1, in Stacker
// x + S/2 on 0..1), limited to the ends. VERIFIED (MP1 to MP3 with macros, HK5, HK11 to HK15 with mod envelopes:
// left level on the pan law to 0.01 dB, the full end silent).
inline float modulatedPan (float pan, float sum) { return std::clamp (pan + sum, -1.0f, 1.0f); }
inline float panGainLeft (float p)  { return std::clamp (1.0f - p, 0.0f, 1.0f); }
inline float panGainRight (float p) { return std::clamp (1.0f + p, 0.0f, 1.0f); }

// Flanger (ERGEBNIS-OFFEN-31, -33 to -41).
// VERIFIED (ERGEBNIS-OFFEN-56, delay to 0.002 samples over the whole range): 'FlangerDelay' x -> D = 25 ms (e^(4x) - 1) / (e^4 - 1)
// (0.2864 -> 1 ms, 0.5 -> 2.98007 ms); 'FlangerModRate' (depth) x -> a = (e^(2x) - 1) / (e^2 - 1) (0.1 -> 0.0346534,
// 0.5 -> 0.268941, the default 0.247 -> 0.1).
inline float flangerDelayMs (float x) { return 25.0f * std::expm1 (4.0f * clamp01 (x)) / std::expm1 (4.0f); }
inline float flangerDepth (float x)   { return std::expm1 (2.0f * clamp01 (x)) / std::expm1 (2.0f); }
// VERIFIED (21 points on 0.035 %): 'FlangerModSpeed' is the period, T = 0.05 s + 59.95 s (e^(8x) - 1) / (e^8 - 1).
inline double flangerPeriodSeconds (float x) { return 0.05 + 59.95 * std::expm1 (8.0 * (double) clamp01 (x)) / std::expm1 (8.0); }
// VERIFIED (25 points): with Sync the note value is floor (10 x): 1/128 ... 4 bars, in quarters; Triplet x 2/3,
// Dotted has no effect.
inline int flangerSyncStep (float x) { return std::clamp ((int) std::floor (10.0f * clamp01 (x)), 0, 10); }
inline double flangerSyncQuarters (int step)
{
    static constexpr double quarters[] = { 1.0 / 32, 1.0 / 16, 1.0 / 8, 1.0 / 4, 1.0 / 2, 1, 2, 4, 8, 12, 16 };
    return quarters[std::clamp (step, 0, 10)];
}
// VERIFIED (ERGEBNIS-OFFEN-56, seven points from 0.1 to 1, exponent 0.4200): each round trip multiplies by f^0.42,
// f = displayed feedback = 0.999 x; 'FlangerFeedbackMode' 1 turns the sign. At 1, g = 0.99958: the echoes still fade.
inline float flangerFeedbackDisplay (float x) { return 0.999f * clamp01 (x); }
inline float flangerFeedbackGain (float f, bool negative)
{
    const float g = f > 0.0f ? std::pow (std::min (f, 1.0f), 0.42f) : 0.0f;
    return negative ? -g : g;
}
// VERIFIED: 'FlangerModSource' round (5 x): sine, triangle, saw up, saw down, square, random steps.
inline int flangerShapeIndex (float x) { return std::clamp ((int) std::lround (5.0f * x), 0, 5); }

// Mod Shift (ring modulator, ERGEBNIS-OFFEN-28, -31, -32).
// VERIFIED (ERGEBNIS-OFFEN-51, 0.05 to 1 within 0.01 Hz): 'RingModFrequency' x -> 10 kHz (e^(4x) - 1) / (e^4 - 1).
inline float modShiftCarrierHz (float x) { return 10000.0f * std::expm1 (4.0f * clamp01 (x)) / std::expm1 (4.0f); }
// VERIFIED: 'RingModMode' displayed round (2x): 0 = ring, 1 = only the upper sideband, 2 = no effect
// (0.3 acts as 0.5, 0.8 as 1).
inline int modShiftModeIndex (float x) { return std::clamp ((int) std::lround (2.0f * clamp01 (x)), 0, 2); }
// VERIFIED (ERGEBNIS-OFFEN-51): 'RingModMIDINote' x -> note floor (127 x) (default 0.4724 = 60), carrier
// 440 Hz 2^((note - 69) / 12), the played note does not count. 'RingModMIDISwitch' stored 1 = the frequency
// control, 0 = this note. The small offset keeps 60 for the stored default 0.47244096 (127 x = 60.0000016).
inline int modShiftNote (float x) { return std::clamp ((int) std::floor (127.0 * (double) clamp01 (x) + 1.0e-6), 0, 127); }

// Sends of the channels to the delay (A) and impulse (B) returns. VERIFIED (RT30, RT31, RT32): gain
// (e^(2x) - 1) / (e^2 - 1), the same for both sends and on every echo; 0.5 gives -11.41 dB.
inline double sendGain (double x) { return std::expm1 (2.0 * std::clamp (x, 0.0, 1.0)) / std::expm1 (2.0); }

// Impulse return. VERIFIED (ERGEBNIS-OFFEN-63, -64, RT, RH): the impulse response is the file played sample by
// sample at the host rate, without sample rate conversion and without normalising; return = send x file.
// 'ReverbTune' and 'ReverbHiPass' have three steps, step = floor (2x + 0.5).
inline int impulseStep (float x) { return std::clamp ((int) std::floor (2.0 * (double) clamp01 (x) + 0.5), 0, 2); }
// Tune: half, normal or double speed of the impulse response (RH13, RH14).
inline double impulseSpeed (int step) { return step <= 0 ? 0.5 : (step >= 2 ? 2.0 : 1.0); }
// High pass on the return (RH1 to RH5): off, or a 2nd order Butterworth at 252 or 813 Hz. 0 = off.
inline double impulseHighPassHz (int step) { return step <= 0 ? 0.0 : (step == 1 ? 252.0 : 813.0); }
// The return starts 256 samples after the dry signal (RT, RH, 48 kHz, block 512: the file starts 736 samples after
// the note, the click of the test signal is at sample 480). ESTIMATE: the same number of samples at every rate and
// block size.
constexpr int impulseLatencySamples = 256;

} // namespace ds::stacker
