# ImageWalker 1.0: a thumbnail browser and image viewer in C17 on the Windows SDK and libfiles' C API.

set(IW10_SOURCES
    iw_address.c
    iw_base.c
    iw_crash.c
    iw_dib.c
    iw_dib_scale_sse2.c
    iw_frame.c
    iw_help.c
    iw_image.c
    iw_items.c
    iw_jobs.c
    iw_layout.c
    iw_load.c
    iw_log.c
    iw_main.c
    iw_publish.c
    iw_selection.c
    iw_settings.c
    iw_shell.c
    iw_shot.c
    iw_splash.c
    iw_test.c
    iw_text.c
    iw_thumb.c
    iw_view.c
    iw_work.c
)

list(TRANSFORM IW10_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")

add_executable(imagewalker10 WIN32 ${IW10_SOURCES} ImageWalker.rc)
set_property(SOURCE ImageWalker.rc APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/app.manifest")

# Only the 1.0 sources and the private legacy Windows helpers, not the repository's include tree.
target_include_directories(imagewalker10 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../legacy")

set_target_properties(imagewalker10 PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

target_compile_definitions(imagewalker10 PRIVATE
    UNICODE _UNICODE STRICT _CRT_SECURE_NO_WARNINGS
    WINVER=0x0601 _WIN32_WINNT=0x0601 _WIN32_IE=0x0A00)
target_compile_options(imagewalker10 PRIVATE /W4 /WX /utf-8
    "$<$<NOT:$<CONFIG:Debug>>:/Zi>")

target_link_libraries(imagewalker10 PRIVATE
    libfiles::libfiles
    advapi32 comctl32 dbghelp gdi32 htmlhelp ole32 shell32 shlwapi user32 uuid version windowscodecs
)

# The app embeds its own manifest as resource 1.
target_link_options(imagewalker10 PRIVATE /MANIFEST:NO /SUBSYSTEM:WINDOWS,6.01
    $<$<NOT:$<CONFIG:Debug>>:/DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO>)

add_test(NAME imagewalker10-sdk-boundary COMMAND "${CMAKE_COMMAND}"
    "-DIW10_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}" -P
    "${PROJECT_SOURCE_DIR}/cmake/check-iw10-sdk.cmake")
set_tests_properties(imagewalker10-sdk-boundary PROPERTIES LABELS "iw10;headless" TIMEOUT 30)

# Only iw_base.c may call the C runtime's allocator (dd's docs/build.md, "The checks").
add_test(NAME alloc-sites-10 COMMAND "${CMAKE_COMMAND}"
    "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}" "-DDIRS=." "-DALLOWED=iw_base.c" -P
    "${PROJECT_SOURCE_DIR}/cmake/alloc-sites.cmake")
set_tests_properties(alloc-sites-10 PROPERTIES LABELS "iw10;headless" TIMEOUT 30)
