#pragma once

#include <juce_core/juce_core.h>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>

// Reading typed values back in the unit that a control displays (issue #86): "3 kHz" is 3000 Hz, "2 s" is
// 2000 ms, "75" on a macro is 75 %. Text without a number gives no value, and the control keeps its value.
namespace ds
{
// The first number in the text (a comma counts as decimal point) and the text after it, trimmed and in lower case.
// "-inf" counts as minus infinity.
inline std::optional<double> parseLeadingNumber (const juce::String& text, juce::String& suffix)
{
    const auto t = text.trim().replaceCharacter (',', '.').toLowerCase();
    if (t.startsWith ("-inf"))
    {
        suffix = t.substring (4).trim();
        return -std::numeric_limits<double>::infinity();
    }
    int start = 0;
    while (start < t.length() && ! (juce::CharacterFunctions::isDigit (t[start]) || t[start] == '.'
                                    || ((t[start] == '-' || t[start] == '+') && start + 1 < t.length()
                                        && (juce::CharacterFunctions::isDigit (t[start + 1]) || t[start + 1] == '.'))))
        ++start;
    int end = start;
    if (end < t.length() && (t[end] == '-' || t[end] == '+'))
        ++end;
    bool digits = false, point = false;
    while (end < t.length() && (juce::CharacterFunctions::isDigit (t[end]) || (t[end] == '.' && ! point)))
    {
        digits = digits || juce::CharacterFunctions::isDigit (t[end]);
        point = point || t[end] == '.';
        ++end;
    }
    if (! digits)
        return std::nullopt;
    suffix = t.substring (end).trim();
    return t.substring (start, end).getDoubleValue();
}

// A typed value in the unit of the control: Hz controls take "k"/"kHz", ms controls take "s"; other suffixes
// (%, dB, the unit itself) are ignored.
inline std::optional<double> parseValueInUnit (const juce::String& text, const juce::String& unit)
{
    juce::String suffix;
    auto v = parseLeadingNumber (text, suffix);
    if (! v.has_value() || std::isinf (*v))
        return std::nullopt;
    if (unit == "Hz" && suffix.startsWith ("k"))
        return *v * 1000.0;
    if (unit == "ms" && (suffix == "s" || suffix.startsWith ("sec")))
        return *v * 1000.0;
    if (unit == "s" && suffix == "ms")
        return *v / 1000.0;
    return v;
}

// A note as JUCE shows it with middle C as C3 ("C3", "F#2", "Db4", "C-1"), or a MIDI note number.
inline std::optional<int> parseNoteName (const juce::String& text)
{
    const auto t = text.trim().toUpperCase().removeCharacters (" ");
    if (t.isEmpty())
        return std::nullopt;
    if (juce::CharacterFunctions::isDigit (t[0]))
    {
        const int n = t.getIntValue();
        return juce::isPositiveAndBelow (n, 128) ? std::optional<int> (n) : std::nullopt;
    }
    static const int semis[] { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
    if (t[0] < 'A' || t[0] > 'G')
        return std::nullopt;
    int note = semis[t[0] - 'A'];
    int pos = 1;
    if (pos < t.length() && (t[pos] == '#' || (t[pos] == 'B' && pos + 1 < t.length()
                             && (juce::CharacterFunctions::isDigit (t[pos + 1]) || t[pos + 1] == '-'))))
    {
        note += t[pos] == '#' ? 1 : -1;
        ++pos;
    }
    const auto octaveText = t.substring (pos);
    if (octaveText.isEmpty() || ! octaveText.containsOnly ("-0123456789"))
        return std::nullopt;
    const int n = note + (octaveText.getIntValue() + 2) * 12;   // middle C (60) is C3
    return juce::isPositiveAndBelow (n, 128) ? std::optional<int> (n) : std::nullopt;
}

// True if the typed text is the text the slider shows now: then it keeps its exact value (the shown text is
// rounded, and reading it back would move the value a little).
template <typename SliderType>
bool isShownText (SliderType& slider, const juce::String& text)
{
    return text.trim() == slider.getTextFromValue (slider.getValue()).trim();
}

// For a parameter whose text rises with its normalised value (a send in dB, a rate in Hz): the normalised value
// whose text shows the typed number, by bisection.
inline std::optional<float> normalisedForText (const std::function<juce::String (float)>& textOf, const juce::String& typed)
{
    juce::String suffix;
    const auto target = parseLeadingNumber (typed, suffix);
    if (! target.has_value())
        return std::nullopt;
    auto valueAt = [&textOf] (float x)
    {
        juce::String s;
        return parseLeadingNumber (textOf (x), s).value_or (-std::numeric_limits<double>::infinity());
    };
    if (*target <= valueAt (0.0f))
        return 0.0f;
    if (*target >= valueAt (1.0f))
        return 1.0f;
    float lo = 0.0f, hi = 1.0f;
    for (int i = 0; i < 40; ++i)
    {
        const float mid = 0.5f * (lo + hi);
        (valueAt (mid) < *target ? lo : hi) = mid;
    }
    return 0.5f * (lo + hi);
}
} // namespace ds
