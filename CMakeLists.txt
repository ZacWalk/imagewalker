cmake_minimum_required(VERSION 3.28)

project(imagewalker-all
        DESCRIPTION "Standalone ImageWalker applications: 1.0, 2.0, 2.2, 2.3 and 3.0"
        LANGUAGES C CXX)

if(WIN32)
    if(NOT MSVC)
        message(FATAL_ERROR "ImageWalker builds with MSVC on Windows.")
    endif()
    if(NOT MSVC_CXX_ARCHITECTURE_ID MATCHES "^(X86|x64)$")
        message(FATAL_ERROR "ImageWalker builds for x86 or x64, not ${MSVC_CXX_ARCHITECTURE_ID}.")
    endif()
elseif(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT APPLE)
    message(FATAL_ERROR "ImageWalker builds with MSVC on Windows, and ImageWalker 3.0 on Linux and macOS.")
endif()

option(IW_BUILD_10_ONLY "Build just the Windows SDK edition, ImageWalker 1.0" OFF)
option(IW_BUILD_LEGACY_ONLY "Build ImageWalker 1.0 and 2.x without ImageWalker 3.0" OFF)
option(IW_BUILD_30_ONLY "Build only ImageWalker 3.0 and its tests" OFF)
option(IW_SANITIZE "Instrument C and C++ with AddressSanitizer (and fatal UBSan on GCC)" OFF)
if((IW_BUILD_10_ONLY AND IW_BUILD_LEGACY_ONLY) OR
   ((IW_BUILD_10_ONLY OR IW_BUILD_LEGACY_ONLY) AND IW_BUILD_30_ONLY))
    message(FATAL_ERROR "Select only one ImageWalker edition or the legacy collection")
endif()
if(IW_SANITIZE AND NOT IW_BUILD_30_ONLY)
    message(FATAL_ERROR "IW_SANITIZE requires IW_BUILD_30_ONLY to leave preserved editions untouched")
endif()
if((IW_BUILD_10_ONLY OR IW_BUILD_LEGACY_ONLY) AND NOT WIN32)
    message(FATAL_ERROR "The legacy ImageWalker releases require Windows.")
endif()

if(IW_BUILD_10_ONLY)
    set(IW_VERSIONS 10)
elseif(IW_BUILD_LEGACY_ONLY)
    set(IW_VERSIONS 10 20 22 23)
elseif(IW_BUILD_30_ONLY OR NOT WIN32)
    set(IW_VERSIONS 30)
else()
    set(IW_VERSIONS 10 20 22 23 30)
endif()

if(IW_SANITIZE)
    if(MSVC)
        foreach(lang C CXX)
            string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_${lang}_FLAGS_DEBUG "${CMAKE_${lang}_FLAGS_DEBUG}")
        endforeach()
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/fsanitize=address>)
        add_link_options(/INCREMENTAL:NO)
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=address,undefined>
            $<$<COMPILE_LANGUAGE:C,CXX>:-fno-sanitize-recover=undefined>
            $<$<COMPILE_LANGUAGE:C,CXX>:-fno-omit-frame-pointer>)
        add_link_options(-fsanitize=address,undefined)
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=address>
            $<$<COMPILE_LANGUAGE:C,CXX>:-fno-omit-frame-pointer>)
        add_link_options(-fsanitize=address)
    else()
        message(FATAL_ERROR "IW_SANITIZE requires MSVC, GCC or Clang")
    endif()
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Release builds are compiled for speed. The presets build RelWithDebInfo, which keeps the PDBs
# the crash reporter needs, so it is the release configuration - but CMake's RelWithDebInfo
# downgrades /O2's implied /Ob2 to /Ob1, which limits inlining to functions the source marked
# inline. Replaced rather than appended, since appending /Ob2 leaves both on the command line and
# every compile then reports D9025, and here, before anything is added, so every app and every
# library fetched or vendored below inline fully. GCC's Release keeps CMake's -O3.
if(MSVC)
    foreach(lang C CXX)
        string(REPLACE "/Ob1" "/Ob2" CMAKE_${lang}_FLAGS_RELWITHDEBINFO "${CMAKE_${lang}_FLAGS_RELWITHDEBINFO}")
    endforeach()
else()
    # A Debug build checks the standard library's preconditions - an index past the end, a clamp
    # whose bounds have crossed - as MSVC's Debug library does.
    add_compile_definitions($<$<CONFIG:Debug>:_GLIBCXX_ASSERTIONS>)
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
enable_testing()

