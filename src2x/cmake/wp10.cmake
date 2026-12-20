# WP10, dialogs, metadata, print and tools: the dialogs, the metadata report, print mode, the contact sheet and the
# tools. The package's shared sources go in iw2x_wp10_sources, and the libraries its code links in iw2x_wp10_libraries.
# The release data names the search and print attach entries (iw_dlg_search_attach and iw_print_attach).
set(iw2x_wp10_sources
	iw_dlg_common.c
	iw_dlg_about.c
	iw_dlg_progress.c
	iw_dlg_yesno.c
	iw_dlg_tag.c
	iw_dlg_sort.c
	iw_dlg_property.c
	iw_dlg_options.c
	iw_dlg_savefile.c
	iw_dlg_rename.c
	iw_dlg_search.c
	iw_dlg_resize.c
	iw_tool_dialog.c
	iw_tool_convert.c
	iw_tool_jpeg.c
	iw_tool_resize.c
	iw_metadata_report.c
	iw_print.c
	iw_contact.c)
set(iw2x_wp10_libraries "")
