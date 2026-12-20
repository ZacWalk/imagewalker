# WP9, image pane, render and photo editor: its test sources and suites. Each suite is a const iw_test_suite object
# made with IW_TEST_SUITE and named iw2x_wp9_<area>. List the C files as ${CMAKE_CURRENT_LIST_DIR}/<name>.c in
# iw2x_wp9_test_sources, and the suite objects in iw2x_wp9_test_suites, in the order /test runs them. A test executable
# the package needs goes in this file too.
set(iw2x_wp9_test_sources
	${CMAKE_CURRENT_LIST_DIR}/wp9_edit_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp9_pane_tests.c)
set(iw2x_wp9_test_suites iw2x_wp9_edit iw2x_wp9_pane)
