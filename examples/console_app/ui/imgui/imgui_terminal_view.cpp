#include "imgui_terminal_view.h"

#include <imgui.h>
#include <vterm/config/defaults.h>
#include <vterm/utils/color.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

namespace vt = lcf::vterm;

namespace lcf::console_app::imgui_backend {

namespace {

constexpr float k_canvas_pad_x = 6.0f;
constexpr float k_canvas_pad_y = 4.0f;
constexpr std::size_t k_wheel_scroll_lines = 3u;
constexpr ImU32 k_selection_col32 = IM_COL32(76, 136, 228, 110);
constexpr ImU32 k_border_focused_col32 = IM_COL32(78, 152, 255, 200);
constexpr ImU32 k_border_unfocused_col32 = IM_COL32(55, 62, 76, 170);

struct ResolvedCellColors
{
    ImU32 m_fg = 0;
    ImU32 m_bg = 0;
    bool m_has_custom_bg = false;
};

struct Utf8Glyph
{
    std::array<char, 5> m_bytes {};
    std::size_t m_length = 0;
};

constexpr ImU32 to_col32(vt::Rgb rgb, std::uint8_t alpha = 255u) noexcept
{
    return IM_COL32(rgb.getR(), rgb.getG(), rgb.getB(), alpha);
}

constexpr bool is_box_or_block_glyph(char32_t cp) noexcept
{
    return cp >= 0x2500u and cp <= 0x259Fu;
}

Utf8Glyph encode_codepoint_utf8(char32_t cp) noexcept
{
    if (cp > 0x10FFFFu or (cp >= 0xD800u and cp <= 0xDFFFu)) { cp = 0xFFFDu; }
    Utf8Glyph out {};
    if (cp < 0x80u) {
        out.m_bytes[0] = static_cast<char>(cp);
        out.m_length = 1u;
        return out;
    }
    if (cp < 0x800u) {
        out.m_bytes[0] = static_cast<char>(0xC0u | (cp >> 6u));
        out.m_bytes[1] = static_cast<char>(0x80u | (cp & 0x3Fu));
        out.m_length = 2u;
        return out;
    }
    if (cp < 0x10000u) {
        out.m_bytes[0] = static_cast<char>(0xE0u | (cp >> 12u));
        out.m_bytes[1] = static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu));
        out.m_bytes[2] = static_cast<char>(0x80u | (cp & 0x3Fu));
        out.m_length = 3u;
        return out;
    }
    out.m_bytes[0] = static_cast<char>(0xF0u | (cp >> 18u));
    out.m_bytes[1] = static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu));
    out.m_bytes[2] = static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu));
    out.m_bytes[3] = static_cast<char>(0x80u | (cp & 0x3Fu));
    out.m_length = 4u;
    return out;
}

ResolvedCellColors resolve_cell_colors(const vt::TextStyle & style) noexcept
{
    vt::Rgb fg = vt::utils::resolve_rgb(style.getForeground(), vt::config::k_default_foreground);
    vt::Rgb bg = vt::utils::resolve_rgb(style.getBackground(), vt::config::k_default_background);

    if (style.isBold() and style.getForeground().isIndexed()) {
        if (const auto idx = style.getForeground().getIndex(); idx and std::to_underlying(*idx) < 8u) {
            fg = vt::utils::xterm_color_to_rgb(static_cast<std::uint8_t>(std::to_underlying(*idx) + 8u));
        }
    }
    if (style.isInverse()) { std::swap(fg, bg); }

    std::uint8_t fg_alpha = 255u;
    if (style.isDim()) { fg_alpha = 150u; }
    const bool has_custom_bg = style.isInverse() or not style.getBackground().isDefault();
    return ResolvedCellColors {
        .m_fg = to_col32(fg, fg_alpha),
        .m_bg = to_col32(bg, 255u),
        .m_has_custom_bg = has_custom_bg,
    };
}

vt::EKeyModifierFlags current_key_mods(const ImGuiIO & io) noexcept
{
    vt::EKeyModifierFlags mods = vt::EKeyModifierFlags::None;
    if (io.KeyShift) { mods |= vt::EKeyModifierFlags::Shift; }
    if (io.KeyAlt) { mods |= vt::EKeyModifierFlags::Alt; }
    if (io.KeyCtrl) { mods |= vt::EKeyModifierFlags::Control; }
    return mods;
}

vt::GridPosition mouse_pos_to_cell(
    ImVec2 mouse, float origin_x, float origin_y, float cell_w, float cell_h,
    std::uint16_t rows, std::uint16_t cols) noexcept
{
    if (rows == 0u or cols == 0u) { return {0u, 0u}; }
    const int col = std::clamp(static_cast<int>(std::floor((mouse.x - origin_x) / cell_w)), 0, static_cast<int>(cols) - 1);
    const int row = std::clamp(static_cast<int>(std::floor((mouse.y - origin_y) / cell_h)), 0, static_cast<int>(rows) - 1);
    return {static_cast<std::uint16_t>(row), static_cast<std::uint16_t>(col)};
}

