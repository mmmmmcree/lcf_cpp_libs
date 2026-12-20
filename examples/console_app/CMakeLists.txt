lcf_fetch_deps_manifest("${CMAKE_CURRENT_LIST_DIR}/deps.json")

set(console_app_target lcf_example_console_app)

set(imgui_sources
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
)
set(console_app_sources
    # Entry point
    main.cpp

    # Layer 1: isolated single-library subsystems
    console/console_host.cpp
    console/vt_stream_adapter.cpp
    pty/pty_poller_host.cpp
    pty/pty_process.cpp
    vterm/terminal_emulator.cpp
    cli/command_engine.cpp

    # Layer 2: application wiring & pipelines
    app/console_pty_pipeline.cpp
    app/route_address.cpp
    app/console_tree.cpp
    app/terminal_pipeline.cpp
    app/terminal_workspace.cpp
    app/input_router.cpp
    app/app_session.cpp
    app/smoke_test.cpp

    # Layer 3: decoupled presentation (window + console + vterm + ImGui)
    ui/imgui/imgui_console_view.cpp
    ui/imgui/imgui_lcf_win.cpp
    ui/imgui/imgui_split_layout.cpp
    ui/imgui/imgui_terminal_view.cpp
    ui/imgui/imgui_ui_surface.cpp
)
set(imgui_backend_defines)
set(imgui_backend_libs)
set(console_app_defines)

if(WIN32)
    list(APPEND imgui_sources "${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp")
    list(APPEND console_app_sources ui/imgui/renderer_dx11.cpp)
    list(APPEND imgui_backend_defines NOMINMAX WIN32_LEAN_AND_MEAN IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS)
    list(APPEND imgui_backend_libs d3d11 dxgi d3dcompiler imm32)
    list(APPEND console_app_defines NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
elseif(APPLE)
    enable_language(OBJCXX)
    list(APPEND imgui_sources "${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm")
    list(APPEND console_app_sources ui/imgui/renderer_metal.mm)
    list(APPEND imgui_backend_libs "-framework Metal" "-framework QuartzCore" "-framework Cocoa")
elseif(UNIX)
    list(APPEND imgui_sources "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp")
    list(APPEND console_app_sources ui/imgui/renderer_opengl.cpp)
    list(APPEND imgui_backend_libs ${CMAKE_DL_LIBS})
else()
    message(FATAL_ERROR "Unsupported platform for ${console_app_target}.")
endif()

add_library(${console_app_target}_imgui STATIC EXCLUDE_FROM_ALL ${imgui_sources})
target_include_directories(${console_app_target}_imgui PUBLIC
    "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends"
)
target_compile_definitions(${console_app_target}_imgui
    PUBLIC IMGUI_USE_WCHAR32
    PRIVATE ${imgui_backend_defines}
)
target_link_libraries(${console_app_target}_imgui PUBLIC ${imgui_backend_libs})
set_target_properties(${console_app_target}_imgui PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES OFF
)

add_executable(${console_app_target} ${console_app_sources})
target_link_libraries(${console_app_target} PRIVATE
    LCFConsole::console
    LCFCli::cli
    LCFLog::log
    LCFPty::pty
    LCFVterm::vterm
    LCFWindow::window
    ${console_app_target}_imgui
)
target_include_directories(${console_app_target} PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
target_compile_definitions(${console_app_target} PRIVATE ${console_app_defines})
set_target_properties(${console_app_target} PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    CXX_SCAN_FOR_MODULES OFF
)
if(MSVC)
    target_compile_options(${console_app_target} PRIVATE /W4 /permissive- /Zc:__cplusplus /Zc:preprocessor)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${console_app_target} PRIVATE -Wall -Wextra)
endif()

if(APPLE)
    set_target_properties(${console_app_target}_imgui ${console_app_target} PROPERTIES
        OBJCXX_STANDARD 23
        OBJCXX_STANDARD_REQUIRED ON
        OBJCXX_EXTENSIONS OFF
    )
    target_compile_options(${console_app_target}_imgui PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
    target_compile_options(${console_app_target} PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc;-Wall;-Wextra>")
endif()
