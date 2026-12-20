/* ImageWalker 2.0, 2.2 and 2.3 in C: the loader table, the load and save of a picture, and the lossless JPEG transforms.

   The loader table is the legacy's (FileFormatAny and Legacy.h's ImageLoaders): the keys the settings and the images name
   the formats by, the titles and extensions the dialogs show, the flags that say what a format carries, and the first two
   bytes a format starts with. A file is read by its extension's loader first, and by its signature's loader when that one
   fails, as CLoadAnyCore::Read does.

   Decoding and encoding go through libfiles' C API (iw_libfiles.c), except where Windows is the codec the legacy reaches:
   WIC for the formats of the Windows image codecs row, metafile playback (WMF, EMF and Aldus placeable files), the OLE
   thumbnail of the compound documents (PPT, PPS, VSD) and compressed BMP. Each of those is in a fenced file named for it
   (iw_codec_*_win.c). The implementations of this header are iw_codec.c, iw_libfiles.c and iw_jpeg.c. */

#ifndef IW_CODEC_H
#define IW_CODEC_H

#include "iw_base.h"
#include "iw_file.h"
#include "iw_image.h"
#include "iw_settings.h"
#include "iw_sys.h"
#include "iw_text.h"
#include "iw_work.h"

#include "libfiles/identify.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* ---- The loader table ----------------------------------------------------------------------------------------------- */

/* What a loader's format carries, as the legacy's ImageLoaderFlags. */
enum
{
	IW_LOADER_SAVE = 0x001,     /* offered by Save As and the conversion tools */
	IW_LOADER_ALPHA = 0x002,    /* may hold transparency */
	IW_LOADER_METADATA = 0x004, /* may carry metadata that a save keeps */
	IW_LOADER_EXIF = 0x008,
	IW_LOADER_ICC = 0x010,
	IW_LOADER_HTML = 0x020, /* listed in the help's format list */
	IW_LOADER_TRANSPARENCY = 0x040,
	IW_LOADER_MULTIPAGE = 0x080,
	IW_LOADER_THUMBONLY = 0x100 /* a preview, not a picture: the thumbnail is what is read */
};

/* How a loader reads its format. A compressed BMP has the BMP loader but is read by the Windows route, as the legacy does. */
typedef enum iw_loader_route
{
	IW_ROUTE_JPEG,
	IW_ROUTE_BMP,
	IW_ROUTE_GIF,
	IW_ROUTE_PNG,
	IW_ROUTE_TIFF,
	IW_ROUTE_PSD,
	IW_ROUTE_WPG,
	IW_ROUTE_PCX,
	IW_ROUTE_METAFILE,
	IW_ROUTE_COMPOUND,
	IW_ROUTE_WEBP,
	IW_ROUTE_WIC
} iw_loader_route;

/* One row of the table. The strings are static. The Windows image codecs row's extension list is filled once, from the
   codecs installed when the table is first asked for, and that first call runs on the UI thread. */
typedef struct iw_loader
{
	iw_wstring key;   /* "JointPhotographicExpertsGroupJFIF", "WebP" ...: what an image's loader name holds */
	iw_wstring title; /* the name the dialogs show */
	iw_wstring description;
	iw_wstring extensions;        /* upper case, comma-separated: "JPG,JPEG,JPE" */
	iw_wstring extension_default; /* the extension a save writes: "JPG" */
	uint32_t flags;               /* IW_LOADER_* */
	uint32_t route;               /* iw_loader_route */
	uint16_t signature;           /* the first two bytes, as a little-endian word; 0 when the format has none */
	uint16_t signature2;   /* a second signature of the same format (TIFF's "MM" beside "II"); 0 when there is none */
	lf_image_format image; /* the libfiles format the loader decodes; unknown where libfiles has none */
} iw_loader;

/* The table in the legacy's order: by key, in lower case. The count is written to count. Never null. */
const iw_loader* iw_loaders(size_t* count);
/* The loader a name identifies, as ImageLoaders::Find does: a key first (case-insensitively), then an extension with or
   without its dot. Null when none does. */