struct SpecialKeyMapping
{
    ImGuiKey m_imgui_key;
    vt::EKeyCode m_vt_key;
};

constexpr std::array<SpecialKeyMapping, 26> k_special_key_map {{
    {ImGuiKey_Enter, vt::EKeyCode::Enter},
    {ImGuiKey_KeypadEnter, vt::EKeyCode::Enter},
    {ImGuiKey_Tab, vt::EKeyCode::Tab},
    {ImGuiKey_Backspace, vt::EKeyCode::Backspace},
    {ImGuiKey_Escape, vt::EKeyCode::Escape},
    {ImGuiKey_UpArrow, vt::EKeyCode::Up},
    {ImGuiKey_DownArrow, vt::EKeyCode::Down},
    {ImGuiKey_LeftArrow, vt::EKeyCode::Left},
    {ImGuiKey_RightArrow, vt::EKeyCode::Right},
    {ImGuiKey_Home, vt::EKeyCode::Home},
    {ImGuiKey_End, vt::EKeyCode::End},
    {ImGuiKey_Insert, vt::EKeyCode::Insert},
    {ImGuiKey_Delete, vt::EKeyCode::Delete},
    {ImGuiKey_PageUp, vt::EKeyCode::PageUp},
    {ImGuiKey_PageDown, vt::EKeyCode::PageDown},
    {ImGuiKey_F1, vt::EKeyCode::F1},
    {ImGuiKey_F2, vt::EKeyCode::F2},
    {ImGuiKey_F3, vt::EKeyCode::F3},
    {ImGuiKey_F4, vt::EKeyCode::F4},
    {ImGuiKey_F5, vt::EKeyCode::F5},
    {ImGuiKey_F6, vt::EKeyCode::F6},
    {ImGuiKey_F7, vt::EKeyCode::F7},
    {ImGuiKey_F8, vt::EKeyCode::F8},
    {ImGuiKey_F9, vt::EKeyCode::F9},
    {ImGuiKey_F10, vt::EKeyCode::F10},
    {ImGuiKey_F12, vt::EKeyCode::F12},
}};

struct ModCharMapping
{
    ImGuiKey m_imgui_key;
    char32_t m_codepoint;
};

constexpr std::array<ModCharMapping, 45> k_mod_char_map {{
    {ImGuiKey_A, U'a'}, {ImGuiKey_B, U'b'}, {ImGuiKey_C, U'c'}, {ImGuiKey_D, U'd'},
    {ImGuiKey_E, U'e'}, {ImGuiKey_F, U'f'}, {ImGuiKey_G, U'g'}, {ImGuiKey_H, U'h'},
    {ImGuiKey_I, U'i'}, {ImGuiKey_J, U'j'}, {ImGuiKey_K, U'k'}, {ImGuiKey_L, U'l'},
    {ImGuiKey_M, U'm'}, {ImGuiKey_N, U'n'}, {ImGuiKey_O, U'o'}, {ImGuiKey_P, U'p'},
    {ImGuiKey_Q, U'q'}, {ImGuiKey_R, U'r'}, {ImGuiKey_S, U's'}, {ImGuiKey_T, U't'},
    {ImGuiKey_U, U'u'}, {ImGuiKey_V, U'v'}, {ImGuiKey_W, U'w'}, {ImGuiKey_X, U'x'},
    {ImGuiKey_Y, U'y'}, {ImGuiKey_Z, U'z'},
    {ImGuiKey_0, U'0'}, {ImGuiKey_1, U'1'}, {ImGuiKey_2, U'2'}, {ImGuiKey_3, U'3'},
    {ImGuiKey_4, U'4'}, {ImGuiKey_5, U'5'}, {ImGuiKey_6, U'6'}, {ImGuiKey_7, U'7'},
    {ImGuiKey_8, U'8'}, {ImGuiKey_9, U'9'},
    {ImGuiKey_Space, U' '}, {ImGuiKey_LeftBracket, U'['}, {ImGuiKey_Backslash, U'\\'},
    {ImGuiKey_RightBracket, U']'}, {ImGuiKey_Slash, U'/'}, {ImGuiKey_Minus, U'-'},
    {ImGuiKey_Period, U'.'}, {ImGuiKey_Comma, U','}, {ImGuiKey_Equal, U'='},
}};

struct MouseButtonPair
{
    ImGuiMouseButton m_imgui_button;
    vt::EMouseButton m_vt_button;
};

