#pragma once

#include "pty/pty_runner.h"
#include "terminal/terminal_session.h"

#include <console/Console.h>
#include <pty/declarations/structs.h>
#include <window/Display.h>

#include <memory>
#include <optional>
#include <string>

namespace lcf::console_app {

struct MainHostActions
{
    bool m_request_toggle_detach = false;
    bool m_request_close_overlay = false;
    bool m_log_info = false;
    bool m_log_warn = false;
    bool m_log_error = false;
    bool m_log_rainbow = false;
    bool m_stop_pty = false;
    bool m_kill_pty = false;
    bool m_attach_python = false;
    bool m_open_terminal_shell = false;
    bool m_open_terminal_agy = false;
    std::optional<std::string> m_run_shell_command {};
    std::optional<lcf::pty::TerminalSize> m_pty_resize {};
};

struct DetachedConsoleActions
{
    bool m_request_toggle_detach = false;
    bool m_stop_pty = false;
    bool m_kill_pty = false;
    std::optional<lcf::pty::TerminalSize> m_pty_resize {};
};

class UiSurface
{
public:
    virtual ~UiSurface() noexcept = default;
    virtual void resize(lcf::win::PixelSize pixel_size) = 0;
    virtual void feedEvent(const lcf::win::Event & ev, float dpi_scale) = 0;
    virtual bool wantsTextInput() const noexcept = 0;
    virtual void selectTerminalTab(bool focus_canvas = true) noexcept = 0;
    virtual MainHostActions renderMainWindow(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console, const PtyViewStatus & pty_status,
        TerminalSession & terminal_session,
        bool has_detached_window, bool show_overlay) = 0;
    virtual DetachedConsoleActions renderDetachedConsole(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console, const PtyViewStatus & pty_status,
        TerminalSession & terminal_session) = 0;
};

class UiBackend
{
public:
    virtual ~UiBackend() noexcept = default;
    [[nodiscard]] virtual std::unique_ptr<UiSurface> createSurface(
        const lcf::win::platform::WindowHandle & handle,
        lcf::win::PixelSize pixel_size,
        float dpi_scale) = 0;
};

// Swappable factory point: backed by Dear ImGui today, replaceable by lcf::gui without changing app or command logic.
[[nodiscard]] std::unique_ptr<UiBackend> make_default_ui_backend();

} // namespace lcf::console_app
