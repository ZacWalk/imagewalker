# WP10, dialogs, description, print and tools: its in-app test sources and suites. Each suite is a const iw_test_suite
# object made with IW_TEST_SUITE and named iw2x_wp10_<area>. List the C files as ${CMAKE_CURRENT_LIST_DIR}/<name>.c in
# iw2x_wp10_test_sources, and the suite objects in iw2x_wp10_test_suites, in /test's run order. A test executable
# the package needs goes in this file too.
set(iw2x_wp10_test_sources
	${CMAKE_CURRENT_LIST_DIR}/wp10_tests.c)
set(iw2x_wp10_test_suites
	iw2x_wp10_print
	iw2x_wp10_tool)
