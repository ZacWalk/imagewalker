# ImageWalker 1.0 is C17 on the Windows SDK and libfiles: no C++ source, no GUI framework or private codec API, nothing
# included from the repository's include tree, and only SDK libraries plus libfiles' public target linked.
file(GLOB cxx_sources "${IW10_SOURCE_DIR}/*.cpp" "${IW10_SOURCE_DIR}/*.cc" "${IW10_SOURCE_DIR}/*.cxx"
     "${IW10_SOURCE_DIR}/*.hpp")
if(cxx_sources)
    message(FATAL_ERROR "ImageWalker 1.0 is C17; C++ sources remain: ${cxx_sources}")
endif()
file(GLOB sources "${IW10_SOURCE_DIR}/*.h" "${IW10_SOURCE_DIR}/*.c" "${IW10_SOURCE_DIR}/*.rc")
foreach(path IN LISTS sources)
    file(READ "${path}" text)
    if(text MATCHES "#include[ \t]*[<\"](atl|afx|wtl|libdesktop/|iw/|core/|jpeg|png\\.h)" OR
       text MATCHES "CFrameWindowImpl|CWindowImpl|CAppModule|BEGIN_MSG_MAP")
        message(FATAL_ERROR "ImageWalker 1.0 must use the Windows SDK, not a GUI framework or a private codec API: ${path}")
    endif()
    string(REGEX MATCHALL "#[ \t]*include[ \t]*\"[^\"]*\"" quoted "${text}")
    foreach(include IN LISTS quoted)
        string(REGEX REPLACE "^[^\"]*\"([^\"]*)\"$" "\\1" name "${include}")
        if(NOT name MATCHES "^(iw[a-z_]*\\.h|resource\\.h|winres\\.h)$")
            message(FATAL_ERROR "ImageWalker 1.0 includes \"${name}\" from outside its own sources: ${path}")
        endif()
    endforeach()
endforeach()
file(READ "${IW10_SOURCE_DIR}/CMakeLists.txt" build)
if(build MATCHES "iw::flags|iw_imaging|libdesktop|include/wtl|iw::(jpeg|png|tiff|gif|webp|zlib)|PROJECT_SOURCE_DIR}/include")
    message(FATAL_ERROR "ImageWalker 1.0 must only link SDK libraries and the public libfiles target, and include nothing from the repository's include tree")
endif()