constexpr std::array<MouseButtonPair, 3> k_mouse_buttons {{
    {ImGuiMouseButton_Left, vt::EMouseButton::Left},
    {ImGuiMouseButton_Middle, vt::EMouseButton::Middle},
    {ImGuiMouseButton_Right, vt::EMouseButton::Right},
}};

void draw_row_backgrounds(
    ImDrawList * draw_list, std::span<const vt::Cell> row_cells,
    float origin_x, float row_y, float cell_w, float cell_h) noexcept
{
    const std::size_t cols = row_cells.size();
    std::size_t col = 0u;
    while (col < cols) {
        const vt::TextStyle style = row_cells[col].getStyle();
        if (not style.isInverse() and style.getBackground().isDefault()) { ++col; continue; }
        const ResolvedCellColors colors = resolve_cell_colors(style);
        if (not colors.m_has_custom_bg) { ++col; continue; }

        std::size_t run_end = col + 1u;
        while (run_end < cols) {
            const vt::TextStyle next_style = row_cells[run_end].getStyle();
            if (not next_style.isInverse() and next_style.getBackground().isDefault()) { break; }
            const ResolvedCellColors next = resolve_cell_colors(next_style);
            if (not next.m_has_custom_bg or next.m_bg != colors.m_bg) { break; }
            ++run_end;
        }
        const float x0 = origin_x + static_cast<float>(col) * cell_w;
        const float x1 = origin_x + static_cast<float>(run_end) * cell_w;
        draw_list->AddRectFilled(ImVec2(x0, row_y), ImVec2(x1, row_y + cell_h), colors.m_bg);
        col = run_end;
    }
}

void draw_row_selection(
    ImDrawList * draw_list, std::uint16_t row, std::uint16_t cols,
    vt::GridPosition sel_start, vt::GridPosition sel_end,
    float origin_x, float row_y, float cell_w, float cell_h) noexcept
{
    if (row < sel_start.getRow() or row > sel_end.getRow() or cols == 0u) { return; }
    std::uint16_t col_from = 0u;
    if (row == sel_start.getRow()) { col_from = sel_start.getCol(); }
    const auto last_col = static_cast<std::uint16_t>(cols - 1u);
    std::uint16_t col_to = last_col;
    if (row == sel_end.getRow()) { col_to = std::min<std::uint16_t>(sel_end.getCol(), last_col); }
    if (col_from > col_to) { return; }

    const float x0 = origin_x + static_cast<float>(col_from) * cell_w;
    const float x1 = origin_x + static_cast<float>(col_to + 1u) * cell_w;
    draw_list->AddRectFilled(ImVec2(x0, row_y), ImVec2(x1, row_y + cell_h), k_selection_col32);
}

void draw_row_glyphs(
    ImDrawList * draw_list, ImFont * font, float font_size, std::span<const vt::Cell> row_cells,
    float origin_x, float row_y, float cell_w, float cell_h) noexcept
{
    float glyph_scale = 1.0f;
    if (font != nullptr and font->FontSize > 0.0f) { glyph_scale = font_size / font->FontSize; }
    std::array<char, 256> ascii_buf {};

    std::size_t col = 0u;
    while (col < row_cells.size()) {
        const vt::Cell & cell = row_cells[col];
        if (cell.isWideTrail()) { ++col; continue; }
        const vt::TextStyle style = cell.getStyle();
        if (style.isHidden()) { ++col; continue; }

        const char32_t cp = cell.getCodepoint();
        const bool is_blank = (cp == U' ' or cp == 0u);
        const bool is_decorated = style.isUnderlined() or style.isStrikethrough();
        if (is_blank and not is_decorated) { ++col; continue; }

        const ResolvedCellColors colors = resolve_cell_colors(style);
        const float x = origin_x + static_cast<float>(col) * cell_w;

        if (font != nullptr and not cell.isWideLead() and not is_decorated and cp >= 0x21u and cp <= 0x7Eu
            and std::abs(font->GetCharAdvance(static_cast<ImWchar>(cp)) * glyph_scale - cell_w) <= 1e-3f) {
            std::size_t run_len = 0u;
            std::size_t trimmed_len = 0u;
            std::size_t next_col = col;
            while (next_col < row_cells.size() and run_len < ascii_buf.size()) {
                const vt::Cell & cur = row_cells[next_col];
                if (cur.isWideTrail() or cur.isWideLead() or cur.getStyle() != style) { break; }
                const char32_t cur_cp = cur.getCodepoint();
                if (cur_cp < 0x20u or cur_cp > 0x7Eu) { break; }
                if (std::abs(font->GetCharAdvance(static_cast<ImWchar>(cur_cp)) * glyph_scale - cell_w) > 1e-3f) { break; }
                ascii_buf[run_len++] = static_cast<char>(cur_cp);
                if (cur_cp != U' ') { trimmed_len = run_len; }
                ++next_col;
            }
            if (trimmed_len > 0u) {
                const char * text_begin = ascii_buf.data();
                const char * text_end = ascii_buf.data() + trimmed_len;
                draw_list->AddText(font, font_size, ImVec2(x, row_y), colors.m_fg, text_begin, text_end);
                if (style.isBold()) {
                    draw_list->AddText(font, font_size, ImVec2(x + 0.5f, row_y), colors.m_fg, text_begin, text_end);
                }
            }
            col = next_col;
            continue;
        }

        float span_w = cell_w;
        if (cell.isWideLead()) { span_w = 2.0f * cell_w; }

        if (not is_blank) {
            const Utf8Glyph utf8 = encode_codepoint_utf8(cp);
            draw_list->AddText(font, font_size, ImVec2(x, row_y), colors.m_fg, utf8.m_bytes.data(), utf8.m_bytes.data() + utf8.m_length);
            if (style.isBold() and not is_box_or_block_glyph(cp)) {
                draw_list->AddText(
                    font, font_size, ImVec2(x + 0.5f, row_y), colors.m_fg,
                    utf8.m_bytes.data(), utf8.m_bytes.data() + utf8.m_length);
            }
        }
        if (style.isUnderlined()) {
            const float y = row_y + cell_h - 1.5f;
            draw_list->AddLine(ImVec2(x, y), ImVec2(x + span_w, y), colors.m_fg, 1.0f);
        }
        if (style.isStrikethrough()) {
            const float y = row_y + cell_h * 0.5f;
            draw_list->AddLine(ImVec2(x, y), ImVec2(x + span_w, y), colors.m_fg, 1.0f);
        }
        ++col;
    }
}

} // namespace

