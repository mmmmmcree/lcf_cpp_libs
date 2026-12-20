#pragma once

#include "ui/ui_types.h"
#include "vterm/terminal_emulator.h"

#include <console/Console.h>
#include <window/Display.h>

#include <memory>

namespace lcf::console_app {

// Layer 3 swappable presentation interface: depends only on window + console + vterm (+ ImGui inside backend).
// Zero dependency on lcf::pty, lcf::cli, lcf::log, or app/ pipelines.
class UiSurface
{
public:
    virtual ~UiSurface() noexcept = default;
    virtual void resize(lcf::win::PixelSize pixel_size) = 0;
    virtual void feedEvent(const lcf::win::Event & ev, float dpi_scale) = 0;
    virtual bool wantsTextInput() const noexcept = 0;
    virtual void selectTerminalTab(bool focus_canvas = true) noexcept = 0;
    virtual UiActions renderMainWindow(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console, const ConsoleProcessStatus & console_process_status,
        const TerminalEmulator & terminal_emulator, const TerminalStatus & terminal_status,
        bool has_detached_window, bool show_overlay) = 0;
    virtual UiActions renderDetachedConsole(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        lcf::console::Console & console, const ConsoleProcessStatus & console_process_status,
        const TerminalEmulator & terminal_emulator, const TerminalStatus & terminal_status) = 0;
};

[[nodiscard]] std::unique_ptr<UiSurface> make_ui_surface(
    const lcf::win::platform::WindowHandle & handle,
    lcf::win::PixelSize pixel_size,
    float dpi_scale);

} // namespace lcf::console_app
