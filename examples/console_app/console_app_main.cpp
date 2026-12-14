#include "commands/app_commands.h"
#include "pty/pty_runner.h"
#include "terminal/terminal_session.h"
#include "ui/ui_backend.h"

#include <cli/cli.h>
#include <console/Console.h>
#include <log/log.h>
#include <vterm/VirtualTerminal.h>
#include <window/Display.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <format>
#include <iostream>
#include <memory>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace lcf::console_app {

namespace cli = lcf::cli;
namespace con = lcf::console;
namespace log = lcf::log;
namespace pty = lcf::pty;
namespace vt = lcf::vterm;
namespace win = lcf::win;

namespace {

struct LaunchConfig
{
    std::string m_title = "lcf::console_app (~ Console / F11 Fullscreen)";
    std::optional<std::uint32_t> m_width {};
    std::optional<std::uint32_t> m_height {};
    std::optional<std::string> m_terminal_cmd {};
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

static_assert(con::wakeable_c<WakeSignal>);
static_assert(pty::wakeable_c<win::Display>);
static_assert(vt::wakeable_c<win::Display>);

bool read_buffer_contains(const con::ReadBuffer & buffer, std::string_view needle)
{
    for (const con::StyledLine & line : buffer) {
        std::string text;
        for (const con::TextSegment & segment : line.getSegments()) { text.append(segment.getText()); }
        if (text.find(needle) != std::string::npos) { return true; }
    }
    return false;
}

struct WindowHost
{
    static WindowHost create(win::Display & display, UiBackend & ui_backend, const win::WindowOptions & options)
    {
        auto expected = display.createWindow(options);
        if (not expected) { return {}; }
        WindowHost host {.m_window = std::move(*expected)};
        const auto snap = host.m_window.getStateSnapshot();
        host.m_surface = ui_backend.createSurface(
            host.m_window.getNativeHandle(), snap.getPixelSize(), snap.getScale().getX());
        if (not host.m_surface) { host.destroy(); }
        return host;
    }

    bool isValid() const noexcept { return static_cast<bool>(m_window) and static_cast<bool>(m_surface); }

    void destroy()
    {
        m_surface.reset();
        if (m_window) { m_window.destroy(); }
    }

    void feedEvent(const win::Event & event) const
    {
        m_surface->feedEvent(event, m_window.getStateSnapshot().getScale().getX());
    }

    win::Window m_window {};
    std::unique_ptr<UiSurface> m_surface {};
};

class ConsoleAppSession
{
public:
    explicit ConsoleAppSession(LaunchConfig config) : m_config(std::move(config)) {}

    bool init()
    {
        m_ui_backend = make_default_ui_backend();
        if (not m_ui_backend) {
            log::error("Failed to create UI backend.");
            return false;
        }

        auto expected_display = win::make_display(win::DisplayOptions {}.setMaxWindows(4).setEventQueueCapacity(512));
        if (not expected_display) {
            log::error("make_display failed: {}", expected_display.error().message());
            return false;
        }
        m_display = std::move(*expected_display);

        con::ConsoleOptions console_options;
        console_options.addRedirectStreams(con::StandardStreamFlags::eAll)
            .setWakeTarget(con::WakeTargetKind::eOutput, m_display)
            .setWakeTarget(con::WakeTargetKind::eInput, m_input_wake);
        if (m_config.m_smoke_mode) {
            console_options.addFlags(con::ConsoleFlags::eNoHostOutput | con::ConsoleFlags::eNoHostInput);
        }

        auto expected_console = con::make_console(console_options);
        if (not expected_console) {
            log::error("make_console failed: {}", expected_console.error().message());
            return false;
        }
        m_console = std::move(*expected_console);

        if (not m_pty_runner.init(m_console, m_display)) {
            return false;
        }
        if (not m_terminal_session.init(m_display)) {
            return false;
        }

        CommandCallbacks callbacks {
            .m_request_quit = [this] {
                m_running.store(false, std::memory_order_release);
                m_display.wake();
            },
            .m_run_progress = [this](int steps, int delay_ms) {
                this->runProgressDemo(steps, delay_ms);
            },
            .m_is_pty_running = [this] { return m_pty_runner.isRunning(); },
            .m_run_shell = [this](std::string_view cmd) { m_pty_runner.runShellCommand(cmd); },
            .m_attach_process = [this](std::string_view program, std::span<const std::string> args, std::string_view label) {
                m_pty_runner.attachProcess(program, args, label);
            },
            .m_detach_pty = [this] { m_pty_runner.detach(); },
            .m_send_pty_eof = [this] { (void)m_pty_runner.sendEof(); },
            .m_send_pty_line = [this](std::string_view line) { (void)m_pty_runner.writeLine(line); },
            .m_set_cwd = [this](std::string_view path) {
                auto result = m_pty_runner.setWorkingDirectory(path);
                if (result) { m_terminal_session.setWorkingDirectory(*result); }
                return result;
            },
            .m_get_cwd = [this] { return m_pty_runner.getWorkingDirectory(); },
        };
        m_commands.init(m_console, std::move(callbacks));

        m_console.setCompletionProvider([this](con::CompletionContext ctx) {
            return m_commands.completeInput(m_console, ctx);
        });
        m_console.setInterruptCallback([this] {
            if (m_pty_runner.isRunning()) {
                (void)m_pty_runner.sendInterrupt();
                return;
            }
            m_interrupted.store(true, std::memory_order_release);
        });

        win::WindowOptions win_opts;
        win_opts.setTitle(m_config.m_title);
        if (m_config.m_width and m_config.m_height) {
            win_opts.setLogicalSize({*m_config.m_width, *m_config.m_height});
        } else {
            win_opts.setSizeRatio(0.65f, 0.65f);
        }
        if (m_config.m_smoke_mode) {
            win_opts.addFlags(win::WindowFlags::eHidden);
        }

        m_main = WindowHost::create(m_display, *m_ui_backend, win_opts);
        if (not m_main.isValid()) {
            log::error("Failed to initialize main window or UI surface.");
            return false;
        }
        if (not m_config.m_smoke_mode and m_config.m_terminal_cmd.has_value()) {
            m_terminal_session.startShellCommand(*m_config.m_terminal_cmd);
            m_main.m_surface->selectTerminalTab(true);
        }
        return true;
    }

