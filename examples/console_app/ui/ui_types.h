#pragma once

#include <vterm/VirtualTerminal.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lcf::console_app {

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
    lcf::vterm::TerminalSize m_size {};
    std::optional<int> m_last_exit_code {};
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
    ConsoleInputActions m_console {};
    TerminalInputActions m_terminal {};
};

} // namespace lcf::console_app
