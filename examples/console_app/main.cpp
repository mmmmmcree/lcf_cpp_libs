#include "app/app_session.h"

#include <cli/cli.h>
#include <log/log.h>

#include <format>
#include <iostream>
#include <utility>

int main(int argc, char ** argv)
{
    namespace cli = lcf::cli;
    namespace log = lcf::log;

    lcf::console_app::LaunchConfig config {};
    cli::CommandRegistry launch_registry {
        cli::RegistryOptions {}
            .setName("lcf_example_console_app")
            .setDescription("Layered developer console app (lcf::console + lcf::pty + lcf::vterm + lcf::cli + lcf::log + lcf::win).")};
    cli::Command launch_root = launch_registry.getRoot();
    launch_root.addFlag("--smoke", config.m_smoke_mode, "Run headless initialization smoke check and exit");
    launch_root.addFlag("--visible", config.m_visible_smoke, "Show GUI windows during --smoke automated UI verification");
    launch_root.addOption("--title", config.m_title, "Main window title");
    launch_root.addOption("--width", config.m_width, "Initial logical window width");
    launch_root.addOption("--height", config.m_height, "Initial logical window height");
    launch_root.addOption("--terminal-cmd", config.m_terminal_command, "Open Terminal tab and run a shell command on startup");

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
        .setMaxMessageBytes(4096u)
        .setMaxLineBytes(8192u)
        .setConsoleOptions(log::ConsoleSinkOptions {}.setColorMode(log::ColorMode::eAlways));
    auto log_guard = log::configure(log_options);
    if (not log_guard) {
        std::cerr << std::format("log::configure failed: {}\n", log_guard.error().message());
        return 1;
    }

    lcf::console_app::AppSession session {std::move(config)};
    if (not session.init()) { return 1; }
    return session.run();
}
