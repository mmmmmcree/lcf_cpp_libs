# @NAME@

[English](README.md) | [简体中文](README.zh-CN.md)

独立的 C++23 库。目标：`@PACKAGE@::@NAME@`。

## 构建

    cmake --preset clang
    cmake --build --preset clang-debug
    cmake --build --preset clang-debug --target @NAME@_examples @NAME@_sandbox
    ctest --preset clang-debug

预设提供 `clang`、`gcc`、`msvc`（及开启命名模块后的 `*-modules`）。MSVC 需要开发者环境。可通过以下命令重新生成预设：

    cmake -P cmake/utilities/cmake_presets/generate_cmake_presets.cmake

编译型库由调用者在配置时通过 `-DBUILD_SHARED_LIBS=ON` 或 `OFF` 选择类型。纯头文件目标忽略此选项。预编译包保留构建该包时选定的类型。

项目配置位于 `cmake/project/config.cmake`。测试、`examples/`、`sandbox/` 仅在独立开发时默认注册，作为消费者使用时默认关闭。`tests/verify/` 会将 GoogleTest 延迟到测试执行时获取；基准测试（`@OPTION_PREFIX@_BUILD_BENCHMARKS`）及带外部 `deps.json` 的示例默认关闭，可在 CMake Cache 中按需开启。

源码外构建目录会自动生成独立的 `.gitignore`（`*`）。

没有第三方依赖的纯头文件库可直接复制 `include/@NAME@` 使用，不需要生成头文件或运行 CMake 配置。编译型库使用生成的导出头文件，并将其与公共头文件一同安装，因此 Windows 上也支持静态和动态库构建。

## 使用

    add_subdirectory(path/to/@NAME@)
    target_link_libraries(app PRIVATE @PACKAGE@::@NAME@)

也可以先安装本库，再使用 `find_package(@PACKAGE@ CONFIG REQUIRED)`。第三方依赖包和运行时 DLL 部署由消费者提供和负责。

## 常规依赖

本项目生成时的依赖选项为 `WITH_DEPS=@WITH_DEPS@`。

@dependency_readme_zh@
