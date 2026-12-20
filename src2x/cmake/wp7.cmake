# WP7, frame, commands and menus: the main window, its chrome rows and logo, the commands, toolbars and menus, the key routing
# before each message is dispatched, and the shared entry points of iw_ui.h. The package's shared sources go in
# iw2x_wp7_sources, and the libraries its code links in iw2x_wp7_libraries. The WP1 stubs of iw_ui.c and iw_frame.c and the
# iw_keys.c stub are replaced by WP7 in place.
set(iw2x_wp7_sources
	iw_chrome.c
	iw_commands.c
	iw_frame.c
	iw_keys.c
	iw_menu.c
	iw_toolbar.c
	iw_ui.c)
set(iw2x_wp7_libraries "")
