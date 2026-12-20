#pragma once

#include "app/console_tree.h"
#include "app/input_router.h"
#include "app/terminal_workspace.h"
#include "app/workspace_state.h"
#include "pty/pty_poller_host.h"
#include "ui/ui_surface.h"

#include <window/Display.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lcf::console_app {

struct LaunchConfig
{
    std::string m_title = "lcf::console_app (~ Console / F11 Fullscreen)";
    std::optional<std::uint32_t> m_width {};
    std::optional<std::uint32_t> m_height {};
    std::optional<std::string> m_terminal_command {};
    bool m_smoke_mode = false;
    bool m_visible_smoke = false;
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
    WindowKey getKey() const noexcept;
    void destroy();
    void feedEvent(const lcf::win::Event & event) const;

    lcf::win::Window m_window {};
    std::unique_ptr<UiSurface> m_surface {};
};

// Layer 2 composition root: owns PtyPollerHost, recursive ConsoleTree, TerminalWorkspace,
// stateless InputRouter, and all OS windows (main, detached console, duplicated terminal windows).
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
    friend bool pump_gui_frames(AppSession & session, int frame_count);

    struct PendingWorkspaceCommand
    {
        enum class EKind : std::uint8_t { Split, Tab, Window };

        EKind m_kind = EKind::Split;
        std::string m_arg {};
    };

    struct CollectedWindowActions
    {
        WindowKey m_window_key = 0u;
        UiActions m_actions {};
    };

    struct EventBatchEffects
    {
        bool m_close_detached = false;
        std::vector<WindowKey> m_extra_to_close {};
        std::vector<WindowKey> m_duplicate_windows_from {};
    };

    void shutdownSubsystems();
    void queueWorkspaceCommand(PendingWorkspaceCommand::EKind kind, std::string_view arg);
    void drainPendingWorkspaceCommands();
    void executeWorkspaceCommand(const PendingWorkspaceCommand & cmd);
    std::vector<CollectedWindowActions> renderFrame(
        float dt, const ConsoleNodeView & console_root_view, bool allow_vsync = true, bool * out_paced_by_vsync = nullptr);
    void handleUiActions(WindowKey window_key, const UiActions & actions, bool & want_toggle_detach, std::vector<WindowKey> & windows_to_close);
    void applyConsoleActions(const std::vector<TargetedConsoleAction> & console_actions);
    void applyTerminalWorkspaceActions(WindowKey window_key, const UiActions & actions, std::vector<WindowKey> & windows_to_close);
    void runProgressDemo(ConsoleNodeId node_id, int steps, int delay_ms);
    WindowHost * hostForWindow(lcf::win::WindowId id) noexcept;
    WindowHost * hostForKey(WindowKey key) noexcept;
    void selectTabOnWindow(WindowKey window_key, TerminalTabId tab_id, TerminalPaneId pane_id);
    void toggleDetachedConsole();
    WindowKey duplicateTerminalWindow(std::string_view cwd_override = {}, bool hidden = false);
    void closeExtraWindow(WindowKey key);
    void processWindowEvents();
    void handleWindowEvent(WindowHost & host, const lcf::win::Event & event, EventBatchEffects & effects);
    void handleWindowKeyPressed(WindowHost & host, const lcf::win::KeyPressedEvent & key_ev, EventBatchEffects & effects);
    void handleWorkspaceShortcut(WindowHost & host, lcf::win::EKeyCode key, EventBatchEffects & effects);
private:
    LaunchConfig m_config {};
    lcf::win::Display m_display {};
    WakeSignal m_cli_wake_signal {};
    WorkspaceState m_workspace {};
    PtyPollerHost m_pty_poller_host {};
    ConsoleTree m_console_tree {};
    TerminalWorkspace m_terminal_workspace {};
    InputRouter m_input_router {};
    WindowHost m_main_host {};
    WindowHost m_detached_host {};
    std::vector<WindowHost> m_extra_windows {};
    std::uint64_t m_next_window_number = 2u;
    std::mutex m_workspace_cmd_mutex {};
    std::vector<PendingWorkspaceCommand> m_pending_workspace_cmds {};
    std::atomic<bool> m_running {true};
    bool m_show_overlay_console = true;
};

} // namespace lcf::console_app