const iw_loader* iw_loader_find(iw_wstring name);
/* The extensions a loader claims, as the table's list, or for the Windows image codecs row the list the installed codecs
   read that no other loader claims (iw_wic_extension_list). Use this rather than loader->extensions for that row. */
iw_wstring iw_loader_extensions(const iw_loader* loader);
/* The loader that claims an extension, with or without its dot, case-insensitively; null when none does. */
const iw_loader* iw_loader_for_extension(iw_wstring extension);
/* The loader whose signature is these two bytes (the first two bytes of a file, as a little-endian word); null when none. */
const iw_loader* iw_loader_for_signature(uint16_t signature);
/* The Save As filter, as GetSaveFilter builds it: for each SAVE loader, in the table's order, "EXT - Title ( *.ext;... )"
   and then "*.ext;...", each followed by a NUL, and a final NUL. The length counts those NULs, so the text is given to
   GetSaveFileName as it is. default_index receives the 0-based index of the JPEG entry. */
iw_status iw_loader_save_filter(iw_arena* arena, iw_wstring* filter, uint32_t* default_index);

/* ---- Metadata kinds -------------------------------------------------------------------------------------------------- */

/* The kinds of metadata block an image keeps: iw_image.metadata is indexed by these. An IPTC block that begins with
   "Photoshop 3.0" is kept as PHOTOSHOP, as the legacy's metadata_is_photoshop does. */
typedef enum iw_metadata_kind
{
	IW_META_EXIF,
	IW_META_IPTC,
	IW_META_XMP,
	IW_META_ICC,
	IW_META_PHOTOSHOP,
	IW_META_PNG_TEXT,
	IW_META_AUTHOR,
	IW_META_COMMENT,
	IW_META_COUNT
} iw_metadata_kind;

/* ---- Load and save ---------------------------------------------------------------------------------------------------- */

/* Reads the picture at path into out, which must be initialised (iw_image_init). The file is read by the loader its
   extension names, and then by the one its first two bytes name, as CLoadAnyCore::Read does. While auto-rotate is on
   (iw_codec_set_auto_rotate), the pixels are upright when the file's EXIF orientation is 2 to 8: a JPEG is turned
   losslessly first, as FixOrientation does, and the other formats are turned by pixel. While it is off, the picture is read
   as it is stored, with its orientation and EXIF block as the file states them. The file's metadata blocks are copied into
   out, and a JPEG or PNG keeps its file bytes for a lossless save. The legacy's messages are kept: "Canceled!" for
   cancellation, "The decoded image exceeds the destination limit." for a page the budget refuses, and libfiles' text
   otherwise. scratch may be null. */
iw_status iw_load_file(iw_wstring path, iw_arena* scratch, iw_progress progress, iw_image* out, iw_error* error);
/* The same over bytes in memory, with the extension (without its dot, or empty) the loader is first asked for. */
iw_status iw_load_bytes(iw_view_u8 bytes, iw_wstring extension, iw_arena* scratch, iw_progress progress, iw_image* out,
                        iw_error* error);
/* Turns image upright by its pixels, as the legacy's FixOrientation does for a picture that is not a JPEG, and states the upright
   orientation and the new pixel size in its EXIF block, which is copied into the image's arena. A picture whose orientation is 1,
   or outside 2 to 8, is left alone. */
iw_status iw_codec_upright(iw_image* image, iw_arena* scratch, iw_error* error);
/* Auto-rotate: whether a read turns its picture upright by the EXIF orientation, the legacy's ExifAutoRotate setting. Every
   read honours it: the viewer, the thumbnails, the tools and printing. On until the UI thread sets it from the settings,
   which it does when they are loaded and when the Options dialog changes them; a read on another thread sees the change at
   its next picture. */
void iw_codec_set_auto_rotate(bool on);
bool iw_codec_auto_rotate(void);

