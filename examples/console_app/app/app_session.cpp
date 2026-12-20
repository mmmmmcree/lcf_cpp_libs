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

namespace {

void apply_single_console_input(ConsoleNode & node, const ConsoleInputActions & input)
{
    con::Console & console = node.m_console_host.getConsole();
    if (input.m_clear_output) { console.clear(con::EConsoleClearFlags::Output); }
    if (input.m_mirror_host_output.has_value()) {
        if (*input.m_mirror_host_output) { console.removeFlags(con::EConsoleFlags::NoHostOutput); }
        else { console.addFlags(con::EConsoleFlags::NoHostOutput); }
    }
    if (input.m_trigger_interrupt) { console.triggerInterrupt(); }
    if (input.m_submit_line.has_value()) {
        console.setInputText(*input.m_submit_line);
        console.applyAction(con::EEditAction::Submit);
    }
    if (input.m_grid_resize.has_value()) { node.m_console_pty.resize(*input.m_grid_resize); }
}

void emit_progress_text(bool is_root, con::Console & console, std::string_view text)
{
    if (is_root) { std::cout << text << std::flush; }
    else { console.write(con::EStreamKind::Stdout, text); }
}

void emit_progress_summary(bool is_root, con::Console & console, bool cancelled)
{
    if (cancelled) {
        if (is_root) { log::warn("Progress interrupted."); }
        else { console.writeLine(con::EStreamKind::Stderr, "Progress interrupted."); }
        return;
    }
    if (is_root) { log::info("Progress complete."); }
    else { console.writeLine(con::EStreamKind::System, "Progress complete."); }
}

bool is_renderable_snapshot(const win::WindowStateSnapshot & snap) noexcept
{
    return not snap.isMinimized() and not snap.getPixelSize().isEmpty();
}

} // namespace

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

WindowKey WindowHost::getKey() const noexcept
{
    if (not m_window) { return 0u; }
    return static_cast<WindowKey>(std::to_underlying(m_window.getId()));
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
    auto expected_display = win::make_display(win::DisplayOptions {}.setMaxWindows(16).setEventQueueCapacity(1024));
    if (not expected_display) {
        log::error("make_display failed: {}", expected_display.error().message());
        return false;
    }
    m_display = std::move(*expected_display);

    const auto poller_result = m_pty_poller_host.init(64u);
    if (not poller_result) {
        log::error("make_pty_poller failed: {}", poller_result.error().message());
        return false;
    }

    ConsoleTreeOptions tree_options {
        .m_root_redirect_streams = con::EStandardStreamFlags::All,
        .m_root_flags = con::EConsoleFlags::None,
        .m_root_start_io_thread = not m_config.m_smoke_mode,
        .m_output_wake_target = m_display,
        .m_input_wake_target = m_cli_wake_signal,
        .m_pty_wake_target = m_display,
    };
    if (m_config.m_smoke_mode) {
        tree_options.m_root_flags = con::EConsoleFlags::NoHostOutput | con::EConsoleFlags::NoHostInput;
    }
    if (not m_console_tree.init(m_pty_poller_host, tree_options)) { return false; }

    m_terminal_workspace.init(m_pty_poller_host, m_workspace, m_display, m_display);

    m_input_router.init(InputRouterHost {
        .m_console_tree = m_console_tree,
        .m_on_workspace_changed = [this] { m_display.wake(); },
        .m_on_quit_requested = [this] {
            m_running.store(false, std::memory_order_release);
            m_display.wake();
        },
        .m_on_run_progress = [this](ConsoleNodeId node_id, int steps, int delay_ms) {
            this->runProgressDemo(node_id, steps, delay_ms);
        },
        .m_on_split_terminal = [this](std::string_view dir) {
            this->queueWorkspaceCommand(PendingWorkspaceCommand::EKind::Split, dir);
        },
        .m_on_tab_action = [this](std::string_view action) {
            this->queueWorkspaceCommand(PendingWorkspaceCommand::EKind::Tab, action);
        },
        .m_on_window_action = [this](std::string_view action) {
            this->queueWorkspaceCommand(PendingWorkspaceCommand::EKind::Window, action);
        },
    });

    m_console_tree.setCallbacks(
        [this](ConsoleNodeId node_id, const con::Console & console, con::CompletionContext ctx) {
            return m_input_router.completeInput(node_id, console, ctx);
        },
        [this](ConsoleNodeId node_id) {
            const auto node = m_console_tree.acquireNode(node_id);
            if (not node) { return; }
            if (node->m_console_pty.isRunning()) {
                (void)node->m_console_pty.sendInterrupt();
                return;
            }
            node->m_progress_interrupted.store(true, std::memory_order_release);
        });

    win::WindowOptions win_opts;
    win_opts.setTitle(m_config.m_title);
    if (m_config.m_width and m_config.m_height) {
        win_opts.setLogicalSize({*m_config.m_width, *m_config.m_height});
    } else {
        win_opts.setSizeRatio(0.65f, 0.65f);
    }
    if (m_config.m_smoke_mode and not m_config.m_visible_smoke) { win_opts.addFlags(win::EWindowFlags::Hidden); }

    m_main_host = WindowHost::create(m_display, win_opts);
    if (not m_main_host.isValid()) {
        log::error("Failed to initialize main window or UI surface.");
        return false;
    }

    const auto [init_tab_id, init_pane_id] = m_terminal_workspace.createTab(m_main_host.getKey(), {}, false);
    if (init_tab_id == 0u) {
        log::error("Failed to initialize primary terminal tab.");
        return false;
    }
    if (not m_config.m_smoke_mode and m_config.m_terminal_command.has_value()) {
        if (TerminalPipeline * pane_p = m_terminal_workspace.findPane(init_pane_id)) {
            pane_p->startShellCommand(*m_config.m_terminal_command);
        }
        m_main_host.m_surface->selectTerminalTab(init_tab_id, init_pane_id);
    }
    return true;
}

