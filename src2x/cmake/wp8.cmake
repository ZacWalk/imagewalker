# WP8, browser and chrome panes: the items pane, the folder tree, the address bar, the status bar, the splitter, the normal view,
# the mode selectors and the 2.3 skin. The package's shared sources go in iw2x_wp8_sources, and the libraries its code links in
# iw2x_wp8_libraries. The WP1 stub that iw_status.c replaced is gone.
set(iw2x_wp8_sources
	iw_address.c
	iw_folder_layouts.c
	iw_folder_pane.c
	iw_folder_tree.c
	iw_modes.c
	iw_modes_bar.c
	iw_modes_tabs.c
	iw_normal_view.c
	iw_skin.c
	iw_splitter.c
	iw_status.c)
set(iw2x_wp8_libraries "")
