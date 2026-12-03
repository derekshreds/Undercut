#pragma once
#include <juce_core/juce_core.h>
#include <cmath>
#include <locale>
#include <optional>
#include <sstream>

namespace studio::automation
{
struct Quantity
{
    double value = 0, resolution = 1;
    juce::String unit;
};
inline juce::String cleanNumber(juce::String text)
{
    return text.trim().replaceCharacter(0x2212, '-');
}
// Parse a complete decimal prefix. Clients explicitly check the remaining unit rather than
// accepting the permissive suffix/zero fallback used by some third-party plug-ins.
inline std::optional<Quantity> quantity(juce::String text)
{
    text = cleanNumber(text);
    if (text.isEmpty() || text.length() > 128)
        return {};
    int i = 0, digits = 0, decimals = 0;
    auto digit = [&] { return i < text.length() && text[i] >= '0' && text[i] <= '9'; };
    if (text[i] == '+' || text[i] == '-')
        ++i;
    while (digit())
    {
        ++i;
        ++digits;
    }
    if (i < text.length() && text[i] == '.')
    {
        ++i;
        while (digit())
        {
            ++i;
            ++digits;
            ++decimals;
        }
    }
    if (!digits)
        return {};
    int exponent = 0;
    if (i < text.length() && (text[i] == 'e' || text[i] == 'E'))
    {
        ++i;
        bool negative = false;
        if (i < text.length() && (text[i] == '+' || text[i] == '-'))
        {
            negative = text[i] == '-';
            ++i;
        }
        if (!digit())
            return {};
        while (digit())
        {
            exponent = std::min(1000, exponent * 10 + int(text[i] - '0'));
            ++i;
        }
        if (negative)
            exponent = -exponent;
    }
    const auto numeric = text.substring(0, i).toStdString();
    std::istringstream in(numeric);
    in.imbue(std::locale::classic());
    double value = 0;
    in >> value;
    if (!in || !std::isfinite(value))
        return {};
    return Quantity{value, std::pow(10., exponent - decimals), text.substring(i).trim()};
}
inline void baseUnit(Quantity &q, const juce::String &fallback)
{
    if (q.unit.isEmpty())
        q.unit = fallback.trim();
    q.unit = q.unit.toLowerCase();
    double factor = 1.;
    if (q.unit == "khz")
    {
        q.unit = "hz";
        factor = 1000.;
    }
    if (q.unit == "ms")
    {
        q.unit = "s";
        factor = .001;
    }
    q.value *= factor;
    q.resolution *= factor;
}
} // namespace studio::automation