int AppSession::run()
{
    if (m_config.m_smoke_mode) { return run_smoke_test(*this); }

    std::thread cli_thread([this] {
        log::info("lcf::console_app ready. Try '/help', '/fission 2', '[0]/help', '/split right', or '!git status'.");
        while (m_running.load(std::memory_order_acquire)) {
            for (const auto & [node_id, line] : m_console_tree.collectSubmittedLines()) {
                if (not m_input_router.executeLine(node_id, line)) { return; }
            }
            if (not m_running.load(std::memory_order_acquire)) { break; }
            m_cli_wake_signal.wait();
        }
    });

    auto last_frame = std::chrono::steady_clock::now();
    while (m_running.load(std::memory_order_acquire)) {
        this->processWindowEvents();
        if (not m_running.load(std::memory_order_acquire)) { break; }
        this->drainPendingWorkspaceCommands();

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - std::exchange(last_frame, now)).count();

        bool paced_by_vsync = false;
        std::vector<CollectedWindowActions> frame_actions;
        {
            // Lock-free UI render: m_pinned_nodes keeps all Console* pointers alive until after endFrame().
            const ConsoleRenderSnapshot snapshot = m_console_tree.snapshotRenderView();
            if (snapshot.m_root_view.has_value()) {
                frame_actions = this->renderFrame(dt, *snapshot.m_root_view, true, &paced_by_vsync);
            }
        }

        bool want_toggle_detach = false;
        std::vector<WindowKey> windows_to_close;
        for (const auto & [window_key, actions] : frame_actions) {
            this->handleUiActions(window_key, actions, want_toggle_detach, windows_to_close);
        }
        for (const WindowKey key : windows_to_close) { this->closeExtraWindow(key); }
        if (want_toggle_detach) { this->toggleDetachedConsole(); }
        if (not paced_by_vsync) {
            (void)m_display.waitUntil(std::chrono::steady_clock::now() + std::chrono::milliseconds(16));
        }
    }

    m_running.store(false, std::memory_order_release);
    m_cli_wake_signal.wake();
    cli_thread.join();
    this->shutdownSubsystems();
    return 0;
}

