# WinMiracastRec

基于 Windows 原生接口的 Miracast 接收端，使用 C++ 开发。

## 功能特性

- 使用 Windows 原生 Wi-Fi Direct / WinRT API 实现 Miracast Sink
- C++17 现代C++开发
- Conan 2 + CMake 构建系统

## 环境要求

- Windows 10 2004+ / Windows 11
- Visual Studio 2022（需安装 C++ 桌面开发工作负载）
- Windows SDK 10.0.19041.0（Miracast 接收端 API 的最低 SDK 版本，需在 Visual Studio Installer 中勾选安装；可在 `CMakeLists.txt` 的 `CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION` 调整）
- [Conan 2](https://docs.conan.io/2/) 包管理器
- CMake 3.20+
- Qt 6.x（本工程通过环境变量 `QT_HOME` 定位 Qt 根目录，例如 `C:\Qt\6.8.3\msvc2022_64`；未设置时回退到该默认路径。建议同时把 `%QT_HOME%\bin` 加入 `PATH`）

## 构建

以下命令均在项目根目录执行，构建产物统一输出到 `build/` 目录
（可执行文件：`build/bin/WinMiracastRec.exe`）。

### Debug

```bash
# 1. 通过 Conan 安装依赖（生成 build/generators/ 下的工具链）
conan install . --build=missing -s build_type=Debug

# 2. 配置并构建
cmake --preset debug
cmake --build build --config Debug
```

### Release

```bash
conan install . --build=missing -s build_type=Release
cmake --preset release
cmake --build build --config Release
```

> Debug / Release 的依赖（如 fmt）是不同配置的二进制包，切换构建类型时需重新执行对应的 `conan install`。

### 不使用 preset 的手动方式

```bash
conan install . --build=missing -s build_type=Debug
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 \
      -DCMAKE_TOOLCHAIN_FILE=build/generators/conan_toolchain.cmake
cmake --build build --config Debug
```

### 运行 Qt 依赖

Qt 根目录由环境变量 `QT_HOME` 指定（如 `C:\Qt\6.8.3\msvc2022_64`），其 `bin` 目录应加入 `PATH`。

构建完成后会自动运行 `windeployqt`（见 `CMakeLists.txt` 的 POST_BUILD 步骤），把 Qt 运行时 DLL 与 `platforms/qwindows.dll` 平台插件部署到 `build/bin/`，因此可直接运行 `build/bin/WinMiracastRec.exe`。

若需手动部署：`%QT_HOME%\bin\windeployqt.exe build\bin\WinMiracastRec.exe`；平台插件找不到时设 `QT_QPA_PLATFORM_PLUGIN_PATH=%QT_HOME%\plugins\platforms`。

## 项目结构

```text
win_miracast_rec/
├── src/
│   └── main.cpp         # 程序入口
├── conanfile.py         # Conan 2 包配置
├── CMakeLists.txt       # CMake 构建配置
├── .gitignore
├── LICENSE              # MIT
└── README.md
```

## 许可证

[MIT](LICENSE)
