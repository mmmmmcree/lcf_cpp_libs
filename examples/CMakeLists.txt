# Cross-library examples consuming workspace targets directly.

include("${CMAKE_SOURCE_DIR}/lib_project_template/common/cmake/utilities/dependencies/deps_manifest.cmake")

option(LCF_EXAMPLE_CONSOLE_APP "Build console_app example (console + cli + log + pty + vterm + window + UI backend; fetches ImGui)" OFF)

if(LCF_EXAMPLE_CONSOLE_APP)
    if(NOT TARGET LCFCli::cli AND EXISTS "${CMAKE_SOURCE_DIR}/cli/CMakeLists.txt")
        add_subdirectory("${CMAKE_SOURCE_DIR}/cli" "${CMAKE_BINARY_DIR}/libraries/cli")
    endif()
    if(NOT TARGET LCFPty::pty AND EXISTS "${CMAKE_SOURCE_DIR}/pty/CMakeLists.txt")
        add_subdirectory("${CMAKE_SOURCE_DIR}/pty" "${CMAKE_BINARY_DIR}/libraries/pty")
    endif()
    if(NOT TARGET LCFVterm::vterm AND EXISTS "${CMAKE_SOURCE_DIR}/vterm/CMakeLists.txt")
        add_subdirectory("${CMAKE_SOURCE_DIR}/vterm" "${CMAKE_BINARY_DIR}/libraries/vterm")
    endif()
    set(_missing_targets)
    foreach(_req_target IN ITEMS LCFConsole::console LCFCli::cli LCFLog::log LCFPty::pty LCFVterm::vterm LCFWindow::window)
        if(NOT TARGET ${_req_target})
            list(APPEND _missing_targets "${_req_target}")
        endif()
    endforeach()
    if(_missing_targets)
        message(FATAL_ERROR
            "LCF_EXAMPLE_CONSOLE_APP=ON requires workspace targets: ${_missing_targets}. "
            "Include console, cli, log, pty, vterm, and window in LCF_LIBRARIES.")
    endif()
    add_subdirectory(console_app)
endif()