std::vector<AppSession::CollectedWindowActions> AppSession::renderFrame(
    float dt, const ConsoleNodeView & console_root_view, bool allow_vsync, bool * out_paced_by_vsync)
{
    enum class ERenderSlot : std::uint8_t { None, Main, Detached, Extra };

    const win::WindowStateSnapshot main_snap = m_main_host.m_window.getStateSnapshot();
    win::WindowStateSnapshot detached_snap {};
    if (m_detached_host.isValid()) { detached_snap = m_detached_host.m_window.getStateSnapshot(); }
    std::vector<win::WindowStateSnapshot> extra_snaps;
    extra_snaps.reserve(m_extra_windows.size());
    for (const WindowHost & extra : m_extra_windows) {
        if (extra.isValid()) { extra_snaps.push_back(extra.m_window.getStateSnapshot()); }
        else { extra_snaps.emplace_back(); }
    }

    ERenderSlot vsync_slot = ERenderSlot::None;
    std::size_t vsync_extra_index = 0u;
    for (std::size_t i = m_extra_windows.size(); i > 0u; --i) {
        const std::size_t idx = i - 1u;
        if (m_extra_windows[idx].isValid() and is_renderable_snapshot(extra_snaps[idx])) {
            vsync_slot = ERenderSlot::Extra;
            vsync_extra_index = idx;
            break;
        }
    }
    if (vsync_slot == ERenderSlot::None and m_detached_host.isValid() and is_renderable_snapshot(detached_snap)) {
        vsync_slot = ERenderSlot::Detached;
    }
    if (vsync_slot == ERenderSlot::None and m_main_host.isValid() and is_renderable_snapshot(main_snap)) {
        vsync_slot = ERenderSlot::Main;
    }
    if (out_paced_by_vsync != nullptr) {
        *out_paced_by_vsync = allow_vsync and vsync_slot != ERenderSlot::None;
    }

    std::vector<CollectedWindowActions> frame_actions;
    const WindowKey main_key = m_main_host.getKey();
    WorkspaceRenderView main_view {.m_console_root_p = &console_root_view};
    if (m_detached_host.isValid()) { main_view.m_console_root_p = nullptr; }
    m_terminal_workspace.populateRenderView(main_key, main_view);
    const bool main_vsync = allow_vsync and vsync_slot == ERenderSlot::Main;
    frame_actions.push_back(CollectedWindowActions {
        .m_window_key = main_key,
        .m_actions = m_main_host.m_surface->renderMainWindow(
            main_snap, dt, console_root_view.m_process_status, main_view,
            m_detached_host.isValid(), m_show_overlay_console, m_extra_windows.size(), main_vsync),
    });

    if (m_detached_host.isValid()) {
        WorkspaceRenderView detached_view {.m_console_root_p = &console_root_view};
        const bool detached_vsync = allow_vsync and vsync_slot == ERenderSlot::Detached;
        frame_actions.push_back(CollectedWindowActions {
            .m_window_key = m_detached_host.getKey(),
            .m_actions = m_detached_host.m_surface->renderSecondaryWindow(
                detached_snap, dt, detached_view, true, detached_vsync),
        });
    }

    for (std::size_t i = 0u; i < m_extra_windows.size(); ++i) {
        const WindowHost & extra = m_extra_windows[i];
        if (not extra.isValid()) { continue; }
        const WindowKey extra_key = extra.getKey();
        WorkspaceRenderView extra_view {};
        m_terminal_workspace.populateRenderView(extra_key, extra_view);
        const bool extra_vsync = allow_vsync and vsync_slot == ERenderSlot::Extra and vsync_extra_index == i;
        frame_actions.push_back(CollectedWindowActions {
            .m_window_key = extra_key,
            .m_actions = extra.m_surface->renderSecondaryWindow(
                extra_snaps[i], dt, extra_view, false, extra_vsync),
        });
    }
    return frame_actions;
}

void AppSession::shutdownSubsystems()
{
    m_terminal_workspace.shutdown();
    m_console_tree.shutdown();
    m_pty_poller_host.shutdown();
    for (WindowHost & extra : m_extra_windows) { extra.destroy(); }
    m_extra_windows.clear();
    m_detached_host.destroy();
    m_main_host.destroy();
}

void AppSession::queueWorkspaceCommand(PendingWorkspaceCommand::EKind kind, std::string_view arg)
{
    {
        std::scoped_lock lock {m_workspace_cmd_mutex};
        m_pending_workspace_cmds.push_back(PendingWorkspaceCommand {.m_kind = kind, .m_arg = std::string {arg}});
    }
    m_display.wake();
}

