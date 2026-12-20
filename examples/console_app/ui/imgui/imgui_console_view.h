#pragma once

#include "pty/pty_runner.h"

#include <console/Console.h>
#include <pty/declarations/structs.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

struct ImGuiInputTextCallbackData;

namespace lcf::console_app { struct UiActions; }

namespace lcf::console_app::imgui_backend {

inline constexpr std::size_t k_input_buffer_bytes = 1024u;
inline constexpr std::size_t k_filter_buffer_bytes = 128u;

// Dear ImGui view over lcf::console::Console: reads styled lines via revision-gated ReadBuffer
// (skips locking when unchanged) and feeds line-editing / completion requests back into Console.
class ImGuiConsoleView
{
public:
    void draw(lcf::console::Console & console, const PtyViewStatus & pty_status, bool is_detached, UiActions & actions);
private:
    struct InputCallbackContext
    {
        ImGuiConsoleView * m_view_p = nullptr;
        lcf::console::Console * m_console_p = nullptr;
    };

    static int on_input_callback(ImGuiInputTextCallbackData * data);

    void drawToolbar(lcf::console::Console & console, const PtyViewStatus & pty_status, bool is_detached, UiActions & actions);
    lcf::pty::TerminalSize drawOutputRegion(float footer_height);
    void drawCompletionBar();
    void drawInputBar(lcf::console::Console & console, std::string_view prompt, bool pty_running);
    int handleInputCallback(ImGuiInputTextCallbackData & data, lcf::console::Console & console);
    void refreshCompletions(lcf::console::Console & console);
    void applyCandidate(ImGuiInputTextCallbackData & data, lcf::console::Console & console, std::size_t index);
    std::string_view activeGhostHint(std::string_view input_text) const noexcept;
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
