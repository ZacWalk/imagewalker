include(FetchContent)

# Several of these projects predate CMP0077, so their option() calls would wipe the
# settings below. NEW makes option() defer to the variables we set here.
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
# Likewise CMP0091: without NEW, CMAKE_MSVC_RUNTIME_LIBRARY is ignored and these
# libraries silently build against the dynamic CRT.
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)

# Every dependency is fetched and built from source, static, no tools/tests/docs. libfiles is
# pinned by commit; its manifest pins the codecs and shared media libraries.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_TESTING OFF)

# ------------------------------------------------------------------ libfiles
# libfiles, the file library ImageWalker shares with Diffractor, builds the codecs both use, each
# pinned by SHA-256 in its own manifest: libjpeg-turbo, with its SIMD and the libjpeg 8 API, libpng
# over zlib-ng built zlib-compatible, libwebp, and HEIF/AVIF, JPEG XL and camera raw, which ImageWalker
# 3.0 shares with Diffractor and ImageWalker 1.0 and 2.x decode. A sibling checkout at ../libfiles is
# built instead of the pin when one exists, whatever its HEAD; CI and a fresh clone build the pin.
set(LIBFILES_HEIF ON)
set(LIBFILES_MEDIA OFF)
if(30 IN_LIST IW_VERSIONS)
    set(LIBFILES_MEDIA ON)
endif()
if(NOT 30 IN_LIST IW_VERSIONS)
    set(LIBFILES_AVIF_ENCODE OFF)
endif()
set(LIBFILES_JXL ON)
set(LIBFILES_RAW ON)
set(LIBFILES_GIF ON)
set(LIBFILES_TIFF ON)
dd_dependency_arguments("${IW_DEPENDENCIES}" libfiles IW_LIBFILES_ACQUISITION)
FetchContent_Declare(libfiles ${IW_LIBFILES_ACQUISITION}
    SYSTEM
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(libfiles)

add_library(iw::zlib ALIAS libfiles-zlib)

if(NOT 30 IN_LIST IW_VERSIONS)
    if(TARGET libfiles::aom)
        message(STATUS "The selected libfiles revision does not omit libaom in the legacy build.")
    endif()
    add_custom_target(third_party DEPENDS libfiles::libfiles)
    return()
endif()

foreach(dependency IN ITEMS ffmpeg openmpt)
    if(NOT TARGET libfiles::${dependency})
        message(FATAL_ERROR "libfiles must provide its shared media targets (LIBFILES_MEDIA=ON): ${dependency}")
    endif()
endforeach()

# ---------------------------------------------------------------------------
add_custom_target(third_party
    DEPENDS libfiles-zlib libfiles-jpeg libfiles-png libfiles-webp libfiles-gif tiff
        libfiles::ffmpeg libfiles::openmpt)