void AppSession::drainPendingWorkspaceCommands()
{
    std::vector<PendingWorkspaceCommand> pending;
    {
        std::scoped_lock lock {m_workspace_cmd_mutex};
        if (m_pending_workspace_cmds.empty()) { return; }
        pending.swap(m_pending_workspace_cmds);
    }
    for (const PendingWorkspaceCommand & cmd : pending) {
        this->executeWorkspaceCommand(cmd);
    }
}

void AppSession::executeWorkspaceCommand(const PendingWorkspaceCommand & cmd)
{
    const WindowKey main_key = m_main_host.getKey();
    const auto & [kind, arg] = cmd;
    switch (kind) {
        case PendingWorkspaceCommand::EKind::Split: {
            ESplitAxis axis = ESplitAxis::Horizontal;
            if (arg == "down" or arg == "v") { axis = ESplitAxis::Vertical; }
            const TerminalTabId tab_id = m_terminal_workspace.getActiveTab(main_key);
            const TerminalPaneId pane_id = m_terminal_workspace.getActivePane(main_key);
            if (const TerminalPaneId new_pane_id = m_terminal_workspace.splitPane(tab_id, pane_id, axis)) {
                m_show_overlay_console = true;
                m_main_host.m_surface->selectTerminalTab(tab_id, new_pane_id);
            }
        } break;
        case PendingWorkspaceCommand::EKind::Tab: {
            if (arg == "dup") {
                const auto [tab_id, pane_id] = m_terminal_workspace.duplicateTab(main_key, m_terminal_workspace.getActiveTab(main_key));
                this->selectTabOnWindow(main_key, tab_id, pane_id);
            } else if (arg == "close") {
                const TerminalTabId active = m_terminal_workspace.getActiveTab(main_key);
                if (active != 0u) { (void)m_terminal_workspace.closeTab(main_key, active); }
            } else {
                const auto [tab_id, pane_id] = m_terminal_workspace.createTab(main_key, {}, false);
                if (tab_id != 0u) { m_show_overlay_console = true; }
                this->selectTabOnWindow(main_key, tab_id, pane_id);
            }
        } break;
        case PendingWorkspaceCommand::EKind::Window: {
            if (arg == "close") {
                if (not m_extra_windows.empty()) { this->closeExtraWindow(m_extra_windows.back().getKey()); }
                return;
            }
            (void)this->duplicateTerminalWindow(m_terminal_workspace.resolveActiveWorkingDirectory(main_key));
        } break;
    }
}

void AppSession::handleUiActions(
    WindowKey window_key, const UiActions & actions, bool & want_toggle_detach, std::vector<WindowKey> & windows_to_close)
{
    if (actions.m_log_info) { log::info("Button clicked from GUI host!"); }
    if (actions.m_log_warn) { log::warn("Sample warning via lcf::log"); }
    if (actions.m_log_error) { log::error("Sample error via lcf::log"); }
    if (actions.m_log_rainbow) { log::info<log::rainbow>("Logger TrueColor gradient via lcf::log."); }
    if (actions.m_close_overlay) { m_show_overlay_console = false; }

    if (const auto root = m_console_tree.acquireRoot()) {
        if (actions.m_run_shell_command.has_value()) { root->m_console_pty.runShellCommand(*actions.m_run_shell_command); }
        if (actions.m_attach_python) {
            const std::array<std::string, 1> args {{"-i"}};
            root->m_console_pty.attachProcess("python", args, "python -i");
        }
        if (actions.m_stop_console_pty) { (void)root->m_console_pty.sendInterrupt(); }
        if (actions.m_kill_console_pty) { root->m_console_pty.detach(); }
    }

    this->applyConsoleActions(actions.m_console_actions);
    this->applyTerminalWorkspaceActions(window_key, actions, windows_to_close);
    want_toggle_detach |= actions.m_toggle_detach;
}

