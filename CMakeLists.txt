# ============================================================================
# Xraya 构建脚本（T01 构建基座）
#
# 本文件是**唯一**需要随业务模块增长而改动的构建脚本：
#   · src/ 下的 .cpp/.h 用 GLOB_RECURSE + CONFIGURE_DEPENDS 自动收集，
#     新增模块（parser/core/store/ui）无需再手改这里；
#   · tests/ 下的 .cpp 同样自动收集，新增测试文件自动进入 xraya_tests；
#   · 业务代码编成静态库 xraya_core，主程序与测试共用一份编译产物。
#
# 注意：CMake 官方文档对 GLOB 的保留意见是"新增文件后不会自动重新配置"，
#       CONFIGURE_DEPENDS 正是为解决这一点而存在（Ninja/Make 构建时自动重跑
#       CMake）。本项目据此采用，属于可接受的现代做法。
# ============================================================================

# 3.24+ 才能使用 $<LINK_LIBRARY:WHOLE_ARCHIVE,...>（见下方静态库链接处的说明）
cmake_minimum_required(VERSION 3.24)

project(Xraya
    VERSION 0.1.0
    DESCRIPTION "Xray proxy client GUI built with C++ and Qt Widgets"
    LANGUAGES CXX
)

# C++23：本机 GCC 16.2.1 完整支持（std::expected / std::print / ranges / std::to_underlying）
# 注意：需要 GCC 13+ 或 Clang 17+；较老编译器请在 -DCMAKE_CXX_STANDARD=20 降级
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# 构建加速
# ---------------------------------------------------------------------------

# mold：比 GNU ld / lld 快数倍的链接器。本机已装（/usr/bin/mold）。
# 用 AUTO 探测：装了就用，没装静默退回默认链接器，不会让别人的机器构建失败。
option(XRAYA_USE_MOLD "Use mold linker when available" ON)
if(XRAYA_USE_MOLD AND NOT MSVC)
    find_program(MOLD_EXECUTABLE mold)
    if(MOLD_EXECUTABLE)
        add_link_options("-fuse-ld=mold")
        message(STATUS "Xraya: 使用 mold 链接器 (${MOLD_EXECUTABLE})")
    else()
        message(STATUS "Xraya: 未找到 mold，使用默认链接器")
    endif()
endif()

# ccache：编译缓存。装了就用（RULES_FILE 让编译器探测走 ccache 的规则，
# 避免 CMake 每次配置都对每个编译器跑一遍 -E 探测）。
find_program(CCACHE_EXECUTABLE ccache)
if(CCACHE_EXECUTABLE)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_EXECUTABLE}")
    message(STATUS "Xraya: 使用 ccache (${CCACHE_EXECUTABLE})")
else()
    message(STATUS "Xraya: 未找到 ccache（安装后重新 configure 即自动启用）")
endif()

# Test 组件给 xraya_tests 用；主程序不链接它。
# Svg：侧栏/按钮图标是手写 SVG，需要 Qt6::Svg 才能经由 QIcon 渲染。
# 可选：找不到时降级（图标不显示，但构建不失败），避免在没装 qt6-svg 的机器上卡住。
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network Test)
find_package(Qt6 6.5 QUIET COMPONENTS Svg)
if(TARGET Qt6::Svg)
    message(STATUS "Xraya: 使用 Qt6::Svg 渲染 SVG 图标")
else()
    message(STATUS "Xraya: 未找到 Qt6::Svg，SVG 图标将不显示（安装 qt6-svg 后重新 configure）")
endif()

qt_standard_project_setup()

# 单测由 ctest 驱动
enable_testing()

# ----------------------------------------------------------------------------
# 1. 源文件自动收集（src/ 递归）
# ----------------------------------------------------------------------------
file(GLOB_RECURSE XRAYA_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h
)

# 兜底：万一将来有人把测试代码放进 src/ 下的 tests/ 子目录，不要编进产物。
list(FILTER XRAYA_SOURCES EXCLUDE REGEX "/tests?/")

# main.cpp 必须从静态库中剔除：
#   · 主程序 xraya 自己带一份 main.cpp；
#   · 测试目标 xraya_tests 有自己的 main（tests/unit/test_main.cpp）；
#   若 main.cpp 进静态库，链接期必然出现 "multiple definition of main"。
set(XRAYA_SOURCES_NOMAIN ${XRAYA_SOURCES})
list(FILTER XRAYA_SOURCES_NOMAIN EXCLUDE REGEX "/main\\.cpp$")

