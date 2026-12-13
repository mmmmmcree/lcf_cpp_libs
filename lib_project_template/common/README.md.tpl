# @NAME@

[English](README.md) | [简体中文](README.zh-CN.md)

Independent C++23 library. Target: `@PACKAGE@::@NAME@`.

## Build

    cmake --preset clang
    cmake --build --preset clang-debug
    cmake --build --preset clang-debug --target @NAME@_examples @NAME@_sandbox
    ctest --preset clang-debug

Presets provide `clang`, `gcc`, and `msvc` (plus `*-modules` when C++ named modules are enabled). MSVC requires its developer environment. Regenerate presets via:

    cmake -P cmake/utilities/cmake_presets/generate_cmake_presets.cmake

For compiled libraries, the caller selects `-DBUILD_SHARED_LIBS=ON` or `OFF` at configure time. Header-only targets ignore that choice. A prebuilt package retains its producer's type.

Project configuration lives in `cmake/project/config.cmake`. Tests, `examples/`, and `sandbox/` are registered by default for standalone development and disabled for consumers. Verification (`tests/verify/`) defers GoogleTest acquisition until tests run; optional benchmarks (`@OPTION_PREFIX@_BUILD_BENCHMARKS`) and examples with external `deps.json` are opt-in via CMake Cache.

Out-of-source build directories automatically generate a local `.gitignore` (`*`).

Header-only libraries without third-party dependencies can be used by copying `include/@NAME@`; no generated headers or CMake configuration are required. Compiled libraries use a generated export header, installed with their public headers, so static/shared builds work on Windows as well.

## Consume

    add_subdirectory(path/to/@NAME@)
    target_link_libraries(app PRIVATE @PACKAGE@::@NAME@)

Alternatively install the library and use `find_package(@PACKAGE@ CONFIG REQUIRED)`. Consumers provide third-party packages and runtime DLL deployment.

@dependency_readme@
