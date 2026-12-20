# ImageWalker 2.0, 2.2 and 2.3 in C (iw2x): one folder of shared sources, three executables. Each release's data file
# and resource set make its executable, and the shared code is compiled once per release against that release's
# resource.h, so its resource numbers mean what the release meant. Added by the top-level CMakeLists.txt on Windows.
#
# Packages edit only their own files, so they can work in parallel: cmake\wpN.cmake lists the package's shared sources
# and link libraries, and tests\iw2x\wpN.cmake lists its in-app test sources, its suite objects and any test executable
# of its own. Nothing in this file changes for a package.

if(NOT WIN32)
	message(FATAL_ERROR "src2x is the Windows port of ImageWalker 2.0, 2.2 and 2.3.")
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(iw2x_tests_dir "${CMAKE_CURRENT_SOURCE_DIR}/../tests/iw2x")
set(iw2x_packages 1 2 3 4 5 6 7 8 9 10)

# The C settings every target of the port shares: C17 at /W4 /WX, the definitions of the 2.x programs, the system
# libraries they link and the release optimisation. Release configurations are optimised with
# CMake's /O2 /Ob2 (the top-level file replaces RelWithDebInfo's /Ob1), and the others keep their symbols.
add_library(iw2x_settings INTERFACE)
target_include_directories(iw2x_settings INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/../legacy")
target_compile_options(iw2x_settings INTERFACE /W4 /WX /permissive- /utf-8 $<$<NOT:$<CONFIG:Debug>>:/Zi>)
target_compile_definitions(iw2x_settings INTERFACE UNICODE _UNICODE STRICT WINVER=0x0601 _WIN32_WINNT=0x0601
	_WIN32_IE=0x0A00)
target_link_libraries(iw2x_settings INTERFACE comctl32 shlwapi gdi32 user32 ole32 oleaut32 uuid advapi32 shell32
	comdlg32 winspool htmlhelp dbghelp version bcrypt msimg32 windowscodecs)
target_link_options(iw2x_settings INTERFACE $<$<NOT:$<CONFIG:Debug>>:/DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO>)

# The packages' shared sources and link libraries (cmake\wpN.cmake). The sources are compiled into every release's core
# library, and the foundation (WP1) is built alone, so the unit checks link without the shared code.
set(iw2x_shared_sources "")
set(iw2x_shared_libraries "")
foreach(wp IN LISTS iw2x_packages)
	include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/wp${wp}.cmake")
	list(APPEND iw2x_shared_sources ${iw2x_wp${wp}_sources})
	list(APPEND iw2x_shared_libraries ${iw2x_wp${wp}_libraries})
endforeach()

# The foundation: the base, the text layer and the in-app harness. Each target that needs them links this one library.
add_library(iw2x_foundation STATIC ${iw2x_wp1_foundation_sources})
target_include_directories(iw2x_foundation PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(iw2x_foundation PUBLIC iw2x_settings)

foreach(ver IN ITEMS 20 22 23)
	# The release's own resources: its resource.h comes first on the include path, so the shared code sees its numbers.
	set(core "iw2x_core_${ver}")
	add_library(${core} STATIC ${iw2x_shared_sources})
	target_include_directories(${core} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/res/${ver}" "${CMAKE_CURRENT_SOURCE_DIR}")
	target_link_libraries(${core} PUBLIC iw2x_foundation libfiles::libfiles iw::zlib ${iw2x_shared_libraries})
endforeach()

# The packages' tests (tests\iw2x\wpN.cmake): their in-app test sources and suites, and any test executable of their
# own, which may link the cores above.
set(iw2x_test_sources "")
set(iw2x_test_suites "")
foreach(wp IN LISTS iw2x_packages)
	include("${iw2x_tests_dir}/wp${wp}.cmake")
	list(APPEND iw2x_test_sources ${iw2x_wp${wp}_test_sources})
	list(APPEND iw2x_test_suites ${iw2x_wp${wp}_test_suites})
endforeach()

# The registry lists the in-app suites in package order, and /test runs them. CMake writes it, so adding a suite never
# edits a shared file.
list(LENGTH iw2x_test_suites iw2x_test_suite_total)
set(iw2x_registry "${CMAKE_CURRENT_BINARY_DIR}/iw2x_test_registry.c")
set(iw2x_registry_text "/* Written by src2x/CMakeLists.txt from the packages' tests files (tests/iw2x/wpN.cmake). */\n")
string(APPEND iw2x_registry_text "#include \"iw_test.h\"\n\n")
foreach(suite IN LISTS iw2x_test_suites)
	string(APPEND iw2x_registry_text "extern const iw_test_suite ${suite};\n")
endforeach()
string(APPEND iw2x_registry_text "\nconst iw_test_suite* const iw2x_test_suites[] = {\n")
foreach(suite IN LISTS iw2x_test_suites)
	string(APPEND iw2x_registry_text "\t&${suite},\n")
endforeach()
string(APPEND iw2x_registry_text "\tNULL,\n};\nconst size_t iw2x_test_suite_count = ${iw2x_test_suite_total};\n")
file(CONFIGURE OUTPUT "${iw2x_registry}" CONTENT "${iw2x_registry_text}")

foreach(ver IN ITEMS 20 22 23)
	# The packages' in-app tests, built with the release's resources, and the registry that lists them.
	set(core "iw2x_core_${ver}")
	set(tests "iw2x_tests_${ver}")
	add_library(${tests} STATIC ${iw2x_test_sources} "${iw2x_registry}")
	target_include_directories(${tests} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/res/${ver}" "${CMAKE_CURRENT_SOURCE_DIR}")
	target_link_libraries(${tests} PUBLIC ${core})

	# The executable: the entry point, the release's data file and its resource script. The top-level CMakeLists.txt
	# sets the output directory, debug postfix, test registration and help embedding for every imagewalker<ver> target.
	set(exe "imagewalker${ver}")
	set(resource "res/${ver}/imagewalker${ver}.rc")
	add_executable(${exe} WIN32 iw_main.c release/release_${ver}.c ${resource})
	set_property(SOURCE ${resource} APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/res/${ver}/app.manifest")
	target_include_directories(${exe} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/res/${ver}" "${CMAKE_CURRENT_SOURCE_DIR}")
	target_link_libraries(${exe} PRIVATE ${tests} ${core})
	target_link_options(${exe} PRIVATE /SUBSYSTEM:WINDOWS,6.01 /MANIFEST:NO)
endforeach()


