# ============================================================================
# Xraya build script.
#
# Source and test files are collected with GLOB_RECURSE + CONFIGURE_DEPENDS so
# that new modules and test files are picked up without editing this file.
# Application code is compiled once into the xraya_core static library and
# shared by the executable and both test targets.
# ============================================================================

# 3.24 is required for $<LINK_LIBRARY:WHOLE_ARCHIVE,...> below.
cmake_minimum_required(VERSION 3.24)

project(Xraya
    VERSION 0.1.0
    DESCRIPTION "Xray proxy client GUI built with C++ and Qt Widgets"
    LANGUAGES CXX
)

# C++23 is required (std::expected, std::print, ranges, std::to_underlying).
# GCC 13+ or Clang 17+ is recommended.
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Build acceleration
# ---------------------------------------------------------------------------

# mold is used when available; otherwise the linker configured by the
# toolchain is kept.
option(XRAYA_USE_MOLD "Use mold linker when available" ON)
if(XRAYA_USE_MOLD AND NOT MSVC)
    find_program(MOLD_EXECUTABLE mold)
    if(MOLD_EXECUTABLE)
        add_link_options("-fuse-ld=mold")
        message(STATUS "Xraya: using mold linker (${MOLD_EXECUTABLE})")
    else()
        message(STATUS "Xraya: mold not found; using the default linker")
    endif()
endif()

# ccache is used when available to reuse object files across builds.
find_program(CCACHE_EXECUTABLE ccache)
if(CCACHE_EXECUTABLE)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_EXECUTABLE}")
    message(STATUS "Xraya: using ccache (${CCACHE_EXECUTABLE})")
else()
    message(STATUS "Xraya: ccache not found (reconfigure after installing to enable it)")
endif()

# Qt6::Test is only linked by the test targets. Qt6::Svg is optional: icons
# degrade gracefully when the module is not installed.
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network Test)
find_package(Qt6 6.5 QUIET COMPONENTS Svg)
if(TARGET Qt6::Svg)
    message(STATUS "Xraya: using Qt6::Svg for SVG icons")
else()
    message(STATUS "Xraya: Qt6::Svg not found; SVG icons will not render (reconfigure after installing qt6-svg)")
endif()

qt_standard_project_setup()

# Tests are driven by CTest.
enable_testing()

# ----------------------------------------------------------------------------
# 1. Source collection (src/, recursive)
# ----------------------------------------------------------------------------
file(GLOB_RECURSE XRAYA_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h
)

# Never compile test sources that happen to live below src/.
list(FILTER XRAYA_SOURCES EXCLUDE REGEX "/tests?/")

# main.cpp stays out of the static library: the application and the unit-test
# binary each provide their own main(), so including it would break linking.
set(XRAYA_SOURCES_NOMAIN ${XRAYA_SOURCES})
list(FILTER XRAYA_SOURCES_NOMAIN EXCLUDE REGEX "/main\\.cpp$")

list(LENGTH XRAYA_SOURCES_NOMAIN _xraya_core_count)
if(_xraya_core_count EQUAL 0)
    message(FATAL_ERROR "No application source files were found under src/; cannot continue.")
endif()

# ----------------------------------------------------------------------------
# 2. Warning policy shared by the application, library and tests.
#
# -Wall -Wextra -Wpedantic are enabled but -Werror is deliberately omitted so
# that a single unused parameter does not block local builds.
# ----------------------------------------------------------------------------
add_library(xraya_warnings INTERFACE)
target_compile_options(xraya_warnings INTERFACE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
)

# ----------------------------------------------------------------------------
# 3. Shared application library.
#
# Compiling the application code once keeps build times down and guarantees
# that the executable and tests use identical compile definitions.
#
# WHOLE_ARCHIVE is used at link time because static-initialization registries
# (for example the parser registry) may otherwise be discarded as unreferenced.
# ----------------------------------------------------------------------------
add_library(xraya_core STATIC ${XRAYA_SOURCES_NOMAIN})