    int run()
    {
        if (m_config.m_smoke_mode) { return this->runSmoke(); }

        std::thread io_thread([this] {
            while (not m_console.isStopRequested()) {
                m_console.drainReadyIo();
                if (m_console.canWait()) { m_console.wait(); }
            }
            m_console.drainReadyIo();
        });

        std::thread cli_thread([this] {
            log::info("lcf::console_app ready. Type '/help', '!git status', or '/attach python -i'.");
            while (m_running.load(std::memory_order_acquire)) {
                while (auto line = m_console.tryPopSubmittedLine()) {
                    if (not m_commands.executeLine(*line)) { return; }
                }
                if (not m_running.load(std::memory_order_acquire)) { break; }
                m_input_wake.wait();
            }
        });

        auto last_frame = std::chrono::steady_clock::now();
        while (m_running.load(std::memory_order_acquire)) {
            this->processWindowEvents();
            if (not m_running.load(std::memory_order_acquire)) { break; }

            const auto now = std::chrono::steady_clock::now();
            const float dt = std::chrono::duration<float>(now - std::exchange(last_frame, now)).count();
            const PtyViewStatus pty_status = m_pty_runner.getStatus();

            bool want_toggle_detach = false;
            const auto main_actions = m_main.m_surface->renderMainWindow(
                m_main.m_window.getStateSnapshot(), dt, m_console, pty_status, m_terminal_session,
                m_detached.isValid(), m_show_overlay_console);
            this->handleMainActions(main_actions, want_toggle_detach);

            if (m_detached.isValid()) {
                const auto detached_actions = m_detached.m_surface->renderDetachedConsole(
                    m_detached.m_window.getStateSnapshot(), dt, m_console, pty_status, m_terminal_session);
                this->handleDetachedActions(detached_actions, want_toggle_detach);
            }
            if (want_toggle_detach) { this->toggleDetachedConsole(); }
        }

        m_terminal_session.shutdown();
        m_pty_runner.shutdown();
        m_detached.destroy();
        m_main.destroy();
        m_running.store(false, std::memory_order_release);
        m_input_wake.wake();
        cli_thread.join();
        m_console.requestStop();
        io_thread.join();
        m_console.detachStandardStreams();
        return 0;
    }
private:
    int runSmoke()
    {
        (void)m_display.dispatchOsEvents();
        m_console.setInputText("/lo");
        const auto comp = m_console.queryCompletions();
        const bool comp_ok = not comp.getCandidates().empty()
            and comp.getCandidates().front().getLabel() == "/log";

        m_console.setInputText("!gi");
        const auto bang_comp = m_console.queryCompletions();
        const bool bang_comp_ok = not bang_comp.getCandidates().empty()
            and bang_comp.getCandidates().front().getLabel().starts_with("!git");

        const bool cmd_ok = m_commands.executeLine("/log info Smoke check via lcf::cli");
        const bool pty_cmd_ok = m_commands.executeLine("!echo CONSOLE_APP_PTY_SMOKE_OK");
        const bool pty_finished = m_pty_runner.waitForIdle(std::chrono::seconds(5));
        const auto pty_exit = m_pty_runner.getLastExitStatus();

        m_console.drainReadyIo();
        con::ReadBuffer lines;
        (void)lines.reserve(m_console.getReadBufferCapacity());
        (void)m_console.readLines(lines);
        const bool pty_output_ok = read_buffer_contains(lines, "CONSOLE_APP_PTY_SMOKE_OK");

        m_terminal_session.startShellCommand("echo CONSOLE_APP_VTERM_SMOKE_OK", "smoke");
        const bool vterm_finished = m_terminal_session.waitForIdle(std::chrono::seconds(5));
        const TerminalViewStatus vterm_status = m_terminal_session.getStatus();
        vt::ScreenBuffer vterm_screen;
        (void)vterm_screen.reserve(m_terminal_session.getScreenBufferCapacity());
        (void)m_terminal_session.readScreen(vterm_screen);
        std::pmr::string vterm_text;
        if (vterm_screen.getRows() > 0u and vterm_screen.getCols() > 0u) {
            (void)vterm_screen.extractText(
                {0u, 0u},
                {static_cast<std::uint16_t>(vterm_screen.getRows() - 1u), static_cast<std::uint16_t>(vterm_screen.getCols() - 1u)},
                vterm_text);
        }
        const bool vterm_output_ok = vterm_text.find("CONSOLE_APP_VTERM_SMOKE_OK") != std::pmr::string::npos;
        const bool vterm_exit_ok = vterm_status.m_last_exit.has_value() and vterm_status.m_last_exit->getCode() == 0;

        m_terminal_session.shutdown();
        m_pty_runner.shutdown();
        m_main.destroy();
        m_console.detachStandardStreams();

        const bool all_ok = comp_ok and bang_comp_ok and cmd_ok and pty_cmd_ok and
            pty_finished and pty_exit.has_value() and pty_exit->getCode() == 0 and pty_output_ok and
            vterm_finished and vterm_exit_ok and vterm_output_ok;
        if (not all_ok) {
            std::cerr << std::format(
                "Smoke verification failed (comp={}, bang={}, cmd={}, pty_cmd={}, finished={}, exit={}, output={}, vterm_fin={}, vterm_exit={}, vterm_out={}).\n",
                comp_ok, bang_comp_ok, cmd_ok, pty_cmd_ok, pty_finished,
                pty_exit.has_value() ? pty_exit->getCode() : -1, pty_output_ok,
                vterm_finished, vterm_status.m_last_exit.has_value() ? vterm_status.m_last_exit->getCode() : -1, vterm_output_ok);
            return 1;
        }
        std::cout << "console_app smoke test succeeded (including lcf::pty and lcf::vterm end-to-end checks).\n";
        return 0;
    }

