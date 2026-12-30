# Ubuntu 22.04, on which the AppImage is built, has CMake 3.22.
cmake_minimum_required(VERSION 3.22)
project(native-commander VERSION 0.1.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

include(CTest)
include(GNUInstallDirs)
option(NC_SANITIZE "Build with the address and undefined behaviour sanitizers" OFF)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets DBus)
find_program(CARGO cargo REQUIRED)

# The core. Cargo knows best whether there is something to build, so it is always asked.
set(repository ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(core_target_dir ${CMAKE_CURRENT_BINARY_DIR}/core)
set(core_library ${core_target_dir}/release/libnative_commander.a)
add_custom_target(core_build
    COMMAND ${CARGO} build --release --locked --package nc-ffi
            --manifest-path ${repository}/Cargo.toml --target-dir ${core_target_dir}
    BYPRODUCTS ${core_library}
    USES_TERMINAL
    COMMENT "Building the core")

find_package(Threads REQUIRED)
add_library(core STATIC IMPORTED)
add_dependencies(core core_build)
set_target_properties(core PROPERTIES IMPORTED_LOCATION ${core_library})
target_include_directories(core INTERFACE ${repository}/ffi/include)
# The core reads and makes archives with libarchive.
find_package(LibArchive 3.6 REQUIRED)
target_link_libraries(core INTERFACE LibArchive::LibArchive Threads::Threads ${CMAKE_DL_LIBS} m)

# Everything except main, so that the tests can use it too.
add_library(window STATIC
    src/apps.cpp
    src/archive_dialogs.cpp
    src/archives.cpp
    src/arrangement.cpp
    src/benchmark.cpp
    src/checksums_dialog.cpp
    src/clipboard.cpp
    src/columns.cpp
    src/commands.cpp
    src/comparison.cpp
    src/comparison_dialog.cpp
    src/conflicts_dialog.cpp
    src/controls.cpp
    src/conversion.cpp
    src/copy_dialog.cpp
    src/dialog.cpp
    src/disks.cpp
    src/documents.cpp
    src/eject_dialog.cpp
    src/key_set_dialog.cpp
    src/file_drag.cpp
    src/files_outside.cpp
    src/file_facts.cpp
    src/file_grid.cpp
    src/file_header.cpp
    src/file_info.cpp
    src/file_list.cpp
    src/file_panel.cpp
    src/file_view.cpp
    src/file_work.cpp
    src/folder_digest.cpp
    src/folder_view.cpp
    src/folder_watcher.cpp
    src/font_view.cpp
    src/format.cpp
    src/highlighter.cpp
    src/history_window.cpp
    src/icons.cpp
    src/job_panel.cpp
    src/keys_list.cpp
    src/layout_menu.cpp
    src/listing.cpp
    src/main_window.cpp
    src/main_window_archives.cpp
    src/main_window_beside.cpp
    src/main_window_disks.cpp
    src/main_window_convert.cpp
    src/main_window_documents.cpp
    src/main_window_files.cpp
    src/main_window_servers.cpp
    src/main_window_share.cpp
    src/main_window_shelf.cpp
    src/main_window_terminal.cpp
    src/markdown.cpp
    src/markdown_styler.cpp
    src/media_view.cpp
    src/menu.cpp
    src/model.cpp
    src/model_view.cpp
    src/notice.cpp
    src/obsidian_dialog.cpp
    src/operations.cpp
    src/package.cpp
    src/package_view.cpp
    src/pages_view.cpp
    src/pale_readme.cpp
    src/palette.cpp
    src/palette_list.h
    src/pane.cpp
    src/path_bar.cpp
    src/pdf_dialog.cpp
    src/pdf_files.cpp
    src/permissions_dialog.cpp
    src/picture_view.cpp
    src/picture_files.cpp
    src/pictures_dialog.cpp
    src/places.cpp
    src/preview.cpp
    src/quick_view.cpp
    src/search.cpp
    src/search_bar.cpp
    src/server_address.cpp
    src/server_dialogs.cpp
    src/servers.cpp
    src/settings_window.cpp
    src/share.cpp
    src/share_dialog.cpp
    src/share_row.cpp
    src/sheet_view.cpp
    src/shelf.cpp
    src/shelf_edge.cpp
    src/shelf_panel.cpp
    src/shelf_view.cpp
    src/shrink_dialog.cpp
    src/side_card.cpp
    src/store.cpp
    src/tab_strip.cpp
    src/terminal_colors.cpp
    src/terminal_panel.cpp
    src/terminal_view.cpp
    src/text_editor.cpp
    src/theme.cpp
    src/thin_scroll_bar.cpp
    src/thumbnails.cpp
    src/toolbar.cpp
    src/toolbar_editor.cpp
    src/visits.cpp)
target_include_directories(window PUBLIC src)
target_link_libraries(window PUBLIC Qt6::Widgets Qt6::DBus core)
# GVfs connects servers, and GIO is the way to it and to the other programs.
find_package(PkgConfig REQUIRED)
pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0>=2.72 gio-unix-2.0>=2.72)
target_link_libraries(window PRIVATE PkgConfig::GIO)
# Quick View shows PDF files if this module is there; everything else works without it.
find_package(Qt6 6.8 QUIET COMPONENTS PdfWidgets)
if(Qt6PdfWidgets_FOUND)
    target_link_libraries(window PUBLIC Qt6::PdfWidgets)
    target_compile_definitions(window PUBLIC NC_PDF)