target_include_directories(xraya_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# Every source subdirectory is added to the include path so flat includes
# such as #include "Redact.h" keep working as modules move between folders.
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

# SVG icon rendering (optional).
if(TARGET Qt6::Svg)
    target_link_libraries(xraya_core PUBLIC Qt6::Svg)
endif()

# Precompiled header for the application library only. The executable and GUI
# test each contain a single translation unit, and the unit-test binary is a
# QCoreApplication target that should not pull in the QtWidgets umbrella.
target_precompile_headers(xraya_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/pch.h
)

# Expose the project version to all consumers (main.cpp uses XRAYA_VERSION).
target_compile_definitions(xraya_core PUBLIC
    XRAYA_VERSION="${PROJECT_VERSION}"
)

# Keep every object file when the static library is linked (see above).
set(XRAYA_CORE_LINK $<LINK_LIBRARY:WHOLE_ARCHIVE,xraya_core>)

# ----------------------------------------------------------------------------
# 4. Application target and shared UI resources.
# ----------------------------------------------------------------------------

# Icon list reused by the resource helper. Missing directories are skipped.
set(XRAYA_ICON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/icons)
set(_xraya_icon_files "")
if(EXISTS ${XRAYA_ICON_DIR})
    file(GLOB _xraya_icons CONFIGURE_DEPENDS ${XRAYA_ICON_DIR}/*.svg)
    foreach(_icon ${_xraya_icons})
        get_filename_component(_icon_name ${_icon} NAME)
        # Keep the file name as the resource alias: :/icons/<name>.svg
        set_property(SOURCE ${_icon} PROPERTY QT_RESOURCE_ALIAS ${_icon_name})
        list(APPEND _xraya_icon_files ${_icon})
    endforeach()
endif()

# Font list (.otf/.ttf) with the file name as the alias: :/fonts/<name>.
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

# Attach the theme stylesheet, map data, icons and fonts to a target.
#
# Resources belong to the executable rather than the static library. Sharing
# this helper guarantees that the GUI tests exercise exactly the same assets as
# the application. Call it after qt_add_executable().
function(xraya_attach_ui_resources target)
    # Compile the stylesheet into the binary.
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/resources/app.qss
                 PROPERTY QT_RESOURCE_ALIAS app.qss)
    qt_add_resources(${target} "theme"
        PREFIX "/theme"
        FILES ${CMAKE_CURRENT_SOURCE_DIR}/resources/app.qss
    )

    # Simplified Natural Earth 110m land outlines (about 30 KB).
    set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/resources/map/world.json
                 PROPERTY QT_RESOURCE_ALIAS world.json)
    qt_add_resources(${target} "mapdata"
        PREFIX "/map"
        FILES ${CMAKE_CURRENT_SOURCE_DIR}/resources/map/world.json
    )

    # SVG icon resources.
    if(_xraya_icon_files)
        qt_add_resources(${target} "icons"
            PREFIX "/icons"
            FILES ${_xraya_icon_files}
        )
        list(LENGTH _xraya_icon_files _xraya_icon_count)
        message(STATUS "Xraya: mounted ${_xraya_icon_count} icon resources for ${target}")
    else()
        message(STATUS "Xraya: resources/icons does not exist; skipping icon resources for ${target}")
    endif()

    # Bundled fonts (Noto Sans SC / JetBrains Mono) are compiled into the
    # binary as well so rendering does not depend on system font packages.
    if(_xraya_font_files)
        qt_add_resources(${target} "fonts"
            PREFIX "/fonts"
            FILES ${_xraya_font_files}
        )
        list(LENGTH _xraya_font_files _xraya_font_count)
        message(STATUS "Xraya: mounted ${_xraya_font_count} font resources for ${target}")
    else()
        message(STATUS "Xraya: resources/fonts does not exist; skipping font resources for ${target}")
    endif()
endfunction()

qt_add_executable(xraya
    src/main.cpp
)

target_link_libraries(xraya PRIVATE
    ${XRAYA_CORE_LINK}
    xraya_warnings
)

# Application resources, shared verbatim with the GUI tests.
xraya_attach_ui_resources(xraya)

# Optional geographic data resources. The directory may not exist yet.
#
# qt_add_resources rejects absolute source paths without an alias, so each file
# gets a QT_RESOURCE_ALIAS relative to geo/. The parent directory is watched
# because CONFIGURE_DEPENDS cannot observe a directory that does not exist.
set(XRAYA_GEO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/geo)

# Always watch the parent directory; it exists.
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
            # Use the path relative to geo/ as the resource alias.
            file(RELATIVE_PATH _geo_rel "${XRAYA_GEO_DIR}" "${_geo_file}")
            set_property(SOURCE "${_geo_file}" PROPERTY QT_RESOURCE_ALIAS "${_geo_rel}")
            list(APPEND _xraya_geo_relative_files "${_geo_file}")
        endforeach()

        qt_add_resources(xraya "geodata"
            PREFIX "/geo"
            FILES ${_xraya_geo_relative_files}
        )
        message(STATUS "Xraya: mounted geodata resources from ${XRAYA_GEO_DIR} (${_xraya_geo_relative_files} files)")
    else()
        message(STATUS "Xraya: resources/geo exists but contains no json files; skipping geodata resources")
    endif()
else()
    message(STATUS "Xraya: resources/geo does not exist; skipping geodata resources")
endif()

install(TARGETS xraya RUNTIME DESTINATION bin)
install(FILES LICENSE DESTINATION share/licenses/xraya)
if(_xraya_icon_files)
    install(FILES resources/icons/LICENSE.txt DESTINATION share/licenses/xraya
            RENAME LICENSE-icons.txt)
endif()
if(_xraya_font_files)
    install(FILES resources/fonts/OFL-JetBrainsMono.txt resources/fonts/OFL-NotoSansSC.txt
            DESTINATION share/licenses/xraya)
endif()

# ----------------------------------------------------------------------------
# 4b. Privileged capture helper (xraya-capture-helper).
#
# The helper lives in helper/ on purpose: src/*.cpp is collected with
# GLOB_RECURSE, so putting its main() below src/ would clash with src/main.cpp
# and break xraya_core. It links xraya_core for the pure rule generators
# (CaptureRules / CaptureIpc) so that the GUI and the root daemon can never
# drift apart. Installation of the binary itself is done by
# scripts/install-capture-helper.sh; `cmake --install` only stages it.
# ----------------------------------------------------------------------------
set(XRAYA_HELPER_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/helper/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/helper/Helper.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/helper/Helper.h
)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/helper/main.cpp)
    qt_add_executable(xraya_capture_helper ${XRAYA_HELPER_SOURCES})

    target_include_directories(xraya_capture_helper PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/helper
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )

    target_link_libraries(xraya_capture_helper PRIVATE
        ${XRAYA_CORE_LINK}
        Qt6::Network
        xraya_warnings
    )

    set_target_properties(xraya_capture_helper PROPERTIES
        OUTPUT_NAME "xraya-capture-helper"
    )

    install(TARGETS xraya_capture_helper RUNTIME DESTINATION libexec)

    message(STATUS "Xraya: registered privileged helper target xraya_capture_helper (helper/)")
else()
    message(STATUS "Xraya: helper/main.cpp not found; skipping xraya_capture_helper target")
endif()

# ----------------------------------------------------------------------------
# 5. Unit-test target xraya_tests.
#
# Test sources are compiled directly into the executable: static registrars
# inside a static library could be dropped by the linker and silently produce
# an empty test suite.
# ----------------------------------------------------------------------------
file(GLOB_RECURSE XRAYA_TEST_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp
)

# GUI tests define their own main() and require QApplication, so they are
# built as a separate target in section 6.
list(FILTER XRAYA_TEST_SOURCES EXCLUDE REGEX "/tests/gui/")

# Track the test directories so that new test sources trigger a reconfigure.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/tests
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui
)

#
# Guard against incomplete source trees: test sources include project headers
# with quotes. If a header is missing, xraya_tests is excluded from the default
# build while the application remains buildable. Once the header appears the
# target returns automatically on the next configure.
#
file(GLOB_RECURSE _xraya_src_headers CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h
)
file(GLOB_RECURSE _xraya_test_headers CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.h
)
file(GLOB_RECURSE _xraya_helper_headers CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/helper/*.h
)

# Collect known header names; test includes use bare file names.
set(_xraya_known_headers "")
foreach(_hdr IN LISTS _xraya_src_headers _xraya_test_headers _xraya_helper_headers)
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
            "Xraya: tests depend on ${_missing_count} missing application headers; "
            "xraya_tests is excluded from the default build:\n"
            "         ${_xraya_missing_headers}\n"
            "         Rebuilding will reconfigure and restore the test target once those headers exist.")
    endif()
endif()

if(XRAYA_TEST_SOURCES)
    qt_add_executable(xraya_tests
        ${XRAYA_TEST_SOURCES}
    )

    # Keep the target buildable on demand when headers are missing.
    if(_xraya_missing_headers)
        set_target_properties(xraya_tests PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()

    # Add the test directories to the include path for test_registry.h and
    # other local headers.
    target_include_directories(xraya_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/unit
    )

    target_link_libraries(xraya_tests PRIVATE
        ${XRAYA_CORE_LINK}
        Qt6::Test
        xraya_warnings
    )

    # Helper lifecycle tests are linked into the unit executable. Capture
    # smoke cases create private network namespaces before running real rules.
    # Run the suite inside the documented mount and network isolation wrapper.
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/helper/Helper.cpp)
        target_sources(xraya_tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/helper/Helper.cpp
            ${CMAKE_CURRENT_SOURCE_DIR}/helper/Helper.h
        )
        target_include_directories(xraya_tests PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/helper
        )
    endif()

    # Locate tests/data fixtures without relying on the process working directory.
    target_compile_definitions(xraya_tests PRIVATE
        XRAYA_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    if(NOT _xraya_missing_headers)
        add_test(NAME xraya_tests COMMAND xraya_tests)
        # Headless execution keeps the suite independent of an X server.
        set_tests_properties(xraya_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        )
    else()
        # Do not register a test whose executable cannot be built yet.
        message(STATUS "Xraya: unresolved dependencies; xraya_tests is not registered with ctest")
    endif()
else()
    # Missing test sources must never break the application build.
    message(WARNING
        "No .cpp files were found under tests/; skipping xraya_tests. "
        "The xraya application target is unaffected; adding tests/unit/*.cpp triggers a reconfigure.")
endif()

# ----------------------------------------------------------------------------
# 6. GUI-test target xraya_gui_tests.
#
# QCoreApplication cannot create widgets, so window-level assertions need a
# separate QApplication binary. Keeping the two suites apart lets the pure
# logic tests run in any environment while GUI tests force the offscreen
# platform. Both test targets share xraya_core and the same UI resources as the
# application.
# ----------------------------------------------------------------------------
file(GLOB_RECURSE XRAYA_GUI_TEST_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui/*.cpp
)

if(XRAYA_GUI_TEST_SOURCES)
    qt_add_executable(xraya_gui_tests
        ${XRAYA_GUI_TEST_SOURCES}
    )

    # gui_fixtures.h lives next to the test source; project headers come from
    # xraya_core's public include directories.
    target_include_directories(xraya_gui_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui
    )

    # Qt6::Test provides the QTest framework. Qt6::Svg is optional and only
    # linked when available.
    target_link_libraries(xraya_gui_tests PRIVATE
        ${XRAYA_CORE_LINK}
        Qt6::Test
        xraya_warnings
    )
    if(TARGET Qt6::Svg)
        target_link_libraries(xraya_gui_tests PRIVATE Qt6::Svg)
    endif()

    # Attach the same resources as the application, otherwise pixel-level
    # assertions would inspect an unstyled window.
    xraya_attach_ui_resources(xraya_gui_tests)

    # Same fixture-root definition as xraya_tests.
    target_compile_definitions(xraya_gui_tests PRIVATE
        XRAYA_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )

    add_test(NAME xraya_gui_tests COMMAND xraya_gui_tests)

    # Force the offscreen platform so headless CI and SSH sessions do not need
    # an X server. QT_SCALE_FACTOR is pinned to keep pixel assertions stable,
    # and logging rules silence harmless offscreen warnings. Test data
    # isolation is performed in initTestCase() via Paths::setOverrideRoot()
    # and QSettings::setPath().
    set_tests_properties(xraya_gui_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1;QT_LOGGING_RULES=qt.qpa.*=false"
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        # One case may launch the real core when /usr/bin/xray exists.
        TIMEOUT 120
    )

    # HiDPI smoke coverage: layout-only cases are repeated at 1.25x, 1.5x and
    # 2x. Pixel-coordinate cases stay at 1x by design.
    set(XRAYA_HIDPI_LAYOUT_TESTS
        subscriptionDialogKeepsControlsVisible
        settingsIconsFollowTheme
        settingsRowsHaveNoDeadGapOrTruncation
        settingsGroupsStayInSingleColumn
        compactWindowKeepsSkeleton
        sheetDockRowHasBlocksInFixedOrder
        drawerHeaderShowsNodeProtocolAndSpeed
        hudExitChipNeverElides
        inspectorOverviewHasSingleColumnLinkAndCompactMetrics
        ipDetailPageCompactGridAndActions)
    add_test(NAME xraya_gui_tests_hidpi_125
             COMMAND xraya_gui_tests ${XRAYA_HIDPI_LAYOUT_TESTS})
    add_test(NAME xraya_gui_tests_hidpi_150
             COMMAND xraya_gui_tests ${XRAYA_HIDPI_LAYOUT_TESTS})
    add_test(NAME xraya_gui_tests_hidpi_200
             COMMAND xraya_gui_tests ${XRAYA_HIDPI_LAYOUT_TESTS})
    set_tests_properties(xraya_gui_tests_hidpi_125 PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.25;QT_LOGGING_RULES=qt.qpa.*=false"
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        TIMEOUT 120
    )
    set_tests_properties(xraya_gui_tests_hidpi_150 PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.5;QT_LOGGING_RULES=qt.qpa.*=false"
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        TIMEOUT 120
    )
    set_tests_properties(xraya_gui_tests_hidpi_200 PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=2;QT_LOGGING_RULES=qt.qpa.*=false"
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        TIMEOUT 120
    )

    message(STATUS "Xraya: registered GUI test target xraya_gui_tests (offscreen platform)")
else()
    # Missing GUI tests must never break the application build.
    message(STATUS "Xraya: tests/gui/*.cpp not found; skipping xraya_gui_tests target")
endif()
