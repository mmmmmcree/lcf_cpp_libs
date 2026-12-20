#include "app/route_address.h"

#include <charconv>
#include <format>

namespace lcf::console_app {

std::string_view trim_route_spaces(std::string_view text) noexcept
{
    text = trim_route_leading_spaces(text);
    while (not text.empty() and (text.back() == ' ' or text.back() == '\t')) { text.remove_suffix(1u); }
    return text;
}

std::string_view trim_route_leading_spaces(std::string_view text) noexcept
{
    while (not text.empty() and (text.front() == ' ' or text.front() == '\t')) { text.remove_prefix(1u); }
    return text;
}

std::optional<std::size_t> parse_route_index(std::string_view text) noexcept
{
    if (text.empty()) { return std::nullopt; }
    std::size_t value = 0u;
    const char * const last = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), last, value);
    if (ec != std::errc {} or ptr != last) { return std::nullopt; }
    return value;
}

std::string format_console_address(std::span<const std::size_t> path)
{
    if (path.empty()) { return "root"; }
    std::string out;
    for (std::size_t i = 0u; i < path.size(); ++i) {
        if (i > 0u) { out.append(", "); }
        out.append(std::to_string(path[i]));
    }
    return out;
}

ParsedBracketRoute parse_bracket_route(std::string_view line)
{
    ParsedBracketRoute result {};
    if (line.empty() or line.front() != '[') {
        result.m_error = "Route address must start with '['.";
        return result;
    }

    const std::size_t close_pos = line.find(']');
    if (close_pos == std::string_view::npos) {
        result.m_error = "Unclosed route prefix; expected '[0]/cmd'.";
        return result;
    }

    const std::string_view body = trim_route_spaces(line.substr(1u, close_pos - 1u));
    if (body.empty()) {
        result.m_error = "Empty route address; expected '[0]/cmd' or '[*]/cmd'.";
        return result;
    }

    const std::string_view remainder = trim_route_leading_spaces(line.substr(close_pos + 1u));
    if (remainder.empty()) {
        result.m_error = "Missing command after route prefix.";
        return result;
    }

    std::size_t pos = 0u;
    while (pos <= body.size()) {
        const std::size_t comma = body.find(',', pos);
        std::size_t end = body.size();
        if (comma != std::string_view::npos) { end = comma; }
        const std::string_view seg = trim_route_spaces(body.substr(pos, end - pos));
        if (seg.empty()) {
            result.m_error = "Empty segment in route address.";
            result.m_segments.clear();
            return result;
        }
        if (seg == "*") {
            result.m_segments.push_back(std::nullopt);
        } else {
            const auto idx = parse_route_index(seg);
            if (not idx.has_value()) {
                result.m_error = std::format("Invalid route index '{}'.", seg);
                result.m_segments.clear();
                return result;
            }
            result.m_segments.push_back(*idx);
        }
        if (comma == std::string_view::npos) { break; }
        pos = comma + 1u;
    }

    result.m_ok = true;
    result.m_command = remainder;
    return result;
}

PartialBracketAddress parse_partial_bracket_address(std::string_view prefix)
{
    PartialBracketAddress result {};
    if (prefix.empty() or prefix.front() != '[') { return result; }
    const std::string_view body = prefix.substr(1u);
    if (body.find(']') != std::string_view::npos) { return result; }

    std::size_t pos = 0u;
    while (true) {
        const std::size_t comma = body.find(',', pos);
        if (comma == std::string_view::npos) {
            result.m_partial_segment = trim_route_spaces(body.substr(pos));
            result.m_valid = true;
            return result;
        }
        const std::string_view seg = trim_route_spaces(body.substr(pos, comma - pos));
        const auto idx = parse_route_index(seg);
        if (not idx.has_value()) { return PartialBracketAddress {}; }
        result.m_completed_indices.push_back(*idx);
        pos = comma + 1u;
    }
}

std::optional<std::size_t> find_bracket_command_offset(std::string_view input, std::size_t cursor) noexcept
{
    if (input.empty() or input.front() != '[') { return std::nullopt; }
    const std::size_t close_pos = input.find(']');
    if (close_pos == std::string_view::npos or cursor <= close_pos) { return std::nullopt; }
    std::size_t offset = close_pos + 1u;
    while (offset < input.size() and (input[offset] == ' ' or input[offset] == '\t')) { ++offset; }
    if (cursor < offset) { return std::nullopt; }
    return offset;
}

} // namespace lcf::console_app
