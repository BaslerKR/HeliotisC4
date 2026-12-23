#pragma once

#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace heliotis::internal {

inline std::optional<double> parseFeatureFloat(std::string_view text)
{
    // Preserve strtod's leading ASCII whitespace without consulting LC_NUMERIC.
    constexpr std::string_view asciiWhitespace = " \t\n\r\f\v";
    const auto first = text.find_first_not_of(asciiWhitespace);
    if (first == std::string_view::npos) return std::nullopt;
    text.remove_prefix(first);
    if (text.front() == '+') {
        text.remove_prefix(1);
        if (!text.empty() && text.front() == '-') return std::nullopt;
    }
    if (text.empty()) return std::nullopt;
    double value = 0.0;
    const auto* const end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value)) return std::nullopt;
    return value;
}

inline std::string formatFeatureFloat(double value)
{
    if (!std::isfinite(value)) return "<unavailable>";
    std::array<char, 64> buffer{};
    const auto encoded = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    if (encoded.ec != std::errc{}) throw std::runtime_error("Float encoding failed.");
    return std::string(buffer.data(), encoded.ptr);
}

} // namespace heliotis::internal
