#include "ui/ui_surface.h"

#include "ui/imgui/imgui_console_view.h"
#include "ui/imgui/imgui_lcf_win.h"
#include "ui/imgui/imgui_terminal_view.h"
#include "ui/imgui/renderer.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <string>

namespace lcf::console_app {

namespace {

namespace ib = imgui_backend;

void draw_console_pty_quick_tasks(const ConsoleProcessStatus & status, UiActions & actions)
{
    ImGui::Separator();
    const std::string cwd_line = std::format(
        "PTY ({}x{})  |  CWD: {}",
        status.m_grid_size.m_cols, status.m_grid_size.m_rows, status.m_working_directory);
    ImGui::TextUnformatted(cwd_line.c_str());

    if (status.m_running) {
        const std::string active = std::format("Running: {} ({:.1f}s)", status.m_label, status.m_elapsed_seconds);
        ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f), "%s", active.c_str());
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.24f, 0.24f, 1.0f));
        if (ImGui::Button("Stop (Ctrl+C)")) { actions.m_stop_console_pty = true; }
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::Button("Kill / Detach")) { actions.m_kill_console_pty = true; }
        return;
    }

    if (ImGui::Button("Git Status")) { actions.m_run_shell_command = "git status"; }
    ImGui::SameLine();
    if (ImGui::Button("Git Log")) { actions.m_run_shell_command = "git log -n 8 --oneline --graph --color=always"; }
    ImGui::SameLine();
#if defined(_WIN32)
    if (ImGui::Button("Ping (Ctrl+C)")) { actions.m_run_shell_command = "ping -n 6 127.0.0.1"; }
#else
    if (ImGui::Button("Ping (Ctrl+C)")) { actions.m_run_shell_command = "ping -c 6 127.0.0.1"; }
#endif
    ImGui::SameLine();
    if (ImGui::Button("Attach Python")) { actions.m_attach_python = true; }

    ImGui::Separator();
    ImGui::TextUnformatted("Interactive Terminal (lcf::vterm + lcf::pty):");
    ImGui::SameLine();
    if (ImGui::Button("Open Shell")) { actions.m_open_terminal_shell = true; }
}

class ImGuiUiSurface final : public UiSurface
{
public:
    explicit ImGuiUiSurface(std::unique_ptr<ib::WindowRenderer> renderer) noexcept :
        m_renderer(std::move(renderer)) {}

    void resize(lcf::win::PixelSize pixel_size) override
    {
        if (m_renderer) { m_renderer->resize(pixel_size); }
    }

    void feedEvent(const lcf::win::Event & ev, float dpi_scale) override
    {
        if (m_renderer) { ib::feed_window_event_to_imgui(m_renderer->getImGuiContext(), ev, dpi_scale); }
    }

    bool wantsTextInput() const noexcept override
    {
        if (not m_renderer) { return false; }
        ImGui::SetCurrentContext(m_renderer->getImGuiContext());
        return ImGui::GetIO().WantTextInput or m_terminal_view.wantsKeyboard();
    }

    void selectTerminalTab(bool focus_canvas) noexcept override
    {
        m_pending_select_terminal_tab = true;
        if (focus_canvas) { m_terminal_view.requestFocus(); }
    }