void ImGuiTerminalView::draw(
    const TerminalPaneView & pane, TerminalTabId tab_id,
    bool is_active_pane, bool can_close_pane, bool is_detached,
    TerminalInputActions & pane_actions, UiActions & actions)
{
    if (pane.m_emulator_p == nullptr) { return; }
    const TerminalEmulator & emulator = *pane.m_emulator_p;
    const TerminalStatus & status = pane.m_status;

    ImGui::PushID(static_cast<int>(pane.m_id));
    if (not is_active_pane and m_focused) {
        this->clearFocus(pane_actions);
    }

    this->drawToolbar(pane.m_id, tab_id, status, can_close_pane, is_detached, pane_actions, actions);
    ImGui::Separator();

    const float cell_w = std::max(6.0f, ImGui::CalcTextSize("M").x);
    const float cell_h = std::max(10.0f, ImGui::GetTextLineHeight());

    constexpr ImGuiWindowFlags k_canvas_flags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoMove;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, to_col32(vt::config::k_default_background));
    const bool canvas_open = ImGui::BeginChild("##vterm_canvas", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, k_canvas_flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    if (canvas_open) {
        const ImVec2 canvas_min = ImGui::GetCursorScreenPos();
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const ImVec2 canvas_max {canvas_min.x + std::max(1.0f, avail.x), canvas_min.y + std::max(1.0f, avail.y)};

        this->syncScreen(emulator, status, avail.x, avail.y, cell_w, cell_h, pane_actions);
        if (not status.m_started_once) {
            pane_actions.m_start_default_shell = true;
            m_focus_canvas_next = true;
        }

        const bool canvas_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
        this->handleMouse(
            pane_actions, actions, tab_id, pane.m_id,
            canvas_min.x + k_canvas_pad_x, canvas_min.y + k_canvas_pad_y, cell_w, cell_h, canvas_hovered);
        if (m_focus_canvas_next and is_active_pane) {
            m_focus_canvas_next = false;
            this->setFocused(pane_actions, true);
        }
        if (m_focused and is_active_pane) {
            ImGui::SetNextFrameWantCaptureKeyboard(true);
            this->handleKeyboard(pane_actions);
        }

        ImDrawList * draw_list = ImGui::GetWindowDrawList();
        draw_list->PushClipRect(canvas_min, canvas_max, true);
        draw_list->AddRectFilled(canvas_min, canvas_max, to_col32(vt::config::k_default_background));
        this->drawGrid(canvas_min.x + k_canvas_pad_x, canvas_min.y + k_canvas_pad_y, cell_w, cell_h);
        this->drawCursor(canvas_min.x + k_canvas_pad_x, canvas_min.y + k_canvas_pad_y, cell_w, cell_h);
        draw_list->PopClipRect();
        ImU32 border_col = k_border_unfocused_col32;
        if (m_focused and is_active_pane) { border_col = k_border_focused_col32; }
        draw_list->AddRect(canvas_min, canvas_max, border_col, 2.0f, 0, 1.0f);
    }
    ImGui::EndChild();
    ImGui::PopID();
}

