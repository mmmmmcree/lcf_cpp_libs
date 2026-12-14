#pragma once

#include "pty/pty_runner.h"

#include <console/Console.h>
#include <pty/declarations/structs.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace lcf::console_app::imgui_backend {

inline constexpr std::size_t k_input_buffer_bytes = 1024u;
inline constexpr std::size_t k_filter_buffer_bytes = 128u;

struct ConsoleViewActions
{
    bool m_request_toggle_detach = false;
    bool m_request_close_overlay = false;
    bool m_stop_pty = false;
    bool m_kill_pty = false;
    std::optional<lcf::pty::TerminalSize> m_pty_resize {};
};

class ImGuiConsoleView
{
public:
    ConsoleViewActions draw(
        lcf::console::Console & console, const PtyViewStatus & pty_status, bool is_detached);
private:
    lcf::console::ReadBuffer m_read_buffer {};
    lcf::console::CompletionResult m_completion {};
    std::array<char, k_input_buffer_bytes> m_input_buffer {};
    std::array<char, k_filter_buffer_bytes> m_filter_buffer {};
    std::size_t m_selected_candidate = 0;
    std::optional<std::size_t> m_pending_candidate_apply {};
    lcf::pty::TerminalSize m_last_reported_size {};
    bool m_pending_accept_hint = false;
    bool m_pending_clear_input = false;
    bool m_completion_dismissed = false;
    bool m_cursor_at_end = true;
    bool m_auto_scroll = true;
    bool m_focus_input_next = true;
    std::uint64_t m_last_total_lines = 0;
};

} // namespace lcf::console_app::imgui_backend