/* Encodes image as loader's format into arena: out is the file's bytes, which the arena keeps until it is freed or
   restored. The settings are the legacy's: JPEG quality (1 to 100), progressive and optimize. A JPEG-to-JPEG save, where
   the image still holds its JPEG file, keeps the file's markers and writes the density in centimetres, through the lossless
   transform (iw_jpeg.c). A WebP takes exactly one frame and no metadata. */
iw_status iw_encode_image(const iw_image* image, const iw_loader* loader, const iw_codec_settings* settings,
                          iw_arena* arena, iw_view_u8* out, iw_progress progress, iw_error* error);
/* Encodes image as loader's format and writes it to output, the temporary the caller commits. Writes nothing when the
   encode fails, so an abort leaves no output behind. */
iw_status iw_save_image(const iw_image* image, const iw_loader* loader, const iw_codec_settings* settings,
                        iw_file_temp* output, iw_progress progress, iw_error* error);

/* ---- Lossless JPEG transforms (iw_jpeg.c) ------------------------------------------------------------------------- */

/* The turns and mirrors of the JPEG tool, as libfiles' coefficient transforms name them. */
typedef enum iw_jpeg_turn
{
	IW_JPEG_TURN_NONE,
	IW_JPEG_TURN_LEFT,      /* a quarter turn counter-clockwise: libfiles' rotate270 */
	IW_JPEG_TURN_RIGHT,     /* a quarter turn clockwise: rotate90 */
	IW_JPEG_TURN_180,       /* rotate180 */
	IW_JPEG_TURN_MIRROR_LR, /* flip horizontal */
	IW_JPEG_TURN_MIRROR_TB, /* flip vertical */
	IW_JPEG_TURN_TRANSPOSE, /* across the UL-to-LR axis: libfiles' transpose (EXIF orientation 5 without its density) */
	IW_JPEG_TURN_TRANSVERSE /* across the UR-to-LL axis: libfiles' transverse (EXIF orientation 7 without its density) */
} iw_jpeg_turn;

typedef struct iw_jpeg_options
{
	iw_jpeg_turn turn;
	bool trim_edges; /* the tool's DropEdge: discard the partial edge blocks, which the perfect policy refuses */
	bool grey_scale; /* the tool's GreyScale: keep the luma and drop the colour */
	bool optimize;
	bool progressive;
	bool has_density; /* when set, density_x and density_y, in centimetres, replace the source's density */
	uint16_t density_x;
	uint16_t density_y;
} iw_jpeg_options;

/* Transforms the JPEG's coefficients: no pixel is decoded or recompressed, and every marker is kept. The result is copied
   into arena, which keeps it until it is freed or restored. Malformed input is IW_MALFORMED or IW_TRUNCATED with libfiles'
   text; a cancelled transform is IW_CANCELLED with "JPEG transformation was cancelled."; one that exceeds the memory limit
   is IW_RESOURCE_LIMIT with "JPEG transformation exceeds the memory limit.". */
iw_status iw_jpeg_transform_bytes(iw_view_u8 jpeg, const iw_jpeg_options* options, iw_arena* arena,
                                  iw_progress progress, iw_view_u8* out, iw_error* error);
/* Re-encodes a JPEG's coefficients for the EXIF orientation 2 to 8 it states (FixOrientation's JPEG path): the turn that
   orientation asks, with the density in centimetres from pels_x and pels_y, copied into arena. The result is the bytes the
   image is decoded from. */
iw_status iw_jpeg_orient_bytes(iw_view_u8 jpeg, uint32_t orientation, int32_t pels_x, int32_t pels_y, iw_arena* arena,
                               iw_view_u8* out, iw_progress progress, iw_error* error);
/* The same, written to output, the temporary the caller commits. */
iw_status iw_jpeg_transform(iw_view_u8 jpeg, const iw_jpeg_options* options, iw_progress progress, iw_file_temp* output,
                            iw_error* error);

