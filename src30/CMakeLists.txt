# ImageWalker 3.0 -> imagewalker30.exe on Windows, imagewalker30 on Linux
#
# ImageWalker 3.0 is C17 (dd's docs/c.md) on libdesktop's and libfiles' C APIs, the same on every system: its window,
# panes, bars, dialogs and agent session are libdesktop's, and its files libfiles'. It mirrors Diffractor's C port, file
# for file, as a reduced Diffractor. The historical releases keep their own build targets. Its help pages are embedded
# and opened in the browser on every system; the portable ImageWalker.chm holds the same topics for the editions that
# use HTML Help.

include("${PROJECT_SOURCE_DIR}/cmake/dd-c.cmake")

# ImageWalker 3.0's own C, the same on every system. Code that is one system's alone sits in the fenced *_win.c and
# *_linux.c files below; nothing else has an #if.
set(IW30_SOURCES
    app.c
    app_breadcrumbs.c
    app_commands.c
    app_crash_report.c
    app_diagnostics.c
    app_dialogs.c
    app_files.c
    app_help.c
    app_mcp.c
    app_mcp_tools.c
    app_mcp_ui.c
    app_resources.c
    app_screenshot.c
    app_settings.c
    app_tasks.c
    app_text.c
    app_theme.c
    app_toolbar.c
    app_tools.c
    app_undo.c
    app_updates.c
    app_util.c
    app_version.c
    app_workers.c
    av_format.c
    av_pcm.c
    av_player.c
    av_sid.c
    av_subtitle.c
    av_tracker.c
    av_visualizer.c
    files.c
    files_update.c
    iw3_base.c
    media_edit.c
    metadata.c
    model.c
    model_dates.c
    model_display.c
    model_document.c
    model_items.c
    model_location.c
    model_property.c
    model_zoom.c
    ui_c64.c
    ui_controllers.c
    ui_controls.c
    ui_dialog.c
    ui_document.c
    ui_elements.c
    ui_music.c
    ui_sid.c
    ui_tracker.c
    ui_view.c
    view_batch.c
    view_edit.c
    view_folder_tree.c
    view_items.c
    view_items_media.c
    view_list.c
    view_media.c
    view_mode_bar.c
    view_rename.c
)
if(WIN32)
    list(APPEND IW30_SOURCES
        platform_win_av.c
        platform_win_media_foundation.c
    )
else()
    list(APPEND IW30_SOURCES
        platform_linux_app.c
        platform_linux_media_foundation.c
    )
endif()
# What a build is for is chosen by the files it compiles rather than by defines (app_version.h): a package that is
# updated by its package manager leaves out the application's own updates, and a Debug build its debug-only commands.
if(WIN32)
    list(APPEND IW30_SOURCES app_build_desktop.c)
else()
    list(APPEND IW30_SOURCES app_build_package.c)
