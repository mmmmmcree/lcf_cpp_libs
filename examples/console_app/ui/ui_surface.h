#pragma once

#include "ui/ui_types.h"

#include <window/Display.h>

#include <cstddef>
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
    virtual void selectTerminalTab(TerminalTabId tab_id, TerminalPaneId focus_pane_id = 0u) noexcept = 0;
    virtual UiActions renderMainWindow(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        const ConsoleProcessStatus & host_status, const WorkspaceRenderView & workspace,
        bool has_detached_window, bool show_overlay, std::size_t extra_window_count, bool vsync = true) = 0;
    virtual UiActions renderSecondaryWindow(
        const lcf::win::WindowStateSnapshot & snap, float dt,
        const WorkspaceRenderView & workspace, bool is_detached_console, bool vsync = true) = 0;
};

[[nodiscard]] std::unique_ptr<UiSurface> make_ui_surface(
    const lcf::win::platform::WindowHandle & handle,
    lcf::win::PixelSize pixel_size,
    float dpi_scale);

} // namespace lcf::console_app
