#include "imgui_console_view.h"

#include <console/utils/color.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace con = lcf::console;
namespace stdr = std::ranges;

namespace lcf::console_app::imgui_backend {

namespace {

constexpr float k_filter_width_em = 10.0f;
constexpr float k_dim_alpha = 0.65f;
constexpr float k_opaque_alpha = 1.0f;
constexpr float k_rgb_channel_max = 255.0f;
constexpr std::size_t k_max_visible_candidates = 6u;
constexpr ImVec2 k_output_item_spacing {4.0f, 2.0f};
constexpr ImVec4 k_prompt_color {0.38f, 0.84f, 0.84f, 1.0f};
constexpr ImVec4 k_candidate_selected_color {0.42f, 0.86f, 0.96f, 1.0f};
constexpr ImVec4 k_candidate_label_color {0.82f, 0.86f, 0.92f, 1.0f};
constexpr ImVec4 k_hint_text_color {0.55f, 0.61f, 0.70f, 0.85f};
constexpr ImU32 k_ghost_text_col32 = IM_COL32(138, 152, 174, 175);
constexpr ImU32 k_selection_col32 = IM_COL32(76, 136, 228, 110);

constexpr char ascii_to_lower(char ch) noexcept
{
    return static_cast<char>(ch + static_cast<int>(ch >= 'A' and ch <= 'Z') * ('a' - 'A'));
}

constexpr con::Rgb stream_fallback_rgb(con::EStreamKind stream_kind) noexcept
{
    constexpr std::array<con::Rgb, 4> k_fallbacks {{
        {224u, 228u, 234u},
        {240u, 110u, 110u},
        {130u, 195u, 255u},
        {224u, 228u, 234u},
    }};
    return k_fallbacks[std::to_underlying(stream_kind)];
}

ImVec4 resolve_segment_color(const con::TextSegment & segment, con::EStreamKind stream_kind) noexcept
{
    const con::Rgb rgb = con::utils::resolve_rgb(segment.getStyle().getForeground(), stream_fallback_rgb(stream_kind));
    float alpha = k_opaque_alpha;
    if (segment.getStyle().isDim()) { alpha = k_dim_alpha; }
    return ImVec4(
        static_cast<float>(rgb.getR()) / k_rgb_channel_max,
        static_cast<float>(rgb.getG()) / k_rgb_channel_max,
        static_cast<float>(rgb.getB()) / k_rgb_channel_max,
        alpha);
}

bool contains_case_insensitive(std::string_view haystack, std::string_view needle) noexcept
{
    return stdr::contains_subrange(haystack, needle, {}, ascii_to_lower, ascii_to_lower);
}

void draw_text_segment(const con::TextSegment & segment, con::EStreamKind stream_kind)
{
    ImGui::PushStyleColor(ImGuiCol_Text, resolve_segment_color(segment, stream_kind));
    const std::string_view text = segment.getText();
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopStyleColor();
}

void draw_styled_line(const con::StyledLine & line)
{
    const std::span<const con::TextSegment> segments = line.getSegments();
    if (segments.empty()) { ImGui::TextUnformatted(""); return; }
    draw_text_segment(segments.front(), line.getStreamKind());
    for (const con::TextSegment & segment : segments.subspan(1u)) {
        ImGui::SameLine(0.0f, 0.0f);
        draw_text_segment(segment, line.getStreamKind());
    }
}

void flatten_line_text(const con::StyledLine & line, std::string & out)
{
    out.clear();
    for (const con::TextSegment & segment : line.getSegments()) { out.append(segment.getText()); }
}

std::size_t utf8_char_length(std::string_view text, std::size_t offset) noexcept
{
    const std::size_t remaining = text.size() - offset;
    if (remaining == 0u) { return 0u; }
    const auto lead = static_cast<unsigned char>(text[offset]);
    std::size_t len = 1u;
    if ((lead & 0xE0u) == 0xC0u) { len = 2u; }
    else if ((lead & 0xF0u) == 0xE0u) { len = 3u; }
    else if ((lead & 0xF8u) == 0xF0u) { len = 4u; }
    return std::min(len, remaining);
}

std::size_t hit_test_line_byte_offset(std::string_view text, float local_x) noexcept
{
    if (local_x <= 0.0f or text.empty()) { return 0u; }
    float x = 0.0f;
    std::size_t offset = 0u;
    while (offset < text.size()) {
        const std::size_t char_len = utf8_char_length(text, offset);
        const char * begin_p = text.data() + offset;
        const float glyph_w = ImGui::CalcTextSize(begin_p, begin_p + char_len).x;
        if (local_x < x + glyph_w * 0.5f) { return offset; }
        x += glyph_w;
        offset += char_len;
    }
    return text.size();
}

float measure_line_prefix_x(std::string_view text, std::size_t byte_offset) noexcept
{
    const std::size_t clamped = std::min(byte_offset, text.size());
    if (clamped == 0u) { return 0.0f; }
    return ImGui::CalcTextSize(text.data(), text.data() + clamped).x;
}

bool line_matches_filter(const con::StyledLine & line, std::string_view filter, std::string & scratch)
{
    flatten_line_text(line, scratch);
    return contains_case_insensitive(scratch, filter);
}

void sync_console_to_imgui(ImGuiInputTextCallbackData & data, const con::Console & console)
{
    const con::InputState state = console.copyInputState();
    const std::string_view text = state.getText();
    data.DeleteChars(0, data.BufTextLen);
    data.InsertChars(0, text.data(), text.data() + text.size());
    data.CursorPos = static_cast<int>(state.getCursorByteOffset());
    data.SelectionStart = data.CursorPos;
    data.SelectionEnd = data.CursorPos;
}

GridDimensions measure_terminal_grid(ImVec2 region_size) noexcept
{
    const float char_w = std::max(1.0f, ImGui::CalcTextSize("M").x);
    const float line_h = std::max(1.0f, ImGui::GetTextLineHeight() + k_output_item_spacing.y);
    const auto cols = static_cast<std::uint16_t>(std::clamp(static_cast<int>(std::floor(region_size.x / char_w)), 24, 400));
    const auto rows = static_cast<std::uint16_t>(std::clamp(static_cast<int>(std::floor(region_size.y / line_h)), 6, 120));
    return GridDimensions {.m_cols = cols, .m_rows = rows};
}

float compute_description_column_x(std::span<const con::CompletionCandidate> visible_candidates, float start_x) noexcept
{
    float max_label_width = ImGui::GetFontSize() * 10.0f;
    for (const con::CompletionCandidate & cand : visible_candidates) {
        const std::string_view label = cand.getLabel();
        const float width = ImGui::CalcTextSize(label.data(), label.data() + label.size()).x;
        max_label_width = std::max(max_label_width, width);
    }
    return start_x + max_label_width + ImGui::GetFontSize() * 1.5f;
}

} // namespace

void ImGuiConsoleView::draw(
    const ConsoleNodeView & node, bool is_root, bool is_detached,
    TargetedConsoleAction & node_action, UiActions & actions)
{
    if (node.m_console_p == nullptr) { return; }
    con::Console & console = *node.m_console_p;
    const ConsoleProcessStatus & process_status = node.m_process_status;

    ImGui::PushID(static_cast<int>(node.m_id));
    constexpr ImGuiWindowFlags k_scope_flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::BeginChild("##console_scope", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, k_scope_flags)) {
        const con::InputState input_state = console.copyInputState();
        std::string_view prompt = input_state.getPrompt();
        if (prompt.empty()) { prompt = "> "; }

        this->drawToolbar(node, is_root, is_detached, node_action, actions);
        ImGui::Separator();

        const bool show_candidates = not m_completion_dismissed and not m_completion.getCandidates().empty();
        const std::size_t visible_rows = std::min(m_completion.getCandidates().size(), k_max_visible_candidates);
        float candidate_list_height = 0.0f;
        float candidate_bar_height = 0.0f;
        if (show_candidates) {
            candidate_list_height = static_cast<float>(visible_rows) * ImGui::GetTextLineHeightWithSpacing()
                + ImGui::GetStyle().ItemSpacing.y;
            candidate_bar_height = candidate_list_height + ImGui::GetStyle().ItemSpacing.y * 2.0f;
        }
        const float footer_height = candidate_bar_height + ImGui::GetStyle().ItemSpacing.y + ImGui::GetFrameHeightWithSpacing();

        // Revision-gated read: skips internal shared_lock completely when revision is unchanged.
        (void)console.readLines(m_read_buffer);
        const GridDimensions measured_size = this->drawOutputRegion(footer_height);
        if (not measured_size.isEmpty() and measured_size != m_last_reported_size) {
            m_last_reported_size = measured_size;
            node_action.m_input.m_grid_resize = measured_size;
        }
        ImGui::Separator();

        if (show_candidates) {
            this->drawCompletionBar(candidate_list_height);
            ImGui::Separator();
        }
        this->drawInputBar(console, prompt, process_status.m_running, node_action.m_input);
    }
    ImGui::EndChild();
    ImGui::PopID();
}