else()
    message(STATUS "Qt PDF was not found, so Quick View will not show PDF files")
endif()
# It also plays films and music if this one is there.
find_package(Qt6 6.8 QUIET COMPONENTS Multimedia)
if(Qt6Multimedia_FOUND)
    target_link_libraries(window PUBLIC Qt6::Multimedia)
    target_compile_definitions(window PUBLIC NC_MEDIA)
else()
    message(STATUS "Qt Multimedia was not found, so Quick View will not play films and music")
endif()
target_compile_options(window PUBLIC -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
target_compile_definitions(window PUBLIC QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII
    QT_DISABLE_DEPRECATED_UP_TO=0x060800)
if(NC_SANITIZE)
    target_compile_options(window PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(window PUBLIC -fsanitize=address,undefined)
endif()

add_executable(native-commander src/main.cpp)
target_compile_definitions(native-commander PRIVATE NC_VERSION="${PROJECT_VERSION}")
target_link_libraries(native-commander PRIVATE window)
target_link_options(native-commander PRIVATE -Wl,--gc-sections)
install(TARGETS native-commander)
# A short name for the terminal. `nc` would clash with netcat.
install(CODE "file(CREATE_LINK native-commander
    \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/ncmd\" SYMBOLIC)")
install(FILES packaging/native-commander.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/native-commander.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
foreach(size 16x16 22x22 24x24 32x32)
    install(FILES packaging/native-commander-small.svg RENAME native-commander.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}/apps)
endforeach()

if(BUILD_TESTING)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    foreach(name window operations away folder search panes grid columns beside archive terminal shelf disks keys
        toolbar servers comparison editor documents share convert pdf shrink checksums
        preview)
        add_executable(${name}-test tests/${name}_test.cpp tests/window_fixture.h)
        target_link_libraries(${name}-test PRIVATE window Qt6::Test)
        add_test(NAME ${name} COMMAND ${name}-test)
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endforeach()
    # Servers with the real GVfs. By hand, with tests/servers_in_a_box.sh.
    add_executable(servers-real EXCLUDE_FROM_ALL tests/servers_real_test.cpp)
    target_link_libraries(servers-real PRIVATE window Qt6::Test)
    # Draws the window in many states, for a person who works on the design. Not a test.
    add_executable(pictures EXCLUDE_FROM_ALL tests/pictures.cpp)
    target_link_libraries(pictures PRIVATE window Qt6::Test)
endif()
