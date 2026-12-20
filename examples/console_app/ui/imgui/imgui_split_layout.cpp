#include "ui/imgui/imgui_split_layout.h"

#include <imgui.h>

#include <algorithm>
#include <format>
#include <string>

namespace lcf::console_app::imgui_backend {

namespace {

constexpr float k_splitter_thickness = 6.0f;
constexpr float k_min_pane_extent = 120.0f;
constexpr ImU32 k_splitter_idle_col = IM_COL32(60, 68, 82, 160);
constexpr ImU32 k_splitter_active_col = IM_COL32(88, 160, 255, 230);

void draw_split_bar(
    SplitNodeId split_id, TerminalTabId tab_id, ESplitAxis axis, float ratio, float total_extent, float cross_extent, UiActions & actions)
{
    const float bar_cross = std::max(1.0f, cross_extent);
    ImVec2 bar_size {k_splitter_thickness, bar_cross};
    if (axis == ESplitAxis::Vertical) { bar_size = ImVec2(bar_cross, k_splitter_thickness); }

    const std::string btn_id = std::format("##split_{}", split_id);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(btn_id.c_str(), bar_size);
    const ImVec2 size = ImGui::GetItemRectSize();

    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    ImU32 col = k_splitter_idle_col;
    if (hovered or active) { col = k_splitter_active_col; }
    ImDrawList * dl = ImGui::GetWindowDrawList();
    float delta_px = 0.0f;
    const ImVec2 delta = ImGui::GetIO().MouseDelta;
    switch (axis) {
        case ESplitAxis::Horizontal: {
            if (hovered or active) { ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW); }
            const float cx = pos.x + size.x * 0.5f;
            dl->AddLine(ImVec2(cx, pos.y), ImVec2(cx, pos.y + size.y), col, 2.0f);
            delta_px = delta.x;
        } break;
        case ESplitAxis::Vertical: {
            if (hovered or active) { ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS); }
            const float cy = pos.y + size.y * 0.5f;
            dl->AddLine(ImVec2(pos.x, cy), ImVec2(pos.x + size.x, cy), col, 2.0f);
            delta_px = delta.y;
        } break;
    }

    if (active and total_extent > k_splitter_thickness + 1.0f and delta_px != 0.0f) {
        const float new_ratio = std::clamp(ratio + delta_px / total_extent, 0.15f, 0.85f);
        actions.m_resize_split = ResizeSplitRequest {
            .m_tab_id = tab_id,
            .m_split_id = split_id,
            .m_ratio = new_ratio,
        };
    }
}

} // namespace

void draw_terminal_split_tree(
    const SplitLayoutNode & node,
    TerminalTabId tab_id,
    TerminalPaneId active_pane_id,
    bool can_close_pane,
    const std::function<void(TerminalPaneId pane_id, bool is_active, bool can_close)> & draw_leaf,
    UiActions & actions)
{
    if (node.isLeaf()) {
        draw_leaf(node.m_pane_id, node.m_pane_id == active_pane_id, can_close_pane);
        return;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const bool horizontal = (node.m_axis == ESplitAxis::Horizontal);
    float total_extent = avail.y;
    float cross_extent = avail.x;
    if (horizontal) {
        total_extent = avail.x;
        cross_extent = avail.y;
    }
    const float bar_cross = std::max(1.0f, cross_extent);
    const float usable = std::max(1.0f, total_extent - k_splitter_thickness);
    const float clamped_ratio = std::clamp(node.m_ratio, 0.15f, 0.85f);
    float first_extent = usable * clamped_ratio;
    if (usable > k_min_pane_extent * 2.0f) {
        first_extent = std::clamp(first_extent, k_min_pane_extent, usable - k_min_pane_extent);
    }

    ImVec2 first_size {bar_cross, first_extent};
    ImVec2 second_size {0.0f, 0.0f};
    if (horizontal) { first_size = ImVec2(first_extent, bar_cross); }

    ImGui::PushID(static_cast<int>(node.m_id));
    constexpr ImGuiWindowFlags k_child_flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove;
    if (ImGui::BeginChild("##split_a", first_size, ImGuiChildFlags_None, k_child_flags)) {
        if (node.m_first) {
            draw_terminal_split_tree(*node.m_first, tab_id, active_pane_id, can_close_pane, draw_leaf, actions);
        }
    }
    ImGui::EndChild();

    if (horizontal) { ImGui::SameLine(0.0f, 0.0f); }
    draw_split_bar(node.m_id, tab_id, node.m_axis, clamped_ratio, usable, bar_cross, actions);
    if (horizontal) { ImGui::SameLine(0.0f, 0.0f); }

    if (ImGui::BeginChild("##split_b", second_size, ImGuiChildFlags_None, k_child_flags)) {
        if (node.m_second) {
            draw_terminal_split_tree(*node.m_second, tab_id, active_pane_id, can_close_pane, draw_leaf, actions);
        }
    }
    ImGui::EndChild();
    ImGui::PopID();
}

void draw_console_fission_tree(
    const ConsoleNodeView & node,
    bool is_root,
    bool is_detached,
    const std::function<void(const ConsoleNodeView & leaf, bool is_root, bool is_detached)> & draw_console_leaf)
{
    if (node.m_children.empty()) {
        draw_console_leaf(node, is_root, is_detached);
        return;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float parent_height = std::max(140.0f, avail.y * 0.42f);
    const float child_area_height = std::max(140.0f, avail.y - parent_height - 6.0f);

    ImGui::PushID(static_cast<int>(node.m_id));
    if (ImGui::BeginChild("##parent_console", ImVec2(0.0f, parent_height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoMove)) {
        ImGui::TextColored(
            ImVec4(0.45f, 0.80f, 1.0f, 1.0f),
            "Parent Console [%s]  (route: [0]/help  [0, 1]/help  [*]/pwd)",
            node.m_address.c_str());
        ImGui::Separator();
        draw_console_leaf(node, is_root, is_detached);
    }
    ImGui::EndChild();

    const std::size_t count = node.m_children.size();
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float child_w = std::max(180.0f, (avail.x - spacing * static_cast<float>(count - 1u)) / static_cast<float>(count));
    for (std::size_t i = 0u; i < count; ++i) {
        if (i > 0u) { ImGui::SameLine(); }
        const ConsoleNodeView & child = node.m_children[i];
        const std::string child_id = std::format("##child_console_{}", child.m_id);
        if (ImGui::BeginChild(child_id.c_str(), ImVec2(child_w, child_area_height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoMove)) {
            draw_console_fission_tree(child, false, is_detached, draw_console_leaf);
        }
        ImGui::EndChild();
    }
    ImGui::PopID();
}

} // namespace lcf::console_app::imgui_backend