/* ---- The libfiles bridge (iw_libfiles.c), called by iw_codec.c and iw_jpeg.c --------------------------------------- */

/* Decodes the frames of a document of format from input into image: every frame is a page with its bitmap in image's arena,
   and every metadata block the file holds is copied into image->metadata. The file's size, pels, orientation and loader key
   are set on image. Errors are the legacy's words. */
iw_status iw_lf_decode_document(const dd_file_reader* input, lf_image_format format, iw_progress progress, iw_image* image,
                                iw_error* error);
/* Decodes a still WebP, with libfiles' decoder, into one page of image, with the orientation the file gives. */
iw_status iw_lf_decode_webp(const dd_file_reader* input, iw_progress progress, iw_image* image, iw_error* error);
bool iw_lf_preview_jpeg(const dd_file_reader* input, iw_size target, iw_progress progress, iw_image* image);
bool iw_load_jpeg_preview(iw_wstring path, iw_size target, iw_progress progress, iw_image* image, iw_file_stamp* stamp);

const dd_allocator* iw_dd_allocator(void);
/* Encodes image's pages as a native document format (JPEG, PNG, GIF, BMP or TIFF) into arena, converting the pixels to
   what the format writes, as the legacy's write_libfiles_document does. */
iw_status iw_lf_encode_document(const iw_image* image, lf_image_format format, const iw_codec_settings* settings,
                                iw_progress progress, iw_arena* arena, iw_view_u8* out, iw_error* error);
/* Encodes the first page as a static WebP, with libfiles' lossy encoder at the settings' quality, as the legacy does. */
iw_status iw_lf_encode_webp(const iw_image* image, const iw_codec_settings* settings, iw_progress progress,
                            iw_arena* arena, iw_view_u8* out, iw_error* error);
/* The first page's pixels as BGRA32, top-down, in arena: converted from the page's storage and palette by libfiles'
   copy_bgra, as the legacy's image_pixels converts them. */
iw_status iw_lf_page_bgra(const iw_page* page, iw_arena* arena, uint32_t** pixels, iw_error* error);

/* ---- Fenced Windows codec routes (iw_codec_*_win.c) ---------------------------------------------------------------- */

/* WIC (iw_codec_wic_win.c): decodes the bytes with the installed Windows image codecs into a 32-bit page of image's arena,
   with straight alpha, and the file's EXIF orientation in image->orientation. Cancellation is polled between rows. */
iw_status iw_wic_decode(iw_view_u8 bytes, iw_progress progress, iw_image* image, iw_error* error);
/* The extensions the installed WIC decoders read, lower case, dotless, sorted and comma-separated, all in one static text
   that the process keeps (the first call reads the codecs; the call runs on the UI thread or a worker, whichever asks
   first). Empty when WIC cannot be used. */
iw_wstring iw_wic_extension_list(void);

/* Metafile playback (iw_codec_metafile_win.c): a WMF, an Aldus placeable WMF or an EMF, played into a 32-bit page of
   image's arena as the legacy's DibSurface renders it: a white page, then the picture. */
iw_status iw_metafile_decode(iw_view_u8 bytes, iw_progress progress, iw_image* image, iw_error* error);

/* Compound documents (iw_codec_compound_win.c): the metafile thumbnail a compound document keeps in its summary
   information, played as iw_metafile_decode plays one. Failures are the legacy's words. */
iw_status iw_compound_decode(iw_view_u8 bytes, iw_progress progress, iw_image* image, iw_error* error);

/* Compressed BMP (iw_codec_bmp_win.c): a DIB whose compression is not BI_RGB, drawn by StretchDIBits into a 32-bit DIB and
   copied into a PF24 page of image's arena, as Image::Copy(BITMAPINFO) does. */
iw_status iw_bmp_compressed_decode(iw_view_u8 bytes, iw_progress progress, iw_image* image, iw_error* error);

#ifdef __cplusplus
}
#endif

#endif