if(WIN32)
# Static CRT: these exes are meant to be dropped in a folder and run.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(IW_OUTPUT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/exe" CACHE PATH
    "Directory the imagewalker<ver>[d].exe files are written to")
if(30 IN_LIST IW_VERSIONS)
    # 3.0's Open with table is loaded beside the executable, not embedded.
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/exe/imagewalker30-tools.json"
        "${IW_OUTPUT_DIR}/imagewalker30-tools.json" COPYONLY)
endif()
else()
# The executable keeps its settings, logs and test fixtures beside itself, so on Linux it stays in
# its own build tree, apart from the Windows executables and their files in exe/.
set(IW_OUTPUT_DIR "${PROJECT_BINARY_DIR}/exe" CACHE PATH
    "Directory the imagewalker30[d] executable is written to")
endif()

# Keep dependency outputs in each preset's own build tree.
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/lib")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")

# The dependencies' pins are in cmake/dd-dependencies.json: libfiles (third-party/CMakeLists.txt) for
# every application, and libdesktop and lib64 for 3.0 alone, declared before any target that
# consumes them so their usage requirements, include paths among them, stay with their targets. A
# sibling ../libdesktop, ../libfiles or ../lib64 checkout is built in its place when there is one, so
# a local edit there reaches this build at once; CI and the shipping build use the pins.
include(FetchContent)
option(DD_SIBLINGS "Build a dependency from the sibling checkout its declaration names, where one exists" ON)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/dependencies.cmake")
set(IW_DEPENDENCIES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/dd-dependencies.json")
find_package(Git REQUIRED)

if(NOT WIN32)
    # On Linux only ImageWalker 3.0 is built: add third-party (libfiles) before libdesktop so libdesktop's
    # JPEG loader links libfiles' static libjpeg-turbo instead of dlopen'ing a system libjpeg.so.*.
    set(CMAKE_FOLDER "third-party")
    add_subdirectory(third-party)
    unset(CMAKE_FOLDER)
    set(LIBDESKTOP_JPEG_TARGET "libfiles::jpeg" CACHE STRING
        "Static libjpeg target supplied to libdesktop-platform" FORCE)
endif()

if(30 IN_LIST IW_VERSIONS)
dd_dependency_arguments("${IW_DEPENDENCIES}" libdesktop IW_LIBDESKTOP_ACQUISITION)
FetchContent_Declare(libdesktop ${IW_LIBDESKTOP_ACQUISITION} EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(libdesktop)

# lib64, the Commodore 64 emulator ImageWalker 3.0 shares with Diffractor: its core and, over libdesktop, which is
# why it comes after it, its host library - the machine run live and SID tunes rendered. Its pin is in
# cmake/dd-dependencies.json, and a sibling ../lib64 checkout is built in its place as libdesktop's is.
dd_dependency_arguments("${IW_DEPENDENCIES}" lib64 IW_LIB64_ACQUISITION)
FetchContent_Declare(lib64 ${IW_LIB64_ACQUISITION} EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(lib64)
endif()

if(WIN32)
    # Keeps the ~100 third-party targets out of the way in the VS solution tree.
    set(CMAKE_FOLDER "third-party")
    add_subdirectory(third-party)
    unset(CMAKE_FOLDER)
endif()

if(20 IN_LIST IW_VERSIONS)
    add_subdirectory(src2x)
endif()
foreach(ver IN LISTS IW_VERSIONS)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src${ver}/CMakeLists.txt")
        add_subdirectory(src${ver})
    endif()
endforeach()

# One place decides what lands in exe/, so the naming cannot drift per app:
# imagewalker<ver>.exe for release, imagewalker<ver>d.exe for debug. The apps
# derive their .ini and .log names from the exe, so a debug and a release build
# in the same directory keep separate settings and separate logs.
foreach(ver IN LISTS IW_VERSIONS)
    if(TARGET imagewalker${ver})
        set_target_properties(imagewalker${ver} PROPERTIES
            OUTPUT_NAME "imagewalker${ver}"
            DEBUG_POSTFIX d
            RUNTIME_OUTPUT_DIRECTORY "${IW_OUTPUT_DIR}")
        if(WIN32)
            set(iw_test_switch /test)
        else()
            set(iw_test_switch --test)
        endif()
        if(TARGET imagewalker${ver}_tests)
            # 3.0's self-tests are a program of their own (tests/iw30), which is never packaged.
            add_test(NAME imagewalker${ver} COMMAND $<TARGET_FILE:imagewalker${ver}_tests>)
        else()
            add_test(NAME imagewalker${ver} COMMAND $<TARGET_FILE:imagewalker${ver}> ${iw_test_switch})
        endif()
        set_tests_properties(imagewalker${ver} PROPERTIES
            WORKING_DIRECTORY "${IW_OUTPUT_DIR}"
            TIMEOUT 120
            RUN_SERIAL TRUE
            LABELS "iw${ver};headless")
    endif()
endforeach()

# Visual Studio generator: open build/vs/imagewalker-all.slnx and just hit F5.
if(CMAKE_GENERATOR MATCHES "Visual Studio")
    if(30 IN_LIST IW_VERSIONS)
        set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT imagewalker30)
    else()
        set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT imagewalker10)
    endif()

    foreach(ver IN LISTS IW_VERSIONS)
        if(TARGET imagewalker${ver})
            set_target_properties(imagewalker${ver} PROPERTIES
                VS_DEBUGGER_WORKING_DIRECTORY "${IW_OUTPUT_DIR}")

            # Multi-config generators append the config name to
            # RUNTIME_OUTPUT_DIRECTORY; the per-config property does not, which
            # keeps the exes beside the ones the Ninja trees produce.
            foreach(cfg IN LISTS CMAKE_CONFIGURATION_TYPES)
                string(TOUPPER "${cfg}" cfg_upper)
                set_target_properties(imagewalker${ver} PROPERTIES
                    RUNTIME_OUTPUT_DIRECTORY_${cfg_upper} "${IW_OUTPUT_DIR}")
            endforeach()
        endif()
    endforeach()
endif()

# --- help file --------------------------------------------------------------
# 1.0 and 2.x embed ImageWalker.chm, which is also written to exe/. 3.0 embeds
# its own topics, which open in the browser on every system
# (src30/CMakeLists.txt); the CHM carries them too, beside 1.0's and 2.x's.
# tools/chmbuild.py writes the CHM container directly: Microsoft has withdrawn
# HTML Help Workshop's compiler, which was only ever a 32-bit binary, and
# Windows' own hh.exe reads the result -- see the notes at the top of that
# script.
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)