list(LENGTH XRAYA_SOURCES_NOMAIN _xraya_core_count)
if(_xraya_core_count EQUAL 0)
    message(FATAL_ERROR "src/ 下没有收集到任何业务源文件，构建无法继续。")
endif()

# ----------------------------------------------------------------------------
# 2. 编译警告策略（主程序、静态库、测试共用）
#
# 保持 -Wall -Wextra -Wpedantic 并要求零警告；
# **刻意不加 -Werror**：开发期一个未使用参数就断构建，会逼大家关掉警告，
# 得不偿失。零警告靠 review 与 CI 报告（见 RELEASE.md）约束。
# ----------------------------------------------------------------------------
add_library(xraya_warnings INTERFACE)
target_compile_options(xraya_warnings INTERFACE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)

# ----------------------------------------------------------------------------
# 3. 业务代码静态库 —— 主程序与测试共用
#
# 为什么用静态库：否则 xraya 与 xraya_tests 会各自把全部业务源码编译一遍，
# 构建时间翻倍，且容易出现两套目标编译宏不一致的隐性 bug。
#
# 为什么链接用 WHOLE_ARCHIVE：静态库默认只抽"被引用到"的目标文件；
# 若某个模块依赖"静态初始化期自注册"（如 parser/命令注册表），
# 该目标文件可能因无人引用而被链接器整体丢弃，注册项在运行期凭空消失。
# WHOLE_ARCHIVE 强制整库入链，从根上避免这类难查的问题。
# ----------------------------------------------------------------------------
add_library(xraya_core STATIC ${XRAYA_SOURCES_NOMAIN})

