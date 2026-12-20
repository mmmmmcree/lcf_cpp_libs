# console_app

Cross-library developer console demo connecting all 6 zero-dependency `lcf` libraries (`window`, `log`, `console`, `pty`, `vterm`, `cli`) with Dear ImGui using a strict 3-layer architecture.

## 3-Layer Architecture

```text
Layer 1 — Pure Single-Library Subsystems (zero horizontal dependencies)
  ├── console/  (lcf::console only)  ConsoleHost (stdio I/O thread) + VtStreamAdapter (1D filter, zero lcf deps)
  ├── pty/      (lcf::pty only)      PtyProcess (shared async PTY transport) + default shell helper
  ├── vterm/    (lcf::vterm only)    TerminalEmulator (2D VT state machine + screen-gate lock)
  └── cli/      (lcf::cli only)      CommandEngine (PMR registry, validators, completers, CommandHandler)

Layer 2 — Application Composition (the ONLY layer that wires libraries together)
  app/
  ├── workspace_state.h              Single thread-safe WorkingDirectory shared across both pipelines & /cd
  ├── console_pty_pipeline.{h,cpp}   Pipeline A (1D): PtyProcess -> VtStreamAdapter -> lcf::console::Console
  ├── terminal_pipeline.{h,cpp}      Pipeline B (2D): PtyProcess <-> TerminalEmulator (8ms ConPTY resize settle)
  ├── input_router.{h,cpp}           Routes '/' (CommandEngine) / active PTY stdin / '!' shell + History hints
  ├── app_session.{h,cpp}            Owns subsystems, OS windows, UI/CLI threads, and main loop
  └── smoke_test.{h,cpp}             Standalone --smoke end-to-end verification

Layer 3 — Decoupled Presentation (window + console + vterm + ImGui; zero pty/cli/log/app deps)
  ui/
  ├── ui_types.h                     Read-only view snapshots + pure intent structs (UiActions / TerminalInputActions)
  ├── ui_surface.h                   Swappable UI surface interface (ImGui today, lcf::gui later)
  └── imgui/                         ImGuiConsoleView, ImGuiTerminalView, ImGuiUiSurface, window/renderer glue

Entry point: main.cpp (~50 lines) — parse_argv + log::configure + AppSession::run()
```

Two symmetric pipelines emerge clearly in Layer 2:
- **Pipeline A (1D Console)**: `log` / `stdout` -> `lcf::console` -> submitted line -> `InputRouter` -> `CommandEngine` (`lcf::cli`) or `ConsolePtyPipeline` (`PtyProcess` -> `VtStreamAdapter` -> `lcf::console`).
- **Pipeline B (2D Terminal)**: `TerminalPipeline` wires `PtyProcess` directly to `TerminalEmulator` (`lcf::vterm`), bypassing `console` and `cli` completely.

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
   - Redirected stdio I/O thread and the 1D VT byte filter showing how 1D SGR lines differ from a 2D terminal grid.
2. **Async PTY Transport (`lcf::pty`)** — [pty/pty_process.h](pty/pty_process.h), [pty/pty_process.cpp](pty/pty_process.cpp)
   - Single reusable `PseudoTerminal` I/O loop shared by both Pipeline A and Pipeline B (`spawn`, `drainReadyIo`/`wait`, `resize` settle hook, `stop`, `close`).
3. **2D Terminal State Machine (`lcf::vterm`)** — [vterm/terminal_emulator.h](vterm/terminal_emulator.h), [vterm/terminal_emulator.cpp](vterm/terminal_emulator.cpp)
   - `VirtualTerminal` wrapper owning `m_screen_gate_mutex` so `resize()` + post-resize output batches stay atomic relative to UI `readScreen()` snapshots.
4. **Command Grammar (`lcf::cli`)** — [cli/command_engine.h](cli/command_engine.h), [cli/command_engine.cpp](cli/command_engine.cpp)
   - PMR-backed `CommandRegistry`, typed variable binding with automatic reset per `parseLine()`, validators, completers, and narrow `CommandHandler` dispatch.
5. **Application Wiring (`app/`)** — [app/console_pty_pipeline.cpp](app/console_pty_pipeline.cpp), [app/terminal_pipeline.cpp](app/terminal_pipeline.cpp), [app/input_router.cpp](app/input_router.cpp), [app/app_session.cpp](app/app_session.cpp)
   - Shows how the 4 independent Layer 1 modules compose into Pipeline A, Pipeline B, input/completion routing, and the main window loop.
6. **Presentation (`ui/`) & Entry (`main.cpp`)** — [ui/ui_types.h](ui/ui_types.h), [ui/ui_surface.h](ui/ui_surface.h), [ui/imgui/imgui_ui_surface.cpp](ui/imgui/imgui_ui_surface.cpp), [main.cpp](main.cpp)
   - Pure intent structs (`UiActions` / `TerminalInputActions`), revision-gated `ReadBuffer` rendering, 2D canvas drawing, and DX11/OpenGL/Metal glue.

## Build & Smoke Test

```powershell
cmake -S . -B build/clang-console-app -G "Ninja Multi-Config" -DCMAKE_CXX_COMPILER=clang++ -DLCF_LIBRARIES="window;cli;console;log;pty;vterm" -DLCF_BUILD_EXAMPLES=ON -DLCF_EXAMPLE_CONSOLE_APP=ON
cmake --build build/clang-console-app --config Debug --target lcf_example_console_app
.\build\clang-console-app\examples\console_app\Debug\lcf_example_console_app.exe --smoke
```

Hotkeys: `F11` toggles borderless fullscreen; `~` (or `Ctrl+~` while typing) toggles the in-window console overlay; `Ctrl+C` interrupts active PTY/progress tasks.
