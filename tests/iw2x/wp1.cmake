# WP1, foundation and start-up: the unit checks of the base, the text layer and the harness, each release's data check,
# and the header, allocation and boundary checks of src2x. Read by src2x\CMakeLists.txt, in package order.
set(iw2x_wp1_test_sources "")
set(iw2x_wp1_test_suites "")

# The foundation's unit checks, run through the harness.
add_executable(iw2x_unit "${iw2x_tests_dir}/unit.c")
target_link_libraries(iw2x_unit PRIVATE iw2x_foundation)
add_test(NAME iw2x-unit COMMAND iw2x_unit)
set_tests_properties(iw2x-unit PROPERTIES LABELS "iw2x;headless")

# The unit check of each release's data against the values the release shipped with, built from its own data file.
foreach(ver IN ITEMS 20 22 23)
	add_executable(iw2x_release_${ver} "${iw2x_tests_dir}/release_check.c"
		"${CMAKE_CURRENT_SOURCE_DIR}/release/release_${ver}.c")
	target_compile_definitions(iw2x_release_${ver} PRIVATE IW_CHECK_RELEASE=${ver})
	target_include_directories(iw2x_release_${ver} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
	target_link_libraries(iw2x_release_${ver} PRIVATE iw2x_core_${ver} libfiles::libfiles)
	add_test(NAME iw2x-release-${ver} COMMAND iw2x_release_${ver})
	set_tests_properties(iw2x-release-${ver} PROPERTIES LABELS "iw${ver};iw2x;headless")
endforeach()

# Every header compiled alone as C17, and all of them in one unit. The targets are built
# by the test, not by a default build.
file(GLOB iw2x_headers CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/iw_*.h")
set(iw2x_header_dir "${CMAKE_CURRENT_BINARY_DIR}/headers")
set(iw2x_header_sources "")
set(iw2x_all_headers "")
foreach(header IN LISTS iw2x_headers)
	get_filename_component(name "${header}" NAME_WE)
	set(IW2X_HEADER "${header}")
	configure_file("${iw2x_tests_dir}/header_alone.c.in" "${iw2x_header_dir}/${name}_alone.c" @ONLY)
	list(APPEND iw2x_header_sources "${iw2x_header_dir}/${name}_alone.c")
	string(APPEND iw2x_all_headers "#include \"${header}\"\n")
endforeach()
file(CONFIGURE OUTPUT "${iw2x_header_dir}/all_headers.c" CONTENT "${iw2x_all_headers}")
list(APPEND iw2x_header_sources "${iw2x_header_dir}/all_headers.c")
add_library(iw2x_headers OBJECT ${iw2x_header_sources})
target_link_libraries(iw2x_headers PRIVATE iw2x_settings libfiles::libfiles)
set_target_properties(iw2x_headers PROPERTIES EXCLUDE_FROM_ALL TRUE FOLDER iw2x)
add_test(NAME iw2x-headers COMMAND ${CMAKE_COMMAND} --build "${CMAKE_BINARY_DIR}" --target iw2x_headers)
set_tests_properties(iw2x-headers PROPERTIES LABELS "iw2x;headless" TIMEOUT 600)

# Allocation sites, in the shared code and in the tests the apps compile, and the boundary of this folder.
add_test(NAME iw2x-alloc-sites COMMAND ${CMAKE_COMMAND} "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}/.."
	"-DDIRS=src2x;tests/iw2x" "-DALLOWED=src2x/iw_base.c" -P "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/alloc-sites.cmake")
set_tests_properties(iw2x-alloc-sites PROPERTIES LABELS "iw2x;headless")
add_test(NAME iw2x-boundary COMMAND ${CMAKE_COMMAND} "-DSRC=${CMAKE_CURRENT_SOURCE_DIR}" -P
	"${iw2x_tests_dir}/boundary.cmake")
set_tests_properties(iw2x-boundary PROPERTIES LABELS "iw2x;headless")