target_include_directories(xraya_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# 把所有源码子目录都加入 include path：
#   · 让 `#include "Redact.h"` 这类扁平写法无需关心文件在 src/support 还是 src/core
#   · 新增模块目录（parser/xray/store/geo …）时自动生效，不必改这里
#   · 用 GLOB 收集目录名而非硬编码，避免成员新增目录后忘记同步
file(GLOB XRAYA_SRC_SUBDIRS LIST_DIRECTORIES true ${CMAKE_CURRENT_SOURCE_DIR}/src/*)
foreach(_sub ${XRAYA_SRC_SUBDIRS})
    if(IS_DIRECTORY ${_sub})
        target_include_directories(xraya_core PUBLIC ${_sub})
    endif()
endforeach()

target_link_libraries(xraya_core
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Network
    PRIVATE
        xraya_warnings
)

# SVG 图标渲染（可选依赖）
if(TARGET Qt6::Svg)
    target_link_libraries(xraya_core PUBLIC Qt6::Svg)
endif()

# 预编译头：Qt 伞形头在每个编译单元里都要重新解析，PCH 把它们的状态
# 缓存一次（g++ + ccache + mold 下收益最明显）。只加在业务静态库上：
# 主程序与 GUI 测试各只有一个 .cpp，单独生成 PCH 反而更慢；
# xraya_tests 是 QCoreApplication 的纯逻辑测试，不应被拖进 QtWidgets 伞形头。
#
# 为什么用文件而不是 target_precompile_headers(... <QString> ...)：
# 头清单集中在一处、带说明，新增模块时不必再翻 CMakeLists。
target_precompile_headers(xraya_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/pch.h
)

# 版本号对所有使用方可见（main.cpp 通过它注入 XRAYA_VERSION）。
target_compile_definitions(xraya_core PUBLIC
    XRAYA_VERSION="${PROJECT_VERSION}"
)

# 静态库汇入可执行文件时整库保留（原因见上）。
set(XRAYA_CORE_LINK $<LINK_LIBRARY:WHOLE_ARCHIVE,xraya_core>)

# ----------------------------------------------------------------------------
# 4. 主程序 + UI 资源挂载（主程序与 GUI 测试共用同一份函数）
# ----------------------------------------------------------------------------

# 图标文件清单：先算好，供下面的资源挂载函数复用。
# 目录不存在时静默跳过（UI 成员还在画图标，不能因此让构建失败）。
set(XRAYA_ICON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/icons)
set(_xraya_icon_files "")
if(EXISTS ${XRAYA_ICON_DIR})
    file(GLOB _xraya_icons CONFIGURE_DEPENDS ${XRAYA_ICON_DIR}/*.svg)
    foreach(_icon ${_xraya_icons})
        get_filename_component(_icon_name ${_icon} NAME)
        # 用相对路径 + QT_RESOURCE_ALIAS 保留文件名 → 资源路径是 :/icons/<name>.svg
        set_property(SOURCE ${_icon} PROPERTY QT_RESOURCE_ALIAS ${_icon_name})
        list(APPEND _xraya_icon_files ${_icon})
    endforeach()
endif()

# 字体文件清单（.otf/.ttf），alias 取文件名 → 资源路径是 :/fonts/<name>。
# 目录不存在时同样静默跳过。
set(XRAYA_FONT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts)
set(_xraya_font_files "")
if(EXISTS ${XRAYA_FONT_DIR})
    file(GLOB _xraya_fonts CONFIGURE_DEPENDS
        ${XRAYA_FONT_DIR}/*.otf
        ${XRAYA_FONT_DIR}/*.ttf
    )
    foreach(_font ${_xraya_fonts})
        get_filename_component(_font_name ${_font} NAME)
        set_property(SOURCE ${_font} PROPERTY QT_RESOURCE_ALIAS ${_font_name})
        list(APPEND _xraya_font_files ${_font})
    endforeach()
endif()

# 把「主题 QSS + 世界地图数据 + 图标」挂到指定目标上。
#
# 为什么做成函数而不是各写一遍（GUI 测试就是第二个使用者）：
#   资源是挂在**可执行文件**上的，不是挂在静态库里（见下）。于是每多一个
#   可执行目标就会多一份"忘记挂资源"的机会 —— 而忘挂的表现是
#   "窗口能开、grab 也不为空，只是样式和图标全是空的"，测试照样绿。
#   这正是 xraya_gui_tests 必须和主程序看到**同一份**资源的原因：
#   否则它验证的是"一个没有样式的窗口"，与用户看到的不是同一个东西。
#
# 注意：必须在 qt_add_executable() 之后调用（目标存在才能挂资源）。
#       资源挂在可执行文件上（不放静态库），保证静态初始化一定被执行。
function(xraya_attach_ui_resources target)
    # 把 QSS 编译进二进制，运行时不依赖外部文件。
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/resources/app.qss
                 PROPERTY QT_RESOURCE_ALIAS app.qss)
    qt_add_resources(${target} "theme"
        PREFIX "/theme"
        FILES ${CMAKE_CURRENT_SOURCE_DIR}/resources/app.qss
    )

    # 世界地图陆地轮廓数据（Natural Earth 110m 简化版，30KB）
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/resources/map/world.json
                 PROPERTY QT_RESOURCE_ALIAS world.json)
    qt_add_resources(${target} "mapdata"
        PREFIX "/map"
        FILES ${CMAKE_CURRENT_SOURCE_DIR}/resources/map/world.json
    )

    # 图标资源（SVG）
    if(_xraya_icon_files)
        qt_add_resources(${target} "icons"
            PREFIX "/icons"
            FILES ${_xraya_icon_files}
        )
        list(LENGTH _xraya_icon_files _xraya_icon_count)
        message(STATUS "Xraya: 为 ${target} 挂载 ${_xraya_icon_count} 个图标资源")
    else()
        message(STATUS "Xraya: resources/icons 尚不存在，${target} 跳过图标资源（UI 产出后自动生效）")
    endif()

    # 自带字体（Noto Sans SC / JetBrains Mono）：同样编进二进制，
    # 避免落到系统字体。字体目录尚不存在时静默跳过，不让构建失败。
    if(_xraya_font_files)
        qt_add_resources(${target} "fonts"
            PREFIX "/fonts"
            FILES ${_xraya_font_files}
        )
        list(LENGTH _xraya_font_files _xraya_font_count)
        message(STATUS "Xraya: 为 ${target} 挂载 ${_xraya_font_count} 个字体资源")
    else()
        message(STATUS "Xraya: resources/fonts 尚不存在，${target} 跳过字体资源")
    endif()
endfunction()

qt_add_executable(xraya
    src/main.cpp
)

target_link_libraries(xraya PRIVATE
    ${XRAYA_CORE_LINK}
    xraya_warnings
)

# 主程序的资源（与 GUI 测试逐字同源，见上面的函数说明）
xraya_attach_ui_resources(xraya)

# 地理数据资源（可选）：由 T13 创建 resources/geo 并放入 json。
# 该目录此刻可能还不存在，因此写成条件块。
#
# 两个关键细节（踩过的坑，勿删）：
#   ① qt_add_resources 不接受"绝对路径且未设 alias"的源文件，会直接 FATAL_ERROR；
#      所以这里用相对路径 + 逐个设置 QT_RESOURCE_ALIAS（取相对 geo/ 的子路径，
#      这样 rcc 里的资源路径是 :/geo/<相对路径>，保持目录结构）。
#   ② CONFIGURE_DEPENDS 只能监视**已存在**的目录。geo 目录尚不存在时它不起作用，
#      因此改为监视父目录 resources/：新建 geo 子目录会改变父目录 mtime，
#      ninja 随即重跑 CMake，资源自动挂上，无需任何人再改本文件。
set(XRAYA_GEO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/geo)

# 无论如何都盯住父目录（存在，故监视有效）。
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/resources
)

if(EXISTS ${XRAYA_GEO_DIR})
    file(GLOB_RECURSE XRAYA_GEO_FILES CONFIGURE_DEPENDS
        ${XRAYA_GEO_DIR}/*.json
    )
    if(XRAYA_GEO_FILES)
        set(_xraya_geo_relative_files "")
        foreach(_geo_file IN LISTS XRAYA_GEO_FILES)
            # 绝对路径 → 相对资源根的路径，用作 alias（rcc 用它决定 :/geo/ 下的路径）
            file(RELATIVE_PATH _geo_rel "${XRAYA_GEO_DIR}" "${_geo_file}")
            set_property(SOURCE "${_geo_file}" PROPERTY QT_RESOURCE_ALIAS "${_geo_rel}")
            list(APPEND _xraya_geo_relative_files "${_geo_file}")
        endforeach()

        qt_add_resources(xraya "geodata"
            PREFIX "/geo"
            FILES ${_xraya_geo_relative_files}
        )
        message(STATUS "Xraya: 已挂载地理数据资源 ${XRAYA_GEO_DIR}（共 ${_xraya_geo_relative_files}）")
    else()
        message(STATUS "Xraya: resources/geo 存在但没有 json 文件，跳过地理数据资源")
    endif()
else()
    message(STATUS "Xraya: resources/geo 尚不存在，跳过地理数据资源（T13 创建后自动生效）")
endif()

install(TARGETS xraya RUNTIME DESTINATION bin)

# ----------------------------------------------------------------------------
# 5. 单元测试目标 xraya_tests
#
# 关键约定（见 tests/unit/test_registry.h）：
#   测试 .cpp 必须**直接编进可执行文件**，不能先打成静态库，
#   否则其中的静态注册器可能被链接器丢弃，导致"零用例组"假象。
#   因此这里用 GLOB 收集 tests 源码后直接交给 qt_add_executable。
# ----------------------------------------------------------------------------
file(GLOB_RECURSE XRAYA_TEST_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp
)

# ⚠️ tests/gui/ 下的用例**必须**从 xraya_tests 的收集范围里剔除：
#   那边是 QTEST_MAIN（自己生成 main，且需要 QApplication），
#   xraya_tests 已有 test_main.cpp 的 main —— 两者同时编进来必然
#   "multiple definition of main"，整个测试目标直接链接失败。
#   GUI 用例走下方第 6 节的独立目标 xraya_gui_tests。
list(FILTER XRAYA_TEST_SOURCES EXCLUDE REGEX "/tests/gui/")

# tests/data 等数据文件变化不需要触发重新配置；但目录本身要加入配置依赖，
# 以便新增 .cpp 时能自动重新配置（GLOB 目录不存在时 CONFIGURE_DEPENDS 不生效）。
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/tests
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui
)

#
# 测试与业务模块的时序问题（构建自愈门控）：
#   tests/ 里的用例会 #include 业务模块头（如 "Base64.h"、"Profile.h"）。
#   这些模块由后续任务陆续落盘，在此之前测试目标**必然编译不过**。
#   若把它无条件放进默认构建，`cmake --build build` 会一直红，
#   连"主程序是否还好"这个最基本的信号都被淹没。
#   因此这里在配置期做一次静态检查：测试引用的项目头文件是否都已存在？
#     · 全部存在 → xraya_tests 正常进入默认构建（ALL）；
#     · 有缺失   → 暂标 EXCLUDE_FROM_ALL，打印缺失清单，主程序照常构建。
#   模块落盘后无需任何人改 CMake：头文件出现即触发重配置，目标自动回归默认构建。
#
#   检查范围限于 tests/ 源码里以引号形式 #include 的 *.h（忽略生成的 *.moc）；
#   Qt / 系统头用尖括号，不参与检查，因此不存在误报。
#
file(GLOB_RECURSE _xraya_src_headers CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h
)
file(GLOB_RECURSE _xraya_test_headers CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.h
)

# 收集"可被满足"的头文件名（只比文件名，用例里都是不带目录的 #include "X.h"）。
set(_xraya_known_headers "")
foreach(_hdr IN LISTS _xraya_src_headers _xraya_test_headers)
    get_filename_component(_hdr_name "${_hdr}" NAME)
    list(APPEND _xraya_known_headers "${_hdr_name}")
endforeach()

set(_xraya_missing_headers "")
if(XRAYA_TEST_SOURCES)
    foreach(_test_src IN LISTS XRAYA_TEST_SOURCES)
        file(STRINGS "${_test_src}" _inc_lines
             REGEX "^[ \t]*#[ \t]*include[ \t]*\"[^\"]+\\.h\"")
        foreach(_inc_line IN LISTS _inc_lines)
            string(REGEX MATCH "\"([^\"]+)\"" _inc_match "${_inc_line}")
            set(_inc_name "${CMAKE_MATCH_1}")
            get_filename_component(_inc_name "${_inc_name}" NAME)
            if(NOT _inc_name IN_LIST _xraya_known_headers)
                list(APPEND _xraya_missing_headers "${_inc_name}")
            endif()
        endforeach()
    endforeach()
    if(_xraya_missing_headers)
        list(REMOVE_DUPLICATES _xraya_missing_headers)
        list(SORT _xraya_missing_headers)
        list(LENGTH _xraya_missing_headers _missing_count)
        message(STATUS
            "Xraya: 测试依赖 ${_missing_count} 个尚不存在的业务头文件，"
            "xraya_tests 暂不进入默认构建（先保证 xraya 可构建）：\n"
            "         ${_xraya_missing_headers}\n"
            "         这些头的模块落盘后，重新构建会自动重新配置并恢复测试目标。")
    endif()
endif()

if(XRAYA_TEST_SOURCES)
    qt_add_executable(xraya_tests
        ${XRAYA_TEST_SOURCES}
    )

    # 依赖缺口存在时，把测试目标移出默认构建（仍可用
    # `cmake --build build --target xraya_tests` 手动尝试）。
    if(_xraya_missing_headers)
        set_target_properties(xraya_tests PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()

    # 测试源码里 main/test_main 与各测试文件都在 tests/ 下，
    # 头文件直接 #include "test_registry.h"，所以要把 tests 各层目录加进搜索路径。
    target_include_directories(xraya_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit
    )

    target_link_libraries(xraya_tests PRIVATE
        ${XRAYA_CORE_LINK}
        Qt6::Test
        xraya_warnings
    )

    # 测试通过它定位 tests/data 下的 fixture，不依赖进程工作目录。
    target_compile_definitions(xraya_tests PRIVATE
        XRAYA_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    if(NOT _xraya_missing_headers)
        add_test(NAME xraya_tests COMMAND xraya_tests)
        # 无头环境跑：即使将来出现 UI 相关用例也不会因连不上 X server 而整体失败。
        set_tests_properties(xraya_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
    else()
        # 依赖不全时不注册用例：否则 ctest 会因找不到可执行文件直接报错，
        # 看起来像"测试失败"，实则是"测试还没法编"。缺的模块补齐后自动注册。
        message(STATUS "Xraya: 依赖缺口未消除，暂不注册 ctest 用例 xraya_tests。")
    endif()
else()
    # 测试文件还没写好时不能让整个工程构建失败 —— 主程序优先级最高。
    message(WARNING
        "tests/ 下未发现任何 .cpp，已跳过 xraya_tests 目标；"
        "主程序 xraya 不受影响。tests/unit/*.cpp 落盘后 ninja 会自动重新配置。")
endif()

# ----------------------------------------------------------------------------
# 6. GUI 测试目标 xraya_gui_tests
#
# 为什么必须**独立**一个可执行文件，而不是并进 xraya_tests：
#   tests/unit/test_main.cpp 用的是 QCoreApplication —— 它创建不出 QWidget
#   （Qt 会直接 abort："QWidget: Cannot create a QWidget without QApplication"）。
#   而状态灯颜色 / 地图显隐 / 搜索计数 / 标记转灰这些断言必须真的构造窗口
#   才能验证。把 xraya_tests 改成 QApplication 是最省事但最糟的做法：
#   无头 CI 上所有纯逻辑单测都会被拖进 GUI 依赖，一有显示环境问题就整体红。
#
# 所以这里是两条互不影响的测试线：
#   xraya_tests       → QCoreApplication，纯逻辑，能跑在任何环境
#   xraya_gui_tests   → QApplication   ，窗口行为，强制 offscreen 平台
#
# 本目标与主程序共用同一份业务静态库（xraya_core）与同一套 UI 资源
# （xraya_attach_ui_resources）—— 两者缺一，测的就不是用户看到的东西了。
# ----------------------------------------------------------------------------
file(GLOB_RECURSE XRAYA_GUI_TEST_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui/*.cpp
)

if(XRAYA_GUI_TEST_SOURCES)
    qt_add_executable(xraya_gui_tests
        ${XRAYA_GUI_TEST_SOURCES}
    )

    # 测试源码里 #include "gui_fixtures.h"（同目录），
    # 而业务头文件靠 xraya_core 的 PUBLIC include 目录带进来。
    target_include_directories(xraya_gui_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui
    )

    # Qt6::Test —— 断言与 QTest 框架
    # Qt6::Svg  —— 图标资源是手写 SVG，QIcon 渲染需要它（与主程序同源）
    # 注：Qt6::Svg 是可选依赖（见文件开头的 find_package），没装时不能因此让
    #     GUI 测试编不出来；但那种环境下 resourcesAreMounted() 会先失败并说明原因。
    target_link_libraries(xraya_gui_tests PRIVATE
        ${XRAYA_CORE_LINK}
        Qt6::Test
        xraya_warnings
    )
    if(TARGET Qt6::Svg)
        target_link_libraries(xraya_gui_tests PRIVATE Qt6::Svg)
    endif()

    # 资源（theme / mapdata / icons）必须挂上，否则窗口样式与图标都是空的，
    # 像素级断言会变成"验证一个没上色的窗口"，绿得毫无意义。
    xraya_attach_ui_resources(xraya_gui_tests)

    # 与 xraya_tests 一致的 fixture 根目录宏（GUI 测试目前不读 tests/data，
    # 但保持同一约定，将来搬 fixture 过来不用改 CMake）。
    target_compile_definitions(xraya_gui_tests PRIVATE
        XRAYA_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME xraya_gui_tests COMMAND xraya_gui_tests)

    # GUI 测试需要 QApplication。在无头环境（CI / SSH）下必须强制 offscreen，
    # 否则会尝试连 X11 而失败。用 set_tests_properties 设置环境变量，
    # 这样开发机上有显示器时也不受影响（只是测试时用 offscreen）。
    #
    # 为什么 offscreen 够用（实测结论，不是推测）：
    #   offscreen 平台插件实现了完整的光栅绘制路径，QWidget::grab() 能把控件
    #   渲染进 QImage —— 状态灯的中心像素、地图标记的颜色、整窗颜色种类
    #   都取得到真值。它缺的只是"窗口真的显示在屏幕上"，而测试不需要那个。
    #
    # QT_QPA_PLATFORM 之外还钉住两项，避免测试受开发机状态影响：
    #   · QT_SCALE_FACTOR=1  —— 高 DPI 缩放会让 grab 出来的图变成 2560×1600，
    #                          所有按 1280×800 写的像素断言都会失准
    #   · QT_LOGGING_RULES   —— 屏蔽 offscreen 插件的无害噪声
    #                          （"This plugin does not support propagateSizeHints()"）
    #
    # 数据隔离不靠环境变量，而是靠用例自己在 initTestCase() 里调
    # Paths::setOverrideRoot(<临时目录>) + QSettings::setPath(...)：
    # 那样能保证"读与写都落在同一个临时根下"，而 XRAYA_DATA_DIR 只覆盖数据目录、
    # 管不到 configDir()。实测跑完测试后 ~/.local/share/Xraya 与 ~/.config/Xraya
    # 的 mtime 均不变。
    set_tests_properties(xraya_gui_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1;QT_LOGGING_RULES=qt.qpa.*=false"
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        # 单个用例里会真的拉一次内核（有 /usr/bin/xray 时），留足超时余量。
        # 正常耗时 < 5s；120s 是"卡死"与"慢机器"的分界。
        TIMEOUT 120
    )

    message(STATUS "Xraya: 已注册 GUI 测试目标 xraya_gui_tests（offscreen 平台）")
else()
    # 没写 GUI 用例时不能让工程构建失败：主程序与 xraya_tests 优先级更高。
    message(STATUS "Xraya: tests/gui/ 下未发现 .cpp，已跳过 xraya_gui_tests 目标。")
endif()
