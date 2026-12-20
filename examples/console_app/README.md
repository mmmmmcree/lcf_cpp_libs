# console_app

Cross-library developer console demo connecting all 6 zero-dependency `lcf` libraries (`window`, `log`, `console`, `pty`, `vterm`, `cli`) with Dear ImGui using a strict 3-layer architecture and a constant **4-thread** multiplexed runtime.

## 3-Layer Architecture

```text
Layer 1 — Pure Single-Library Subsystems (zero horizontal dependencies)
  ├── console/  (lcf::console only)  ConsoleHost (root stdio I/O thread; children = 0 threads) + VtStreamAdapter
  ├── pty/      (lcf::pty only)      PtyPollerHost (single shared PtyPoller thread) + PtyProcess endpoint
  ├── vterm/    (lcf::vterm only)    TerminalEmulator (2D VT state machine + atomic resizeAndFeed)
  └── cli/      (lcf::cli only)      CommandEngine (PMR registry, stateless parseLine, shifted completions)

Layer 2 — Application Composition (the ONLY layer that wires libraries together)
  app/
  ├── workspace_state.h              Thread-safe WorkingDirectory shared per console node / fallback
  ├── route_address.{h,cpp}          Bracket-address parser & formatter ([0], [0, 1], [*])
  ├── console_pty_pipeline.{h,cpp}   Pipeline A (1D): PtyProcess -> VtStreamAdapter -> lcf::console::Console
  ├── console_tree.{h,cpp}           Recursive fissioned console tree, ancestor mirroring, lock-free snapshots
  ├── terminal_pipeline.{h,cpp}      Pipeline B (2D): PtyProcess <-> TerminalEmulator (8ms settle + cached PID/CWD)
  ├── terminal_workspace.{h,cpp}     Binary split-pane trees, tabs, and per-window terminal ownership
  ├── input_router.{h,cpp}           Stateless router for '[...]', '/', active PTY stdin, and '!' shell
  ├── app_session.{h,cpp}            Owns subsystems, multi-window hosts (last-window VSync), 4-thread loop
  └── smoke_test.{h,cpp}             Standalone --smoke / --smoke --visible end-to-end verification

Layer 3 — Decoupled Presentation (window + console + vterm + ImGui; zero pty/cli/log/app deps)
  ui/
  ├── ui_types.h                     Read-only view snapshots + pure intent structs (UiActions / TerminalInputActions)
  ├── ui_surface.h                   Swappable UI surface interface (ImGui today, lcf::gui later)
  └── imgui/                         ImGuiConsoleView, ImGuiTerminalView, split layout, window/renderer glue

Entry point: main.cpp — parse_argv + log::configure + AppSession::run()
```

Two symmetric pipelines share one `PtyPollerHost` thread:
- **Pipeline A (1D Console Tree)**: `log` / `stdout` -> root `ConsoleHost` -> submitted line -> `InputRouter` -> `CommandEngine` (`lcf::cli`) or per-node `ConsolePtyPipeline` (`PtyProcess` -> `VtStreamAdapter` -> `lcf::console`).
- **Pipeline B (2D Terminal Workspace)**: `TerminalPipeline` wires each pane/tab/window `PtyProcess` directly to `TerminalEmulator` (`lcf::vterm`), holding `m_output_batch` during the 8ms resize settle window and deferring shell startup until Frame 1 measures the pane.

For an interactive diagram of the 4-thread wait/wake protocol, open [docs/wait_wake_guide.html](docs/wait_wake_guide.html).

## Enforced `#include` Boundaries

