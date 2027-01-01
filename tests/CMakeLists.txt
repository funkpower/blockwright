find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
  if(NOT BW_FETCH_CATCH2)
    message(FATAL_ERROR
      "The tests need Catch2 3, which wasn't found, and BW_FETCH_CATCH2 is OFF, "
      "so it won't be downloaded. Install Catch2 3 (or name its prefix in "
      "CMAKE_PREFIX_PATH), turn BW_FETCH_CATCH2 on, or configure with "
      "-DBUILD_TESTING=OFF to build without the tests.")
  endif()
  include(FetchContent)
  FetchContent_Declare(Catch2
    URL https://github.com/catchorg/Catch2/archive/refs/tags/v3.8.1.tar.gz
    URL_HASH SHA256=18b3f70ac80fccc340d8c6ff0f339b2ae64944782f8d2fca2bd705cf47cadb79
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(Catch2)
  list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
endif()
include(Catch)

# The shell-script tests run the CLI as $BW_CLI_COMMAND: the program, or in a
# cross build a script running it under the emulator, with the CR of each
# CRLF its text-mode stdout and stderr write taken out.
set(BW_CLI_COMMAND $<TARGET_FILE:blockwright-cli>)
if(CMAKE_CROSSCOMPILING)
  set(bw_run_template [[#!/usr/bin/env bash
set -o pipefail
{ "$<TARGET_PROPERTY:PROGRAM,CROSSCOMPILING_EMULATOR>" "$<TARGET_FILE:PROGRAM>" "$@" 2>&1 1>&3 3>&- | tr -d '\r' >&2; } 3>&1 | tr -d '\r'
]])
  foreach(program blockwright-cli)
    string(REPLACE PROGRAM ${program} bw_run "${bw_run_template}")
    file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/run-${program} CONTENT "${bw_run}"
      FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
  endforeach()
  set(BW_CLI_COMMAND ${CMAKE_CURRENT_BINARY_DIR}/run-blockwright-cli)
  endif()
# The scripts skip what a Windows CLI can't do: run sh or python3 generators,
# or be stopped by a file size limit; and take its error texts.
set(BW_CLI_ENV QT_QPA_PLATFORM=offscreen)
if(WIN32)
  list(APPEND BW_CLI_ENV BW_CLI_WINDOWS=1)
endif()

add_executable(blockwright-tests
  test_ansi_parse.cpp
  test_ansi_write.cpp
  test_brush.cpp
  test_regular_file.cpp
  test_composite.cpp
  test_cp437.cpp
  test_utf8_ansi.cpp
  test_edit.cpp
  test_frame.cpp
  test_frame_library.cpp
  test_tdf.cpp
  test_font_store.cpp
  test_golden.cpp
  test_generator.cpp
  test_prefab.cpp
  test_irc.cpp
  test_irc_attrs.cpp
  test_irc_fit.cpp
  test_irc_target.cpp
  test_irc_colours.cpp
  test_layers.cpp
  test_canvas_size.cpp
  test_trim.cpp
  test_library.cpp
  test_stamp_slice.cpp
  test_samples.cpp
  test_irc_read.cpp
  test_irc_view.cpp
  test_micron.cpp
  test_micron_read.cpp
  test_mirc.cpp
  test_mirc_sent.cpp
  test_project.cpp
  test_reference_layers.cpp
  test_sauce.cpp
  test_xbin.cpp
  test_palette_swap.cpp
  test_width.cpp
  test_clip_text.cpp
  test_selection.cpp
  test_big_text.cpp
  test_text.cpp
  test_text_style.cpp
  test_wide_pairs.cpp
  test_wide_cells.cpp
  test_wide_irc.cpp
  test_wide_writers.cpp
  test_wide_read.cpp
  util.h
)
if(WIN32)
  target_sources(blockwright-tests PRIVATE test_junction_win.cpp)
endif()
# The tests' scratch folder. Wine takes a path that starts with / for a host
# path and reads a symbolic link named that way as what it points at (even
# DeleteFileW removes the target), so under wine it is named on wine's drive
# for /, Z:, where links behave as they do on Windows.
set(BW_TEST_TMP "${CMAKE_CURRENT_BINARY_DIR}/catch-tmp")
if(WIN32 AND CMAKE_CROSSCOMPILING)
  set(BW_TEST_TMP "Z:${BW_TEST_TMP}")
endif()
# libzip and zstd to write the broken files test_project.cpp reads
target_link_libraries(blockwright-tests PRIVATE blockwright::core blockwright_cli_io libzip::zip ${BW_ZSTD}
                                                Qt6::Core Catch2::Catch2WithMain)
target_compile_definitions(blockwright-tests PRIVATE BW_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data"
                                                    BW_TEST_TMP="${BW_TEST_TMP}"
                                                    BW_SAMPLES_SOURCE="${PROJECT_SOURCE_DIR}/samples")
catch_discover_tests(blockwright-tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

add_test(NAME cli
  COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/cli_test.sh
          ${BW_CLI_COMMAND} ${CMAKE_CURRENT_SOURCE_DIR}/data ${CMAKE_CURRENT_BINARY_DIR}/cli-tmp)
set_tests_properties(cli PROPERTIES ENVIRONMENT "${BW_CLI_ENV}")

# The bundled Library passes its own check.
add_test(NAME library_bundled_check
  COMMAND ${BW_CLI_COMMAND} library check ${PROJECT_SOURCE_DIR}/library)
set_tests_properties(library_bundled_check PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

add_test(NAME irc_oracle
  COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/irc_oracle_test.sh
          ${BW_CLI_COMMAND} ${CMAKE_CURRENT_SOURCE_DIR}/data ${CMAKE_CURRENT_BINARY_DIR}/irc-oracle-tmp)
set_tests_properties(irc_oracle PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

if(NOT CMAKE_CROSSCOMPILING)  # host tools, and builds on the host
add_test(NAME install_notices
  COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/install_notices_test.sh
          ${PROJECT_BINARY_DIR} ${PROJECT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/install-notices-tmp
          ${CMAKE_INSTALL_FULL_BINDIR} ${CMAKE_INSTALL_FULL_DOCDIR} "$<CONFIG>")
set_tests_properties(install_notices PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
if(BLOCKWRIGHT_MACOS_BUNDLE)
  set_property(TEST install_notices APPEND PROPERTY ENVIRONMENT "BW_NOTICES_DIR=${BW_NOTICES_DIR}")
endif()
# A BLOCKWRIGHT_SYSTEM_UNIFONT build credits the release its .hex files name,
# or none (render/CMakeLists.txt).
if(BLOCKWRIGHT_SYSTEM_UNIFONT)
  set_property(TEST install_notices APPEND PROPERTY ENVIRONMENT
    "BW_UNIFONT_CREDIT=Includes ${BW_UNIFONT_RELEASE} Roman Czyborra, Paul Hardy et al.,")
endif()

# The Debian and Fedora packages (packaging/debian, packaging/rpm) build the
# version the tree is
add_test(NAME linux_packages
  COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/linux_packages_test.sh ${PROJECT_SOURCE_DIR})

# Every packaging/*/THIRD-PARTY file links Qt's source under
# download.qt.io/archive/qt/ through the @QT_MINOR@/@QT_VERSION@ template the
# packaging scripts fill in, never official_releases (which drops old minors)
# and never a fixed version that could drift from the bundled Qt
add_test(NAME packaging_qt_links
  COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/packaging_qt_links_test.sh ${PROJECT_SOURCE_DIR})

# packaging/debian/copyright gives each file the licence its header or its
# third_party/ README states (DEP-5, last match wins)
find_program(BW_PYTHON3 NAMES python3)
if(BW_PYTHON3)
  add_test(NAME debian_copyright
    COMMAND ${BW_PYTHON3} ${CMAKE_CURRENT_SOURCE_DIR}/debian_copyright_test.py ${PROJECT_SOURCE_DIR})
endif()

# The AppImage scripts/package-appimage made, when BW_APPIMAGE names it
if(UNIX AND NOT APPLE)
  if(BW_APPIMAGE)
    add_test(NAME appimage
      COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/appimage_test.sh ${BW_APPIMAGE}
              ${CMAKE_CURRENT_BINARY_DIR}/appimage-tmp ${CMAKE_CURRENT_SOURCE_DIR}/data)
  endif()
  # The Flatpak manifest, statically (the build itself is scripts/package-flatpak)
  add_test(NAME flatpak_manifest
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/flatpak_manifest_test.sh ${PROJECT_SOURCE_DIR})
endif()
endif()

add_executable(blockwright-render-tests
  test_canvas_renderer.cpp
  test_render.cpp
  test_render_golden.cpp
  test_render_palette.cpp
  util.h
)
target_link_libraries(blockwright-render-tests PRIVATE blockwright::render Catch2::Catch2WithMain)
target_compile_definitions(blockwright-render-tests PRIVATE BW_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
# render/src/unifont.h: the tests check cells against Unifont's own bitmaps
target_include_directories(blockwright-render-tests PRIVATE ${PROJECT_SOURCE_DIR}/render/src)
if(NOT BLOCKWRIGHT_SYSTEM_UNIFONT)
  target_compile_definitions(blockwright-render-tests PRIVATE BW_BUNDLED_UNIFONT)
endif()
catch_discover_tests(blockwright-render-tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# The app tests run with HOME and the XDG directories in the build tree, so on
# Linux nothing a test writes past its scratch directory reaches the user's
# real profile (macOS and Windows keep native settings outside HOME). Catch's
# PROPERTIES holds one environment variable and splits a list, so the profile
# goes in through the command Catch runs each test (and its discovery) with.
set(BW_APP_TEST_HOME ${CMAKE_CURRENT_BINARY_DIR}/app-test-home)
file(MAKE_DIRECTORY ${BW_APP_TEST_HOME})
set(BW_APP_TEST_ENV ${CMAKE_COMMAND} -E env QT_QPA_PLATFORM=offscreen
  HOME=${BW_APP_TEST_HOME}/home XDG_CONFIG_HOME=${BW_APP_TEST_HOME}/config
  XDG_DATA_HOME=${BW_APP_TEST_HOME}/data XDG_CACHE_HOME=${BW_APP_TEST_HOME}/cache
  XDG_STATE_HOME=${BW_APP_TEST_HOME}/state)
set(BW_APP_TEST_RUNNER ${BW_APP_TEST_ENV} ${CMAKE_CROSSCOMPILING_EMULATOR})

add_executable(blockwright-app-tests
  test_app_wide.cpp
  test_app_palette.cpp
  test_app_fifo.cpp
  test_app.cpp
  test_app_layers.cpp
  test_app_layer_ops.cpp
  test_app_canvas_size.cpp
  test_app_undo_budget.cpp
  test_app_new_scene.cpp
  test_app_layer_style.cpp
  test_app_draw.cpp
  test_app_format.cpp
  test_app_irc.cpp
  test_app_irc_target.cpp
  test_app_micron.cpp
  test_app_library.cpp
  test_app_clipboard.cpp
  test_app_select.cpp
  test_app_edit_refusal.cpp
  test_app_reference_layers.cpp
  test_app_reference_transform.cpp
  test_app_project.cpp
  test_app_recovery.cpp
  test_app_start_screen.cpp
  test_app_text.cpp
  test_app_generator.cpp
  test_app_fonts.cpp
  scratch_settings.h
  system_input.h
  util.h
)
# QWindowSystemInterface, to deliver input as the platform does
if(NOT TARGET Qt6::GuiPrivate)
  set(QT_NO_PRIVATE_MODULE_WARNING ON)
  find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)
endif()
target_link_libraries(blockwright-app-tests PRIVATE blockwright_app blockwright_cli_io Qt6::GuiPrivate Catch2::Catch2)
# test_app_irc.cpp runs the CLI's export on the projects the app saves.
add_dependencies(blockwright-app-tests blockwright-cli)
target_compile_definitions(blockwright-app-tests PRIVATE BW_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data"
                                                        BW_CLI="$<TARGET_FILE:blockwright-cli>")
set_target_properties(blockwright-app-tests PROPERTIES CROSSCOMPILING_EMULATOR "${BW_APP_TEST_RUNNER}")
catch_discover_tests(blockwright-app-tests
  PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen
  DISCOVERY_MODE PRE_TEST)

if(WIN32)
  # the UTF-8 code page and long paths, as the shipped programs have
  foreach(t blockwright-tests blockwright-render-tests blockwright-app-tests)
    bw_windows_resources(${t})
  endforeach()
endif()

if(TARGET blockwright_mcp)
  add_subdirectory(mcp)
endif()