void ImGuiTerminalView::clearFocus(TerminalInputActions & terminal_actions)
{
    this->setFocused(terminal_actions, false);
    m_selecting = false;
}

void ImGuiTerminalView::drawToolbar(
    TerminalPaneId pane_id, TerminalTabId tab_id,
    const TerminalStatus & status, bool can_close_pane, bool is_detached,
    TerminalInputActions & pane_actions, UiActions & actions)
{
    if (ImGui::Button("Shell")) {
        pane_actions.m_start_default_shell = true;
        m_scroll_offset = 0u;
        this->clearSelection();
        m_focus_canvas_next = true;
        actions.m_focus_pane = FocusPaneRequest {.m_tab_id = tab_id, .m_pane_id = pane_id};
    }
    ImGui::SameLine();
    if (status.m_running) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.24f, 0.24f, 1.0f));
        if (ImGui::Button("Stop")) { pane_actions.m_stop = true; }
        ImGui::PopStyleColor();
        ImGui::SameLine();
    }
    if (ImGui::Button("Clear")) {
        pane_actions.m_clear_screen = true;
        m_scroll_offset = 0u;
        this->clearSelection();
        m_focus_canvas_next = true;
        actions.m_focus_pane = FocusPaneRequest {.m_tab_id = tab_id, .m_pane_id = pane_id};
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(not this->hasSelection());
    if (ImGui::Button("Copy")) {
        this->copySelectionToClipboard();
        m_focus_canvas_next = true;
        actions.m_focus_pane = FocusPaneRequest {.m_tab_id = tab_id, .m_pane_id = pane_id};
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Paste")) {
        this->pasteFromClipboard(pane_actions);
        m_scroll_offset = 0u;
        m_focus_canvas_next = true;
        actions.m_focus_pane = FocusPaneRequest {.m_tab_id = tab_id, .m_pane_id = pane_id};
    }
    ImGui::SameLine();
    if (ImGui::Button("Split R")) {
        actions.m_split_pane = SplitPaneRequest {
            .m_tab_id = tab_id,
            .m_pane_id = pane_id,
            .m_axis = ESplitAxis::Horizontal,
        };
    }
    ImGui::SameLine();
    if (ImGui::Button("Split D")) {
        actions.m_split_pane = SplitPaneRequest {
            .m_tab_id = tab_id,
            .m_pane_id = pane_id,
            .m_axis = ESplitAxis::Vertical,
        };
    }
    ImGui::SameLine();
    if (ImGui::Button("Dup Win")) {
        actions.m_duplicate_terminal_window = true;
    }
    if (can_close_pane) {
        ImGui::SameLine();
        if (ImGui::Button("Close")) {
            actions.m_close_pane = ClosePaneRequest {.m_tab_id = tab_id, .m_pane_id = pane_id};
        }
    }
    if (not is_detached) {
        ImGui::SameLine();
        if (ImGui::Button("Hide (~)")) { actions.m_close_overlay = true; }
    }

    ImGui::SameLine();
    if (status.m_running) {
        std::string_view label_view = status.m_label;
        if (label_view.empty()) { label_view = "running"; }
        std::string_view alt_suffix {};
        if (m_screen.isAlternateScreen()) { alt_suffix = "  [alt]"; }
        std::string badge = std::format("{}  {}x{}{}", label_view, status.m_size.getCols(), status.m_size.getRows(), alt_suffix);
        if (status.m_foreground_pid.has_value()) {
            badge.append(std::format("  pid:{}", *status.m_foreground_pid));
        }
        if (m_pending_size.has_value() and *m_pending_size != status.m_size) {
            badge.append(std::format(" -> {}x{}", m_pending_size->getCols(), m_pending_size->getRows()));
        }
        ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f), "%s", badge.c_str());
    } else if (status.m_last_exit_code.has_value()) {
        const std::string badge = std::format(
            "{} exited ({})  {}x{}",
            status.m_label, *status.m_last_exit_code,
            status.m_size.getCols(), status.m_size.getRows());
        ImGui::TextColored(ImVec4(0.86f, 0.66f, 0.42f, 1.0f), "%s", badge.c_str());
    } else {
        ImGui::TextDisabled("idle  %ux%u", status.m_size.getCols(), status.m_size.getRows());
    }

    if (m_scroll_offset > 0u) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.46f, 0.78f, 0.98f, 1.0f), "[scroll +%zu]", m_scroll_offset);
    }
    if (const std::string_view osc_cwd = m_screen.getWorkingDirectory(); not osc_cwd.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("| %.*s", static_cast<int>(osc_cwd.size()), osc_cwd.data());
    } else if (not status.m_working_directory.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("| %s", status.m_working_directory.c_str());
    }
    if (const std::string_view title = m_screen.getTitle(); not title.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("| %.*s", static_cast<int>(title.size()), title.data());
    }
}

