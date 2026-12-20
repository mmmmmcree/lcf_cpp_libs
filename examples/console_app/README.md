# console_app

Cross-library developer console demo connecting all 6 zero-dependency `lcf` libraries (`window`, `log`, `console`, `pty`, `vterm`, `cli`) with Dear ImGui.

## Architecture

```text
Main / UI thread (lcf::win::Display + ImGui)
  ├── WindowHost (main + optional detached window)
  ├── ImGuiConsoleView   <── revision-gated ReadBuffer ─  lcf::console::Console  <── redirected stdout/stderr/stdin (I/O thread)
  └── ImGuiTerminalView  <── ScreenBuffer snapshot ─────  lcf::vterm::VirtualTerminal
                                                          ▲ feed() / readReplies()
                                                          │
CLI thread (m_input_wake)                                 │
  └── AppCommands (lcf::cli::CommandRegistry)             │
        ├── /help, /log, /cout, /cerr, /colors, /progress │
        ├── /clear, /quit (/exit)                         │
        └── /run (/sh, !cmd), /attach, /detach (/kill),   │
            /eof, /cd, /pwd                               │
              └── PtyRunner (lcf::pty) ── VtStreamAdapter ──> 1D Console
TerminalSession (lcf::pty) ─────────────────────────────────> 2D VirtualTerminal
```

## Bottom-Up Reading Order

1. **Entry & wiring** — [console_app_main.cpp](console_app_main.cpp)
   - Startup `argc/argv` parsing (`lcf::cli::utils::parse_argv`), global `lcf::log::configure`, `lcf::win::Display` + `lcf::console::Console` creation, 3 main-loop threads (UI, console I/O, CLI — plus 1 I/O thread each inside `PtyRunner` and `TerminalSession`), and `--smoke` end-to-end check.
2. **1D Console (`lcf::console`)** — [ui/imgui/imgui_console_view.cpp](ui/imgui/imgui_console_view.cpp)
   - Shows `ReadBuffer` (revision-gated read that skips locking when unchanged), `HistoryBuffer`, `InputState`, `EditAction`, `CompletionResult`, and ANSI SGR rendering.
3. **PTY + 1D Stream Adapter (`lcf::pty`)** — [pty/pty_runner.cpp](pty/pty_runner.cpp), [pty/vt_stream_adapter.cpp](pty/vt_stream_adapter.cpp)
   - Dedicated I/O thread loop (`spawn` → `drainReadyIo`/`wait` → `close`, plus DSR/DA replies) driven by caller-thread `writeLine`/`sendSignal`/`resize`, and how raw VT bytes are simplified for 1D `lcf::console`.
4. **2D Terminal (`lcf::vterm` + `lcf::pty`)** — [terminal/terminal_session.cpp](terminal/terminal_session.cpp), [ui/imgui/imgui_terminal_view.cpp](ui/imgui/imgui_terminal_view.cpp)
   - Full VT emulation (`feed`, pull-based `readReplies`, `encodeKey`/`encodePaste`/`encodeMouse`/`encodeFocus`, `ScreenBuffer`, and `m_screen_gate_mutex` coordinating `resize()` against `readScreen()`).
5. **CLI Router (`lcf::cli`)** — [commands/app_commands.cpp](commands/app_commands.cpp)
   - PMR-backed `CommandRegistry`, typed variable binding with automatic default restoration on each `parseLine()`, custom validators/completers, choices, and tab-completion bridging into `lcf::console`.
6. **Window / ImGui Glue (optional)** — [ui/imgui/imgui_ui_backend.cpp](ui/imgui/imgui_ui_backend.cpp), [ui/imgui/imgui_lcf_win.cpp](ui/imgui/imgui_lcf_win.cpp), [ui/imgui/renderer_dx11.cpp](ui/imgui/renderer_dx11.cpp)
   - `UiActions` / `make_ui_surface`, `win::Event` translation, font loading, and `lcf::win::utils::UniqueHandle` wrapping COM interfaces on DX11.

## Build & Smoke Test

```powershell
cmake -S . -B build/clang-console-app -G "Ninja Multi-Config" -DCMAKE_CXX_COMPILER=clang++ -DLCF_LIBRARIES="window;cli;console;log;pty;vterm" -DLCF_BUILD_EXAMPLES=ON -DLCF_EXAMPLE_CONSOLE_APP=ON
cmake --build build/clang-console-app --config Debug --target lcf_example_console_app
.\build\clang-console-app\examples\console_app\Debug\lcf_example_console_app.exe --smoke
```

Hotkeys: `F11` toggles borderless fullscreen; `~` (or `Ctrl+~` while typing) toggles the in-window console overlay; `Ctrl+C` interrupts active PTY/progress tasks.
