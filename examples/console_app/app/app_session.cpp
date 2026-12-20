#include "app/app_session.h"

#include "app/smoke_test.h"

#include <log/log.h>
#include <vterm/VirtualTerminal.h>

#include <array>
#include <chrono>
#include <format>
#include <iostream>
#include <thread>
#include <utility>
#include <variant>

namespace lcf::console_app {

namespace con = lcf::console;
namespace log = lcf::log;
namespace pty = lcf::pty;
namespace vt = lcf::vterm;
namespace win = lcf::win;

static_assert(con::wakeable_c<WakeSignal>);
static_assert(pty::wakeable_c<win::Display>);
static_assert(vt::wakeable_c<win::Display>);

WindowHost WindowHost::create(win::Display & display, const win::WindowOptions & options)
{
    auto expected = display.createWindow(options);
    if (not expected) { return {}; }
    WindowHost host {.m_window = std::move(*expected)};
    const auto snap = host.m_window.getStateSnapshot();
    host.m_surface = make_ui_surface(host.m_window.getNativeHandle(), snap.getPixelSize(), snap.getContentScale().getX());
    if (not host.m_surface) { host.destroy(); }
    return host;
}

void WindowHost::destroy()
{
    m_surface.reset();
    if (m_window) { m_window.destroy(); }
}

void WindowHost::feedEvent(const win::Event & event) const
{
    m_surface->feedEvent(event, m_window.getStateSnapshot().getContentScale().getX());
}

bool AppSession::init()
{
    auto expected_display = win::make_display(win::DisplayOptions {}.setMaxWindows(4).setEventQueueCapacity(512));
    if (not expected_display) {
        log::error("make_display failed: {}", expected_display.error().message());
        return false;
    }
    m_display = std::move(*expected_display);

    ConsoleHostOptions console_options {
        .m_redirect_streams = con::StandardStreamFlags::eAll,
        .m_output_wake_target = m_display,
        .m_input_wake_target = m_cli_wake_signal,
        .m_start_io_thread = not m_config.m_smoke_mode,
    };
    if (m_config.m_smoke_mode) {
        console_options.m_flags = con::ConsoleFlags::eNoHostOutput | con::ConsoleFlags::eNoHostInput;
    }

    const auto console_result = m_console_host.init(console_options);
    if (not console_result) {
        log::error("make_console failed: {}", console_result.error().message());
        return false;
    }

    con::Console & console = m_console_host.getConsole();
    if (not m_console_pty_pipeline.init(console, m_workspace, m_display)) { return false; }
    if (not m_terminal_pipeline.init(m_workspace, m_display, m_display)) { return false; }

    m_input_router.init(InputRouterHost {
        .m_console = console,
        .m_console_pty = m_console_pty_pipeline,
        .m_workspace = m_workspace,
        .m_on_workspace_changed = [this] { m_display.wake(); },
        .m_on_quit_requested = [this] {
            m_running.store(false, std::memory_order_release);
            m_display.wake();
        },
        .m_on_run_progress = [this](int steps, int delay_ms) { this->runProgressDemo(steps, delay_ms); },
    });

    console.setCompletionProvider([this](con::CompletionContext ctx) {
        return m_input_router.completeInput(m_console_host.getConsole(), ctx);
    });
    console.setInterruptCallback([this] {
        if (m_console_pty_pipeline.isRunning()) {
            (void)m_console_pty_pipeline.sendInterrupt();
            return;
        }
        m_progress_interrupted.store(true, std::memory_order_release);
    });

    win::WindowOptions win_opts;
    win_opts.setTitle(m_config.m_title);
    if (m_config.m_width and m_config.m_height) {
        win_opts.setLogicalSize({*m_config.m_width, *m_config.m_height});
    } else {
        win_opts.setSizeRatio(0.65f, 0.65f);
    }
    if (m_config.m_smoke_mode) { win_opts.addFlags(win::WindowFlags::eHidden); }

    m_main_host = WindowHost::create(m_display, win_opts);
    if (not m_main_host.isValid()) {
        log::error("Failed to initialize main window or UI surface.");
        return false;
    }
    if (not m_config.m_smoke_mode and m_config.m_terminal_command.has_value()) {
        m_terminal_pipeline.startShellCommand(*m_config.m_terminal_command);
        m_main_host.m_surface->selectTerminalTab(true);
    }
    return true;
}

int AppSession::run()
{
    if (m_config.m_smoke_mode) { return run_smoke_test(*this); }

    std::thread cli_thread([this] {
        con::Console & console = m_console_host.getConsole();
        log::info("lcf::console_app ready. Type '/help', '!git status', or '/attach python -i'.");
        while (m_running.load(std::memory_order_acquire)) {
            while (auto line = console.tryPopSubmittedLine()) {
                if (not m_input_router.executeLine(*line)) { return; }
            }
            if (not m_running.load(std::memory_order_acquire)) { break; }
            m_cli_wake_signal.wait();
        }
    });

    auto last_frame = std::chrono::steady_clock::now();
    while (m_running.load(std::memory_order_acquire)) {
        this->processWindowEvents();
        if (not m_running.load(std::memory_order_acquire)) { break; }

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - std::exchange(last_frame, now)).count();
        const ConsoleProcessStatus console_pty_status = m_console_pty_pipeline.getViewStatus();
        const TerminalStatus terminal_status = m_terminal_pipeline.getViewStatus();
        con::Console & console = m_console_host.getConsole();

        bool want_toggle_detach = false;
        auto main_window_ui_actions = m_main_host.m_surface->renderMainWindow(
            m_main_host.m_window.getStateSnapshot(), dt, console, console_pty_status,
            m_terminal_pipeline.getEmulator(), terminal_status, m_detached_host.isValid(), m_show_overlay_console);
        this->handleUiActions(main_window_ui_actions, want_toggle_detach);
        if (m_detached_host.isValid()) {
            auto detached_window_ui_actions = m_detached_host.m_surface->renderDetachedConsole(
                m_detached_host.m_window.getStateSnapshot(), dt, console, console_pty_status,
                m_terminal_pipeline.getEmulator(), terminal_status);
            this->handleUiActions(detached_window_ui_actions, want_toggle_detach);
        }
        if (want_toggle_detach) { this->toggleDetachedConsole(); }
    }

