#pragma once

#include "ui/ui_types.h"
#include "vterm/terminal_emulator.h"

#include <vterm/ScreenBuffer.h>

#include <cstddef>
#include <memory_resource>
#include <optional>
#include <string>
#include <utility>

namespace lcf::console_app::imgui_backend {

// Dear ImGui 2D canvas over TerminalEmulator: renders lcf::vterm::ScreenBuffer and emits input/control intents.
class ImGuiTerminalView
{
public:
    void draw(
        const TerminalPaneView & pane, TerminalTabId tab_id,
        bool is_active_pane, bool can_close_pane, bool is_detached,
        TerminalInputActions & pane_actions, UiActions & actions);
    void clearFocus(TerminalInputActions & terminal_actions);
    void requestFocus() noexcept { m_focus_canvas_next = true; }
    bool wantsKeyboard() const noexcept { return m_focused; }
private:
    void drawToolbar(
        TerminalPaneId pane_id, TerminalTabId tab_id,
        const TerminalStatus & status, bool can_close_pane, bool is_detached,
        TerminalInputActions & pane_actions, UiActions & actions);
    void syncScreen(
        const TerminalEmulator & emulator, const TerminalStatus & status,
        float avail_w, float avail_h, float cell_w, float cell_h, TerminalInputActions & terminal_actions);
    void drawGrid(float origin_x, float origin_y, float cell_w, float cell_h) const;
    void drawCursor(float origin_x, float origin_y, float cell_w, float cell_h) const;
    void handleMouse(
        TerminalInputActions & terminal_actions, UiActions & actions,
        TerminalTabId tab_id, TerminalPaneId pane_id,
        float origin_x, float origin_y, float cell_w, float cell_h, bool canvas_hovered);
    void handleKeyboard(TerminalInputActions & terminal_actions);
    void copySelectionToClipboard();
    void pasteFromClipboard(TerminalInputActions & terminal_actions);
    void setFocused(TerminalInputActions & terminal_actions, bool focused);
    bool hasSelection() const noexcept { return m_selection_start.has_value() and m_selection_end.has_value(); }
    void clearSelection() noexcept { m_selection_start.reset(); m_selection_end.reset(); m_selecting = false; }
    std::pair<lcf::vterm::GridPosition, lcf::vterm::GridPosition> normalizedSelection() const noexcept;
private:
    lcf::vterm::ScreenBuffer m_screen {};
    std::pmr::string m_copy_scratch {};
    std::size_t m_scroll_offset = 0;
    bool m_screen_reserved = false;
    bool m_focused = false;
    bool m_focus_canvas_next = false;
    bool m_selecting = false;
    std::optional<lcf::vterm::GridPosition> m_selection_start {};
    std::optional<lcf::vterm::GridPosition> m_selection_end {};
    lcf::vterm::GridPosition m_last_mouse_cell {};
    lcf::vterm::EMouseButton m_held_mouse_button = lcf::vterm::EMouseButton::None;
    bool m_has_last_mouse_cell = false;
    lcf::vterm::TerminalSize m_committed_size {0u, 0u};
    lcf::vterm::TerminalSize m_measured_size {0u, 0u};
    std::optional<lcf::vterm::TerminalSize> m_pending_size {};
    double m_size_changed_at_seconds = 0.0;
};

} // namespace lcf::console_app::imgui_backend