void AppSession::applyConsoleActions(const std::vector<TargetedConsoleAction> & console_actions)
{
    for (const auto & [node_id, input, fission_count, close_node] : console_actions) {
        if (close_node) {
            (void)m_console_tree.closeNode(node_id);
            continue;
        }
        if (const auto node = m_console_tree.acquireNode(node_id)) {
            apply_single_console_input(*node, input);
        }
        if (fission_count > 0) {
            (void)m_console_tree.fissionNode(node_id, fission_count);
        }
    }
}

void AppSession::applyTerminalWorkspaceActions(
    WindowKey window_key, const UiActions & actions, std::vector<WindowKey> & windows_to_close)
{
    if (actions.m_open_terminal_shell) {
        m_show_overlay_console = true;
        const WindowKey main_key = m_main_host.getKey();
        TerminalTabId tab_id = m_terminal_workspace.getActiveTab(main_key);
        TerminalPaneId pane_id = m_terminal_workspace.getActivePane(main_key);
        if (tab_id == 0u) {
            const auto [new_tab, new_pane] = m_terminal_workspace.createTab(main_key, {}, false);
            tab_id = new_tab;
            pane_id = new_pane;
        } else if (TerminalPipeline * pane_p = m_terminal_workspace.findPane(pane_id)) {
            pane_p->startDefaultShell();
        }
        this->selectTabOnWindow(main_key, tab_id, pane_id);
    }

    if (actions.m_select_terminal_tab.has_value()) {
        m_terminal_workspace.selectTab(window_key, *actions.m_select_terminal_tab);
    }
    if (actions.m_new_terminal_tab) {
        const auto [tab_id, pane_id] = m_terminal_workspace.createTab(window_key, {}, false);
        this->selectTabOnWindow(window_key, tab_id, pane_id);
    }
    if (actions.m_duplicate_terminal_tab.has_value()) {
        const auto [tab_id, pane_id] = m_terminal_workspace.duplicateTab(window_key, *actions.m_duplicate_terminal_tab);
        this->selectTabOnWindow(window_key, tab_id, pane_id);
    }
    if (actions.m_close_terminal_tab.has_value()) {
        (void)m_terminal_workspace.closeTab(window_key, *actions.m_close_terminal_tab);
        if (window_key != m_main_host.getKey() and m_terminal_workspace.getActiveTab(window_key) == 0u) {
            windows_to_close.push_back(window_key);
        }
    }
    if (actions.m_duplicate_terminal_window) {
        (void)this->duplicateTerminalWindow(m_terminal_workspace.resolveActiveWorkingDirectory(window_key));
    }
    if (actions.m_resize_split.has_value()) {
        const auto [tab_id, split_id, ratio] = *actions.m_resize_split;
        m_terminal_workspace.setSplitRatio(tab_id, split_id, ratio);
    }
    if (actions.m_focus_pane.has_value()) {
        const auto [tab_id, pane_id] = *actions.m_focus_pane;
        m_terminal_workspace.setActivePane(tab_id, pane_id);
    }
    if (actions.m_split_pane.has_value()) {
        const auto [tab_id, pane_id, axis] = *actions.m_split_pane;
        if (const TerminalPaneId new_pane_id = m_terminal_workspace.splitPane(tab_id, pane_id, axis)) {
            this->selectTabOnWindow(window_key, tab_id, new_pane_id);
        }
    }
    if (actions.m_close_pane.has_value()) {
        const auto [tab_id, pane_id] = *actions.m_close_pane;
        (void)m_terminal_workspace.closePane(window_key, tab_id, pane_id);
        if (window_key != m_main_host.getKey() and m_terminal_workspace.getActiveTab(window_key) == 0u) {
            windows_to_close.push_back(window_key);
        }
    }
    for (const auto & [pane_id, input] : actions.m_terminal_actions) {
        m_terminal_workspace.applyPaneActions(pane_id, input);
    }
}