    m_running.store(false, std::memory_order_release);
    m_cli_wake_signal.wake();
    cli_thread.join();
    this->shutdownSubsystems();
    return 0;
}

void AppSession::shutdownSubsystems()
{
    m_terminal_pipeline.shutdown();
    m_console_pty_pipeline.shutdown();
    m_detached_host.destroy();
    m_main_host.destroy();
    m_console_host.shutdown();
}

void AppSession::handleUiActions(const UiActions & actions, bool & want_toggle_detach)
{
    if (actions.m_log_info) { log::info("Button clicked from GUI host!"); }
    if (actions.m_log_warn) { log::warn("Sample warning via lcf::log"); }
    if (actions.m_log_error) { log::error("Sample error via lcf::log"); }
    if (actions.m_log_rainbow) { log::info<log::rainbow>("Logger TrueColor gradient via lcf::log."); }
    if (actions.m_close_overlay) { m_show_overlay_console = false; }
    if (actions.m_run_shell_command.has_value()) { m_console_pty_pipeline.runShellCommand(*actions.m_run_shell_command); }
    if (actions.m_attach_python) {
        const std::array<std::string, 1> args {{"-i"}};
        m_console_pty_pipeline.attachProcess("python", args, "python -i");
    }
    if (actions.m_stop_console_pty) { (void)m_console_pty_pipeline.sendInterrupt(); }
    if (actions.m_kill_console_pty) { m_console_pty_pipeline.detach(); }

    con::Console & console = m_console_host.getConsole();
    if (actions.m_console.m_clear_output) { console.clear(con::ConsoleClearFlags::eOutput); }
    if (actions.m_console.m_mirror_host_output.has_value()) {
        if (*actions.m_console.m_mirror_host_output) { console.removeFlags(con::ConsoleFlags::eNoHostOutput); }
        else { console.addFlags(con::ConsoleFlags::eNoHostOutput); }
    }
    if (actions.m_console.m_trigger_interrupt) { console.triggerInterrupt(); }
    if (actions.m_console.m_submit_line.has_value()) {
        console.setInputText(*actions.m_console.m_submit_line);
        console.applyAction(con::EditAction::eSubmit);
    }
    if (actions.m_console.m_grid_resize.has_value()) { m_console_pty_pipeline.resize(*actions.m_console.m_grid_resize); }

    TerminalInputActions terminal_actions = actions.m_terminal;
    if (actions.m_open_terminal_shell) {
        m_show_overlay_console = true;
        terminal_actions.m_start_default_shell = true;
        UiSurface * target_p = m_main_host.m_surface.get();
        if (m_detached_host.isValid()) { target_p = m_detached_host.m_surface.get(); }
        if (target_p) { target_p->selectTerminalTab(true); }
    }
    m_terminal_pipeline.applyInputActions(terminal_actions);

    want_toggle_detach |= actions.m_toggle_detach;
}

