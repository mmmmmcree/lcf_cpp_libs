#pragma once

#include <vterm/VirtualTerminal.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lcf::console { class Console; }

namespace lcf::console_app {

class TerminalEmulator;

using ConsoleNodeId = std::uint64_t;
using TerminalTabId = std::uint64_t;
using TerminalPaneId = std::uint64_t;
using SplitNodeId = std::uint64_t;

enum class ESplitAxis : std::uint8_t
{
    Horizontal = 0, // Side-by-side (split right)
    Vertical = 1,   // Stacked (split down)
};

struct GridDimensions
{
    std::uint16_t m_cols = 0u;
    std::uint16_t m_rows = 0u;

    constexpr bool isEmpty() const noexcept { return m_cols == 0u or m_rows == 0u; }
    constexpr bool operator==(const GridDimensions &) const noexcept = default;
};

struct ConsoleProcessStatus
{
    bool m_running = false;
    bool m_attached_repl = false;
    std::string m_label {};
    std::string m_working_directory {};
    GridDimensions m_grid_size {};
    double m_elapsed_seconds = 0.0;
};

struct TerminalStatus
{
    bool m_running = false;
    bool m_started_once = false;
    std::string m_label {};
    std::string m_working_directory {};
    std::optional<std::uint64_t> m_foreground_pid {};
    lcf::vterm::TerminalSize m_size {};
    std::optional<int> m_last_exit_code {};
};

struct SplitLayoutNode
{
    SplitNodeId m_id = 0u;
    ESplitAxis m_axis = ESplitAxis::Horizontal;
    float m_ratio = 0.5f;
    TerminalPaneId m_pane_id = 0u;
    std::unique_ptr<SplitLayoutNode> m_first {};
    std::unique_ptr<SplitLayoutNode> m_second {};

    bool isLeaf() const noexcept { return not m_first and not m_second; }
};

struct ConsoleNodeView
{
    ConsoleNodeId m_id = 0u;
    std::string m_address {};
    lcf::console::Console * m_console_p = nullptr;
    ConsoleProcessStatus m_process_status {};
    std::vector<ConsoleNodeView> m_children {};
};

struct TerminalPaneView
{
    TerminalPaneId m_id = 0u;
    const TerminalEmulator * m_emulator_p = nullptr;
    TerminalStatus m_status {};
};

struct TerminalTabView
{
    TerminalTabId m_id = 0u;
    std::string m_title {};
    TerminalPaneId m_active_pane_id = 0u;
    std::size_t m_pane_count = 0u;
    const SplitLayoutNode * m_layout_p = nullptr;
};

struct WorkspaceRenderView
{
    const ConsoleNodeView * m_console_root_p = nullptr;
    std::vector<TerminalTabView> m_terminal_tabs {};
    TerminalTabId m_active_terminal_tab_id = 0u;
    std::vector<TerminalPaneView> m_terminal_panes {};

    const TerminalPaneView * findPane(TerminalPaneId id) const noexcept
    {
        for (const TerminalPaneView & pane : m_terminal_panes) {
            if (pane.m_id == id) { return &pane; }
        }
        return nullptr;
    }
};

struct ConsoleInputActions
{
    bool m_clear_output = false;
    bool m_trigger_interrupt = false;
    std::optional<bool> m_mirror_host_output {};
    std::optional<std::string> m_submit_line {};
    std::optional<GridDimensions> m_grid_resize {};
};

struct TerminalInputActions
{
    bool m_start_default_shell = false;
    bool m_stop = false;
    bool m_clear_screen = false;
    std::optional<lcf::vterm::TerminalSize> m_resize {};
    std::optional<bool> m_focus_changed {};
    std::vector<lcf::vterm::KeyEvent> m_keys {};
    std::string m_text {};
    std::optional<std::string> m_paste {};
    std::vector<lcf::vterm::MouseEvent> m_mouse_events {};
};

struct TargetedConsoleAction
{
    ConsoleNodeId m_node_id = 0u;
    ConsoleInputActions m_input {};
    int m_fission_count = 0;
    bool m_close_node = false;
};

struct TargetedTerminalAction
{
    TerminalPaneId m_pane_id = 0u;
    TerminalInputActions m_input {};
};

struct SplitPaneRequest
{
    TerminalTabId m_tab_id = 0u;
    TerminalPaneId m_pane_id = 0u;
    ESplitAxis m_axis = ESplitAxis::Horizontal;
};

struct ClosePaneRequest
{
    TerminalTabId m_tab_id = 0u;
    TerminalPaneId m_pane_id = 0u;
};

struct FocusPaneRequest
{
    TerminalTabId m_tab_id = 0u;
    TerminalPaneId m_pane_id = 0u;
};

struct ResizeSplitRequest
{
    TerminalTabId m_tab_id = 0u;
    SplitNodeId m_split_id = 0u;
    float m_ratio = 0.5f;
};

// Pure UI intent bundle returned each frame. Layer 3 never touches lcf::pty, lcf::cli, or app pipelines directly.
struct UiActions
{
    bool m_toggle_detach = false;
    bool m_close_overlay = false;
    bool m_log_info = false;
    bool m_log_warn = false;
    bool m_log_error = false;
    bool m_log_rainbow = false;
    bool m_stop_console_pty = false;
    bool m_kill_console_pty = false;
    bool m_attach_python = false;
    bool m_open_terminal_shell = false;
    std::optional<std::string> m_run_shell_command {};
    bool m_new_terminal_tab = false;
    std::optional<TerminalTabId> m_duplicate_terminal_tab {};
    std::optional<TerminalTabId> m_close_terminal_tab {};
    std::optional<TerminalTabId> m_select_terminal_tab {};
    bool m_duplicate_terminal_window = false;
    std::optional<SplitPaneRequest> m_split_pane {};
    std::optional<ClosePaneRequest> m_close_pane {};
    std::optional<FocusPaneRequest> m_focus_pane {};
    std::optional<ResizeSplitRequest> m_resize_split {};
    std::vector<TargetedConsoleAction> m_console_actions {};
    std::vector<TargetedTerminalAction> m_terminal_actions {};

    TargetedConsoleAction & consoleActionFor(ConsoleNodeId id)
    {
        for (TargetedConsoleAction & entry : m_console_actions) {
            if (entry.m_node_id == id) { return entry; }
        }
        return m_console_actions.emplace_back(TargetedConsoleAction {.m_node_id = id});
    }

    TargetedTerminalAction & terminalActionFor(TerminalPaneId id)
    {
        for (TargetedTerminalAction & entry : m_terminal_actions) {
            if (entry.m_pane_id == id) { return entry; }
        }
        return m_terminal_actions.emplace_back(TargetedTerminalAction {.m_pane_id = id});
    }
};

} // namespace lcf::console_app
