cmake_minimum_required(VERSION 3.20)
project(rshell VERSION 1.3.8 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(RSHELL_BUILD_TESTS "Build rshell unit tests" ON)
option(RSHELL_ENABLE_DIAGNOSTICS "Include GUI rendering previews and diagnostic commands" OFF)
option(RSHELL_WINDOWS7_COMPAT "Target Windows 7 SP1 / Server 2008 R2 SP1 (requires MSVC v143 or older)" ON)
option(RSHELL_INPUT_EDIT "Use a standard EDIT control for the AI panel input box (A/B size comparison)" OFF)

# WinCNG 的 ECDH/ECDSA 依赖 BCryptDeriveKey 的 RAW_SECRET（Windows 10+）。
# 只开放 curve25519/ECDH 的服务器必须打开它；Win7 兼容构建不能用。
if(RSHELL_WINDOWS7_COMPAT)
    set(RSHELL_WINCNG_ECDSA_DEFAULT OFF)
else()
    set(RSHELL_WINCNG_ECDSA_DEFAULT ON)
endif()
option(RSHELL_WINCNG_ECDSA
    "WinCNG ECDH/ECDSA support (Windows 10+; needed for servers that only offer ECDH, incompatible with Windows 7)" ${RSHELL_WINCNG_ECDSA_DEFAULT})

if(WIN32 AND RSHELL_WINCNG_ECDSA AND RSHELL_WINDOWS7_COMPAT)
    message(FATAL_ERROR
        "RSHELL_WINCNG_ECDSA 需要 Windows 10+ 的 CNG 接口，不能与 RSHELL_WINDOWS7_COMPAT=ON 同时开启。"
        "Win7 构建请加 -DRSHELL_WINCNG_ECDSA=OFF；要连接只开放 curve25519/ECDH 的服务器，"
        "请用 -DRSHELL_WINDOWS7_COMPAT=OFF 构建（默认启用 CNG ECDH）。")
endif()

if(WIN32 AND RSHELL_WINDOWS7_COMPAT)
    if(MSVC AND MSVC_VERSION GREATER_EQUAL 1950)
        message(FATAL_ERROR
            "Windows 7 compatibility requires MSVC v143 (14.44) or older; MSVC 14.50+ removed legacy Windows support. "
            "Install the v143 toolset and configure a fresh build directory with -T v143,version=14.44. "
            "Use -DRSHELL_WINDOWS7_COMPAT=OFF only for a modern-Windows build.")
    endif()
    add_compile_definitions(WINVER=0x0601 _WIN32_WINNT=0x0601 NTDDI_VERSION=0x06010000)
endif()

# 图标资源（src/res/rshell.rc -> src/res/rshell.ico）需要 RC 语言；
# 图标由 tools/make_icon.py 生成，改了设计重跑一次脚本即可。
if(WIN32)
    enable_language(RC)
endif()

# ---------------------------------------------------------------------------
# MSVC 运行库：默认 /MT 静态链接
#   exe 自带 CRT，分发时目标机不需要安装 VC++ 2015-2022 运行库，拷一个 exe 就能跑。
#   代价：rshell-gui.exe 约 +300 KB（747 KB -> 1.06 MB），但仍小于"exe + 3 个 CRT DLL"
#   的 1.6 MB。需要 /MD（例如目标机已统一装好运行库、想减小下载体积）时：
#       cmake -S . -B build_cmake -DRSHELL_STATIC_CRT=OFF
# ---------------------------------------------------------------------------
option(RSHELL_STATIC_CRT "静态链接 MSVC 运行库（/MT），分发无需 VC++ 运行库" ON)

if(MSVC)
    add_compile_options(/utf-8 /W4 /permissive-)
    # 体积优先：/Os 比默认的 /O2 少约 10% 代码段（GUI -290 KB、CLI -135 KB）。
    # 实测终端解析吞吐（24 MB 回放）与 /O2 完全一致，因此默认整体用 /Os。
    add_compile_options(/Os)
    # 少数热点仍用 /O2：终端解析、SFTP 传输缓冲、字符串工具（实测体积代价 < 1 KB）
    set_source_files_properties(src/core/terminal.cpp src/core/sftp_client.cpp src/core/util.cpp
        PROPERTIES COMPILE_OPTIONS "/O2")
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    # vcpkg 的 *-static 三元组使用 /MT 运行库，必须保持一致
    if(DEFINED VCPKG_TARGET_TRIPLET AND VCPKG_TARGET_TRIPLET MATCHES "static")
        set(RSHELL_STATIC_CRT ON)
    endif()
    if(RSHELL_STATIC_CRT)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        message(STATUS "MSVC 运行库: /MT (静态链接，分发时不需要 VC++ 运行库)")
    else()
        # cl 默认就是 /MT，这里必须显式写 DLL，否则 OFF 等于没生效
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        message(STATUS "MSVC 运行库: /MD (目标机需要安装 VC++ 2015-2022 运行库)")
    endif()
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# 依赖：libssh2 (BSD-3-Clause) + 系统加密后端
#   Windows 默认使用 WinCNG（BCrypt，无第三方依赖）
#   如需 ed25519 支持，用 -DRSHELL_CRYPTO_BACKEND=OpenSSL 并让 CMake 找到 OpenSSL
#   Linux/macOS 优先使用系统 libssh2（通常已带 OpenSSL）
# ---------------------------------------------------------------------------
set(RSHELL_CRYPTO_BACKEND "" CACHE STRING
    "libssh2 crypto backend when building the vendored copy (WinCNG/OpenSSL/mbedTLS)")

find_package(PkgConfig QUIET)
set(RSHELL_HAVE_SYSTEM_LIBSSH2 FALSE)
if(NOT WIN32)
    find_package(libssh2 CONFIG QUIET)
    if(TARGET libssh2::libssh2)
        set(RSHELL_LIBSSH2_TARGET libssh2::libssh2)
        set(RSHELL_HAVE_SYSTEM_LIBSSH2 TRUE)
    elseif(PkgConfig_FOUND)
        pkg_check_modules(LIBSSH2 IMPORTED_TARGET libssh2)
        if(TARGET PkgConfig::LIBSSH2)
            set(RSHELL_LIBSSH2_TARGET PkgConfig::LIBSSH2)
            set(RSHELL_HAVE_SYSTEM_LIBSSH2 TRUE)
        endif()
    endif()
endif()

if(NOT RSHELL_HAVE_SYSTEM_LIBSSH2)
    include(FetchContent)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
    set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(BUILD_TESTING_SAVED ${BUILD_TESTING})
    set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(ENABLE_ZLIB_COMPRESSION OFF CACHE BOOL "" FORCE)
    set(CLEAR_MEMORY ON CACHE BOOL "" FORCE)
    if(WIN32 AND (NOT RSHELL_CRYPTO_BACKEND OR RSHELL_CRYPTO_BACKEND STREQUAL "WinCNG"))
        # 把 rshell 的选项转给 vendored libssh2；OpenSSL 后端自带 ECDH，不需要这个开关。
        set(ENABLE_ECDSA_WINCNG ${RSHELL_WINCNG_ECDSA} CACHE BOOL "WinCNG ECDSA support" FORCE)
    endif()
    if(RSHELL_CRYPTO_BACKEND)
        set(CRYPTO_BACKEND ${RSHELL_CRYPTO_BACKEND} CACHE STRING "" FORCE)
    endif()

    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/libssh2/CMakeLists.txt)
        message(STATUS "Using vendored libssh2: third_party/libssh2")
        add_subdirectory(third_party/libssh2 EXCLUDE_FROM_ALL)
        set(RSHELL_LIBSSH2_QUIESCENT TRUE)
    else()
        FetchContent_Declare(libssh2
            GIT_REPOSITORY https://github.com/libssh2/libssh2.git
            GIT_TAG libssh2-1.11.1
            GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(libssh2)
    endif()
    set(RSHELL_LIBSSH2_TARGET libssh2)

    # 内嵌 Monocypher 提供 Ed25519/X25519，补上 WinCNG 后端缺失的密钥登录算法。
    if(WIN32 AND (NOT RSHELL_CRYPTO_BACKEND OR RSHELL_CRYPTO_BACKEND STREQUAL "WinCNG"))
        set(RSHELL_MONOCYPHER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/monocypher")
        # libssh2 是别名，真正的静态库目标名是 libssh2_static。
        target_compile_definitions(libssh2_static PRIVATE LIBSSH2_ED25519_MONOCYPHER)
        target_sources(libssh2_static PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libssh2/src/wincng_ed25519.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libssh2/src/wincng_keys.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libssh2/src/wincng_ppk.c"
            "${RSHELL_MONOCYPHER_DIR}/monocypher.c"
            "${RSHELL_MONOCYPHER_DIR}/monocypher-ed25519.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/argon2.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/core.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/encoding.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/ref.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/thread.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/blake2/blake2b.c")
        target_include_directories(libssh2_static PRIVATE
            "${RSHELL_MONOCYPHER_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/blake2")
        target_compile_definitions(libssh2_static PRIVATE
            LIBSSH2_ED25519_MONOCYPHER ARGON2_NO_THREADS)
        set_source_files_properties(
            "${RSHELL_MONOCYPHER_DIR}/monocypher.c"
            "${RSHELL_MONOCYPHER_DIR}/monocypher-ed25519.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/argon2.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/core.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/encoding.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/ref.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/thread.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/argon2/blake2/blake2b.c"
            PROPERTIES C_STANDARD 99)
    endif()
endif()

message(STATUS "libssh2 target: ${RSHELL_LIBSSH2_TARGET}")


# ---------------------------------------------------------------------------
# 核心库（可复用于 GUI / 单元测试）
# ---------------------------------------------------------------------------
add_library(rshell_core STATIC
    src/core/util.cpp
    src/core/ini.cpp              # sessions.ini / ai.ini / ui.ini / config 共用同一套读写
    src/core/config.cpp
    src/core/progress.cpp
    src/core/secret.cpp             # 口令/密钥的内存卫生：清零、锁页、随机字节
    src/core/credential_store.cpp
    src/core/protected_secret.cpp
    src/core/vault.cpp
    src/core/ssh_session.cpp
    src/core/connection_plan.cpp    # 会话配置 + 内存口令 -> ConnectionOptions
    src/core/proxy.cpp
    src/core/sftp_client.cpp
)

if(WIN32)
    # 拖出下载用的虚拟文件数据对象（OLE）
    target_sources(rshell_core PRIVATE src/core/dnd_virtual_file.cpp)
    target_link_libraries(rshell_core PUBLIC ole32 shell32)
endif()

# src/ 按层分了目录：app（入口与两个前端）/ core（CLI 与 GUI 共用的功能核心）/
# ui（只在 GUI 里的界面层）/ ai / mcp / res（图标与资源 ID）。
# include 仍写裸文件名（#include "util.h"），靠下面这些搜索路径解析：源码里几百处
# include 一处都不用改，也不会因为漏改一处编译不过；代价是 include 行本身看不出
# 文件在哪个目录，找文件按上面的层名找。
target_include_directories(rshell_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/app
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ui
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ai
    ${CMAKE_CURRENT_SOURCE_DIR}/src/mcp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/res)
# rshell 一律按 Unicode 编译：核心和 GUI 都是 std::wstring + W 后缀 API。
# 这个开关挂在构建上而不是散在各 .cpp 里，是因为共享头（ui_dialog.h、ui_menu.h）里的
# LPCWSTR 默认参数依赖它——漏掉任何一个 TU，同一个头就会按 ANSI 口味展开、编译不过。
# 只给 rshell_core 和用它的应用，不惊动 vendored libssh2。
target_compile_definitions(rshell_core PUBLIC UNICODE _UNICODE)
target_link_libraries(rshell_core PUBLIC ${RSHELL_LIBSSH2_TARGET})
if(RSHELL_LIBSSH2_QUIESCENT)
    # The bundled SFTP backend can flush pending read packets before yielding.
    target_compile_definitions(rshell_core PUBLIC RSHELL_LIBSSH2_QUIESCENT=1)
endif()


if(WIN32)
    target_link_libraries(rshell_core PUBLIC ws2_32 crypt32 shell32 bcrypt ncrypt)
endif()

# ---------------------------------------------------------------------------
# CLI 可执行文件
# ---------------------------------------------------------------------------
add_executable(rshell
    src/app/main.cpp
    src/app/cli.cpp
    src/app/sftp_shell.cpp
    src/app/console_io.cpp     # 控制台版 readLine/readPassword：只有 CLI 需要，GUI 不链
)
if(WIN32)
    # exe 图标（资源管理器里显示的那个）
    target_sources(rshell PRIVATE src/res/rshell.rc)
endif()
target_link_libraries(rshell PRIVATE rshell_core)

if(WIN32)
    set_target_properties(rshell PROPERTIES OUTPUT_NAME "rshell")
endif()

# ---------------------------------------------------------------------------
# GUI 可执行文件（Win32 原生窗口 + 内置终端）
# ---------------------------------------------------------------------------
if(WIN32)
    # AI 功能只编进 GUI：CLI 不接入，体积保持 0 增量。
    # winhttp 也只挂在 rshell_gui 上，rshell_core 不感知 HTTP。
    set(RSHELL_AI_SOURCES
        src/core/http_win.cpp
        src/core/ai_json.cpp   # JSON / SSE 解析：AI、检查更新、MCP 三处共用，所以不在 ai/
        src/ai/ai_perf.cpp
        src/ai/ai_client.cpp
        src/ai/ai_tools.cpp
        src/ai/ai_agent.cpp
        src/ai/ai_session.cpp
        src/ai/ai_search.cpp
        src/ai/ai_settings.cpp
        src/ai/md.cpp
        src/mcp/mcp_protocol.cpp
        src/mcp/mcp_http.cpp
        src/mcp/mcp_server.cpp
    )

    add_executable(rshell_gui WIN32
        src/app/gui_main.cpp
        src/ui/ui_gdi.cpp         # GUI / AI 面板共用的绘制原语与文本度量
        src/ui/ui_fonts.cpp       # 字体创建与「字体是否装了」探测
        src/ui/ui_dialog.cpp      # 自绘对话框的控件层
        src/ui/ui_menu.cpp        # 自绘弹出菜单（☰ 主菜单 / 文件区右键菜单共用）
        src/ui/ui_fileicons.cpp   # 按扩展名自绘的文件类型图标
        src/ui/ui_filelist.cpp    # 远端文件列表：行几何、滚动、命中与绘制
        src/ui/ui_dnd.cpp         # 远端文件拖出：OLE 拖动源与事件翻译
        src/ui/ui_message.cpp     # 自绘消息框（信息/警告/错误/询问）
        src/ui/ui_prompt.cpp      # 单行输入与口令对话框
        src/ui/ui_secrets.cpp     # 保险库状态与「口令存到哪里」的界面文案
        src/ui/ui_sessions.cpp    # 会话管理窗口（列表 + 表单 + 保存/删除/清除口令）
        src/ui/ui_remote_edit.cpp # 远端文件的本地编辑副本与自动回传状态机
        src/ui/ui_statusbar.cpp   # 状态栏：连接状态、指标文案、右侧按钮与悬停详情窗
        src/ui/ui_chrome.cpp      # 标题栏、侧栏按钮与 UI 动画状态机
        src/ui/ui_vault.cpp       # 密码保险库的「新建 / 解锁」对话框与菜单入口
        src/ui/ui_placement.cpp   # 窗口几何：最小 / 默认尺寸、上次位置的保存与还原
        src/ui/ui_update.cpp      # 检查更新的界面：版本胶囊、下载与更新助手交接
        src/ui/ui_mcp_approval.cpp # MCP 高危工具的悬浮审批卡
        src/ui/ui_mcp_settings.cpp # MCP 服务的开关、权限与连接信息
        src/ui/ui_terminal_paint.cpp # 终端网格绘制：分段、字体切段、光标与组字串
        src/ui/ui_term_input.cpp    # 终端输入编码与命中几何
        src/ui/ui_hostkey.cpp       # 首次连接的主机指纹确认
        src/ui/ui_layout.cpp        # 主窗口布局规划：各面板分多少地方
        src/ui/ui_session_tabs.cpp  # 顶部会话标签条：布局、命中与绘制
        src/ui/ui_transfers.cpp   # 传输面板：状态栏胶囊 + 逐项列表的几何、命中与绘制
        src/ui/ui_log.cpp         # ~/.rshell/gui.log 轻量日志
        src/core/terminal.cpp
        src/core/ssh_shell.cpp
        src/core/session_store.cpp
        src/core/remote_fs.cpp
        ${RSHELL_AI_SOURCES}
        src/ai/ai_ssh_backend.cpp   # 依赖 RemoteFs，只编进 GUI
        src/ai/ai_panel.cpp         # GDI 自绘面板，只编进 GUI
        src/ai/ai_tab.cpp           # AI 标签页：子窗口 + 工作线程
        src/ai/md_render.cpp        # Markdown 的 GDI 排版
        src/core/update_check.cpp     # 检查 GitHub 新版本（只编进 GUI）
        src/res/rshell.rc
    )
    target_compile_definitions(rshell_gui PRIVATE RSHELL_VERSION="${PROJECT_VERSION}")
    if(RSHELL_ENABLE_DIAGNOSTICS)
        target_compile_definitions(rshell_gui PRIVATE RSHELL_ENABLE_DIAGNOSTICS=1)
    endif()
    if(RSHELL_INPUT_EDIT)
        target_compile_definitions(rshell_gui PRIVATE RSHELL_INPUT_EDIT=1)
    endif()
    target_compile_definitions(rshell PRIVATE RSHELL_VERSION="${PROJECT_VERSION}")
    target_link_libraries(rshell_gui PRIVATE rshell_core comdlg32 comctl32 user32 gdi32 gdiplus dwmapi ole32 uuid imm32 winhttp shell32)
    set_target_properties(rshell_gui PROPERTIES OUTPUT_NAME "rshell-gui")
endif()

# 检查标准库/第三方静态库是否意外引入 Win8+ API，不能只检查我们自己的源码。
if(WIN32 AND MSVC AND RSHELL_WINDOWS7_COMPAT)
    get_filename_component(RSHELL_LINKER_DIRECTORY "${CMAKE_LINKER}" DIRECTORY)
    find_program(RSHELL_DUMPBIN dumpbin HINTS "${RSHELL_LINKER_DIRECTORY}" REQUIRED)
    foreach(target rshell rshell_gui)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                "-DEXECUTABLE=$<TARGET_FILE:${target}>" "-DDUMPBIN=${RSHELL_DUMPBIN}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_win7_imports.cmake"
            VERBATIM)
    endforeach()
endif()

# ---------------------------------------------------------------------------
# 单元测试（不依赖网络，不需要 SSH 服务器）
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# 端到端测试（需要 Python 3 + paramiko；本地拉起临时 SFTP 服务器）
# ---------------------------------------------------------------------------
find_package(Python3 COMPONENTS Interpreter QUIET)
if(RSHELL_BUILD_TESTS AND Python3_Interpreter_FOUND)
    # 代理连通性：本地 SSH + SOCKS5 / HTTP CONNECT（都要求认证）
    add_custom_target(rshell_proxy_e2e
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/proxy_test.py
                --exe $<TARGET_FILE:rshell>
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        DEPENDS rshell
        COMMENT "运行 SOCKS5 / HTTP CONNECT 代理连通性测试"
        USES_TERMINAL)
endif()

if(RSHELL_BUILD_TESTS AND Python3_Interpreter_FOUND)
    add_custom_target(rshell_e2e
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e_test.py
                --exe $<TARGET_FILE:rshell>
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        DEPENDS rshell
        COMMENT "运行 rshell 端到端测试（put/get/mkdir/rm/rename/chmod/exec/密钥认证）"
        USES_TERMINAL)
endif()

if(RSHELL_BUILD_TESTS)
    enable_testing()
    add_executable(rshell_tests tests/test_main.cpp src/core/terminal.cpp src/core/session_store.cpp)
    if(WIN32)
        # AI 的 JSON / SSE 解析是纯逻辑，放进单元测试；CLI 仍不包含
        target_sources(rshell_tests PRIVATE ${RSHELL_AI_SOURCES})
        target_link_libraries(rshell_tests PRIVATE rshell_core winhttp)
    else()
        target_link_libraries(rshell_tests PRIVATE rshell_core)
    endif()
    add_test(NAME rshell_tests COMMAND rshell_tests)

    if(WIN32)
        # 隐藏窗口回归：直接调用 GUI 的标签、事件分发及连接清理路径。
        add_executable(rshell_gui_tabs_probe tests/gui_tabs_probe.cpp
            src/core/terminal.cpp src/core/ssh_shell.cpp src/core/session_store.cpp src/core/remote_fs.cpp
            src/ui/ui_gdi.cpp src/ui/ui_fonts.cpp src/ui/ui_dialog.cpp src/ui/ui_menu.cpp src/ui/ui_fileicons.cpp
            src/ui/ui_filelist.cpp src/ui/ui_dnd.cpp src/ui/ui_message.cpp src/ui/ui_prompt.cpp src/ui/ui_secrets.cpp
            src/ui/ui_sessions.cpp src/ui/ui_remote_edit.cpp src/ui/ui_statusbar.cpp src/ui/ui_chrome.cpp src/ui/ui_vault.cpp src/ui/ui_placement.cpp
            src/ui/ui_update.cpp
            src/ui/ui_mcp_approval.cpp src/ui/ui_mcp_settings.cpp src/ui/ui_terminal_paint.cpp
            src/ui/ui_term_input.cpp src/ui/ui_hostkey.cpp src/ui/ui_session_tabs.cpp src/ui/ui_layout.cpp
            src/ui/ui_transfers.cpp src/ui/ui_log.cpp
            src/ai/ai_panel.cpp src/ai/ai_tab.cpp src/ai/ai_ssh_backend.cpp src/ai/md_render.cpp
            src/core/update_check.cpp ${RSHELL_AI_SOURCES})
        target_compile_definitions(rshell_gui_tabs_probe PRIVATE
            RSHELL_VERSION="${PROJECT_VERSION}" RSHELL_ENABLE_DIAGNOSTICS=1)
        target_link_libraries(rshell_gui_tabs_probe PRIVATE rshell_core
            comdlg32 comctl32 user32 gdi32 gdiplus dwmapi ole32 uuid imm32 winhttp shell32)
        add_test(NAME rshell_gui_tabs COMMAND rshell_gui_tabs_probe)

        # 自更新测试：仅在临时目录启动，绝不覆盖正在运行的 rshell。
        add_executable(rshell_update_fixture WIN32 tests/update_fixture.cpp)
        if(Python3_Interpreter_FOUND)
            add_test(NAME rshell_update_helper
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/update_helper_e2e.py
                        --gui $<TARGET_FILE:rshell_gui> --fixture $<TARGET_FILE:rshell_update_fixture>)
        endif()

        # AI 工具链对真实 SSH/SFTP 的冒烟测试（需先启动 tests/sftp_test_server.py）
        add_executable(rshell_ai_probe tests/ai_tools_probe.cpp
            src/core/remote_fs.cpp src/ai/ai_ssh_backend.cpp ${RSHELL_AI_SOURCES})
        target_link_libraries(rshell_ai_probe PRIVATE rshell_core winhttp)

        # 不联网检查跨线程取消作用域与排队任务撤销；可另外连接测试服务器做回归。
        add_executable(rshell_remote_cancel_probe tests/remote_cancel_probe.cpp
            src/core/remote_fs.cpp src/ai/ai_ssh_backend.cpp ${RSHELL_AI_SOURCES})
        target_link_libraries(rshell_remote_cancel_probe PRIVATE rshell_core winhttp)
        add_test(NAME rshell_remote_cancel COMMAND rshell_remote_cancel_probe)

        # 内置 MCP 服务：回环 HTTP + 假后端，验证握手、权限开关和认证。
        add_executable(rshell_mcp_probe tests/mcp_http_probe.cpp ${RSHELL_AI_SOURCES})
        target_compile_definitions(rshell_mcp_probe PRIVATE
            RSHELL_VERSION="${PROJECT_VERSION}")
        target_link_libraries(rshell_mcp_probe PRIVATE rshell_core winhttp)
        add_test(NAME rshell_mcp COMMAND rshell_mcp_probe)

        # 限速本地 fixture 验证传输期间同一连接上的交互/FIFO/取消隔离。
        # python tests/transfer_interaction_e2e.py --exe <此目标路径>
        add_executable(rshell_transfer_interaction_probe tests/transfer_interaction_probe.cpp
            src/core/remote_fs.cpp)
        target_link_libraries(rshell_transfer_interaction_probe PRIVATE rshell_core)

        # 运行内存分布探针：按子系统逐项量 PrivateUsage / WorkingSet 增量。
        # python tests/mem_e2e.py --exe <此目标路径>
        add_executable(rshell_mem_probe tests/mem_probe.cpp
            src/core/terminal.cpp src/core/ssh_shell.cpp src/core/remote_fs.cpp
            src/ui/ui_gdi.cpp src/ui/ui_fonts.cpp src/ai/md_render.cpp src/ai/md.cpp)
        target_link_libraries(rshell_mem_probe PRIVATE rshell_core psapi user32 gdi32 gdiplus)

        # 参照底噪：最小 Win32 窗口进程自报各阶段 private commit，
        # 用来判断 rshell-gui 的空闲底噪里有多少是 Win32 进程本身的开销。
        add_executable(rshell_win32_floor WIN32 tests/win32_floor.cpp)
        target_link_libraries(rshell_win32_floor PRIVATE psapi user32 gdi32 gdiplus d2d1 dwrite)
    endif()

    # 无 GUI 的交互式 shell 冒烟测试（配合 tests/sftp_test_server.py 使用）
    add_executable(rshell_shell_probe tests/shell_probe.cpp src/core/ssh_shell.cpp)
    target_link_libraries(rshell_shell_probe PRIVATE rshell_core)

    # 离屏回放：把抓到的原始输出喂给终端模拟器并打印文本网格（排查 TUI 渲染问题）
    add_executable(rshell_term_replay tests/replay.cpp src/core/terminal.cpp)
    target_link_libraries(rshell_term_replay PRIVATE rshell_core)
endif()