endif()
list(TRANSFORM IW30_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
list(APPEND IW30_SOURCES
    "$<IF:$<CONFIG:Debug>,${CMAKE_CURRENT_SOURCE_DIR}/app_build_debug.c,${CMAKE_CURRENT_SOURCE_DIR}/app_build_release.c>")

# The test program's own code: the self-tests, their fixtures and runner, in tests/iw30 (docs/testing.md). None of it
# is part of the application, which the test program links whole.
set(IW30_TEST_DIR "${PROJECT_SOURCE_DIR}/tests/iw30")
set(IW30_TEST_SOURCES
    test_app.c
    test_app_2.c
    test_av.c
    test_files.c
    test_fixtures.c
    test_main.c
    test_media_edit.c
    test_metadata.c
    test_runner.c
    test_view.c
)
if(WIN32)
    list(APPEND IW30_TEST_SOURCES test_platform_win.c)
else()
    list(APPEND IW30_TEST_SOURCES test_platform_linux.c)
endif()
list(TRANSFORM IW30_TEST_SOURCES PREPEND "${IW30_TEST_DIR}/")

# The icon font the bars, panes and dialogs draw their symbols from: Fluent UI System Icons, MIT licensed, as
# Diffractor embeds it.
set(IW30_EMBED
    "${CMAKE_CURRENT_SOURCE_DIR}/Res/FluentSystemIcons-Resizable.ttf"
    "${CMAKE_CURRENT_SOURCE_DIR}/Res/FileTypes/audio.bmp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Res/FileTypes/document.bmp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Res/FileTypes/folder.bmp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Res/FileTypes/other.bmp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Res/FileTypes/photo.bmp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Res/FileTypes/video.bmp")

# The help pages are embedded by name with the list of their paths, imagewalker30-help.txt, which app_help.c writes
# them out by.
set(IW30_HELP_DIR "${PROJECT_SOURCE_DIR}/Help")
file(GLOB IW30_HELP_PAGES CONFIGURE_DEPENDS RELATIVE "${IW30_HELP_DIR}"
    "${IW30_HELP_DIR}/*.html" "${IW30_HELP_DIR}/*.css" "${IW30_HELP_DIR}/images/*")
list(SORT IW30_HELP_PAGES)
list(JOIN IW30_HELP_PAGES "\n" IW30_HELP_LIST)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/imagewalker30-help.txt" CONTENT "${IW30_HELP_LIST}\n"
    NEWLINE_STYLE UNIX)
list(TRANSFORM IW30_HELP_PAGES PREPEND "${IW30_HELP_DIR}/")
list(APPEND IW30_EMBED "${CMAKE_CURRENT_BINARY_DIR}/imagewalker30-help.txt" ${IW30_HELP_PAGES})

if(APPLE)
    # The tools file sits beside the executable, as exe/imagewalker30-tools.json does on Windows.
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/Res/imagewalker30-tools-macos.json"
        "${IW_OUTPUT_DIR}/imagewalker30-tools.json" COPYONLY)
elseif(NOT WIN32)
    # The tools file sits beside the executable, as exe/imagewalker30-tools.json does on Windows.
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/Res/imagewalker30-tools-linux.json"
        "${IW_OUTPUT_DIR}/imagewalker30-tools.json" COPYONLY)
endif()

# The release version: the version resource and About box, and the version its setup, ZIP and GitHub release carry
# (docs/deployment.md). app_version.c holds the same number for the application.
set(IW30_VERSION 3.1.0.0)
set(IW30_VERSION "${IW30_VERSION}" PARENT_SCOPE)

# The application's code, compiled once for the two programs linked from it: ImageWalker 3.0, whose entry point is
# main.c, and its test program, whose entry point and self-tests are tests/iw30's. Each program embeds the resources
# and carries the icon and version of its own.
add_library(imagewalker30_code OBJECT ${IW30_SOURCES})
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/app_crash_report.c"
    PROPERTIES COMPILE_DEFINITIONS ZLIB_CONST=1)

libdesktop_add_app(imagewalker30
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/main.c"
    EMBED ${IW30_EMBED}
    ICON "${CMAKE_CURRENT_SOURCE_DIR}/Res/ImageWalker.ico"
    ICON_BITMAP "${CMAKE_CURRENT_SOURCE_DIR}/Res/app-icon.bmp"
    DESCRIPTION "ImageWalker 3.0"
    COMPANY "Zac Walker"
    VERSION "${IW30_VERSION}"
    OUTPUT_NAME imagewalker30)

# Beside the application in exe/, reading the same files, and never packaged: package-release.ps1 names the
# application's binary alone.
libdesktop_add_app(imagewalker30_tests
    SOURCES ${IW30_TEST_SOURCES}
    EMBED ${IW30_EMBED}
    ICON "${CMAKE_CURRENT_SOURCE_DIR}/Res/ImageWalker.ico"
    ICON_BITMAP "${CMAKE_CURRENT_SOURCE_DIR}/Res/app-icon.bmp"
    DESCRIPTION "ImageWalker 3.0 tests"
    COMPANY "Zac Walker"
    VERSION "${IW30_VERSION}"
    OUTPUT_NAME imagewalker30-tests)
