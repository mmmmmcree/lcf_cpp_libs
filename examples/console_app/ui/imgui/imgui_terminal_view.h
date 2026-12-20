#pragma once

#include "terminal/terminal_session.h"

#include <vterm/ScreenBuffer.h>

#include <cstddef>
#include <memory_resource>
#include <optional>
#include <string>
#include <utility>

namespace lcf::console_app { struct UiActions; }

namespace lcf::console_app::imgui_backend {

// Dear ImGui 2D canvas over TerminalSession: renders lcf::vterm::ScreenBuffer and forwards key/mouse/paste input.
class ImGuiTerminalView
{
public:
    void draw(TerminalSession & session, bool is_detached, UiActions & actions);
    void clearFocus(TerminalSession & session);
    void requestFocus() noexcept { m_focus_next = true; }
    bool wantsKeyboard() const noexcept { return m_focused; }
private:
    void drawToolbar(TerminalSession & session, const TerminalViewStatus & status, bool is_detached, UiActions & actions);
    void syncScreen(TerminalSession & session, const TerminalViewStatus & status, float avail_w, float avail_h, float cell_w, float cell_h);
    void drawGrid(float origin_x, float origin_y, float cell_w, float cell_h) const;
    void drawCursor(float origin_x, float origin_y, float cell_w, float cell_h) const;
    void handleMouse(
        TerminalSession & session, float origin_x, float origin_y,
        float cell_w, float cell_h, bool canvas_hovered);
    void handleKeyboard(TerminalSession & session);
    void copySelectionToClipboard();
    void pasteFromClipboard(TerminalSession & session);
    void setFocused(TerminalSession & session, bool focused);
    bool hasSelection() const noexcept { return m_sel_start.has_value() and m_sel_end.has_value(); }
    void clearSelection() noexcept { m_sel_start.reset(); m_sel_end.reset(); m_selecting = false; }
    std::pair<lcf::vterm::GridPosition, lcf::vterm::GridPosition> normalizedSelection() const noexcept;
private:
    lcf::vterm::ScreenBuffer m_screen {};
    std::pmr::string m_copy_scratch {};
    std::size_t m_scroll_offset = 0;
    bool m_reserved = false;
    bool m_focused = false;
    bool m_focus_next = false;
    bool m_selecting = false;
    std::optional<lcf::vterm::GridPosition> m_sel_start {};
    std::optional<lcf::vterm::GridPosition> m_sel_end {};
    lcf::vterm::GridPosition m_last_mouse_cell {};
    lcf::vterm::MouseButton m_held_mouse_button = lcf::vterm::MouseButton::eNone;
    bool m_has_last_mouse_cell = false;
    lcf::vterm::TerminalSize m_committed_size {0u, 0u};
    lcf::vterm::TerminalSize m_measured_size {0u, 0u};
    std::optional<lcf::vterm::TerminalSize> m_pending_size {};
    double m_size_changed_at = 0.0;
};

} // namespace lcf::console_app::imgui_backend