    UiActions renderMainWindow(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console, const ConsoleProcessStatus & console_process_status,
        const TerminalEmulator & terminal_emulator, const TerminalStatus & terminal_status,
        bool has_detached_window, bool show_overlay) override
    {
        UiActions actions {};
        if (not this->beginSurfaceFrame(snap, dt, {0.08f, 0.11f, 0.16f})) { return actions; }

        ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f), ImGuiCond_FirstUseEver);
        ImGui::Begin("Console App Host", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::Text("F11: Toggle Borderless Fullscreen  |  ~: Toggle In-Window Console");
        if (ImGui::Button("Log Info")) { actions.m_log_info = true; }
        ImGui::SameLine();
        if (ImGui::Button("Log Warn")) { actions.m_log_warn = true; }
        ImGui::SameLine();
        if (ImGui::Button("Log Error")) { actions.m_log_error = true; }
        ImGui::SameLine();
        if (ImGui::Button("Log Rainbow")) { actions.m_log_rainbow = true; }
        ImGui::SameLine();
        const char * detach_label = "Pop Out Console";
        if (has_detached_window) { detach_label = "Dock Console"; }
        if (ImGui::Button(detach_label)) { actions.m_toggle_detach = true; }
        draw_console_pty_quick_tasks(console_process_status, actions);
        ImGui::End();

        if (not has_detached_window and show_overlay) {
            const float scale = std::max(1.0f, snap.getContentScale().getX());
            const ImVec2 disp_sz = ImGui::GetIO().DisplaySize;
            const float pad = 16.0f;
            const float top_y = std::min(disp_sz.y * 0.34f, 220.0f * scale);
            ImGui::SetNextWindowPos(ImVec2(pad, top_y), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(
                ImVec2(std::max(360.0f, disp_sz.x - pad * 2.0f), std::max(240.0f, disp_sz.y - top_y - pad)),
                ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Console / Terminal (In-Window)")) {
                this->drawTabbedPanel(console, console_process_status, terminal_emulator, terminal_status, false, actions);
            } else {
                m_terminal_view.clearFocus(actions.m_terminal);
            }
            ImGui::End();
        } else {
            m_terminal_view.clearFocus(actions.m_terminal);
        }
        this->syncKeyboardNavFlag();
        m_renderer->endFrame();
        return actions;
    }

    UiActions renderDetachedConsole(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console, const ConsoleProcessStatus & console_process_status,
        const TerminalEmulator & terminal_emulator, const TerminalStatus & terminal_status) override
    {
        UiActions actions {};
        if (not this->beginSurfaceFrame(snap, dt, {0.07f, 0.08f, 0.10f})) { return actions; }

        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        constexpr ImGuiWindowFlags k_fill =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin("##detached_console", nullptr, k_fill)) {
            this->drawTabbedPanel(console, console_process_status, terminal_emulator, terminal_status, true, actions);
        }
        ImGui::End();
        this->syncKeyboardNavFlag();
        m_renderer->endFrame();
        return actions;
    }
private:
    void drawTabbedPanel(
        lcf::console::Console & console, const ConsoleProcessStatus & console_process_status,
        const TerminalEmulator & terminal_emulator, const TerminalStatus & terminal_status,
        bool is_detached, UiActions & actions)
    {
        if (not ImGui::BeginTabBar("##console_tabs")) { return; }

        if (ImGui::BeginTabItem("App Console")) {
            m_terminal_view.clearFocus(actions.m_terminal);
            m_console_view.draw(console, console_process_status, is_detached, actions);
            ImGui::EndTabItem();
        }

        ImGuiTabItemFlags term_flags = ImGuiTabItemFlags_None;
        if (m_pending_select_terminal_tab) { term_flags = ImGuiTabItemFlags_SetSelected; }
        m_pending_select_terminal_tab = false;
        if (ImGui::BeginTabItem("Terminal", nullptr, term_flags)) {
            m_terminal_view.draw(terminal_emulator, terminal_status, is_detached, actions);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    void syncKeyboardNavFlag() const noexcept
    {
        ImGuiIO & io = ImGui::GetIO();
        if (m_terminal_view.wantsKeyboard()) { io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard; }
        else { io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; }
    }

    bool beginSurfaceFrame(const lcf::win::WindowStateSnapshot & snap, float dt, std::array<float, 3> rgb)
    {
        if (not m_renderer or snap.isMinimized() or snap.getPixelSize().isEmpty()) { return false; }
        ib::begin_imgui_window_frame(m_renderer->getImGuiContext(), snap, dt);
        return m_renderer->beginFrame(rgb[0], rgb[1], rgb[2]);
    }
private:
    std::unique_ptr<ib::WindowRenderer> m_renderer {};
    ib::ImGuiConsoleView m_console_view {};
    ib::ImGuiTerminalView m_terminal_view {};
    bool m_pending_select_terminal_tab = false;
};

} // namespace

std::unique_ptr<UiSurface> make_ui_surface(
    const lcf::win::platform::WindowHandle & handle,
    lcf::win::PixelSize pixel_size,
    float dpi_scale)
{
    auto renderer = ib::WindowRenderer::create(handle, pixel_size, dpi_scale);
    if (not renderer) { return nullptr; }
    return std::make_unique<ImGuiUiSurface>(std::move(renderer));
}

} // namespace lcf::console_app