void AppSession::runProgressDemo(ConsoleNodeId node_id, int steps, int delay_ms)
{
    if (steps <= 0) { steps = 1; }
    const auto node = m_console_tree.acquireNode(node_id);
    if (not node) { return; }
    const bool is_root = (node_id == m_console_tree.getRootId());
    con::Console & console = node->m_console_host.getConsole();
    node->m_progress_interrupted.store(false, std::memory_order_release);
    (void)console.setInputPrompt("busy> ");

    bool cancelled = false;
    for (int i = 0; i <= steps; ++i) {
        if (node->m_progress_interrupted.load(std::memory_order_acquire) or not m_running.load(std::memory_order_acquire)) {
            cancelled = true;
            break;
        }
        const int pct = (i * 100) / steps;
        const auto filled = static_cast<std::size_t>(pct / 5);
        emit_progress_text(is_root, console, std::format("\r\x1b[33mWorking: [{:<20}] {:3d}%\x1b[0m", std::string(filled, '#'), pct));
        if (delay_ms > 0) { std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms)); }
    }
    emit_progress_text(is_root, console, "\n");
    (void)console.setInputPrompt("> ");
    emit_progress_summary(is_root, console, cancelled);
}

WindowHost * AppSession::hostForWindow(win::WindowId id) noexcept
{
    if (id == m_main_host.m_window.getId()) { return &m_main_host; }
    if (m_detached_host.isValid() and id == m_detached_host.m_window.getId()) { return &m_detached_host; }
    for (WindowHost & extra : m_extra_windows) {
        if (extra.isValid() and id == extra.m_window.getId()) { return &extra; }
    }
    return nullptr;
}

WindowHost * AppSession::hostForKey(WindowKey key) noexcept
{
    if (m_main_host.getKey() == key) { return &m_main_host; }
    if (m_detached_host.isValid() and m_detached_host.getKey() == key) { return &m_detached_host; }
    for (WindowHost & extra : m_extra_windows) {
        if (extra.isValid() and extra.getKey() == key) { return &extra; }
    }
    return nullptr;
}

void AppSession::selectTabOnWindow(WindowKey window_key, TerminalTabId tab_id, TerminalPaneId pane_id)
{
    if (tab_id == 0u) { return; }
    if (WindowHost * host_p = this->hostForKey(window_key)) {
        host_p->m_surface->selectTerminalTab(tab_id, pane_id);
    }
}

void AppSession::toggleDetachedConsole()
{
    if (m_detached_host.isValid()) {
        m_detached_host.destroy();
        m_show_overlay_console = true;
        return;
    }
    win::WindowOptions options;
    options.setTitle("lcf::console_app (Detached Console)").setLogicalSize({840u, 560u});
    if (m_config.m_smoke_mode and not m_config.m_visible_smoke) { options.addFlags(win::EWindowFlags::Hidden); }
    m_detached_host = WindowHost::create(m_display, options);
}

WindowKey AppSession::duplicateTerminalWindow(std::string_view cwd_override, bool hidden)
{
    const std::uint64_t window_number = m_next_window_number++;
    win::WindowOptions options;
    options.setTitle(std::format("lcf::console_app (Terminal Window #{})", window_number))
        .setLogicalSize({880u, 540u});
    if (hidden) { options.addFlags(win::EWindowFlags::Hidden); }
    WindowHost host = WindowHost::create(m_display, options);
    if (not host.isValid()) {
        log::warn("Failed to create duplicated terminal window.");
        return 0u;
    }
    const WindowKey key = host.getKey();
    const auto [tab_id, pane_id] = m_terminal_workspace.createTab(key, cwd_override, false);
    if (tab_id == 0u) {
        host.destroy();
        return 0u;
    }
    host.m_surface->selectTerminalTab(tab_id, pane_id);
    m_extra_windows.push_back(std::move(host));
    return key;
}

void AppSession::closeExtraWindow(WindowKey key)
{
    for (auto it = m_extra_windows.begin(); it != m_extra_windows.end(); ++it) {
        if (it->getKey() != key) { continue; }
        m_terminal_workspace.closeWindow(key);
        it->destroy();
        m_extra_windows.erase(it);
        return;
    }
}