void ImGuiTerminalView::syncScreen(
    const TerminalEmulator & emulator, const TerminalStatus & status,
    float avail_w, float avail_h, float cell_w, float cell_h, TerminalInputActions & terminal_actions)
{
    const vt::ScreenBufferCapacity cap = emulator.getScreenBufferCapacity();
    if (not m_screen_reserved and cap.getMaxCols() > 0u and cap.getMaxRows() > 0u) {
        m_screen_reserved = not static_cast<bool>(m_screen.reserve(cap));
    }

    const int max_cols = std::max<int>(8, cap.getMaxCols());
    const int max_rows = std::max<int>(4, cap.getMaxRows());
    const int cols = std::clamp(static_cast<int>(std::floor((avail_w - k_canvas_pad_x * 2.0f) / cell_w)), 8, max_cols);
    const int rows = std::clamp(static_cast<int>(std::floor((avail_h - k_canvas_pad_y * 2.0f) / cell_h)), 4, max_rows);
    const vt::TerminalSize desired {static_cast<std::uint16_t>(cols), static_cast<std::uint16_t>(rows)};

    constexpr double k_drag_resize_debounce_seconds = 0.12;
    if (not status.m_started_once or m_committed_size.isEmpty()) {
        terminal_actions.m_resize = desired;
        m_committed_size = desired;
        m_measured_size = desired;
        m_pending_size.reset();
    } else if (desired != m_committed_size) {
        const double now = ImGui::GetTime();
        if (desired != m_measured_size) {
            m_measured_size = desired;
            m_size_changed_at_seconds = now;
        }
        m_pending_size = desired;
        const bool dragging = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool settled = (now - m_size_changed_at_seconds) >= k_drag_resize_debounce_seconds;
        if (not dragging or settled) {
            terminal_actions.m_resize = desired;
            m_committed_size = desired;
            m_pending_size.reset();
        }
    } else {
        m_measured_size = desired;
        m_pending_size.reset();
    }

    (void)emulator.readScreen(m_screen, m_scroll_offset);
    m_scroll_offset = m_screen.getScrollOffset();
}

void ImGuiTerminalView::drawGrid(float origin_x, float origin_y, float cell_w, float cell_h) const
{
    const std::uint16_t rows = m_screen.getRows();
    const std::uint16_t cols = m_screen.getCols();
    if (rows == 0u or cols == 0u) { return; }

    ImDrawList * draw_list = ImGui::GetWindowDrawList();
    ImFont * font = ImGui::GetFont();
    const float font_size = ImGui::GetFontSize();
    const bool has_sel = this->hasSelection();
    std::pair<vt::GridPosition, vt::GridPosition> selection {};
    if (has_sel) { selection = this->normalizedSelection(); }
    const auto [sel_start, sel_end] = selection;

    for (std::uint16_t r = 0u; r < rows; ++r) {
        const float row_y = origin_y + static_cast<float>(r) * cell_h;
        const std::span<const vt::Cell> row_cells = m_screen.getRow(r);
        draw_row_backgrounds(draw_list, row_cells, origin_x, row_y, cell_w, cell_h);
        if (has_sel) {
            draw_row_selection(draw_list, r, cols, sel_start, sel_end, origin_x, row_y, cell_w, cell_h);
        }
        draw_row_glyphs(draw_list, font, font_size, row_cells, origin_x, row_y, cell_w, cell_h);
    }
}

void ImGuiTerminalView::drawCursor(float origin_x, float origin_y, float cell_w, float cell_h) const
{
    if (m_scroll_offset > 0u) { return; }
    const vt::CursorState cursor = m_screen.getCursor();
    if (not cursor.isVisible()) { return; }
    const vt::GridPosition cursor_pos = cursor.getPosition();
    if (cursor_pos.getRow() >= m_screen.getRows() or cursor_pos.getCol() >= m_screen.getCols()) { return; }
    if (m_focused and cursor.isBlinking() and std::fmod(ImGui::GetTime(), 1.0) >= 0.65) { return; }

    const vt::Cell & cell = m_screen.getCell(cursor_pos.getRow(), cursor_pos.getCol());
    float span_w = cell_w;
    if (cell.isWideLead()) { span_w = 2.0f * cell_w; }
    const float x0 = origin_x + static_cast<float>(cursor_pos.getCol()) * cell_w;
    const float y0 = origin_y + static_cast<float>(cursor_pos.getRow()) * cell_h;
    const float x1 = x0 + span_w;
    const float y1 = y0 + cell_h;

    ImDrawList * draw_list = ImGui::GetWindowDrawList();
    const ImU32 cursor_col = to_col32(vt::config::k_default_foreground, 220u);
    if (not m_focused) {
        draw_list->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), to_col32(vt::config::k_default_foreground, 150u), 0.0f, 0, 1.0f);
        return;
    }

    if (cursor.getShape() == vt::ECursorShape::Underline) {
        draw_list->AddRectFilled(ImVec2(x0, y1 - 2.0f), ImVec2(x1, y1), cursor_col);
        return;
    }
    if (cursor.getShape() == vt::ECursorShape::Bar) {
        draw_list->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + 2.0f, y1), cursor_col);
        return;
    }

    draw_list->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), cursor_col);
    const char32_t cp = cell.getCodepoint();
    if (cp != U' ' and cp != 0u and not cell.isWideTrail() and not cell.getStyle().isHidden()) {
        const Utf8Glyph utf8 = encode_codepoint_utf8(cp);
        draw_list->AddText(
            ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(x0, y0),
            to_col32(vt::config::k_default_background),
            utf8.m_bytes.data(), utf8.m_bytes.data() + utf8.m_length);
    }
}