    void handleMainActions(const MainHostActions & actions, bool & want_toggle_detach)
    {
        if (actions.m_log_info) { log::info("Button clicked from GUI host!"); }
        if (actions.m_log_warn) { log::warn("Sample warning via lcf::log"); }
        if (actions.m_log_error) { log::error("Sample error via lcf::log"); }
        if (actions.m_log_rainbow) { log::info<log::rainbow>("Logger TrueColor gradient via lcf::log."); }
        if (actions.m_request_close_overlay) { m_show_overlay_console = false; }
        if (actions.m_run_shell_command.has_value()) { m_pty_runner.runShellCommand(*actions.m_run_shell_command); }
        if (actions.m_attach_python) {
            const std::array<std::string, 1> args {{"-i"}};
            m_pty_runner.attachProcess("python", args, "python -i");
        }
        if (actions.m_stop_pty) { (void)m_pty_runner.sendInterrupt(); }
        if (actions.m_kill_pty) { m_pty_runner.detach(); }
        if (actions.m_pty_resize.has_value()) { m_pty_runner.resize(*actions.m_pty_resize); }
        if (actions.m_open_terminal_shell or actions.m_open_terminal_agy) {
            m_show_overlay_console = true;
            if (actions.m_open_terminal_agy) { m_terminal_session.startAgy(); }
            else { m_terminal_session.startDefaultShell(); }
            UiSurface * target = m_detached.isValid() ? m_detached.m_surface.get() : m_main.m_surface.get();
            if (target) { target->selectTerminalTab(true); }
        }
        want_toggle_detach |= actions.m_request_toggle_detach;
    }

    void handleDetachedActions(const DetachedConsoleActions & actions, bool & want_toggle_detach)
    {
        if (actions.m_stop_pty) { (void)m_pty_runner.sendInterrupt(); }
        if (actions.m_kill_pty) { m_pty_runner.detach(); }
        if (actions.m_pty_resize.has_value()) { m_pty_runner.resize(*actions.m_pty_resize); }
        want_toggle_detach |= actions.m_request_toggle_detach;
    }

