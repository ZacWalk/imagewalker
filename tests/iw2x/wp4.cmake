# WP4, imaging engine: its in-app test sources and suites. Each suite is a const iw_test_suite object made with
# IW_TEST_SUITE and named iw2x_wp4_<area>. List the C files as ${CMAKE_CURRENT_LIST_DIR}/<name>.c in
# iw2x_wp4_test_sources, and the suite objects in iw2x_wp4_test_suites, in the order /test runs them. A test executable
# the package needs goes in this file too.
set(iw2x_wp4_test_sources
	${CMAKE_CURRENT_LIST_DIR}/wp4_rules.c
	${CMAKE_CURRENT_LIST_DIR}/wp4_golden.c
	${CMAKE_CURRENT_LIST_DIR}/wp4_edit.c
	${CMAKE_CURRENT_LIST_DIR}/wp4_imaging.c
	${CMAKE_CURRENT_LIST_DIR}/wp4_goldens.c)
set(iw2x_wp4_test_suites iw2x_wp4_rules iw2x_wp4_edit iw2x_wp4_imaging iw2x_wp4_goldens)
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/wp4_golden.c ${CMAKE_CURRENT_LIST_DIR}/wp4_goldens.c
	PROPERTIES COMPILE_DEFINITIONS "IW2X_GOLDEN_DIR=\"${CMAKE_CURRENT_LIST_DIR}/../golden/iw2x\"")

# The speed check of the imaging engine against the legacy bench. It is built by name and is not run by CTest.
add_executable(iw2x_bench_wp4 EXCLUDE_FROM_ALL ${CMAKE_CURRENT_LIST_DIR}/wp4_bench.c ${CMAKE_CURRENT_LIST_DIR}/wp4_golden.c)
target_include_directories(iw2x_bench_wp4 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_LIST_DIR}")
target_link_libraries(iw2x_bench_wp4 PRIVATE iw2x_core_23 iw2x_foundation)
set_target_properties(iw2x_bench_wp4 PROPERTIES FOLDER iw2x)