set_target_properties(imagewalker30_tests PROPERTIES
    OUTPUT_NAME imagewalker30-tests
    DEBUG_POSTFIX d
    RUNTIME_OUTPUT_DIRECTORY "${IW_OUTPUT_DIR}")
target_include_directories(imagewalker30_tests PRIVATE "${IW30_TEST_DIR}")

foreach(target IN ITEMS imagewalker30_code imagewalker30 imagewalker30_tests)
    dd_c_target(${target})
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${PROJECT_SOURCE_DIR}/include"
        "${PROJECT_SOURCE_DIR}/tests")

    target_link_libraries(${target} PRIVATE
        libdesktop::ui libdesktop::web libdesktop::platform libdesktop::draw libdesktop::text libdesktop::sys
        libfiles::libfiles libfiles::ffmpeg
        # The Commodore 64 and its SID tunes, through lib64's host library as Diffractor plays them, and tracker
        # modules.
        lib64::host lib64::sid lib64::lib64 libfiles::openmpt)

    if(MSVC)
        target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
        target_compile_options(${target} PRIVATE /MP $<$<NOT:$<CONFIG:Debug>>:/Zi /guard:cf>)
        # A call with no prototype in sight, the wrong number of arguments, an incompatible pointer or a struct first
        # named in a parameter list is an error whatever DD_WERROR says, as other C17 compilers make it.
        target_compile_options(${target} PRIVATE
            $<$<COMPILE_LANGUAGE:C>:/we4013 /we4020 /we4024 /we4029 /we4047 /we4115 /we4133>)
    endif()
endforeach()

foreach(target IN ITEMS imagewalker30 imagewalker30_tests)
    target_link_libraries(${target} PRIVATE imagewalker30_code)
    if(MSVC)
        # mfuuid is the Media Foundation GUIDs alone: the DLLs themselves are loaded only when present (Windows N).
        target_link_libraries(${target} PRIVATE ole32 shlwapi advapi32 bcrypt mfuuid)

        # Optimised builds keep their PDBs.
        target_link_options(${target} PRIVATE
            /SUBSYSTEM:WINDOWS,10.00
            $<$<NOT:$<CONFIG:Debug>>:/DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO>)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # The executable links libpng and zlib statically, and libraries the desktop loads into the process
        # name the same functions: keep its static libraries' symbols out of its dynamic symbol table.
        target_link_options(${target} PRIVATE LINKER:--exclude-libs,ALL)
    endif()
endforeach()
# The vendored dd.h and dd_test.h are dd's own (cmake/dd-h.cmake), and only the base allocates (dd's docs/memory.md).
add_test(NAME imagewalker30-dd-h COMMAND "${CMAKE_COMMAND}" "-DROOT=${PROJECT_SOURCE_DIR}"
    -P "${PROJECT_SOURCE_DIR}/cmake/dd-h.cmake")
set_tests_properties(imagewalker30-dd-h PROPERTIES LABELS "iw;iw30;headless" TIMEOUT 60)
add_test(NAME alloc-sites-30 COMMAND "${CMAKE_COMMAND}" "-DROOT=${PROJECT_SOURCE_DIR}"
    "-DDIRS=src30;tests/iw30" "-DALLOWED=src30/iw3_base.c"
    -P "${PROJECT_SOURCE_DIR}/cmake/alloc-sites.cmake")
set_tests_properties(alloc-sites-30 PROPERTIES LABELS "iw;iw30;headless" TIMEOUT 60
    PASS_REGULAR_EXPRESSION "alloc-sites: [1-9][0-9]* C files checked, none allocates outside the base")
