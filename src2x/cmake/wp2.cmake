# WP2, system services: the command line, the log, the crash reporter, the help file, the settings, the style and the
# workers. The package's shared sources go in iw2x_wp2_sources, and the libraries its code links in iw2x_wp2_libraries.
set(iw2x_wp2_sources
	iw_cursor.c
	iw_file.c
	iw_palette.c
	iw_screenshot.c
	iw_settings.c
	iw_style.c
	iw_sys_args.c
	iw_sys_crash.c
	iw_sys_crash_seh_win.c
	iw_sys_help.c
	iw_sys_ini.c
	iw_sys_log.c
	iw_work.c)
set(iw2x_wp2_libraries "")
