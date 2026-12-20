# WP7, frame, commands and menus: its test sources and suites. Each suite is a const iw_test_suite object made with
# IW_TEST_SUITE and named iw2x_wp7_<area>. List the C files as ${CMAKE_CURRENT_LIST_DIR}/<name>.c in
# iw2x_wp7_test_sources, and the suite objects in iw2x_wp7_test_suites, in the order /test runs them. A test executable
# the package needs goes in this file too.
set(iw2x_wp7_test_sources
	${CMAKE_CURRENT_LIST_DIR}/wp7_commands_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp7_menu_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp7_keys_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp7_frame_tests.c)
set(iw2x_wp7_test_suites
	iw2x_wp7_commands
	iw2x_wp7_menu
	iw2x_wp7_keys
	iw2x_wp7_frame)
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/wp7_commands_tests.c ${CMAKE_CURRENT_LIST_DIR}/wp7_menu_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp7_keys_tests.c ${CMAKE_CURRENT_LIST_DIR}/wp7_frame_tests.c
	PROPERTIES COMPILE_DEFINITIONS "IW2X_GOLDEN_DIR=\"${CMAKE_CURRENT_LIST_DIR}/../golden/iw2x\"")