| Directory / File | Allowed `lcf` / App Includes | Forbidden Includes |
|---|---|---|
| `console/` | `<console/...>` (plus zero `lcf` deps in `vt_stream_adapter`) | `pty`, `vterm`, `cli`, `window`, `log`, `imgui`, `app`, `ui` |
| `pty/` | `<pty/...>` | `console`, `vterm`, `cli`, `window`, `log`, `imgui`, `app`, `ui` |
| `vterm/` | `<vterm/...>` | `console`, `pty`, `cli`, `window`, `log`, `imgui`, `app`, `ui` |
| `cli/` | `<cli/...>` | `console`, `pty`, `vterm`, `window`, `log`, `imgui`, `app`, `ui` |
| `ui/` | `<window/...>`, `<console/...>`, `<vterm/...>`, `"vterm/terminal_emulator.h"`, `<imgui.h>` | `pty`, `cli`, `log`, `app` |
| `app/` | All layers + `<log/...>` + `<window/...>` | `<imgui.h>` |
| `main.cpp` | `"app/app_session.h"`, `<cli/cli.h>`, `<log/log.h>` | `imgui`, `pty`, `vterm`, `console`, `ui` |

## Bottom-Up Reading Order

1. **1D Console (`lcf::console`)** — [console/console_host.h](console/console_host.h), [console/vt_stream_adapter.h](console/vt_stream_adapter.h)
   - Root stdio I/O thread (compact 0-thread child mode) and 1D VT byte filter.
2. **Multiplexed Async PTY (`lcf::pty`)** — [pty/pty_poller_host.h](pty/pty_poller_host.h), [pty/pty_process.h](pty/pty_process.h)
   - Single `PtyPollerHost` thread multiplexing all 1D/2D `PtyProcess` endpoints, 8ms resize settle batching, and throttled 750ms metadata refresh.
3. **2D Terminal State Machine (`lcf::vterm`)** — [vterm/terminal_emulator.h](vterm/terminal_emulator.h), [vterm/terminal_emulator.cpp](vterm/terminal_emulator.cpp)
   - Thin `VirtualTerminal` wrapper using lazy buffer reservation, OSC CWD tracking, and atomic `resizeAndFeed()`.
4. **Stateless Command Grammar (`lcf::cli`)** — [cli/command_engine.h](cli/command_engine.h), [cli/command_engine.cpp](cli/command_engine.cpp)
   - PMR-backed `CommandRegistry`, stateless `Command::parse` returning `ParseResult`, and shifted route completion ranges.
5. **Application Wiring (`app/`)** — [app/console_tree.cpp](app/console_tree.cpp), [app/terminal_workspace.cpp](app/terminal_workspace.cpp), [app/terminal_pipeline.cpp](app/terminal_pipeline.cpp), [app/input_router.cpp](app/input_router.cpp), [app/app_session.cpp](app/app_session.cpp)
   - Recursive console fission, split/tab/window management, last-window VSync, and graceful shutdown.
6. **Presentation (`ui/`) & Entry (`main.cpp`)** — [ui/ui_types.h](ui/ui_types.h), [ui/ui_surface.h](ui/ui_surface.h), [ui/imgui/imgui_split_layout.cpp](ui/imgui/imgui_split_layout.cpp), [ui/imgui/imgui_terminal_view.cpp](ui/imgui/imgui_terminal_view.cpp), [main.cpp](main.cpp)
   - Pure intent structs, split tree rendering, ASCII run batching, cached font paths, and DX11/OpenGL/Metal glue.

## Build & Smoke Test

```powershell
cmake -S . -B build/clang-console-app -G "Ninja Multi-Config" -DCMAKE_CXX_COMPILER=clang++ -DLCF_LIBRARIES="window;cli;console;log;pty;vterm" -DLCF_BUILD_EXAMPLES=ON -DLCF_EXAMPLE_CONSOLE_APP=ON
cmake --build build/clang-console-app --config Debug --target lcf_example_console_app
.\build\clang-console-app\examples\console_app\Debug\lcf_example_console_app.exe --smoke --visible
```

Hotkeys: `F11` toggles borderless fullscreen; `~` (or `Ctrl+~` while typing) toggles the in-window console overlay; `Ctrl+C` interrupts active PTY/progress tasks; `Ctrl+Shift+D/E` splits right/down; `Ctrl+Shift+T` opens a tab; `Ctrl+Shift+N` duplicates a terminal window; `Ctrl+Shift+W` closes the active pane.
