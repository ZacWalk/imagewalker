# WP9, image pane, render and photo editor: the image pane, its overlays and frames, the render surface and the edit
# view. The package's shared sources go in iw2x_wp9_sources, and the libraries its code links in iw2x_wp9_libraries.
# The 16.16 zoom arithmetic (iw_zoom_*, from ViewScale.h) is WP4's, not this package's: WP9 uses it and lists no stub.
set(iw2x_wp9_sources
	iw_edit_view.c
	iw_frames.c
	iw_frames_info.c
	iw_frames_walker.c
	iw_image_controls.c
	iw_image_gutter.c
	iw_image_pane.c
	iw_layers.c
	iw_navigator.c
	iw_pane_rules.c
	iw_render_surface.c)
set(iw2x_wp9_libraries "")
