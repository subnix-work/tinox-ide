cmake_minimum_required(VERSION 3.21)
project(tinoxkde VERSION 1.0.0 LANGUAGES C CXX)

# Application version is independent of the additive bridge ABI / SONAME.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../tinox.toml" _version_line REGEX "^version = ")
list(GET _version_line 0 _version_line)
string(REGEX REPLACE "^version = \"([^\"]+)\".*" "\\1" TINOX_IDE_VERSION "${_version_line}")
configure_file(src/version.h.in generated/version.h @ONLY)

set(QT_MIN_VERSION "6.6.0")

# -DTKDE_SANITIZE=address,undefined (or thread) builds everything instrumented: `make test-asan`
set(TKDE_SANITIZE "" CACHE STRING "Sanitizers to enable, e.g. address,undefined")
# -DTKDE_FUZZ=ON (clang): `make fuzz` builds the command fuzzer; the library is instrumented for coverage
option(TKDE_FUZZ "Build the libFuzzer command fuzzer" OFF)
if(TKDE_FUZZ)
    add_compile_options(-fsanitize=fuzzer-no-link)
    # clang does not link its runtimes into shared libraries; the fuzzer executable provides them
    add_link_options(-Wl,-z,undefs)
endif()

if(TKDE_SANITIZE)
    add_compile_options(-fsanitize=${TKDE_SANITIZE} -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${TKDE_SANITIZE})
endif()

include(GNUInstallDirs)
include(cmake/settings.cmake)

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Core Widgets Quick QuickWidgets DBus)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GC REQUIRED IMPORTED_TARGET bdw-gc)
find_package(Threads REQUIRED)