int ImGuiConsoleView::on_input_callback(ImGuiInputTextCallbackData * data)
{
    auto * ctx_p = static_cast<InputCallbackContext *>(data->UserData);
    if (ctx_p == nullptr or ctx_p->m_view_p == nullptr or ctx_p->m_console_p == nullptr) { return 0; }
    return ctx_p->m_view_p->handleInputCallback(*data, *ctx_p->m_console_p);
}

void ImGuiConsoleView::drawToolbar(
    const ConsoleNodeView & node, bool is_root, bool is_detached,
    TargetedConsoleAction & node_action, UiActions & actions)
{
    const con::Console & console = *node.m_console_p;
    const ConsoleProcessStatus & process_status = node.m_process_status;
    const con::ConsoleSnapshot snapshot = console.getSnapshot();

    ImVec4 badge_color {0.42f, 0.86f, 0.96f, 1.0f};
    if (not is_root) { badge_color = ImVec4(0.95f, 0.78f, 0.38f, 1.0f); }
    ImGui::TextColored(badge_color, "[%s]", node.m_address.c_str());
    ImGui::SameLine();
    if (ImGui::Button("Clear")) {
        node_action.m_input.m_clear_output = true;
        this->clearOutputSelection();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(not this->hasOutputSelection());
    if (ImGui::Button("Copy")) {
        this->copyOutputSelectionToClipboard(std::string_view {m_filter_buffer.data()});
    }
    ImGui::EndDisabled();
    if (is_root) {
        ImGui::SameLine();
        bool mirror_host = not con::utils::has_flags(snapshot.getFlags(), con::EConsoleFlags::NoHostOutput);
        if (ImGui::Checkbox("Mirror", &mirror_host)) {
            node_action.m_input.m_mirror_host_output = mirror_host;
        }
    }
    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &m_auto_scroll);
    ImGui::SameLine();
    if (ImGui::Button("+ Child")) { node_action.m_fission_count = 1; }
    ImGui::SameLine();
    if (ImGui::Button("Fission x2")) { node_action.m_fission_count = 2; }
    if (not is_root) {
        ImGui::SameLine();
        if (ImGui::Button("Close")) { node_action.m_close_node = true; }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * k_filter_width_em);
    ImGui::InputTextWithHint("##filter", "Filter...", m_filter_buffer.data(), m_filter_buffer.size());
    if (is_root) {
        ImGui::SameLine();
        const char * detach_label = "Pop Out";
        if (is_detached) { detach_label = "Dock"; }
        if (ImGui::Button(detach_label)) { actions.m_toggle_detach = true; }
        if (not is_detached) {
            ImGui::SameLine();
            if (ImGui::Button("Hide (~)")) { actions.m_close_overlay = true; }
        }
    }
    if (not process_status.m_running) { return; }

    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.24f, 0.24f, 1.0f));
    if (ImGui::Button("Stop (^C)")) {
        if (is_root) { actions.m_stop_console_pty = true; }
        else { node_action.m_input.m_trigger_interrupt = true; }
    }
    ImGui::PopStyleColor();
    ImGui::SameLine();
    if (ImGui::Button("Kill")) {
        if (is_root) { actions.m_kill_console_pty = true; }
        else { node_action.m_input.m_submit_line = "/detach"; }
    }
    ImGui::SameLine();
    const std::string badge = std::format("[PTY: {} {:.1f}s]", process_status.m_label, process_status.m_elapsed_seconds);
    ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f), "%s", badge.c_str());
}