void AppSession::processWindowEvents()
{
    (void)m_display.dispatchOsEvents();
    std::array<win::Event, 128> batch {};
    EventBatchEffects effects {};
    for (const auto & event : m_display.drainEvents(batch)) {
        WindowHost * host_p = this->hostForWindow(event.getWindowId());
        if (host_p == nullptr) { continue; }
        this->handleWindowEvent(*host_p, event, effects);
    }
    for (const WindowKey src_key : effects.m_duplicate_windows_from) {
        (void)this->duplicateTerminalWindow(m_terminal_workspace.resolveActiveWorkingDirectory(src_key));
    }
    if (effects.m_close_detached) {
        m_detached_host.destroy();
        m_show_overlay_console = true;
    }
    for (const WindowKey key : effects.m_extra_to_close) { this->closeExtraWindow(key); }
}

void AppSession::handleWindowEvent(WindowHost & host, const win::Event & event, EventBatchEffects & effects)
{
    host.feedEvent(event);
    std::visit([&](const auto & payload) {
        using T = std::decay_t<decltype(payload)>;
        if constexpr (std::is_same_v<T, win::CloseRequestedEvent>) {
            if (&host == &m_main_host) { m_running.store(false, std::memory_order_release); }
            else if (&host == &m_detached_host) { effects.m_close_detached = true; }
            else { effects.m_extra_to_close.push_back(host.getKey()); }
        } else if constexpr (std::is_same_v<T, win::ResizeEvent>) {
            host.m_surface->resize(payload.getPixelSize());
        } else if constexpr (std::is_same_v<T, win::KeyPressedEvent>) {
            this->handleWindowKeyPressed(host, payload, effects);
        }
    }, event.getPayload());
}

void AppSession::handleWindowKeyPressed(WindowHost & host, const win::KeyPressedEvent & key_ev, EventBatchEffects & effects)
{
    const win::EKeyModifierFlags mods = key_ev.getModifiers();
    const bool ctrl = win::utils::has_flags(mods, win::EKeyModifierFlags::Control);
    const bool shift = win::utils::has_flags(mods, win::EKeyModifierFlags::Shift);
    const bool is_main = (&host == &m_main_host);
    const bool is_detached = (&host == &m_detached_host);

    switch (key_ev.getKey()) {
        case win::EKeyCode::F11: {
            win::EWindowMode mode = win::EWindowMode::Fullscreen;
            if (host.m_window.getStateSnapshot().isFullscreen()) { mode = win::EWindowMode::Windowed; }
            host.m_window.setMode(mode);
        } break;
        case win::EKeyCode::Grave: {
            if (is_main and (ctrl or not m_main_host.m_surface->wantsTextInput())) {
                m_show_overlay_console = not m_show_overlay_console;
            }
        } break;
        default: {
            if (ctrl and shift and not is_detached) {
                this->handleWorkspaceShortcut(host, key_ev.getKey(), effects);
            }
        } break;
    }
}

void AppSession::handleWorkspaceShortcut(WindowHost & host, win::EKeyCode key, EventBatchEffects & effects)
{
    const WindowKey win_key = host.getKey();
    const TerminalTabId tab_id = m_terminal_workspace.getActiveTab(win_key);
    const TerminalPaneId pane_id = m_terminal_workspace.getActivePane(win_key);
    switch (key) {
        case win::EKeyCode::D:
        case win::EKeyCode::E: {
            ESplitAxis axis = ESplitAxis::Horizontal;
            if (key == win::EKeyCode::E) { axis = ESplitAxis::Vertical; }
            if (const TerminalPaneId new_id = m_terminal_workspace.splitPane(tab_id, pane_id, axis)) {
                host.m_surface->selectTerminalTab(tab_id, new_id);
            }
        } break;
        case win::EKeyCode::T: {
            const auto [new_tab_id, new_pane_id] = m_terminal_workspace.createTab(win_key, {}, false);
            if (new_tab_id != 0u) { host.m_surface->selectTerminalTab(new_tab_id, new_pane_id); }
        } break;
        case win::EKeyCode::N: {
            // Defer creation until after the event loop so m_extra_windows reallocation cannot invalidate host references.
            effects.m_duplicate_windows_from.push_back(win_key);
        } break;
        case win::EKeyCode::W: {
            (void)m_terminal_workspace.closePane(win_key, tab_id, pane_id);
            if (&host != &m_main_host and m_terminal_workspace.getActiveTab(win_key) == 0u) {
                effects.m_extra_to_close.push_back(win_key);
            }
        } break;
        default: break;
    }
}

} // namespace lcf::console_app
