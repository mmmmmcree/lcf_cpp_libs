#pragma once

#include "app/console_pty_pipeline.h"
#include "app/input_router.h"
#include "app/terminal_pipeline.h"
#include "app/workspace_state.h"
#include "console/console_host.h"
#include "ui/ui_surface.h"

#include <window/Display.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace lcf::console_app {

struct LaunchConfig
{
    std::string m_title = "lcf::console_app (~ Console / F11 Fullscreen)";
    std::optional<std::uint32_t> m_width {};
    std::optional<std::uint32_t> m_height {};
    std::optional<std::string> m_terminal_command {};
    bool m_smoke_mode = false;
};

struct WakeSignal
{
    void wake() noexcept
    {
        m_notified.store(true, std::memory_order_release);
        m_notified.notify_one();
    }

    void wait() noexcept
    {
        while (not m_notified.exchange(false, std::memory_order_acq_rel)) {
            m_notified.wait(false, std::memory_order_acquire);
        }
    }

    std::atomic<bool> m_notified {false};
};

struct WindowHost
{
    static WindowHost create(lcf::win::Display & display, const lcf::win::WindowOptions & options);
    bool isValid() const noexcept { return static_cast<bool>(m_window) and static_cast<bool>(m_surface); }
    void destroy();
    void feedEvent(const lcf::win::Event & event) const;

    lcf::win::Window m_window {};
    std::unique_ptr<UiSurface> m_surface {};
};

// Layer 2 composition root: owns all Layer 1 modules, both pipelines, InputRouter, and OS windows.
class AppSession
{
public:
    explicit AppSession(LaunchConfig config) : m_config(std::move(config)) {}
    AppSession(const AppSession &) = delete;
    AppSession & operator=(const AppSession &) = delete;

    bool init();
    int run();
private:
    friend int run_smoke_test(AppSession & session);

    void shutdownSubsystems();
    void handleUiActions(const UiActions & actions, bool & want_toggle_detach);
    void runProgressDemo(int steps, int delay_ms);
    WindowHost * hostForWindow(lcf::win::WindowId id) noexcept;
    void toggleDetachedConsole();
    void processWindowEvents();
private:
    LaunchConfig m_config {};
    lcf::win::Display m_display {};
    WakeSignal m_cli_wake_signal {};
    WorkspaceState m_workspace {};
    ConsoleHost m_console_host {};
    ConsolePtyPipeline m_console_pty_pipeline {};
    TerminalPipeline m_terminal_pipeline {};
    InputRouter m_input_router {};
    WindowHost m_main_host {};
    WindowHost m_detached_host {};
    std::atomic<bool> m_running {true};
    std::atomic<bool> m_progress_interrupted {false};
    bool m_show_overlay_console = true;
};

} // namespace lcf::console_app