void AppSession::runProgressDemo(int steps, int delay_ms)
{
    con::Console & console = m_console_host.getConsole();
    m_progress_interrupted.store(false, std::memory_order_release);
    (void)console.setInputPrompt("busy> ");
    bool cancelled = false;
    for (int i = 0; i <= steps; ++i) {
        if (m_progress_interrupted.load(std::memory_order_acquire) or not m_running.load(std::memory_order_acquire)) {
            cancelled = true;
            break;
        }
        const int pct = (i * 100) / steps;
        const auto filled = static_cast<std::size_t>(pct / 5);
        std::cout << std::format("\r\x1b[33mWorking: [{:<20}] {:3d}%\x1b[0m", std::string(filled, '#'), pct) << std::flush;
        if (delay_ms > 0) { std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms)); }
    }
    std::cout << '\n' << std::flush;
    (void)console.setInputPrompt("> ");
    if (cancelled) { log::warn("Progress interrupted."); }
    else { log::info("Progress complete."); }
}

WindowHost * AppSession::hostForWindow(win::WindowId id) noexcept
{
    if (id == m_main_host.m_window.getId()) { return &m_main_host; }
    if (m_detached_host.isValid() and id == m_detached_host.m_window.getId()) { return &m_detached_host; }
    return nullptr;
}

void AppSession::toggleDetachedConsole()
{
    if (m_detached_host.isValid()) {
        m_detached_host.destroy();
        m_show_overlay_console = true;
        return;
    }
    m_detached_host = WindowHost::create(
        m_display,
        win::WindowOptions {}.setTitle("lcf::console_app (Detached)").setLogicalSize({760u, 480u}));
}

void AppSession::processWindowEvents()
{
    (void)m_display.dispatchOsEvents();
    std::array<win::Event, 128> batch {};
    bool want_close_detached = false;
    for (const auto & event : m_display.drainEvents(batch)) {
        WindowHost * host_p = this->hostForWindow(event.getWindowId());
        if (not host_p) { continue; }
        host_p->feedEvent(event);
        const bool is_main = (host_p == &m_main_host);
        std::visit([&](const auto & payload) {
            using T = std::decay_t<decltype(payload)>;
            if constexpr (std::is_same_v<T, win::CloseRequestedEvent>) {
                if (is_main) { m_running.store(false, std::memory_order_release); }
                else { want_close_detached = true; }
            } else if constexpr (std::is_same_v<T, win::ResizeEvent>) {
                host_p->m_surface->resize(payload.getPixelSize());
            } else if constexpr (std::is_same_v<T, win::KeyPressedEvent>) {
                if (not is_main) { return; }
                if (payload.getKey() == win::KeyCode::eF11) {
                    win::WindowMode mode = win::WindowMode::eFullscreen;
                    if (m_main_host.m_window.getStateSnapshot().isFullscreen()) { mode = win::WindowMode::eWindowed; }
                    m_main_host.m_window.setMode(mode);
                } else if (payload.getKey() == win::KeyCode::eGrave) {
                    if (win::utils::has_flags(payload.getModifiers(), win::KeyModifierFlags::eControl)
                        or not m_main_host.m_surface->wantsTextInput()) {
                        m_show_overlay_console = not m_show_overlay_console;
                    }
                }
            }
        }, event.getPayload());
    }
    if (want_close_detached) {
        m_detached_host.destroy();
        m_show_overlay_console = true;
    }
}

} // namespace lcf::console_app
