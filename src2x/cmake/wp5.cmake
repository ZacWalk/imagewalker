# WP5, codecs, metadata and document: the loader table, the libfiles bridges, lossless transforms, metadata and the
# shown document. The package's shared sources go in iw2x_wp5_sources, and the libraries its code links in
# iw2x_wp5_libraries.
set(iw2x_wp5_sources
	iw_codec.c
	iw_codec_bmp_win.c
	iw_codec_compound_win.c
	iw_codec_metafile_win.c
	iw_codec_wic_win.c
	iw_doc.c
	iw_jpeg.c
	iw_libfiles.c
	iw_meta.c)
set(iw2x_wp5_libraries "")