# The text and the terminal component of the Tinox Desktop, copies (scripts/update-tdx.sh)
set(TDXTEXT_EXTRAS OFF CACHE BOOL "" FORCE)
add_subdirectory(text)
set(TDXTERM_EXTRAS OFF CACHE BOOL "" FORCE)
add_subdirectory(terminal)
file(GLOB _languages CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/text/syntax/*.json")

add_library(tinoxkde SHARED
    src/abi.cpp src/bridge.cpp src/i18n.cpp src/instance.cpp src/terminal/terminal.cpp src/terminal/findbar.cpp
    src/editor/editor.cpp src/editor/textdocument.cpp src/editor/textview.cpp src/editor/searchbar.cpp src/editor/options.cpp
    src/editor/annotations.cpp src/editor/assistance.cpp src/editor/positions.cpp
    src/widget/widget.cpp src/action/action.cpp src/action/standard.cpp src/action/recent.cpp src/action/shortcuts.cpp src/model/model.cpp
    src/config/file.cpp src/dialog/dialog.cpp src/dialog/config.cpp src/dialog/notify.cpp)
qt_add_resources(tinoxkde languages PREFIX /tinoxide/syntax BASE "${CMAKE_CURRENT_SOURCE_DIR}/text/syntax" FILES ${_languages})
target_include_directories(tinoxkde PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_include_directories(tinoxkde PRIVATE src common "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(tinoxkde PRIVATE tdxtextwidget tdxtermwidget Qt6::Core Qt6::Widgets Qt6::DBus PkgConfig::GC)
set_target_properties(tinoxkde PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION 1   # equals TKDE_ABI_VERSION (docs/abi.md, versioning)
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

install(TARGETS tinoxkde LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES include/tinoxkde.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# Translations: po/<language>/tinox-ide.po become share/locale/<language>/LC_MESSAGES/tinox-ide.mo (docs/i18n.md)
find_program(MSGFMT msgfmt REQUIRED)
file(GLOB _catalogs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../po/*/tinox-ide.po")
foreach(_po IN LISTS _catalogs)
    cmake_path(GET _po PARENT_PATH _dir)
    cmake_path(GET _dir FILENAME _language)
    set(_mo "${CMAKE_CURRENT_BINARY_DIR}/po/${_language}/tinox-ide.mo")
    add_custom_command(OUTPUT "${_mo}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/po/${_language}"
        COMMAND ${MSGFMT} -o "${_mo}" "${_po}" DEPENDS "${_po}" VERBATIM)
    list(APPEND _compiled "${_mo}")
    install(FILES "${_mo}" DESTINATION "${CMAKE_INSTALL_LOCALEDIR}/${_language}/LC_MESSAGES")
endforeach()
add_custom_target(translations ALL DEPENDS ${_compiled})

# Install the separately compiled Tinox executable and its freedesktop resources.
# Plain bridge builds remain possible without a Tinox binary.
set(TKDE_IDE_BINARY "" CACHE FILEPATH "Built Tinox IDE executable to install")
if(TKDE_IDE_BINARY)
    find_program(PATCHELF_EXECUTABLE patchelf REQUIRED)
    install(PROGRAMS "${TKDE_IDE_BINARY}" DESTINATION ${CMAKE_INSTALL_BINDIR} RENAME tinox-ide)
    file(RELATIVE_PATH TKDE_RELATIVE_LIBDIR "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}")
    configure_file(install-rpath.cmake.in install-rpath.cmake @ONLY)
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/install-rpath.cmake")
endif()
set(_resources "${CMAKE_CURRENT_SOURCE_DIR}/../resources")
install(FILES "${_resources}/org.subnix.tinoxide.desktop" DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES "${_resources}/org.subnix.tinoxide.metainfo.xml" DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES "${_resources}/icons/org.subnix.tinoxide.svg" DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES "${_resources}/syntax/tinox.xml" DESTINATION ${CMAKE_INSTALL_DATADIR}/org.kde.syntax-highlighting/syntax)
install(FILES "${_resources}/mime/tinox.xml" DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages RENAME org.subnix.tinoxide.xml)
install(FILES ../LICENSE-MIT ../LICENSE-APACHE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/tinox-ide)
install(FILES terminal/libvterm/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/tinox-ide RENAME LICENSE-libvterm)

# The headless mock of the bridge (no Qt): same ABI, scripted by tests.
add_library(tinoxkde-mock SHARED mock/mock.cpp)
target_include_directories(tinoxkde-mock PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/mock>)
target_include_directories(tinoxkde-mock PRIVATE common)
target_link_libraries(tinoxkde-mock PRIVATE PkgConfig::GC)
set_target_properties(tinoxkde-mock PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION 1
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    AUTOMOC OFF)
# The mock is a development/testing tool and is not installed with the application.

# `make fuzz`: libFuzzer target for the command parser and all commands (clang, docs/testing.md)
if(TKDE_FUZZ)
    add_executable(command_fuzzer fuzz/command_fuzzer.cpp)
    target_compile_options(command_fuzzer PRIVATE -fsanitize=fuzzer-no-link)
    target_link_options(command_fuzzer PRIVATE -fsanitize=fuzzer)
    target_link_libraries(command_fuzzer PRIVATE tinoxkde Qt6::Core Qt6::Widgets PkgConfig::GC)
    set_target_properties(command_fuzzer PROPERTIES AUTOMOC OFF)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(version_test tests/version_test.cpp)
    target_link_libraries(version_test PRIVATE tinoxkde)
    add_test(NAME version COMMAND version_test)

    add_executable(core_test tests/core_test.cpp)
    target_link_libraries(core_test PRIVATE tinoxkde Threads::Threads PkgConfig::GC)
    set_target_properties(core_test PROPERTIES AUTOMOC OFF)
    add_test(NAME core COMMAND core_test)
    set_tests_properties(core PROPERTIES TIMEOUT 120)

    add_executable(editor_test tests/editor_test.cpp)
    target_link_libraries(editor_test PRIVATE tinoxkde Qt6::Core Qt6::Gui Threads::Threads PkgConfig::GC)
    set_target_properties(editor_test PROPERTIES AUTOMOC OFF)
    # the test builds JSON with plain string literals
    target_compile_options(editor_test PRIVATE -UQT_NO_CAST_FROM_ASCII -UQT_NO_CAST_TO_ASCII)
    add_test(NAME editor COMMAND editor_test)
    set_tests_properties(editor PROPERTIES TIMEOUT 180)

    add_executable(editor_ui_test tests/editor_ui_test.cpp)
    target_link_libraries(editor_ui_test PRIVATE tinoxkde Qt6::Widgets Qt6::Test Threads::Threads PkgConfig::GC)
    set_target_properties(editor_ui_test PROPERTIES AUTOMOC OFF)
    target_compile_options(editor_ui_test PRIVATE -UQT_NO_CAST_FROM_ASCII -UQT_NO_CAST_TO_ASCII)
    add_test(NAME editor_ui COMMAND editor_ui_test)
    set_tests_properties(editor_ui PROPERTIES TIMEOUT 120)

    add_executable(widget_test tests/widget_test.cpp)
    target_link_libraries(widget_test PRIVATE tinoxkde Qt6::Core Qt6::Gui Threads::Threads PkgConfig::GC)
    set_target_properties(widget_test PROPERTIES AUTOMOC OFF)
    target_compile_options(widget_test PRIVATE -UQT_NO_CAST_FROM_ASCII -UQT_NO_CAST_TO_ASCII)
    target_compile_definitions(widget_test PRIVATE TKDE_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden/widget")
    add_test(NAME widget COMMAND widget_test)
    # an installed IDE brings its translations, which the test would see
    set_tests_properties(widget PROPERTIES TIMEOUT 180 ENVIRONMENT LANGUAGE=en)

    # A German test catalog, compiled into a private share directory the test puts into XDG_DATA_DIRS.
    set(I18N_SHARE "${CMAKE_CURRENT_BINARY_DIR}/i18n-share")
    add_custom_command(OUTPUT "${I18N_SHARE}/locale/de/LC_MESSAGES/tinox-ide.mo"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${I18N_SHARE}/locale/de/LC_MESSAGES"
        COMMAND ${MSGFMT} -o "${I18N_SHARE}/locale/de/LC_MESSAGES/tinox-ide.mo" "${CMAKE_CURRENT_SOURCE_DIR}/tests/i18n/de/tinox-ide.po"
        DEPENDS tests/i18n/de/tinox-ide.po)
    add_custom_target(i18n_test_catalog DEPENDS "${I18N_SHARE}/locale/de/LC_MESSAGES/tinox-ide.mo")
    add_executable(i18n_test tests/i18n_test.cpp)
    add_dependencies(i18n_test i18n_test_catalog)
    target_link_libraries(i18n_test PRIVATE tinoxkde Qt6::Core Qt6::Gui Threads::Threads PkgConfig::GC)
    set_target_properties(i18n_test PROPERTIES AUTOMOC OFF)
    target_compile_options(i18n_test PRIVATE -UQT_NO_CAST_FROM_ASCII -UQT_NO_CAST_TO_ASCII)
    target_compile_definitions(i18n_test PRIVATE TKDE_I18N_SHARE="${I18N_SHARE}")
    add_test(NAME i18n COMMAND i18n_test)
    set_tests_properties(i18n PROPERTIES TIMEOUT 120)

    find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Test)
    add_executable(action_test tests/action_test.cpp)
    target_link_libraries(action_test PRIVATE tinoxkde Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test Threads::Threads PkgConfig::GC)
    set_target_properties(action_test PROPERTIES AUTOMOC OFF)
    target_compile_options(action_test PRIVATE -UQT_NO_CAST_FROM_ASCII -UQT_NO_CAST_TO_ASCII)
    add_test(NAME action COMMAND action_test)
    # an installed IDE brings its translations, which the test would see
    set_tests_properties(action PROPERTIES TIMEOUT 180 ENVIRONMENT LANGUAGE=en)

    add_executable(model_test tests/model_test.cpp)
    target_link_libraries(model_test PRIVATE tinoxkde Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test Threads::Threads PkgConfig::GC)
    set_target_properties(model_test PROPERTIES AUTOMOC OFF)
    target_compile_options(model_test PRIVATE -UQT_NO_CAST_FROM_ASCII -UQT_NO_CAST_TO_ASCII)
    add_test(NAME model COMMAND model_test)
    set_tests_properties(model PROPERTIES TIMEOUT 300)

    add_executable(terminal_test tests/terminal_test.cpp)
    target_link_libraries(terminal_test PRIVATE tinoxkde Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test Threads::Threads PkgConfig::GC)
    set_target_properties(terminal_test PROPERTIES AUTOMOC OFF)
    target_compile_options(terminal_test PRIVATE -UQT_NO_CAST_FROM_ASCII -UQT_NO_CAST_TO_ASCII)
    add_test(NAME terminal COMMAND terminal_test)
    set_tests_properties(terminal PROPERTIES TIMEOUT 60 ENVIRONMENT LANGUAGE=en)

    add_executable(dialog_test tests/dialog_test.cpp)
    target_link_libraries(dialog_test PRIVATE tinoxkde Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test Threads::Threads PkgConfig::GC)
    set_target_properties(dialog_test PROPERTIES AUTOMOC OFF)
    target_compile_options(dialog_test PRIVATE -UQT_NO_CAST_FROM_ASCII -UQT_NO_CAST_TO_ASCII)
    add_test(NAME dialog COMMAND dialog_test)
    set_tests_properties(dialog PROPERTIES TIMEOUT 300 ENVIRONMENT LANGUAGE=en)

    # what the bridge does on the session bus, with a bus and a notification server of its own
    find_program(DBUS_DAEMON dbus-daemon)
    if(DBUS_DAEMON)
        add_executable(bus_test tests/bus_test.cpp)
        target_link_libraries(bus_test PRIVATE tinoxkde Qt6::Core Qt6::DBus Threads::Threads PkgConfig::GC)
        target_compile_options(bus_test PRIVATE -UQT_NO_CAST_FROM_ASCII -UQT_NO_CAST_TO_ASCII)
        target_compile_definitions(bus_test PRIVATE DBUS_DAEMON="${DBUS_DAEMON}")
        add_test(NAME bus COMMAND bus_test)
        set_tests_properties(bus PROPERTIES TIMEOUT 60 ENVIRONMENT LANGUAGE=en)
    else()
        message(STATUS "dbus-daemon not found: the bus test is skipped")
    endif()

    # settings files, tested without the library around them
    add_executable(config_test tests/config_test.cpp src/config/file.cpp)
    target_compile_features(config_test PRIVATE cxx_std_20)
    target_include_directories(config_test PRIVATE src)
    target_link_libraries(config_test PRIVATE Qt6::Core Qt6::Gui Qt6::Test)
    add_test(NAME config COMMAND config_test)

    # The ABI contract, as plain C against the header: once with the real bridge, once with the
    # mock. Both must pass the same program (docs/testing.md).
    foreach(impl real mock)
        if(impl STREQUAL "real")
            set(lib tinoxkde)
        else()
            set(lib tinoxkde-mock)
        endif()
        add_executable(contract_test_${impl} tests/contract_test.c)
        target_link_libraries(contract_test_${impl} PRIVATE ${lib} Threads::Threads PkgConfig::GC)
        set_target_properties(contract_test_${impl} PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF LINKER_LANGUAGE C C_STANDARD 11 C_STANDARD_REQUIRED ON)
        add_test(NAME contract_${impl} COMMAND contract_test_${impl})
        set_tests_properties(contract_${impl} PROPERTIES TIMEOUT 120)
    endforeach()

    add_executable(bench_queue tests/bench_queue.cpp)   # not a test: `make bench`
    target_link_libraries(bench_queue PRIVATE tinoxkde Threads::Threads PkgConfig::GC)
    set_target_properties(bench_queue PROPERTIES AUTOMOC OFF)

    add_executable(mock_test mock/tests/mock_test.cpp)
    target_link_libraries(mock_test PRIVATE tinoxkde-mock Threads::Threads PkgConfig::GC)
    set_target_properties(mock_test PROPERTIES AUTOMOC OFF)
    add_test(NAME mock COMMAND mock_test)
    add_dependencies(version_test header_c header_cxx)

    # The header must compile as strict C11 and as C++, warnings are errors.
    add_library(header_c OBJECT tests/header_c.c)
    target_include_directories(header_c PRIVATE include)
    set_target_properties(header_c PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF
        C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_compile_options(header_c PRIVATE -Wall -Wextra -Wpedantic -Werror)
    add_library(header_cxx OBJECT tests/header_cxx.cpp)
    target_include_directories(header_cxx PRIVATE include)
    set_target_properties(header_cxx PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_compile_options(header_cxx PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
