# WP3, shell and COM: its in-app test sources and suites. Each suite is a const iw_test_suite object made with
# IW_TEST_SUITE and named iw2x_wp3_<area>. List the C files as ${CMAKE_CURRENT_LIST_DIR}/<name>.c in
# iw2x_wp3_test_sources, and the suite objects in iw2x_wp3_test_suites, in the order /test runs them. A test executable
# the package needs goes in this file too.
set(iw2x_wp3_test_sources
	${CMAKE_CURRENT_LIST_DIR}/wp3_shell_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp3_com_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp3_menu_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp3_clipboard_tests.c)
set(iw2x_wp3_test_suites
	iw2x_wp3_shell
	iw2x_wp3_com
	iw2x_wp3_menu
	iw2x_wp3_clipboard)
