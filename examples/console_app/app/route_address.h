#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lcf::console_app {

// Parsed representation of a bracket-addressed console command like "[0, 1]/help" or "[*]/pwd".
// Each segment is either a child index or std::nullopt for wildcard '*'.
struct ParsedBracketRoute
{
    bool m_ok = false;
    std::string m_error {};
    std::vector<std::optional<std::size_t>> m_segments {};
    std::string_view m_command {};
};

// Parsed representation of an unclosed bracket address prefix like "[0, 1" during completion.
struct PartialBracketAddress
{
    bool m_valid = false;
    std::vector<std::size_t> m_completed_indices {};
    std::string_view m_partial_segment {};
};

std::string_view trim_route_spaces(std::string_view text) noexcept;
std::string_view trim_route_leading_spaces(std::string_view text) noexcept;
std::optional<std::size_t> parse_route_index(std::string_view text) noexcept;
std::string format_console_address(std::span<const std::size_t> path);

ParsedBracketRoute parse_bracket_route(std::string_view line);
PartialBracketAddress parse_partial_bracket_address(std::string_view prefix);
std::optional<std::size_t> find_bracket_command_offset(std::string_view input, std::size_t cursor) noexcept;

} // namespace lcf::console_app
