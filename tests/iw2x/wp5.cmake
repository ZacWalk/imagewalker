# WP5, codecs, metadata and document: its in-app test sources and suites. Each suite is a const iw_test_suite object
# made with IW_TEST_SUITE and named iw2x_wp5_<area>. List the C files as ${CMAKE_CURRENT_LIST_DIR}/<name>.c in
# iw2x_wp5_test_sources, and the suite objects in iw2x_wp5_test_suites, in the order /test runs them. A test executable
# the package needs goes in this file too.
set(iw2x_wp5_test_sources
	${CMAKE_CURRENT_LIST_DIR}/wp5_codec_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp5_doc_tests.c
	${CMAKE_CURRENT_LIST_DIR}/wp5_golden_tests.c)
set(iw2x_wp5_test_suites
	iw2x_wp5_codec
	iw2x_wp5_doc
	iw2x_wp5_golden)
set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/wp5_golden_tests.c
	PROPERTIES COMPILE_DEFINITIONS "IW2X_GOLDEN_DIR=\"${CMAKE_CURRENT_LIST_DIR}/../golden/iw2x\"")
