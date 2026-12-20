# WP6, folder model and workers: its test sources and suites. Each suite is a const iw_test_suite object made with
# IW_TEST_SUITE and named iw2x_wp6_<area>. List the C files as ${CMAKE_CURRENT_LIST_DIR}/<name>.c in
# iw2x_wp6_test_sources, and the suite objects in iw2x_wp6_test_suites, in the order /test runs them. A test executable
# the package needs goes in this file too.
set(iw2x_wp6_test_sources
	${CMAKE_CURRENT_LIST_DIR}/wp6_folder_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp6_nav_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp6_search_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp6_worker_tests.c)
set(iw2x_wp6_test_suites
	iw2x_wp6_folder
	iw2x_wp6_nav
	iw2x_wp6_search
	iw2x_wp6_workers)
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/wp6_folder_tests.c ${CMAKE_CURRENT_LIST_DIR}/wp6_search_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp6_worker_tests.c
	PROPERTIES COMPILE_DEFINITIONS "IW2X_GOLDEN_DIR=\"${CMAKE_CURRENT_LIST_DIR}/../golden/iw2x\"")
