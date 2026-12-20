#pragma once

#include "ui/ui_types.h"

#include <console/Console.h>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

struct ImGuiInputTextCallbackData;

namespace lcf::console_app::imgui_backend {

inline constexpr std::size_t k_input_buffer_bytes = 1024u;
inline constexpr std::size_t k_filter_buffer_bytes = 128u;

// Dear ImGui view over lcf::console::Console: reads styled lines via revision-gated ReadBuffer
// (skips locking when unchanged), emits business/cross-thread actions (Submit, Clear, Mirror,
// Interrupt, GridResize) via UiActions::m_console for AppSession::handleUiActions(), and keeps only
// synchronous local line-editor/completion sync inside handleInputCallback().
class ImGuiConsoleView
{
public:
    void draw(
        const ConsoleNodeView & node, bool is_root, bool is_detached,
        TargetedConsoleAction & node_action, UiActions & actions);
    void requestFocus() noexcept { m_focus_input_next = true; }
private:
    struct InputCallbackContext
    {
        ImGuiConsoleView * m_view_p = nullptr;
        lcf::console::Console * m_console_p = nullptr;
    };

    struct OutputSelectionPoint
    {
        std::uint64_t m_line_sequence = 0;
        std::size_t m_byte_offset = 0;

        constexpr auto operator<=>(const OutputSelectionPoint &) const noexcept = default;
    };

    static int on_input_callback(ImGuiInputTextCallbackData * data);

    void drawToolbar(
        const ConsoleNodeView & node, bool is_root, bool is_detached,
        TargetedConsoleAction & node_action, UiActions & actions);
    GridDimensions drawOutputRegion(float footer_height);
    void drawCompletionBar(float list_height);
    void drawInputBar(lcf::console::Console & console, std::string_view prompt, bool pty_running, ConsoleInputActions & console_actions);
    int handleInputCallback(ImGuiInputTextCallbackData & data, lcf::console::Console & console);
    void refreshCompletions(lcf::console::Console & console);
    void applyCandidate(ImGuiInputTextCallbackData & data, lcf::console::Console & console, std::size_t index);
    std::string_view activeGhostHint(std::string_view input_text) const noexcept;
    bool shouldApplyCandidateOnEnter(std::string_view typed_text) const noexcept;
    bool hasOutputSelection() const noexcept;
    void clearOutputSelection() noexcept;
    std::pair<OutputSelectionPoint, OutputSelectionPoint> normalizedOutputSelection() const noexcept;
    void copyOutputSelectionToClipboard(std::string_view filter) const;
private:
    lcf::console::ReadBuffer m_read_buffer {};
    lcf::console::CompletionResult m_completion {};
    std::vector<std::size_t> m_filtered_line_indices {};
    std::array<char, k_input_buffer_bytes> m_input_buffer {};
    std::array<char, k_filter_buffer_bytes> m_filter_buffer {};
    std::size_t m_selected_candidate_index = 0;
    std::optional<std::size_t> m_pending_candidate_index {};
    std::optional<OutputSelectionPoint> m_output_selection_start {};
    std::optional<OutputSelectionPoint> m_output_selection_end {};
    GridDimensions m_last_reported_size {};
    bool m_selecting_output = false;
    bool m_pending_accept_hint = false;
    bool m_pending_clear_input = false;
    bool m_completion_dismissed = false;
    bool m_candidate_selected_by_key = false;
    bool m_cursor_at_end = true;
    bool m_auto_scroll = true;
    bool m_focus_input_next = false;
    bool m_scroll_candidate_into_view = false;
    std::uint64_t m_last_total_lines = 0;
};

} // namespace lcf::console_app::imgui_backend
