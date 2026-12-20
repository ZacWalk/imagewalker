# The boundary of src2x (docs/design.md, "Checks the code keeps"). Run in script mode:
#
#   cmake -DSRC=<repository>/src2x -P tests/iw2x/boundary.cmake
#
# Fails when src2x holds C++, names the legacy's include trees, WTL or ATL, keeps a release's files outside its own
# folders, uses a resource ID that a release's resource.h does not define, or has a shared iw_*.c that no package's
# source list (cmake\wpN.cmake) names. Each problem is listed, and the script exits with an error when there is one.

cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED SRC)
	message(FATAL_ERROR "boundary: SRC, the src2x folder, is required")
endif()

set(problems "")
set(releases 20 22 23)

# ---- C++ -------------------------------------------------------------------------------------------------------------

file(GLOB_RECURSE cxx_files "${SRC}/*.cpp" "${SRC}/*.cc" "${SRC}/*.cxx" "${SRC}/*.hpp" "${SRC}/*.hh" "${SRC}/*.hxx"
	"${SRC}/*.cppm" "${SRC}/*.ixx")
foreach(file IN LISTS cxx_files)
	list(APPEND problems "C++ source: ${file}")
endforeach()

# ---- Includes and C++ names in the C and header files ----------------------------------------------------------------

file(GLOB_RECURSE c_files "${SRC}/*.c" "${SRC}/*.h")
set(forbidden_include "(include[/\\\\](iw|wtl|core)|[<\"]atl|[<\"]wtl|atlres|imagewalker|/src2[03]|src2[03]/)")
string(CONCAT forbidden_code
	"(IW::|std::|CString|CComPtr|CWnd|nullptr|static_cast|reinterpret_cast|dynamic_cast|"
	"namespace |template ?<|[^A-Za-z0-9_](ATL|WTL)[^A-Za-z0-9_])")
string(CONCAT stock_ids
	"^(IDC_(ARROW|HAND|IBEAM|WAIT|CROSS|NO|APPSTARTING|HELP|SIZEALL|SIZENS|SIZEWE|SIZENWSE|SIZENESW|UPARROW|ICON)|"
	"IDI_(APPLICATION|WARNING|ERROR|INFORMATION|QUESTION|SHIELD|ASTERISK|EXCLAMATION|HAND))$")
set(resource_ids_used "")
foreach(file IN LISTS c_files)
	file(RELATIVE_PATH shown "${SRC}" "${file}")
	if(shown MATCHES "^(release|res)[/\\\\]")
		continue()
	endif()
	file(READ "${file}" text)
	# Comments may name anything; only code and #include lines count.
	string(REGEX REPLACE "/\\*([^*]|\\*+[^*/])*\\*+/" " " code "${text}")
	string(REGEX REPLACE "//[^\n]*" "" code "${code}")
	string(REGEX MATCHALL "#[ \t]*include[ \t]*[<\"][^>\"\n]*[>\"]" includes "${code}")
	foreach(include IN LISTS includes)
		if(include MATCHES "${forbidden_include}")
			list(APPEND problems "${shown} includes ${include}")
		endif()
	endforeach()
	string(REGEX MATCH "${forbidden_code}" bad_code "${code}")
	if(bad_code)
		list(APPEND problems "${shown} uses ${bad_code}, which is C++ or a legacy name")
	endif()
	# Resource IDs the shared code names. The Windows constants with underscores are not the program's.
	string(REGEX MATCHALL "(^|[^A-Za-z0-9_])ID[SDRBCMI]?_[A-Z0-9_]+" ids "${code}")
	foreach(id IN LISTS ids)
		string(REGEX REPLACE "^[^A-Za-z0-9_]" "" id "${id}")
		if(NOT id MATCHES "${stock_ids}")
			list(APPEND resource_ids_used "${id}")
		endif()
	endforeach()
endforeach()

# ---- Where a release's files live ------------------------------------------------------------------------------------

file(GLOB_RECURSE all_files "${SRC}/*")
foreach(file IN LISTS all_files)
	file(RELATIVE_PATH shown "${SRC}" "${file}")
	get_filename_component(name "${file}" NAME)
	if(name MATCHES "^release_[0-9]+\\.c$" AND NOT shown MATCHES "^release[/\\\\]release_[0-9]+\\.c$")
		list(APPEND problems "${shown}: a release data file belongs in release\\")
	endif()
	if(name MATCHES "\\.(rc|manifest)$" OR name STREQUAL "resource.h" OR name STREQUAL "Ver.h")
		if(NOT shown MATCHES "^res[/\\\\][0-9]+[/\\\\][^/\\\\]+$"
			AND NOT shown MATCHES "^res[/\\\\][0-9]+[/\\\\]Res[/\\\\]")
			list(APPEND problems "${shown}: a resource file belongs in res\\NN\\")
		endif()
	endif()
endforeach()
foreach(file IN LISTS c_files)
	file(RELATIVE_PATH shown "${SRC}" "${file}")
	if(shown MATCHES "^release[/\\\\]")
		continue()
	endif()
	file(READ "${file}" text)
	if(text MATCHES "iw_release_get[ \t]*\\([ \t]*void[ \t]*\\)[ \t\n]*\\{")
		list(APPEND problems "${shown} defines iw_release_get: only a release's data file may")
	endif()
endforeach()
foreach(ver IN LISTS releases)
	set(folder "${SRC}/res/${ver}")
	if(NOT EXISTS "${folder}/imagewalker${ver}.rc" OR NOT EXISTS "${folder}/resource.h" OR NOT EXISTS "${folder}/Ver.h")
		list(APPEND problems "res/${ver} needs imagewalker${ver}.rc, resource.h and Ver.h")
	endif()
	if(NOT EXISTS "${SRC}/release/release_${ver}.c")
		list(APPEND problems "release/release_${ver}.c is missing")
	endif()
endforeach()

# ---- Resource IDs ----------------------------------------------------------------------------------------------------

list(REMOVE_DUPLICATES resource_ids_used)
foreach(ver IN LISTS releases)
	file(READ "${SRC}/res/${ver}/resource.h" header)
	foreach(id IN LISTS resource_ids_used)
		if(NOT header MATCHES "#[ \t]*define[ \t]+${id}[ \t]")
			list(APPEND problems "${id} is used by the shared code but res/${ver}/resource.h does not define it")
		endif()
	endforeach()
endforeach()

# ---- Every shared source is in a package's list ----------------------------------------------------------------------

file(GLOB package_lists "${SRC}/cmake/wp*.cmake")
set(listed "")
foreach(list_file IN LISTS package_lists)
	file(READ "${list_file}" text)
	string(APPEND listed "${text}")
endforeach()
foreach(file IN LISTS c_files)
	file(RELATIVE_PATH shown "${SRC}" "${file}")
	get_filename_component(name "${file}" NAME)
	if(shown MATCHES "^iw_[a-z0-9_]+\\.c$" AND NOT name STREQUAL "iw_main.c"
		AND NOT listed MATCHES "[ \t\n]${name}[ \t\n)]")
		list(APPEND problems "${shown} is in no package's source list (cmake\\wpN.cmake)")
	endif()
endforeach()

if(problems)
	list(JOIN problems "\n  " shown_problems)
	message(FATAL_ERROR "boundary: src2x crosses its boundary:\n  ${shown_problems}")
endif()
list(LENGTH c_files checked)
message(STATUS "boundary: ${checked} C files and headers keep to the boundary; "
	"${releases} releases define their resources")