if(TARGET imagewalker30)
    add_test(NAME imagewalker30-icon COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_icon.py")
    set_tests_properties(imagewalker30-icon PROPERTIES LABELS "iw;iw30;headless" TIMEOUT 30)
    # The agent session driven over its pipes, its window drawn out of sight: on Linux without a display, with
    # SDL's offscreen video driver, as the self-test runs (docs/build.md).
    add_test(NAME imagewalker30-mcp COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_iw30_mcp.py" $<TARGET_FILE:imagewalker30>
        "${LIBDESKTOP_CMAKE_DIR}/../tools")
    set_tests_properties(imagewalker30-mcp PROPERTIES LABELS "iw;iw30;headless" TIMEOUT 300 RUN_SERIAL TRUE)
    # libdesktop's check of the session any of its applications serves, over the screenshots folder in a profile of
    # its own.
    libdesktop_add_agent_test(imagewalker30 NAME imagewalker30-agent
        ARGS "-profile:${CMAKE_CURRENT_BINARY_DIR}/agent-profile" "${CMAKE_CURRENT_SOURCE_DIR}/docs/screenshots"
        LABELS iw iw30 headless)
    if(TEST imagewalker30-agent)
        set_tests_properties(imagewalker30-agent PROPERTIES RUN_SERIAL TRUE)
    endif()
endif()

if(WIN32)
    add_test(NAME help-compiler COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_chmbuild.py")
    set_tests_properties(help-compiler PROPERTIES TIMEOUT 120 LABELS headless)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET imagewalker30)
    include(cmake/DebianPackage.cmake)
endif()

set(IW_HELP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Help")
set(IW_HELP_PROJECT "${IW_HELP_DIR}/imagewalker.hhp")
set(IW_HELP_OUTPUT "${IW_OUTPUT_DIR}/ImageWalker.chm")

if(NOT WIN32)
    # Linux has no HTML Help, and only 3.0 builds there.
elseif(Python3_Interpreter_FOUND AND EXISTS "${IW_HELP_PROJECT}")
    file(GLOB IW_HELP_SOURCES CONFIGURE_DEPENDS
        "${IW_HELP_DIR}/*.html" "${IW_HELP_DIR}/*.hhc" "${IW_HELP_DIR}/*.hhk"
        "${IW_HELP_DIR}/*.css"  "${IW_HELP_DIR}/images/*")

    # Several build trees can write this one path. That is normally a trap - each tree
    # believes its own output is current while the other overwrote it - but the
    # help file has no per-configuration content, so the worst case is a
    # redundant recompile of a file that comes out identical either way.
    add_custom_command(
        OUTPUT "${IW_HELP_OUTPUT}"
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/chmbuild.py"
                "${IW_HELP_PROJECT}" --strict -o "${IW_HELP_OUTPUT}"
        # helpids.h is the [MAP] section: the context IDs the apps are compiled
        # against and the ones baked into the help file have to come from the
        # same edit, or F1 opens the wrong topic.
        DEPENDS "${IW_HELP_PROJECT}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/chmbuild.py"
                "${CMAKE_CURRENT_SOURCE_DIR}/include/iw/helpids.h"
                ${IW_HELP_SOURCES}
        COMMENT "Compiling ImageWalker.chm"
        VERBATIM)

    add_custom_target(iw_help DEPENDS "${IW_HELP_OUTPUT}")
    set_target_properties(iw_help PROPERTIES FOLDER "help")
    # Each executable embeds the help file and writes it out before showing it
    # (src10/iw_help.c, src2x/iw_sys_help.c): a .chm extracted from a downloaded
    # zip, or on a network share, opens with blank pages. The resource compiler
    # finds the file on this include path, and the script recompiles whenever
    # the file changes. IW_EMBED_HELP is a property of each script rather than an
    # RC-only target definition, because Visual Studio generators give the
    # resource compiler the C definitions instead.
    foreach(ver IN LISTS IW_VERSIONS)
        if(TARGET imagewalker${ver} AND NOT ver EQUAL 30)
            add_dependencies(imagewalker${ver} iw_help)
            target_include_directories(imagewalker${ver} PRIVATE
                "$<$<COMPILE_LANGUAGE:RC>:${IW_OUTPUT_DIR}>")
            get_target_property(iw_sources imagewalker${ver} SOURCES)
            get_target_property(iw_source_dir imagewalker${ver} SOURCE_DIR)
            foreach(iw_source IN LISTS iw_sources)
                if(iw_source MATCHES "\\.rc$")
                    cmake_path(ABSOLUTE_PATH iw_source BASE_DIRECTORY "${iw_source_dir}")
                    set_property(SOURCE "${iw_source}" TARGET_DIRECTORY imagewalker${ver}
                        APPEND PROPERTY COMPILE_DEFINITIONS IW_EMBED_HELP)
                    set_property(SOURCE "${iw_source}" TARGET_DIRECTORY imagewalker${ver}
                        APPEND PROPERTY OBJECT_DEPENDS "${IW_HELP_OUTPUT}")
                    if(EXISTS "${iw_source_dir}/Res/ImageWalker.ico")
                        set_property(SOURCE "${iw_source}" TARGET_DIRECTORY imagewalker${ver}
                            APPEND PROPERTY OBJECT_DEPENDS "${iw_source_dir}/Res/ImageWalker.ico")
                    elseif(EXISTS "${iw_source_dir}/res/${ver}/Res/ImageWalker.ico")
                        set_property(SOURCE "${iw_source}" TARGET_DIRECTORY imagewalker${ver}
                            APPEND PROPERTY OBJECT_DEPENDS "${iw_source_dir}/res/${ver}/Res/ImageWalker.ico")
                    endif()
                endif()
            endforeach()
        endif()
    endforeach()
    add_custom_target(iw_check_help
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/test_chmbuild.py"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/checkhelp.py"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/chmbuild.py"
            "${IW_HELP_PROJECT}" --strict -o "${IW_HELP_OUTPUT}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        VERBATIM)
    set_target_properties(iw_check_help PROPERTIES FOLDER "help")
else()
    # Not fatal: the apps run without a help file, they just cannot show it.
    message(STATUS "Help file not built (Python 3.9+ required); the executables will carry no help")
endif()
