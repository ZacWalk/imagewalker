# WP1, foundation and start-up. The foundation (base, text layer and in-app harness) is built alone, so the unit checks
# link without the shared code. Variables read by src2x\CMakeLists.txt: iw2x_wp1_foundation_sources, iw2x_wp1_sources
# (compiled into each release's core library) and iw2x_wp1_libraries (link libraries of the core libraries).
set(iw2x_wp1_foundation_sources iw_base.c iw_text.c iw_test.c iw_test_seh_win.c)
set(iw2x_wp1_sources iw_app.c)
set(iw2x_wp1_libraries "")