void ImGuiTerminalView::handleMouse(
    TerminalInputActions & terminal_actions, UiActions & actions,
    TerminalTabId tab_id, TerminalPaneId pane_id,
    float origin_x, float origin_y, float cell_w, float cell_h, bool canvas_hovered)
{
    const ImGuiIO & io = ImGui::GetIO();
    const bool any_mouse_clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left)
        or ImGui::IsMouseClicked(ImGuiMouseButton_Middle)
        or ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    if (any_mouse_clicked) {
        this->setFocused(terminal_actions, canvas_hovered);
        if (canvas_hovered) {
            actions.m_focus_pane = FocusPaneRequest {.m_tab_id = tab_id, .m_pane_id = pane_id};
        }
    }

    const vt::GridPosition cell = mouse_pos_to_cell(
        io.MousePos, origin_x, origin_y, cell_w, cell_h, m_screen.getRows(), m_screen.getCols());
    const vt::EKeyModifierFlags mods = current_key_mods(io);
    const bool track_mouse = m_screen.isMouseTrackingEnabled() and not io.KeyShift;
    if (canvas_hovered and not track_mouse) { ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput); }

    if (canvas_hovered and io.MouseWheel != 0.0f) {
        const int steps = std::max(1, static_cast<int>(std::round(std::abs(io.MouseWheel))));
        if (track_mouse) {
            vt::EMouseButton wheel_btn = vt::EMouseButton::WheelDown;
            if (io.MouseWheel > 0.0f) { wheel_btn = vt::EMouseButton::WheelUp; }
            for (int i = 0; i < steps; ++i) {
                terminal_actions.m_mouse_events.push_back({vt::EMouseEventKind::Wheel, wheel_btn, cell, mods});
            }
        } else {
            const std::size_t delta = static_cast<std::size_t>(steps) * k_wheel_scroll_lines;
            if (io.MouseWheel > 0.0f) {
                m_scroll_offset = std::min(m_screen.getScrollbackCount(), m_scroll_offset + delta);
            } else if (delta >= m_scroll_offset) {
                m_scroll_offset = 0u;
            } else {
                m_scroll_offset -= delta;
            }
        }
    }

    if (track_mouse) {
        m_selecting = false;
        for (const auto & [imgui_button, vt_button] : k_mouse_buttons) {
            if (canvas_hovered and ImGui::IsMouseClicked(imgui_button)) {
                m_held_mouse_button = vt_button;
                terminal_actions.m_mouse_events.push_back({vt::EMouseEventKind::Press, vt_button, cell, mods});
            }
            if (ImGui::IsMouseReleased(imgui_button) and m_held_mouse_button == vt_button) {
                m_held_mouse_button = vt::EMouseButton::None;
                terminal_actions.m_mouse_events.push_back({vt::EMouseEventKind::Release, vt_button, cell, mods});
            }
        }
        const bool want_move = m_held_mouse_button != vt::EMouseButton::None
            or (canvas_hovered and m_screen.getMouseMode() == vt::EMouseTrackingMode::AnyEvent);
        if (want_move and (not m_has_last_mouse_cell or cell != m_last_mouse_cell)) {
            m_last_mouse_cell = cell;
            m_has_last_mouse_cell = true;
            terminal_actions.m_mouse_events.push_back({vt::EMouseEventKind::Move, m_held_mouse_button, cell, mods});
        }
        return;
    }

    if (canvas_hovered and ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_selection_start = cell;
        m_selection_end = cell;
        m_selecting = true;
    }
    if (m_selecting and ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        m_selection_end = cell;
    }
    if (m_selecting and ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        m_selecting = false;
        if (m_selection_start == m_selection_end) { this->clearSelection(); }
    }
    if (canvas_hovered and ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        if (this->hasSelection()) {
            this->copySelectionToClipboard();
            this->clearSelection();
        } else {
            this->pasteFromClipboard(terminal_actions);
            m_scroll_offset = 0u;
        }
    }
}