GridDimensions ImGuiConsoleView::drawOutputRegion(float footer_height)
{
    GridDimensions measured {};
    constexpr ImGuiWindowFlags k_output_flags = ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoMove;
    if (not ImGui::BeginChild("##scroll_region", ImVec2(0.0f, -footer_height), ImGuiChildFlags_None, k_output_flags)) {
        ImGui::EndChild();
        return measured;
    }
    measured = measure_terminal_grid(ImGui::GetContentRegionAvail());
    if (m_read_buffer.isEmpty()) { this->clearOutputSelection(); }

    const std::string_view filter {m_filter_buffer.data()};
    std::string line_scratch;
    std::size_t visible_count = m_read_buffer.size();
    if (not filter.empty()) {
        m_filtered_line_indices.clear();
        for (std::size_t idx = 0u; idx < m_read_buffer.size(); ++idx) {
            if (line_matches_filter(m_read_buffer[idx], filter, line_scratch)) {
                m_filtered_line_indices.push_back(idx);
            }
        }
        visible_count = m_filtered_line_indices.size();
    }
    const auto visible_line = [&](std::size_t row) noexcept -> const con::StyledLine & {
        if (filter.empty()) { return m_read_buffer[row]; }
        return m_read_buffer[m_filtered_line_indices[row]];
    };

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, k_output_item_spacing);
    const ImVec2 content_origin = ImGui::GetCursorScreenPos();
    const float row_height = ImGui::GetTextLineHeight();
    const float row_step = std::max(1.0f, ImGui::GetTextLineHeightWithSpacing());

    const ImVec2 win_pos = ImGui::GetWindowPos();
    float inner_w = ImGui::GetWindowWidth();
    if (ImGui::GetScrollMaxY() > 0.0f) { inner_w = std::max(0.0f, inner_w - ImGui::GetStyle().ScrollbarSize); }
    float inner_h = ImGui::GetWindowHeight();
    if (ImGui::GetScrollMaxX() > 0.0f) { inner_h = std::max(0.0f, inner_h - ImGui::GetStyle().ScrollbarSize); }
    const ImVec2 mouse_pos = ImGui::GetMousePos();
    const bool region_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    const bool over_text_area = region_hovered
        and mouse_pos.x >= win_pos.x and mouse_pos.x < win_pos.x + inner_w
        and mouse_pos.y >= win_pos.y and mouse_pos.y < win_pos.y + inner_h;
    if (over_text_area) { ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput); }

    const auto hit_test_mouse = [&]() -> OutputSelectionPoint {
        const auto raw_row = static_cast<std::ptrdiff_t>(std::floor((mouse_pos.y - content_origin.y) / row_step));
        const auto max_row = static_cast<std::ptrdiff_t>(visible_count - 1u);
        const auto clamped_row = static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(raw_row, 0, max_row));
        const con::StyledLine & target_line = visible_line(clamped_row);
        flatten_line_text(target_line, line_scratch);
        std::size_t byte_offset = 0u;
        if (raw_row >= static_cast<std::ptrdiff_t>(visible_count)) {
            byte_offset = line_scratch.size();
        } else if (raw_row >= 0) {
            byte_offset = hit_test_line_byte_offset(line_scratch, mouse_pos.x - content_origin.x);
        }
        return OutputSelectionPoint {.m_line_sequence = target_line.getSequence(), .m_byte_offset = byte_offset};
    };

    if (over_text_area and ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (visible_count > 0u) {
            const OutputSelectionPoint hit = hit_test_mouse();
            m_output_selection_start = hit;
            m_output_selection_end = hit;
            m_selecting_output = true;
        } else {
            this->clearOutputSelection();
        }
    }
    if (m_selecting_output and ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (visible_count > 0u) { m_output_selection_end = hit_test_mouse(); }
        if (mouse_pos.y < win_pos.y) {
            ImGui::SetScrollY(std::max(0.0f, ImGui::GetScrollY() - row_step));
        } else if (mouse_pos.y > win_pos.y + inner_h) {
            ImGui::SetScrollY(std::min(ImGui::GetScrollMaxY(), ImGui::GetScrollY() + row_step));
        }
    }
    if (m_selecting_output and ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        m_selecting_output = false;
        if (m_output_selection_start == m_output_selection_end) { this->clearOutputSelection(); }
    }
    if (over_text_area and ImGui::IsMouseClicked(ImGuiMouseButton_Right) and this->hasOutputSelection()) {
        this->copyOutputSelectionToClipboard(filter);
        this->clearOutputSelection();
    }

    const bool has_sel = this->hasOutputSelection();
    std::pair<OutputSelectionPoint, OutputSelectionPoint> selection {};
    if (has_sel) { selection = this->normalizedOutputSelection(); }
    const auto [sel_start, sel_end] = selection;
    const float space_width = ImGui::CalcTextSize(" ").x;
    ImDrawList * draw_list = ImGui::GetWindowDrawList();

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(visible_count));
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const con::StyledLine & line = visible_line(static_cast<std::size_t>(row));
            const std::uint64_t seq = line.getSequence();
            if (has_sel and seq >= sel_start.m_line_sequence and seq <= sel_end.m_line_sequence) {
                const ImVec2 row_pos = ImGui::GetCursorScreenPos();
                flatten_line_text(line, line_scratch);
                std::size_t byte_from = 0u;
                if (seq == sel_start.m_line_sequence) { byte_from = std::min(sel_start.m_byte_offset, line_scratch.size()); }
                std::size_t byte_to = line_scratch.size();
                if (seq == sel_end.m_line_sequence) { byte_to = std::min(sel_end.m_byte_offset, line_scratch.size()); }
                const float x0 = row_pos.x + measure_line_prefix_x(line_scratch, byte_from);
                float x1 = row_pos.x + measure_line_prefix_x(line_scratch, byte_to);
                if (seq < sel_end.m_line_sequence) { x1 = std::max(x1, x0 + space_width); }
                if (x1 > x0) {
                    draw_list->AddRectFilled(ImVec2(x0, row_pos.y), ImVec2(x1, row_pos.y + row_height), k_selection_col32);
                }
            }
            draw_styled_line(line);
        }
    }

    const std::uint64_t total_lines = m_read_buffer.getTotalLineCount();
    if (m_auto_scroll and not m_selecting_output and (total_lines != m_last_total_lines or ImGui::GetScrollY() >= ImGui::GetScrollMaxY())) {
        ImGui::SetScrollHereY(1.0f);
    }
    m_last_total_lines = total_lines;
    ImGui::PopStyleVar();
    ImGui::EndChild();
    return measured;
}

