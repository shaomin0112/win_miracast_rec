cmake_minimum_required(VERSION 3.20)

if(POLICY CMP0091)
    cmake_policy(SET CMP0091 NEW)
endif()

# Windows SDK 版本：Miracast 接收端 API 最低要求 10.0.19041.0
# 用 CMAKE_SYSTEM_VERSION 固定 VS 生成器使用的 SDK 版本
set(CMAKE_SYSTEM_VERSION "10.0.19041.0" CACHE STRING "Windows SDK version to target")

project(WinMiracastRec)

# ## C++ 标准
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ## Qt (AUTOMOC 必须在 add_executable 之前)
set(CMAKE_AUTOMOC ON)

# Qt 根目录：优先使用环境变量 QT_HOME，否则回退到默认安装路径
if(DEFINED ENV{QT_HOME} AND NOT "$ENV{QT_HOME}" STREQUAL "")
    set(QT_ROOT "$ENV{QT_HOME}")
else()
    set(QT_ROOT "C:/Qt/6.8.3/msvc2022_64")
endif()

# 放在 conan 路径之前
list(PREPEND CMAKE_PREFIX_PATH "${QT_ROOT}")
find_package(Qt6 REQUIRED COMPONENTS Widgets)

# ## conan 依赖
find_package(fmt REQUIRED CONFIG)

# 源文件
file(GLOB_RECURSE SRC "src/*.cpp" "src/*.hpp" "src/*.h")

include_directories(${PROJECT_SOURCE_DIR}/)

# C++/WinRT 投影头文件：使用最新已安装 SDK 的 cppwinrt。
# 原因：19041 SDK 自带的 cppwinrt 有缺陷（缺 winrt::impl::wait_for 等自由函数），无法编译。
# 投影头是纯编译期代码，与目标平台版本（CMAKE_SYSTEM_VERSION）解耦；运行时目标仍由 CMAKE_SYSTEM_VERSION 决定。
if(DEFINED ENV{WindowsSdkDir} AND NOT "$ENV{WindowsSdkDir}" STREQUAL "")
    set(_winrt_sdk_root "$ENV{WindowsSdkDir}")
else()
    # 非 VS 开发环境（如从普通 shell 跑 cmake）时 WindowsSdkDir 未设置，回退到标准 SDK 根
    set(_winrt_sdk_root "C:/Program Files (x86)/Windows Kits/10/")
endif()
file(GLOB _winrt_candidates LIST_DIRECTORIES true "${_winrt_sdk_root}Include/10.0.*")
list(SORT _winrt_candidates ORDER DESCENDING)
set(_winrt_cppwinrt "")
foreach(_dir IN LISTS _winrt_candidates)
    if(EXISTS "${_dir}/cppwinrt")
        set(_winrt_cppwinrt "${_dir}/cppwinrt")
        break()
    endif()
endforeach()
if(NOT _winrt_cppwinrt)
    set(_winrt_cppwinrt "${_winrt_sdk_root}Include/$ENV{WindowsSDKVersion}cppwinrt")
endif()
include_directories("${_winrt_cppwinrt}")
message(STATUS "C++/WinRT headers: ${_winrt_cppwinrt}")

# 创建可执行文件
add_executable(${PROJECT_NAME} ${SRC})

# 输出到 build/bin（不附加 Debug/Release 子目录）
set_target_properties(${PROJECT_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
)
foreach(CONFIG ${CMAKE_CONFIGURATION_TYPES})
    string(TOUPPER ${CONFIG} CONFIG_UPPER)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_${CONFIG_UPPER} ${CMAKE_BINARY_DIR}/bin
    )
endforeach()

# ## 编译器选项 (MSVC)
if("${CMAKE_CXX_COMPILER_ID}" STREQUAL "MSVC")
    add_definitions(-DWINVER=0x0A00)
    add_definitions(-D_WIN32_WINNT=0x0A00)
    add_definitions(-DNOMINMAX=1)
    add_definitions(-DWINRT_LEAN_AND_MEAN)

    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /EHsc")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /utf-8")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /permissive-")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /MP")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /Zc:__cplusplus")
    string(REGEX REPLACE "/W[0-4]" "/W4" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")

    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /Zi")

    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS_RELEASE} /DEBUG /OPT:REF /OPT:ICF")
endif()

# ## 链接依赖
target_link_libraries(${PROJECT_NAME}
    PRIVATE
    fmt::fmt
    windowsapp
    Qt6::Widgets
)

# ## 构建后自动部署 Qt 运行库（DLL + platforms 插件）到输出目录，
# 避免直接运行 exe 时报“找不到 Qt6Guid.dll / Qt6Widgetsd.dll”。
if(WIN32)
    find_program(QT_WINDEPLOYQT windeployqt HINTS "${QT_ROOT}/bin")
    if(QT_WINDEPLOYQT)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            COMMAND "${QT_WINDEPLOYQT}" "$<IF:$<CONFIG:Debug>,--debug,--release>" "$<TARGET_FILE:${PROJECT_NAME}>"
            COMMENT "Deploying Qt runtime libraries to output dir"
            VERBATIM)
    endif()
endif()