void ImGuiTerminalView::handleKeyboard(TerminalInputActions & terminal_actions)
{
    const ImGuiIO & io = ImGui::GetIO();
    const vt::EKeyModifierFlags mods = current_key_mods(io);

    if ((io.KeyCtrl and io.KeyShift and ImGui::IsKeyPressed(ImGuiKey_C, true))
        or (io.KeyCtrl and not io.KeyShift and ImGui::IsKeyPressed(ImGuiKey_Insert, true))) {
        if (ImGui::IsKeyPressed(ImGuiKey_C, false) or ImGui::IsKeyPressed(ImGuiKey_Insert, false)) {
            this->copySelectionToClipboard();
        }
        return;
    }
    if (this->hasSelection() and io.KeyCtrl and not io.KeyShift and not io.KeyAlt and ImGui::IsKeyPressed(ImGuiKey_C, true)) {
        if (ImGui::IsKeyPressed(ImGuiKey_C, false)) {
            this->copySelectionToClipboard();
            this->clearSelection();
        }
        return;
    }
    if ((io.KeyCtrl and io.KeyShift and ImGui::IsKeyPressed(ImGuiKey_V, true))
        or (io.KeyShift and not io.KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_Insert, true))) {
        if (ImGui::IsKeyPressed(ImGuiKey_V, false) or ImGui::IsKeyPressed(ImGuiKey_Insert, false)) {
            this->pasteFromClipboard(terminal_actions);
            m_scroll_offset = 0u;
        }
        return;
    }
    if (io.KeyShift and not io.KeyCtrl and not io.KeyAlt) {
        const std::size_t half_page = std::max<std::size_t>(1u, m_screen.getRows() / 2u);
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) {
            m_scroll_offset = std::min(m_screen.getScrollbackCount(), m_scroll_offset + half_page);
            return;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) {
            if (half_page >= m_scroll_offset) { m_scroll_offset = 0u; }
            else { m_scroll_offset -= half_page; }
            return;
        }
    }

    bool sent_input = false;
    for (const auto & [imgui_key, vt_key] : k_special_key_map) {
        if (not ImGui::IsKeyPressed(imgui_key, true)) { continue; }
        terminal_actions.m_keys.push_back({vt_key, 0u, mods});
        sent_input = true;
    }

    const bool ctrl_or_alt_only = (io.KeyCtrl != io.KeyAlt);
    if (ctrl_or_alt_only) {
        for (const auto & [imgui_key, codepoint] : k_mod_char_map) {
            if (not ImGui::IsKeyPressed(imgui_key, true)) { continue; }
            terminal_actions.m_keys.push_back({vt::EKeyCode::Character, codepoint, mods});
            sent_input = true;
        }
    }

    if (not ctrl_or_alt_only and not io.InputQueueCharacters.empty()) {
        std::string utf8_batch;
        utf8_batch.reserve(static_cast<std::size_t>(io.InputQueueCharacters.Size) * 3u);
        for (const ImWchar ch : io.InputQueueCharacters) {
            if (ch < 0x20u or ch == 0x7Fu) { continue; }
            const auto [bytes, length] = encode_codepoint_utf8(static_cast<char32_t>(ch));
            utf8_batch.append(bytes.data(), length);
        }
        if (not utf8_batch.empty()) {
            terminal_actions.m_text.append(utf8_batch);
            sent_input = true;
        }
    }

    if (sent_input) {
        m_scroll_offset = 0u;
        this->clearSelection();
    }
}

void ImGuiTerminalView::copySelectionToClipboard()
{
    if (not this->hasSelection()) { return; }
    const auto [start, end] = this->normalizedSelection();
    if (not m_screen.extractText(start, end, m_copy_scratch) and not m_copy_scratch.empty()) {
        ImGui::SetClipboardText(m_copy_scratch.c_str());
    }
}

void ImGuiTerminalView::pasteFromClipboard(TerminalInputActions & terminal_actions)
{
    const char * clip = ImGui::GetClipboardText();
    if (clip and *clip != '\0') { terminal_actions.m_paste = clip; }
}

void ImGuiTerminalView::setFocused(TerminalInputActions & terminal_actions, bool focused)
{
    if (m_focused == focused) { return; }
    m_focused = focused;
    terminal_actions.m_focus_changed = m_focused;
}

std::pair<vt::GridPosition, vt::GridPosition> ImGuiTerminalView::normalizedSelection() const noexcept
{
    if (not this->hasSelection()) { return {{0u, 0u}, {0u, 0u}}; }
    if (*m_selection_start <= *m_selection_end) { return {*m_selection_start, *m_selection_end}; }
    return {*m_selection_end, *m_selection_start};
}

} // namespace lcf::console_app::imgui_backend
