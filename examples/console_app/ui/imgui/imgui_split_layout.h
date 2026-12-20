#pragma once

#include "ui/ui_types.h"

#include <functional>

namespace lcf::console_app::imgui_backend {

// Renders a recursive binary terminal split-pane layout with draggable splitters.
void draw_terminal_split_tree(
    const SplitLayoutNode & node,
    TerminalTabId tab_id,
    TerminalPaneId active_pane_id,
    bool can_close_pane,
    const std::function<void(TerminalPaneId pane_id, bool is_active, bool can_close)> & draw_leaf,
    UiActions & actions);

// Renders a recursive console fission tree: parent console on top, fissioned children side-by-side below.
void draw_console_fission_tree(
    const ConsoleNodeView & node,
    bool is_root,
    bool is_detached,
    const std::function<void(const ConsoleNodeView & leaf, bool is_root, bool is_detached)> & draw_console_leaf);

} // namespace lcf::console_app::imgui_backend
