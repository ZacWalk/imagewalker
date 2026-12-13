# ImageWalker 3.0 -> imagewalker30.exe on Windows, imagewalker30 on Linux
#
# ImageWalker 3.0 is written on libdesktop and libfiles directly, the same on every system: its window, panes, bars,
# dialogs and agent session are libdesktop's, and its files libfiles'. The historical ATL/WTL releases keep their own
# build targets. Its help pages are embedded and opened in the browser on every system; the portable ImageWalker.chm
# holds the same topics for the editions that use HTML Help.

set(IW30_SOURCES
    Agent.cpp
    AudioScope.cpp
    Breadcrumbs.cpp
    CanvasRenderer.cpp
    Commands.cpp
    ControlPanel.cpp
    CrashReports.cpp
    DiagnosticLog.cpp
    Display.cpp
    EditGeometry.cpp
    Files.cpp
    FolderTree.cpp
    Format.cpp
    Help.cpp
    Icons.cpp
    ImageCanvas.cpp
    ImageCanvasInput.cpp
    ImageCanvasLayout.cpp
    ImageCanvasMedia.cpp
    ImageCanvasProperties.cpp
    ImageCanvasRetro.cpp
    ImageCanvasThumbs.cpp
    ImageEditor.cpp
    ImageResampler.cpp
    Main.cpp
    MainWindow.cpp
    MainWindowFiles.cpp
    MainWindowTasks.cpp
    Media.cpp
    MediaDecode.cpp
    MediaEdit.cpp
    MediaPlayer.cpp
    ModeBar.cpp
    OtherScreen.cpp
    Paths.cpp
    RenderedAudio.cpp
    Retro.cpp
    RetroView.cpp
    Screenshot.cpp
    SelectionStack.cpp
    Settings.cpp
    Subtitles.cpp
    TaskConvert.cpp
    TaskEdit.cpp
    TaskMedia.cpp
    TaskRename.cpp
    TaskRunner.cpp
    TaskView.cpp
    Tests.cpp
    Theme.cpp
    Tools.cpp
    Tracker.cpp
    Undo.cpp
    Updates.cpp
    VerboseMetadata.cpp
    Work.cpp
)
# The system's media decoders are files of their own: Media Foundation on Windows, and on Linux, which has no system
# codecs to fall back to, none.
if(WIN32)
    list(APPEND IW30_SOURCES
        MediaFoundation.cpp
        MediaRuntime.cpp)
else()
    list(APPEND IW30_SOURCES
        MediaLinux.cpp)
endif()
list(TRANSFORM IW30_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")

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

# The help pages are embedded by name with the list of their paths, imagewalker30-help.txt, which Help.cpp writes
# them out by.
set(IW30_HELP_DIR "${CMAKE_SOURCE_DIR}/Help")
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
# (docs/deployment.md).
set(IW30_VERSION 3.0.0.10)
set(IW30_VERSION "${IW30_VERSION}" PARENT_SCOPE)

libdesktop_add_app(imagewalker30
    SOURCES ${IW30_SOURCES}
    EMBED ${IW30_EMBED}
    ICON "${CMAKE_CURRENT_SOURCE_DIR}/Res/ImageWalker.ico"
    ICON_BITMAP "${CMAKE_CURRENT_SOURCE_DIR}/Res/app-icon.bmp"
    DESCRIPTION "ImageWalker 3.0"
    COMPANY "Zac Walker"
    VERSION "${IW30_VERSION}"
    OUTPUT_NAME imagewalker30)

target_include_directories(imagewalker30 PRIVATE
    "${CMAKE_SOURCE_DIR}/include")
target_compile_definitions(imagewalker30 PRIVATE IW30_VERSION="${IW30_VERSION}")

target_compile_features(imagewalker30 PRIVATE cxx_std_23)
target_link_libraries(imagewalker30 PRIVATE libdesktop::ui
    iw_imaging
    iw::jpeg iw::png iw::tiff iw::gif iw::zlib
    libfiles::libfiles iw::ffmpeg
    # The Commodore 64 and its SID tunes, through lib64's host library as Diffractor plays them, and tracker modules.
    lib64::host lib64::lib64 iw::openmpt)

if(MSVC)
    target_compile_definitions(imagewalker30 PRIVATE UNICODE _UNICODE STRICT
                                                     WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    # /EHsc is stated rather than inherited: a vendored third-party project FORCEs
    # CMAKE_CXX_FLAGS into the cache, which drops CMake's own default. Without it a
    # throw does not destroy the automatic objects it passes, and the per-row
    # handlers in TaskRunner would leak everything between the throw and the catch.
    target_compile_options(imagewalker30 PRIVATE
        /EHsc /W4 /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8 /MP
        $<$<NOT:$<CONFIG:Debug>>:/Zi /guard:cf>)
    # The self-tests hold more sections than an object file's default format can, unoptimised.
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/Tests.cpp PROPERTIES COMPILE_OPTIONS /bigobj)

    target_link_libraries(imagewalker30 PRIVATE windowscodecs ole32 shlwapi advapi32 mfuuid bcrypt)

    # Optimised builds keep their PDBs.
    target_link_options(imagewalker30 PRIVATE
        /SUBSYSTEM:WINDOWS,10.00
        $<$<NOT:$<CONFIG:Debug>>:/DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO>)
else()
    target_compile_options(imagewalker30 PRIVATE -Wall -Wextra)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # The executable links libpng and zlib statically, and libraries the desktop loads into the process
        # name the same functions: keep its static libraries' symbols out of its dynamic symbol table.
        target_link_options(imagewalker30 PRIVATE LINKER:--exclude-libs,ALL)
    endif()
endif()