void ImGuiConsoleView::drawCompletionBar(float list_height)
{
    const auto candidates = m_completion.getCandidates();
    if (candidates.empty()) { return; }
    m_selected_candidate_index = std::min(m_selected_candidate_index, candidates.size() - 1u);

    if (not ImGui::BeginChild("##completion_list", ImVec2(0.0f, list_height), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::EndChild();
        return;
    }

    const float desc_column_x = compute_description_column_x(candidates, ImGui::GetCursorPosX());
    const float view_top = ImGui::GetWindowPos().y;
    const float view_bottom = view_top + ImGui::GetWindowHeight();

    for (std::size_t i = 0u; i < candidates.size(); ++i) {
        const con::CompletionCandidate & cand = candidates[i];
        const bool is_selected = (i == m_selected_candidate_index);
        ImVec4 text_color = k_candidate_label_color;
        if (is_selected) { text_color = k_candidate_selected_color; }
        ImGui::PushID(static_cast<int>(i));
        ImGui::PushStyleColor(ImGuiCol_Text, text_color);
        const std::string_view label = cand.getLabel();
        if (ImGui::Selectable(std::format("{}##cand", label).c_str(), is_selected, ImGuiSelectableFlags_AllowOverlap)) {
            m_selected_candidate_index = i;
            m_pending_candidate_index = i;
            m_focus_input_next = true;
        }
        ImGui::PopStyleColor();
        if (is_selected and m_scroll_candidate_into_view) {
            if (ImGui::GetItemRectMin().y < view_top) { ImGui::SetScrollHereY(0.0f); }
            else if (ImGui::GetItemRectMax().y > view_bottom) { ImGui::SetScrollHereY(1.0f); }
            m_scroll_candidate_into_view = false;
        }
        if (const std::string_view desc = cand.getDescription(); not desc.empty()) {
            ImGui::SameLine(desc_column_x);
            ImGui::PushStyleColor(ImGuiCol_Text, k_hint_text_color);
            ImGui::TextUnformatted(desc.data(), desc.data() + desc.size());
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void ImGuiConsoleView::drawInputBar(con::Console & console, std::string_view prompt, bool pty_running, ConsoleInputActions & console_actions)
{
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, k_prompt_color);
    ImGui::TextUnformatted(prompt.data(), prompt.data() + prompt.size());
    ImGui::PopStyleColor();
    ImGui::SameLine();

    const bool window_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    if (not ImGui::GetIO().WantTextInput and window_focused
        and (ImGui::IsKeyPressed(ImGuiKey_Slash) or ImGui::IsKeyPressed(ImGuiKey_Enter))) {
        m_focus_input_next = true;
    }
    if (m_focus_input_next) {
        ImGui::SetKeyboardFocusHere();
        m_focus_input_next = false;
    }

    const float send_button_width = ImGui::CalcTextSize("Send").x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(-send_button_width);
    constexpr ImGuiInputTextFlags k_input_flags =
        ImGuiInputTextFlags_EnterReturnsTrue
        | ImGuiInputTextFlags_CallbackCompletion
        | ImGuiInputTextFlags_CallbackHistory
        | ImGuiInputTextFlags_CallbackEdit
        | ImGuiInputTextFlags_CallbackAlways;
    const char * hint = "Type !cmd, /run, /attach, /cd, /log, /progress, /help...";
    if (pty_running) { hint = "Send input to active PTY, /detach, /eof, or Ctrl+C..."; }
    InputCallbackContext ctx {.m_view_p = this, .m_console_p = &console};
    const bool submitted = ImGui::InputTextWithHint(
        "##cmd_input", hint, m_input_buffer.data(), m_input_buffer.size(), k_input_flags, &on_input_callback, &ctx);

    const bool input_active = ImGui::IsItemActive();
    const std::string_view typed_text {m_input_buffer.data()};
    const std::string_view ghost_hint = this->activeGhostHint(typed_text);

    // Draw dimmed inline ghost-text completion right after the typed prefix inside the input box.
    if (not ghost_hint.empty()) {
        const ImVec2 rect_min = ImGui::GetItemRectMin();
        const ImVec2 rect_max = ImGui::GetItemRectMax();
        const ImGuiStyle & style = ImGui::GetStyle();
        const float typed_width = ImGui::CalcTextSize(typed_text.data(), typed_text.data() + typed_text.size()).x;
        const ImVec2 ghost_pos {rect_min.x + style.FramePadding.x + typed_width, rect_min.y + style.FramePadding.y};
        if (ghost_pos.x < rect_max.x - style.FramePadding.x) {
            ImDrawList * draw_list = ImGui::GetWindowDrawList();
            draw_list->PushClipRect(rect_min, ImVec2(rect_max.x - style.FramePadding.x, rect_max.y), true);
            draw_list->AddText(ghost_pos, k_ghost_text_col32, ghost_hint.data(), ghost_hint.data() + ghost_hint.size());
            draw_list->PopClipRect();
        }
    }

    if (input_active and not ghost_hint.empty() and ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
        m_pending_accept_hint = true;
    }
    if (window_focused and ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        if (not m_completion_dismissed and not m_completion.isEmpty()) {
            m_completion_dismissed = true;
        } else if (not typed_text.empty()) {
            m_pending_clear_input = true;
        } else if (this->hasOutputSelection()) {
            this->clearOutputSelection();
        }
    }
    if (window_focused and ImGui::GetIO().KeyCtrl and ImGui::IsKeyPressed(ImGuiKey_C)) {
        if (this->hasOutputSelection() and (ImGui::GetIO().KeyShift or not input_active)) {
            this->copyOutputSelectionToClipboard(std::string_view {m_filter_buffer.data()});
            if (not ImGui::GetIO().KeyShift) { this->clearOutputSelection(); }
        } else {
            console_actions.m_trigger_interrupt = true;
        }
    }

    ImGui::SameLine();
    const bool send_clicked = ImGui::Button("Send", ImVec2(-1.0f, 0.0f));
    if (submitted and this->shouldApplyCandidateOnEnter(typed_text)) {
        const std::size_t index = std::min(m_selected_candidate_index, m_completion.getCandidates().size() - 1u);
        m_pending_candidate_index = index;
        m_focus_input_next = true;
    } else if (submitted or send_clicked) {
        console_actions.m_submit_line.emplace(typed_text);
        m_input_buffer[0] = '\0';
        m_completion = {};
        m_selected_candidate_index = 0u;
        m_completion_dismissed = false;
        m_candidate_selected_by_key = false;
        m_focus_input_next = true;
    }
}

int ImGuiConsoleView::handleInputCallback(ImGuiInputTextCallbackData & data, con::Console & console)
{
    if (data.EventFlag == ImGuiInputTextFlags_CallbackEdit) {
        console.setInputText(std::string_view {data.Buf, static_cast<std::size_t>(data.BufTextLen)});
        console.setInputCursor(static_cast<std::size_t>(data.CursorPos));
        m_cursor_at_end = (data.CursorPos == data.BufTextLen);
        this->refreshCompletions(console);
        return 0;
    }

    if (data.EventFlag == ImGuiInputTextFlags_CallbackAlways) {
        m_cursor_at_end = (data.CursorPos == data.BufTextLen);
        console.setInputCursor(static_cast<std::size_t>(data.CursorPos));
        if (m_pending_clear_input) {
            m_pending_clear_input = false;
            console.applyAction(con::EEditAction::Clear);
            sync_console_to_imgui(data, console);
            m_completion = {};
            m_selected_candidate_index = 0u;
            return 0;
        }
        if (m_pending_candidate_index.has_value()) {
            const std::size_t index = *std::exchange(m_pending_candidate_index, std::nullopt);
            this->applyCandidate(data, console, index);
            return 0;
        }
        if (m_pending_accept_hint) {
            m_pending_accept_hint = false;
            const std::string_view input_sv {data.Buf, static_cast<std::size_t>(data.BufTextLen)};
            if (const std::string_view hint = this->activeGhostHint(input_sv); not hint.empty()) {
                console.feedText(hint);
                sync_console_to_imgui(data, console);
                this->refreshCompletions(console);
            }
        }
        return 0;
    }

    if (data.EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
        if (m_completion_dismissed) {
            this->refreshCompletions(console);
            return 0;
        }
        if (not m_completion.getCandidates().empty()) {
            const std::size_t index = std::min(m_selected_candidate_index, m_completion.getCandidates().size() - 1u);
            this->applyCandidate(data, console, index);
            return 0;
        }
        const std::string_view hint = m_completion.getInlineHint();
        if (not hint.empty() and data.CursorPos == data.BufTextLen) {
            console.feedText(hint);
            sync_console_to_imgui(data, console);
            this->refreshCompletions(console);
        }
        return 0;
    }

    if (data.EventFlag == ImGuiInputTextFlags_CallbackHistory) {
        const auto candidates = m_completion.getCandidates();
        if (not m_completion_dismissed and candidates.size() > 1u) {
            if (data.EventKey == ImGuiKey_UpArrow) {
                m_selected_candidate_index = (m_selected_candidate_index + candidates.size() - 1u) % candidates.size();
            } else {
                m_selected_candidate_index = (m_selected_candidate_index + 1u) % candidates.size();
            }
            m_scroll_candidate_into_view = true;
            m_candidate_selected_by_key = true;
            return 0;
        }
        con::EEditAction action = con::EEditAction::HistoryNext;
        if (data.EventKey == ImGuiKey_UpArrow) { action = con::EEditAction::HistoryPrev; }
        console.applyAction(action);
        sync_console_to_imgui(data, console);
        m_cursor_at_end = (data.CursorPos == data.BufTextLen);
        m_completion = {};
        m_selected_candidate_index = 0u;
        m_candidate_selected_by_key = false;
    }
    return 0;
}

void ImGuiConsoleView::refreshCompletions(con::Console & console)
{
    m_completion = console.queryCompletions();
    m_selected_candidate_index = 0u;
    m_completion_dismissed = false;
    m_scroll_candidate_into_view = true;
    m_candidate_selected_by_key = false;
}

void ImGuiConsoleView::applyCandidate(ImGuiInputTextCallbackData & data, con::Console & console, std::size_t index)
{
    const auto candidates = m_completion.getCandidates();
    if (index >= candidates.size()) { return; }
    const con::CompletionCandidate & cand = candidates[index];
    console.replaceInputRange(cand.getReplaceBegin(), cand.getReplaceEnd(), cand.getInsertText());
    sync_console_to_imgui(data, console);
    this->refreshCompletions(console);
}

std::string_view ImGuiConsoleView::activeGhostHint(std::string_view input_text) const noexcept
{
    if (m_completion_dismissed or not m_cursor_at_end or input_text.empty()) { return {}; }
    const auto candidates = m_completion.getCandidates();
    if (m_selected_candidate_index < candidates.size()) {
        const con::CompletionCandidate & cand = candidates[m_selected_candidate_index];
        if (cand.getReplaceEnd() == input_text.size() and cand.getReplaceBegin() <= input_text.size()) {
            const std::string_view typed_token = input_text.substr(cand.getReplaceBegin());
            const std::string_view insert_text = cand.getInsertText();
            if (insert_text.size() > typed_token.size() and insert_text.starts_with(typed_token)) {
                return insert_text.substr(typed_token.size());
            }
        }
    }
    return m_completion.getInlineHint();
}

bool ImGuiConsoleView::shouldApplyCandidateOnEnter(std::string_view typed_text) const noexcept
{
    if (m_completion_dismissed) { return false; }
    const auto candidates = m_completion.getCandidates();
    if (candidates.empty()) { return false; }
    const std::size_t index = std::min(m_selected_candidate_index, candidates.size() - 1u);
    const con::CompletionCandidate & cand = candidates[index];
    if (cand.getReplaceBegin() > cand.getReplaceEnd() or cand.getReplaceEnd() > typed_text.size()) { return false; }
    const std::string_view typed_token = typed_text.substr(cand.getReplaceBegin(), cand.getReplaceEnd() - cand.getReplaceBegin());
    if (m_candidate_selected_by_key) { return typed_token != cand.getInsertText(); }
    if (typed_token.empty() or typed_token == cand.getLabel() or typed_token == cand.getInsertText()) { return false; }
    return true;
}

bool ImGuiConsoleView::hasOutputSelection() const noexcept
{
    return m_output_selection_start.has_value()
        and m_output_selection_end.has_value()
        and *m_output_selection_start != *m_output_selection_end;
}

void ImGuiConsoleView::clearOutputSelection() noexcept
{
    m_output_selection_start.reset();
    m_output_selection_end.reset();
    m_selecting_output = false;
}

std::pair<ImGuiConsoleView::OutputSelectionPoint, ImGuiConsoleView::OutputSelectionPoint> ImGuiConsoleView::normalizedOutputSelection() const noexcept
{
    if (not this->hasOutputSelection()) { return {{}, {}}; }
    if (*m_output_selection_start <= *m_output_selection_end) { return {*m_output_selection_start, *m_output_selection_end}; }
    return {*m_output_selection_end, *m_output_selection_start};
}

void ImGuiConsoleView::copyOutputSelectionToClipboard(std::string_view filter) const
{
    if (not this->hasOutputSelection()) { return; }
    const auto [sel_start, sel_end] = this->normalizedOutputSelection();
    std::string line_scratch;
    std::string copied;
    bool first = true;
    for (const con::StyledLine & line : m_read_buffer) {
        const std::uint64_t seq = line.getSequence();
        if (seq < sel_start.m_line_sequence or seq > sel_end.m_line_sequence) { continue; }
        if (not filter.empty() and not line_matches_filter(line, filter, line_scratch)) { continue; }
        if (filter.empty()) { flatten_line_text(line, line_scratch); }
        std::size_t byte_from = 0u;
        if (seq == sel_start.m_line_sequence) { byte_from = std::min(sel_start.m_byte_offset, line_scratch.size()); }
        std::size_t byte_to = line_scratch.size();
        if (seq == sel_end.m_line_sequence) { byte_to = std::min(sel_end.m_byte_offset, line_scratch.size()); }
        if (not first) { copied.push_back('\n'); }
        first = false;
        if (byte_to > byte_from) { copied.append(line_scratch.data() + byte_from, byte_to - byte_from); }
    }
    if (not copied.empty()) { ImGui::SetClipboardText(copied.c_str()); }
}

} // namespace lcf::console_app::imgui_backend