    void runProgressDemo(int steps, int delay_ms)
    {
        m_interrupted.store(false, std::memory_order_release);
        (void)m_console.setInputPrompt("busy> ");
        bool cancelled = false;
        for (int i = 0; i <= steps; ++i) {
            if (m_interrupted.load(std::memory_order_acquire) or not m_running.load(std::memory_order_acquire)) {
                cancelled = true;
                break;
            }
            const int pct = (i * 100) / steps;
            const auto filled = static_cast<std::size_t>(pct / 5);
            std::cout << std::format("\r\x1b[33mWorking: [{:<20}] {:3d}%\x1b[0m", std::string(filled, '#'), pct) << std::flush;
            if (delay_ms > 0) { std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms)); }
        }
        std::cout << '\n' << std::flush;
        (void)m_console.setInputPrompt("> ");
        if (cancelled) { log::warn("Progress interrupted."); }
        else { log::info("Progress complete."); }
    }

    WindowHost * hostForWindow(win::WindowId id) noexcept
    {
        if (id == m_main.m_window.getId()) { return &m_main; }
        if (m_detached.isValid() and id == m_detached.m_window.getId()) { return &m_detached; }
        return nullptr;
    }

    void toggleDetachedConsole()
    {
        if (m_detached.isValid()) {
            m_detached.destroy();
            m_show_overlay_console = true;
            return;
        }
        m_detached = WindowHost::create(
            m_display, *m_ui_backend,
            win::WindowOptions {}.setTitle("lcf::console_app (Detached)").setLogicalSize({760u, 480u}));
    }

    void processWindowEvents()
    {
        (void)m_display.dispatchOsEvents();
        std::array<win::Event, 128> batch {};
        bool want_close_detached = false;
        for (const auto & event : m_display.drainEvents(batch)) {
            WindowHost * host_p = this->hostForWindow(event.getWindowId());
            if (not host_p) { continue; }
            host_p->feedEvent(event);
            const bool is_main = (host_p == &m_main);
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
                        const auto mode = m_main.m_window.isFullscreen() ? win::WindowMode::eWindowed : win::WindowMode::eBorderlessFullscreen;
                        m_main.m_window.setWindowMode(mode);
                    } else if (payload.getKey() == win::KeyCode::eGrave) {
                        if (win::has_flags(payload.getMods(), win::KeyModFlags::eControl)
                            or not m_main.m_surface->wantsTextInput()) {
                            m_show_overlay_console = not m_show_overlay_console;
                        }
                    }
                }
            }, event.getPayload());
        }
        if (want_close_detached) {
            m_detached.destroy();
            m_show_overlay_console = true;
        }
    }
private:
    LaunchConfig m_config {};
    std::unique_ptr<UiBackend> m_ui_backend {};
    win::Display m_display {};
    WakeSignal m_input_wake {};
    con::Console m_console {};
    PtyRunner m_pty_runner {};
    TerminalSession m_terminal_session {};
    AppCommands m_commands {};
    WindowHost m_main {};
    WindowHost m_detached {};
    std::atomic<bool> m_running {true};
    std::atomic<bool> m_interrupted {false};
    bool m_show_overlay_console = true;
};

} // namespace

} // namespace lcf::console_app

int main(int argc, char ** argv)
{
    namespace cli = lcf::cli;
    namespace log = lcf::log;

    lcf::console_app::LaunchConfig config {};
    cli::CommandRegistry launch_registry {
        cli::RegistryOptions {}
            .setName("lcf_example_console_app")
            .setDescription("Cross-library developer console app (lcf::console + lcf::cli + lcf::log + lcf::pty + lcf::vterm + lcf::win).")};
    cli::Command launch_root = launch_registry.root();
    launch_root.addFlag("--smoke", config.m_smoke_mode, "Run headless initialization smoke check and exit");
    launch_root.addOption("--title", config.m_title, "Main window title");
    launch_root.addOption("--width", config.m_width, "Initial logical window width");
    launch_root.addOption("--height", config.m_height, "Initial logical window height");
    launch_root.addOption("--terminal-cmd", config.m_terminal_cmd, "Open Terminal tab and run a shell command on startup");

    const auto parsed = cli::utils::parse_argv(launch_registry, argc, argv);
    if (not parsed) {
        std::cerr << std::format("Argument error: {}\n", parsed.error().getMessage());
        return 1;
    }
    if (parsed->isHelpRequested()) {
        std::cout << parsed->getHelpText();
        return 0;
    }

    log::LogOptions log_options;
    log_options.setLoggerName("app")
        .setLevel(log::Level::eTrace)
        .setDispatchMode(log::DispatchMode::eSync)
        .setConsoleOptions(log::ConsoleSinkOptions {}.setColorMode(log::ColorMode::eAlways));
    auto log_guard = log::configure(log_options);
    if (not log_guard) {
        std::cerr << std::format("log::configure failed: {}\n", log_guard.error().message());
        return 1;
    }

    lcf::console_app::ConsoleAppSession session {std::move(config)};
    return session.init() ? session.run() : 1;
}
