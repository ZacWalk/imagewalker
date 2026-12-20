/* ImageWalker 2.0, 2.2 and 2.3 in C: the loader table, the load and save of a picture, and the Save As filter (iw_codec.h).

   The table and its lookups are the legacy's (FileFormatAny, and Legacy.h's ImageLoaders). A file is read by the loader its
   extension names and, when that loader fails, by the loader its first two bytes name, as CLoadAnyCore::Read does. Each
   route reads its format where the legacy reads it: libfiles for the documents and WebP, and the Windows routes in their
   fenced files. After a read, a picture is upright when its EXIF orientation asks and auto-rotate is on, as the legacy's
   FixOrientation does when its ExifAutoRotate setting is: a JPEG is turned losslessly and decoded again, and any other
   format is turned by pixel. */

#include "iw_codec.h"

#include "iw_app.h"
#include "libfiles/exif.h"

#include <limits.h>
#include <string.h>

/* The largest input the WebP and Windows routes read whole: the legacy's 512 MiB input limit. */
#define IW_CODEC_INPUT_LIMIT (UINT64_C(512) * 1024 * 1024)

/* The legacy's descriptions (Text.h). Long texts are concatenated literals. */
#define IW_CODEC_JPEG_DESC                                                                                              \
	"JPEG (pronounced 'jay-peg') is a standardized image compression mechanism.  JPEG stands for Joint Photographic "   \
	"Experts Group, the original name of the committee that wrote the standard.\r\n\r\nJPEG is designed for "           \
	"compressing either full-color or gray-scale images of natural, real-world scenes. It works well on photographs, "  \
	"naturalistic artwork, and similar material; not so well on lettering, simple cartoons, or line drawings. JPEG "    \
	"handles only still images, but there is a related standard called MPEG for motion pictures.\r\n\r\nJPEG is "       \
	"'lossy,' meaning that the decompressed image isn't quite the same as the one you started with. (There are "        \
	"lossless image compression algorithms, but JPEG achieves much greater compression than is possible with lossless " \
	"methods.) "
#define IW_CODEC_PNG_DESC                                                                                                  \
	"The Portable Network Graphics (PNG) format was designed to replace the older and simpler GIF format and, to some "    \
	"extent, the much more complex TIFF format.\r\n\r\nFor the Web, PNG really has three main advantages over GIF: alpha " \
	"channels (variable transparency), gamma correction (cross-platform control of image brightness), and "                \
	"two-dimensional interlacing (a method of progressive display). PNG also compresses better than GIF in almost every "  \
	"case, but the difference is generally only around 5% to 25%, not a large enough factor to encourage folks to "        \
	"switch on that basis alone. One GIF feature that PNG does not try to reproduce is multiple-image support, "           \
	"especially animations; PNG was and is intended to be a single-image format only. "
#define IW_CODEC_TIFF_DESC                                                                                              \
	"TIFF's are one of the most widely supported file formats for storing bit-mapped images on personal computers "     \
	"(both PCs and Macintosh computers).\r\n\r\nTIFF graphics can be any resolution, and they can be black and white, " \
	"gray-scaled, or color.\r\n\r\nA primary goal of TIFF is to provide a rich environment within which applications "  \
	"can exchange image data. This richness is required to take advantage of the varying capabilities of scanners and " \
	"other imaging devices. Though TIFF is a rich format, it can easily be used for simple scanners and applications "  \
	"as well because the number of required fields is small."

/* The table in the legacy's order: by key in lower case. The Windows image codecs row's extensions are not stored here:
   iw_loader_extensions gives them. */
static const iw_loader iw_codec_table[] = {
	{
		.key = IW_WSTR_INIT("CompoundDocFile"),
		.title = IW_WSTR_INIT("Compound Doc File"),
		.description = IW_WSTR_INIT("Compound Doc File such as Word or Excel"),
		.extensions = IW_WSTR_INIT("PPS,PPT,VSD"),
		.extension_default = IW_WSTR_INIT("PPS"),
		.flags = IW_LOADER_THUMBONLY,
		.route = IW_ROUTE_COMPOUND,
		.signature = 0,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_UNKNOWN,
	},
	{
		.key = IW_WSTR_INIT("CompuServeGraphicsInterchange"),
		.title = IW_WSTR_INIT("CompuServe graphics interchange"),
		.description = IW_WSTR_INIT("GIF format used often for displaying bitmap images on World Wide Web pages. The "
                                    "format only supports 256 colors but can support simple animation."),
		.extensions = IW_WSTR_INIT("GIF"),
		.extension_default = IW_WSTR_INIT("GIF"),
		.flags = IW_LOADER_SAVE | IW_LOADER_TRANSPARENCY | IW_LOADER_MULTIPAGE | IW_LOADER_HTML,
		.route = IW_ROUTE_GIF,
		.signature = 0x4947,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_GIF,
	},
	{
		.key = IW_WSTR_INIT("JointPhotographicExpertsGroupJFIF"),
		.title = IW_WSTR_INIT("Joint Photographic Experts Group JFIF"),
		.description = IW_WSTR_INIT(IW_CODEC_JPEG_DESC),
		.extensions = IW_WSTR_INIT("JPG,JPEG,JPE"),
		.extension_default = IW_WSTR_INIT("JPG"),
		.flags = IW_LOADER_SAVE | IW_LOADER_METADATA | IW_LOADER_EXIF | IW_LOADER_ICC | IW_LOADER_HTML,
		.route = IW_ROUTE_JPEG,
		.signature = 0xD8FF,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_JPEG,
	},
	{
		.key = IW_WSTR_INIT("MicrosoftWindowsBitmap"),
		.title = IW_WSTR_INIT("Microsoft Windows bitmap"),
		.description = IW_WSTR_INIT("A BMP file is commonly referred to as a bitmap. This format is typically not "
                                    "compressed and is compatible with many programs that run on Microsoft Windows."),
		.extensions = IW_WSTR_INIT("BMP,DIB"),
		.extension_default = IW_WSTR_INIT("BMP"),
		.flags = IW_LOADER_SAVE,
		.route = IW_ROUTE_BMP,
		.signature = 0x4D42,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_BMP,
	},
	{
		.key = IW_WSTR_INIT("PhotoShop"),
		.title = IW_WSTR_INIT("Adobe Photoshop image"),
		.description = IW_WSTR_INIT("Adobe Photoshop image"),
		.extensions = IW_WSTR_INIT("PSD"),
		.extension_default = IW_WSTR_INIT("PSD"),
		.flags = IW_LOADER_ALPHA | IW_LOADER_METADATA,
		.route = IW_ROUTE_PSD,
		.signature = 0x4238,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_PSD,
	},
	{
		.key = IW_WSTR_INIT("PortableNetworkGraphics"),
		.title = IW_WSTR_INIT("Portable Network Graphics"),
		.description = IW_WSTR_INIT(IW_CODEC_PNG_DESC),
		.extensions = IW_WSTR_INIT("PNG"),
		.extension_default = IW_WSTR_INIT("PNG"),
		.flags = IW_LOADER_ALPHA | IW_LOADER_METADATA | IW_LOADER_SAVE | IW_LOADER_HTML,
		.route = IW_ROUTE_PNG,
		.signature = 0x5089,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_PNG,
	},
	{
		.key = IW_WSTR_INIT("TaggedImageFile"),
		.title = IW_WSTR_INIT("Tagged Image File"),
		.description = IW_WSTR_INIT(IW_CODEC_TIFF_DESC),
		.extensions = IW_WSTR_INIT("TIF,TIFF"),
		.extension_default = IW_WSTR_INIT("TIF"),
		.flags = IW_LOADER_ALPHA | IW_LOADER_METADATA | IW_LOADER_SAVE,
		.route = IW_ROUTE_TIFF,
		.signature = 0x4949,
		.signature2 = 0x4D4D,
		.image = LF_IMAGE_FORMAT_TIFF,
	},
	{
		.key = IW_WSTR_INIT("WebP"),
		.title = IW_WSTR_INIT("WebP"),
		.description = IW_WSTR_INIT("Static WebP image"),
		.extensions = IW_WSTR_INIT("WEBP"),
		.extension_default = IW_WSTR_INIT("WEBP"),
		.flags = IW_LOADER_SAVE | IW_LOADER_ALPHA,
		.route = IW_ROUTE_WEBP,
		.signature = 0x4952,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_WEBP,
	},
	{
		.key = IW_WSTR_INIT("WindowsImagingComponent"),
		.title = IW_WSTR_INIT("Windows image codecs"),
		.description = IW_WSTR_INIT("Additional installed Windows image codecs"),
		.extensions = IW_WSTR_INIT(""),
		.extension_default = IW_WSTR_INIT("WIC"),
		.flags = IW_LOADER_ALPHA,
		.route = IW_ROUTE_WIC,
		.signature = 0,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_UNKNOWN,
	},
	{
		.key = IW_WSTR_INIT("WindowsMetaFile"),
		.title = IW_WSTR_INIT("Windows Meta File"),
		.description = IW_WSTR_INIT(
			"This is a Vector Graphic often used for storing clip art images in Word Processing "
			"documents."),
		.extensions = IW_WSTR_INIT("WMF,EMF"),
		.extension_default = IW_WSTR_INIT("EMF"),
		.flags = 0,
		.route = IW_ROUTE_METAFILE,
		.signature = 0,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_UNKNOWN,
	},
	{
		.key = IW_WSTR_INIT("WordPerfectGraphic"),
		.title = IW_WSTR_INIT("Word Perfect Graphic"),
		.description = IW_WSTR_INIT("Word Perfect Graphic"),
		.extensions = IW_WSTR_INIT("WPG"),
		.extension_default = IW_WSTR_INIT("WPG"),
		.flags = 0,
		.route = IW_ROUTE_WPG,
		.signature = 0,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_WPG,
	},
	{
		.key = IW_WSTR_INIT("ZSoftPaintbrush"),
		.title = IW_WSTR_INIT("ZSoft Paintbrush"),
		.description = IW_WSTR_INIT(
			"PCX was the native format of ZSoft's PC Paintbrush and one of the first bitmap "
			"formats on the PC. Rows are run length encoded, so it stores flat artwork compactly "
			"and photographs poorly. ImageWalker reads 1, 2, 4 and 8 bit palette images and 24 bit RGB."),
		.extensions = IW_WSTR_INIT("PCX"),
		.extension_default = IW_WSTR_INIT("PCX"),
		.flags = 0,
		.route = IW_ROUTE_PCX,
		.signature = 0x050A,
		.signature2 = 0,
		.image = LF_IMAGE_FORMAT_PCX,
	},
};

#define IW_CODEC_TABLE_COUNT (sizeof iw_codec_table / sizeof iw_codec_table[0])

/* ---- Lookups ----------------------------------------------------------------------------------------------------- */

/* Whether one token of a comma-separated list equals ext, case-insensitively. */
static bool iw_codec_list_has(iw_wstring list, iw_wstring ext)
{
	size_t start = 0;
	size_t i;

	for (i = 0; i <= list.len; ++i)
	{
		if (i == list.len || list.p[i] == L',')
		{
			if (i - start == ext.len && iw_wstring_eq_ci(iw_wstring_sub(list, start, i - start), ext)) return true;
			start = i + 1;
		}
	}
	return false;
}

/* The extension without a leading dot. */
static iw_wstring iw_codec_without_dot(iw_wstring ext)
{
	if (ext.len != 0 && ext.p[0] == L'.') return iw_wstring_sub(ext, 1, ext.len - 1);
	return ext;
}

iw_wstring iw_loader_extensions(const iw_loader* loader)
{
	if (loader->route == IW_ROUTE_WIC) return iw_wic_extension_list();
	return loader->extensions;
}

const iw_loader* iw_loaders(size_t* count)
{
	if (count != NULL) *count = IW_CODEC_TABLE_COUNT;
	return iw_codec_table;
}

const iw_loader* iw_loader_for_extension(iw_wstring extension)
{
	size_t i;

	extension = iw_codec_without_dot(extension);
	if (extension.len == 0) return NULL;
	for (i = 0; i < IW_CODEC_TABLE_COUNT; ++i)
	{
		if (iw_codec_table[i].route != IW_ROUTE_WIC && iw_codec_list_has(iw_codec_table[i].extensions, extension))
			return &iw_codec_table[i];
	}
	/* The Windows codecs claim the extensions no other row does: they are checked last. */
	for (i = 0; i < IW_CODEC_TABLE_COUNT; ++i)
	{
		if (iw_codec_table[i].route == IW_ROUTE_WIC && iw_codec_list_has(iw_wic_extension_list(), extension))
			return &iw_codec_table[i];
	}
	return NULL;
}

const iw_loader* iw_loader_find(iw_wstring name)
{
	size_t i;

	for (i = 0; i < IW_CODEC_TABLE_COUNT; ++i)
	{
		if (iw_wstring_eq_ci(iw_codec_table[i].key, name)) return &iw_codec_table[i];
	}
	return iw_loader_for_extension(name);
}

const iw_loader* iw_loader_for_signature(uint16_t signature)
{
	size_t i;

	if (signature == 0) return NULL;
	for (i = 0; i < IW_CODEC_TABLE_COUNT; ++i)
	{
		if (iw_codec_table[i].signature == signature || iw_codec_table[i].signature2 == signature)
			return &iw_codec_table[i];
	}
	return NULL;
}

/* ---- The Save As filter -------------------------------------------------------------------------------------------- */

/* Ordinal comparison of two texts, by code unit, the shorter first when one is a prefix of the other. */
static int iw_codec_compare(iw_wstring a, iw_wstring b)
{
	size_t n = a.len < b.len ? a.len : b.len;
	size_t i;

	for (i = 0; i < n; ++i)
	{
		if (a.p[i] != b.p[i]) return a.p[i] < b.p[i] ? -1 : 1;
	}
	return a.len < b.len ? -1 : a.len > b.len ? 1 : 0;
}

static void iw_codec_put(wchar_t* out, size_t* at, iw_wstring s)
{
	if (out != NULL && s.len != 0) memcpy(out + *at, s.p, s.len * sizeof(wchar_t));
	*at += s.len;
}

static void iw_codec_put_char(wchar_t* out, size_t* at, wchar_t c)
{
	if (out != NULL) out[*at] = c;
	++*at;
}

/* The filter of one loader's extensions: "*.jpg;*.jpeg;*.jpe", in lower case (the legacy's MakeLower on each token). */
static void iw_codec_put_filter(const iw_loader* loader, wchar_t* out, size_t* at)
{
	const iw_wstring list = loader->extensions;
	size_t start = 0;
	size_t i;
	bool first = true;

	for (i = 0; i <= list.len; ++i)
	{
		if (i == list.len || list.p[i] == L',')
		{
			size_t k;
			if (!first) iw_codec_put_char(out, at, L';');
			first = false;
			iw_codec_put_char(out, at, L'*');
			iw_codec_put_char(out, at, L'.');
			for (k = start; k < i; ++k)
			{
				wchar_t c = list.p[k];
				if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
				iw_codec_put_char(out, at, c);
			}
			start = i + 1;
		}
	}
}

/* One filter entry: "EXT - Title ( *.ext;... )" and then its filter, each with a NUL after it. */
static void iw_codec_put_entry(const iw_loader* loader, wchar_t* out, size_t* at)
{
	iw_codec_put(out, at, loader->extension_default);
	iw_codec_put(out, at, IW_WSTR(" - "));
	iw_codec_put(out, at, loader->title);
	iw_codec_put(out, at, IW_WSTR(" ( "));
	iw_codec_put_filter(loader, out, at);
	iw_codec_put_char(out, at, L')');
	iw_codec_put_char(out, at, 0);
	iw_codec_put_filter(loader, out, at);
	iw_codec_put_char(out, at, 0);
}

iw_status iw_loader_save_filter(iw_arena* arena, iw_wstring* filter, uint32_t* default_index)
{
	const iw_loader* sorted[IW_CODEC_TABLE_COUNT];
	size_t count = 0;
	size_t i;
	size_t j;
	size_t total = 1; /* the final NUL */
	size_t at = 0;
	wchar_t* text;

	for (i = 0; i < IW_CODEC_TABLE_COUNT; ++i)
	{
		if ((iw_codec_table[i].flags & IW_LOADER_SAVE) != 0) sorted[count++] = &iw_codec_table[i];
	}
	/* The filter's entries are ordered by their text, which begins with the extension, as CLoadAnyLoadFilter's map has them. */
	for (i = 1; i < count; ++i)
	{
		const iw_loader* item = sorted[i];
		for (j = i; j > 0 && iw_codec_compare(sorted[j - 1]->extension_default, item->extension_default) > 0; --j)
			sorted[j] = sorted[j - 1];
		sorted[j] = item;
	}
	for (i = 0; i < count; ++i)
	{
		at = 0;
		iw_codec_put_entry(sorted[i], NULL, &at);
		total += at;
	}
	text = (wchar_t*)iw_arena_array(arena, total, sizeof(wchar_t), _Alignof(wchar_t));
	if (text == NULL)
	{
		*filter = (iw_wstring){NULL, 0};
		*default_index = 0;
		return IW_RESOURCE_LIMIT;
	}
	at = 0;
	*default_index = 0;
	for (i = 0; i < count; ++i)
	{
		if (iw_wstring_eq(sorted[i]->extension_default, IW_WSTR("JPG"))) *default_index = (uint32_t)i;
		iw_codec_put_entry(sorted[i], text, &at);
	}
	text[at] = 0;
	*filter = (iw_wstring){text, total};
	return IW_OK;
}

/* ---- Reading ---------------------------------------------------------------------------------------------------------- */

static dd_view_u8 iw_codec_lf(iw_view_u8 bytes)
{
	return dd_view_u8_make(bytes.p, bytes.len);
}

/* A copy of bytes in arena (empty for none), or false when the arena refuses it. */
static bool iw_codec_keep(iw_arena* arena, iw_view_u8 bytes, iw_view_u8* out)
{
	iw_slice_u8 copy;

	*out = (iw_view_u8){NULL, 0};
	if (bytes.len == 0) return true;
	copy = iw_arena_bytes(arena, bytes.len);
	if (copy.p == NULL) return false;
	memcpy(copy.p, bytes.p, bytes.len);
	out->p = copy.p;
	out->len = copy.len;
	return true;
}

static uint32_t iw_codec_u32le(const uint8_t* p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Every byte of a stream, into scratch: the input the whole-file routes need. A stream past limit fails with limit_status,
   and an empty one with IW_MALFORMED; each gives its legacy text. */
static iw_status iw_codec_read_all(const dd_file_reader* stream, iw_arena* scratch, uint64_t limit, iw_status limit_status,
                                   const char* empty_text, const char* short_text, iw_view_u8* out, iw_error* error)
{
	const uint64_t size = stream->size(stream->ctx);
	iw_slice_u8 buffer;
	uint64_t done = 0;

	if (size == 0 || size > limit || size > SIZE_MAX)
	{
		const iw_status status = size == 0 ? IW_MALFORMED : limit_status;
		iw_error_set(error, status, empty_text);
		return status;
	}
	buffer = iw_arena_bytes(scratch, (size_t)size);
	if (buffer.p == NULL)
	{
		iw_error_set(error, IW_RESOURCE_LIMIT, "Not enough memory to read the image.");
		return IW_RESOURCE_LIMIT;
	}
	while (done < size)
	{
		size_t got = 0;
		const dd_status rs = stream->read_at(stream->ctx, done, dd_slice_u8_make(buffer.p + done, (size_t)(size - done)), &got);
		if (rs != DD_OK || got == 0)
		{
			iw_error_set(error, IW_FAILED, short_text);
			return IW_FAILED;
		}
		done += got;
	}
	out->p = buffer.p;
	out->len = buffer.len;
	return IW_OK;
}

/* One loader's read: its route decodes the stream into image, whose arena holds the result. */
static iw_status iw_load_with(const iw_loader* loader, const dd_file_reader* stream, iw_arena* scratch, iw_progress progress,
                              iw_image* image, iw_error* error)
{
	iw_view_u8 bytes = {NULL, 0};
	iw_status status;

	switch ((iw_loader_route)loader->route)
	{
	case IW_ROUTE_JPEG:
	case IW_ROUTE_PNG:
	{
		dd_view_file view;
		dd_file_reader reader;

		status = iw_codec_read_all(stream, scratch, UINT64_MAX, IW_RESOURCE_LIMIT, "The file is empty.",
		                           "The file could not be read completely.", &bytes, error);
		if (status != IW_OK) return status;
		view.bytes = iw_codec_lf(bytes);
		reader = dd_view_file_reader(&view);
		status = iw_lf_decode_document(&reader, loader->image, progress, image, error);
		if (status != IW_OK) return status;
		/* A JPEG or PNG keeps its file, so a lossless save can use it (the legacy's JPEG_IMAGE and PNG_IMAGE blobs). */
		if (!iw_codec_keep(&image->arena, bytes, &image->raw_bytes))
		{
			iw_error_set(error, IW_RESOURCE_LIMIT, "Not enough memory to read the image.");
			return IW_RESOURCE_LIMIT;
		}
		return IW_OK;
	}
	case IW_ROUTE_BMP:
	{
		uint8_t header[40];
		size_t got = 0;

		/* BI_RGB (0) is what libfiles reads; any other compression goes to the Windows route, as the legacy does. */
		if (stream->read_at(stream->ctx, 14, dd_slice_u8_make(header, sizeof header), &got) == DD_OK &&
		    got == sizeof header && iw_codec_u32le(header + 16) == 0)
			return iw_lf_decode_document(stream, loader->image, progress, image, error);
		status = iw_codec_read_all(stream, scratch, UINT64_MAX, IW_RESOURCE_LIMIT, "The file is empty.",
		                           "The file could not be read completely.", &bytes, error);
		if (status != IW_OK) return status;
		return iw_bmp_compressed_decode(bytes, progress, image, error);
	}
	case IW_ROUTE_GIF:
	case IW_ROUTE_TIFF:
	case IW_ROUTE_PSD:
	case IW_ROUTE_PCX:
	case IW_ROUTE_WPG: return iw_lf_decode_document(stream, loader->image, progress, image, error);
	case IW_ROUTE_WEBP:
	{
		dd_view_file view;
		dd_file_reader reader;

		status = iw_codec_read_all(stream, scratch, IW_CODEC_INPUT_LIMIT, IW_MALFORMED,
		                           "The encoded image is empty or exceeds the input limit.",
		                           "The encoded image could not be read completely.", &bytes, error);
		if (status != IW_OK) return status;
		/* The loader is also reached by a RIFF header word, which AVI and WAV files share. */
		if (bytes.len < 12 || memcmp(bytes.p, "RIFF", 4) != 0 || memcmp(bytes.p + 8, "WEBP", 4) != 0)
		{
			iw_error_set(error, IW_MALFORMED, "The file does not carry a WebP signature.");
			return IW_MALFORMED;
		}
		view.bytes = iw_codec_lf(bytes);
		reader = dd_view_file_reader(&view);
		return iw_lf_decode_webp(&reader, progress, image, error);
	}
	case IW_ROUTE_METAFILE:
		status = iw_codec_read_all(stream, scratch, UINT64_MAX, IW_RESOURCE_LIMIT, "The metafile is empty.",
		                           "The metafile could not be read completely.", &bytes, error);
		if (status != IW_OK) return status;
		return iw_metafile_decode(bytes, progress, image, error);
	case IW_ROUTE_COMPOUND:
		status = iw_codec_read_all(stream, scratch, INT_MAX, IW_RESOURCE_LIMIT,
		                           "The compound document is empty or exceeds the input limit.",
		                           "The compound document could not be read completely.", &bytes, error);
		if (status != IW_OK) return status;
		return iw_compound_decode(bytes, progress, image, error);
	case IW_ROUTE_WIC:
		status = iw_codec_read_all(stream, scratch, IW_CODEC_INPUT_LIMIT, IW_MALFORMED,
		                           "The encoded image is empty or exceeds the input limit.",
		                           "The encoded image could not be read completely.", &bytes, error);
		if (status != IW_OK) return status;
		return iw_wic_decode(bytes, progress, image, error);
	}
	iw_error_set(error, IW_UNSUPPORTED, "This format is not read by this build.");
	return IW_UNSUPPORTED;
}

/* Set while auto-rotate is off: zero, the start, is on. The UI thread writes it and every reader reads it. */
static iw_flag iw_codec_keep_orientation;

void iw_codec_set_auto_rotate(bool on)
{
	iw_flag_set(&iw_codec_keep_orientation, !on);
}

bool iw_codec_auto_rotate(void)
{
	return !iw_flag_get(&iw_codec_keep_orientation);
}

/* What a read leaves to do once its loader succeeded: the loader's name, and the picture made upright while auto-rotate is
   on. A JPEG is turned losslessly and decoded again, as FixOrientation does; any other picture is turned by pixel
   (iw_image_upright). */
static iw_status iw_load_finish(const iw_loader* loader, iw_image* image, iw_arena* scratch, iw_progress progress,
                                iw_error* error)
{
	if (loader->route != IW_ROUTE_WPG)
	{
		image->loader_key = iw_wide_to_utf8(&image->arena, loader->key);
		if (image->loader_key.p == NULL)
		{
			iw_error_set(error, IW_RESOURCE_LIMIT, "Not enough memory to read the image.");
			return IW_RESOURCE_LIMIT;
		}
	}
	if (image->orientation < 2 || image->orientation > 8 || !iw_codec_auto_rotate()) return IW_OK;
	if (loader->route == IW_ROUTE_JPEG && image->raw_bytes.len != 0)
	{
		iw_view_u8 turned = {NULL, 0};
		iw_image fresh;
		dd_view_file view;
		dd_file_reader reader;
		iw_status status;

		iw_image_init(&fresh);
		status = iw_jpeg_orient_bytes(image->raw_bytes, image->orientation, image->x_pels_per_meter,
		                              image->y_pels_per_meter, scratch, &turned, progress, error);
		if (status == IW_OK)
		{
			view.bytes = iw_codec_lf(turned);
			reader = dd_view_file_reader(&view);
			status = iw_lf_decode_document(&reader, LF_IMAGE_FORMAT_JPEG, progress, &fresh, error);
		}
		if (status == IW_OK)
		{
			fresh.loader_key = iw_wide_to_utf8(&fresh.arena, loader->key);
			if (fresh.loader_key.p == NULL || !iw_codec_keep(&fresh.arena, turned, &fresh.raw_bytes))
				status = IW_RESOURCE_LIMIT;
		}
		if (status != IW_OK)
		{
			iw_image_free(&fresh);
			if (status == IW_RESOURCE_LIMIT) iw_error_set(error, status, "Not enough memory to read the image.");
			return status;
		}
		fresh.orientation = 1;
		fresh.original_format = image->original_format;
		iw_image_free(image);
		*image = fresh;
		return IW_OK;
	}
	return iw_codec_upright(image, scratch, error);
}

/* The legacy's FixOrientation for a picture turned by pixels: the pixels are turned upright (iw_image_upright), and the EXIF block,
   when there is one, is copied into the image's arena with its orientation set to 1 and its pixel size to the upright size, as the
   legacy's SetOrientation and FixExif set them. A block without the "Exif\0\0" signature is copied unchanged. */
iw_status iw_codec_upright(iw_image* image, iw_arena* scratch, iw_error* error)
{
	const iw_view_u8 block = image->metadata[IW_META_EXIF];
	lf_exif_number numbers[4];
	dd_slice_u8 tiff = {NULL, 0};
	uint8_t* copy;
	iw_status status;

	if (image->orientation < 2 || image->orientation > 8) return IW_OK;
	status = iw_image_upright(image, scratch, error);
	if (status != IW_OK || block.len == 0) return status;
	copy = iw_arena_alloc_uninit(&image->arena, block.len, 1);
	if (copy == NULL)
	{
		iw_error_set(error, IW_RESOURCE_LIMIT, "Not enough memory to read the image.");
		return IW_RESOURCE_LIMIT;
	}
	memcpy(copy, block.p, block.len);
	if (block.len >= 14 && memcmp(copy, "Exif\0\0", 6) == 0)
	{
		tiff.p = copy + 6;
		tiff.len = block.len - 6;
	}
	numbers[0] = (lf_exif_number){LF_EXIF_DIRECTORY_PRIMARY, 0x0112, 1};
	numbers[1] = (lf_exif_number){LF_EXIF_DIRECTORY_THUMBNAIL, 0x0112, 1};
	numbers[2] = (lf_exif_number){LF_EXIF_DIRECTORY_EXIF, 0xA002, (uint32_t)image->width};
	numbers[3] = (lf_exif_number){LF_EXIF_DIRECTORY_EXIF, 0xA003, (uint32_t)image->height};
	if (tiff.len != 0) (void)lf_set_exif_numbers(tiff, (lf_exif_number_list){numbers, 4});
	image->metadata[IW_META_EXIF] = iw_view_u8_make(copy, block.len);
	return IW_OK;
}

/* A stream read by the loader its extension names, and then by the one its first two bytes name (CLoadAnyCore::Read). */
static iw_status iw_load_stream(const dd_file_reader* stream, iw_wstring extension, iw_arena* scratch, iw_progress progress,
                                iw_image* out, iw_error* error)
{
	iw_image picture;
	const iw_loader* first = extension.len != 0 ? iw_loader_for_extension(extension) : NULL;
	const iw_loader* sniffed = NULL;
	iw_status status = IW_UNSUPPORTED;
	bool done = false;

	iw_image_init(&picture);
	if (first != NULL)
	{
		status = iw_load_with(first, stream, scratch, progress, &picture, error);
		if (status == IW_OK) status = iw_load_finish(first, &picture, scratch, progress, error);
		done = status == IW_OK;
		if (!done)
		{
			iw_image_free(&picture);
			iw_image_init(&picture);
		}
	}
	if (!done)
	{
		uint8_t head[2] = {0, 0};
		size_t got = 0;
		const dd_status rs = stream->read_at(stream->ctx, 0, dd_slice_u8_make(head, sizeof head), &got);
		const uint16_t signature = (rs == DD_OK && got == sizeof head) ? (uint16_t)(head[0] | (head[1] << 8)) : 0;

		sniffed = iw_loader_for_signature(signature);
		if (sniffed != NULL && sniffed != first)
		{
			status = iw_load_with(sniffed, stream, scratch, progress, &picture, error);
			if (status == IW_OK) status = iw_load_finish(sniffed, &picture, scratch, progress, error);
			done = status == IW_OK;
			if (!done)
			{
				iw_image_free(&picture);
				iw_image_init(&picture);
			}
		}
		else if (first == NULL)
		{
			iw_error_set(error, IW_UNSUPPORTED, "The file is not an image this build reads.");
		}
	}
	if (!done)
	{
		iw_image_free(&picture);
		return status;
	}
	iw_image_free(out);
	*out = picture;
	return IW_OK;
}

iw_status iw_load_file(iw_wstring path, iw_arena* scratch, iw_progress progress, iw_image* out, iw_error* error)
{
	iw_arena local;
	iw_arena* arena = scratch;
	iw_file_reader* reader;
	iw_status status;
	const bool owned = scratch == NULL;

	if (owned)
	{
		iw_arena_init_growable(&local, 64 * 1024);
		arena = &local;
	}
	reader = (iw_file_reader*)iw_arena_alloc(arena, sizeof *reader, _Alignof(iw_file_reader));
	if (reader == NULL)
	{
		iw_error_set(error, IW_RESOURCE_LIMIT, "Not enough memory to read the image.");
		status = IW_RESOURCE_LIMIT;
	}
	else
	{
		status = iw_file_reader_open(reader, path);
		if (status != IW_OK)
		{
			if (error != NULL) iw_error_from_system(error, GetLastError());
		}
		else
		{
			status = iw_load_stream(&reader->stream, iw_path_extension(path), arena, progress, out, error);
			iw_file_reader_close(reader);
		}
	}
	if (owned) iw_arena_free(&local);
	return status;
}

bool iw_load_jpeg_preview(iw_wstring path, iw_size target, iw_progress progress, iw_image* image, iw_file_stamp* stamp)
{
	const iw_loader* loader = iw_loader_for_extension(iw_path_extension(path));
	iw_file_reader reader;
	if (target.cx <= 0 || target.cy <= 0 || loader == NULL || loader->route != IW_ROUTE_JPEG ||
	    iw_file_reader_open(&reader, path) != IW_OK)
		return false;
	/* The read handle denies writes and replacements until it closes. NTFS may change the stamp on the first read. */
	const bool ready = iw_lf_preview_jpeg(&reader.stream, target, progress, image) &&
	                   (stamp == NULL || iw_file_stamp_take(stamp, path, false) == IW_OK);
	iw_file_reader_close(&reader);
	return ready;
}

iw_status iw_load_bytes(iw_view_u8 bytes, iw_wstring extension, iw_arena* scratch, iw_progress progress, iw_image* out,
                        iw_error* error)
{
	iw_arena local;
	iw_arena* arena = scratch;
	dd_view_file view;
	dd_file_reader reader;
	iw_status status;
	const bool owned = scratch == NULL;

	if (owned)
	{
		iw_arena_init_growable(&local, 64 * 1024);
		arena = &local;
	}
	view.bytes = iw_codec_lf(bytes);
	reader = dd_view_file_reader(&view);
	status = iw_load_stream(&reader, extension, arena, progress, out, error);
	if (owned) iw_arena_free(&local);
	return status;
}

/* ---- Writing ----------------------------------------------------------------------------------------------------- */

/* The density a JFIF density in centimetres takes from pels per metre: IW::JfifDensity(pels, true), rounded to the
   nearest and clamped to 1 to 65535. */
static uint16_t iw_codec_density_cm(int32_t pels)
{
	const uint64_t divisor = 100;
	const uint64_t density = ((uint64_t)(uint32_t)pels + divisor / 2) / divisor;

	return (uint16_t)(density < 1 ? 1 : density > 65535 ? 65535 : density);
}

static bool iw_codec_is_jpeg(const iw_image* image)
{
	return iw_string_eq(image->loader_key, IW_STR("JointPhotographicExpertsGroupJFIF"));
}

static bool iw_codec_has_metadata(const iw_image* image)
{
	size_t i;

	for (i = 0; i < IW_META_COUNT; ++i)
	{
		if (image->metadata[i].len != 0) return true;
	}
	return false;
}

/* Wu's colour quantiser (Graphics Gems II, pp. 126-133), as the legacy's CQuantizer (Legacy.h) runs it for a GIF. The page's
   colours fill a 33 by 33 by 33 histogram; the histogram is cut into boxes that minimise the variance of their colours, and
   each box is one palette entry. The legacy's names are kept: mr sums byte 2 of each pixel, mg byte 1 and mb byte 0, and a
   palette entry's bytes are the averages of the same bytes, so the two line up. */

#define IW_WU_SIDE 33
#define IW_WU_CELLS (IW_WU_SIDE * IW_WU_SIDE * IW_WU_SIDE)
#define IW_WU_MAX_BOXES 256
#define IW_WU_START_PALETTE                                                                                            \
	254 /* the legacy's PalSize: boxes are cut until this many exist, or until none can be cut */

enum
{
	IW_WU_BLUE = 0,
	IW_WU_GREEN = 1,
	IW_WU_RED = 2
};

typedef struct iw_wu_box
{
	int32_t r0, r1, g0, g1, b0, b1; /* lower bound (exclusive) and upper bound (inclusive) on each axis */
	int32_t vol;
} iw_wu_box;

typedef struct iw_wu
{
	double* m2;     /* sums of squares, then their moments */
	int64_t* wt;    /* pixel counts, then their moments */
	int64_t* mr;    /* sums of byte 2, then their moments */
	int64_t* mg;    /* sums of byte 1 */
	int64_t* mb;    /* sums of byte 0 */
	uint16_t* qadd; /* the histogram cell of each pixel, row by row */
	uint8_t* tag;   /* the palette entry of each cell */
} iw_wu;

/* The histogram cell of (r, g, b): the legacy's INDEX macro, with 33 cells along each axis. */
static int32_t iw_wu_cell(int32_t r, int32_t g, int32_t b)
{
	return (r << 10) + (r << 6) + r + (g << 5) + g + b;
}

static void iw_wu_histogram(const iw_wu* w, const iw_page* page, int32_t width, int32_t height, uint32_t* line)
{
	int32_t x, y;

	for (y = 0; y < height; ++y)
	{
		iw_page_render_line(page, y, 0, width, line);
		for (x = 0; x < width; ++x)
		{
			const uint32_t c = line[x];
			const int32_t rr = iw_b0(c);
			const int32_t gg = iw_b1(c);
			const int32_t bb = iw_b2(c);
			const int32_t cell = iw_wu_cell((bb >> 3) + 1, (gg >> 3) + 1, (rr >> 3) + 1);

			w->qadd[(size_t)y * (size_t)width + (size_t)x] = (uint16_t)cell;
			w->wt[cell]++;
			w->mr[cell] += bb;
			w->mg[cell] += gg;
			w->mb[cell] += rr;
			w->m2[cell] += (double)(bb * bb + gg * gg + rr * rr);
		}
	}
}

/* Turns each statistic into its cumulative moment over the cells below and left of it. */
static void iw_wu_moments(const iw_wu* w)
{
	int32_t r, g, b, i;
	int64_t area[IW_WU_SIDE], area_r[IW_WU_SIDE], area_g[IW_WU_SIDE], area_b[IW_WU_SIDE];
	double area2[IW_WU_SIDE];

	for (r = 1; r <= 32; r++)
	{
		for (i = 0; i <= 32; i++)
		{
			area2[i] = 0;
			area[i] = area_r[i] = area_g[i] = area_b[i] = 0;
		}
		for (g = 1; g <= 32; g++)
		{
			double line2 = 0;
			int64_t line = 0, line_r = 0, line_g = 0, line_b = 0;

			for (b = 1; b <= 32; b++)
			{
				const int32_t ind1 = iw_wu_cell(r, g, b);
				const int32_t ind2 = ind1 - 1089; /* the cell one step back along red */

				line += w->wt[ind1];
				line_r += w->mr[ind1];
				line_g += w->mg[ind1];
				line_b += w->mb[ind1];
				line2 += w->m2[ind1];
				area[b] += line;
				area_r[b] += line_r;
				area_g[b] += line_g;
				area_b[b] += line_b;
				area2[b] += line2;
				w->wt[ind1] = w->wt[ind2] + area[b];
				w->mr[ind1] = w->mr[ind2] + area_r[b];
				w->mg[ind1] = w->mg[ind2] + area_g[b];
				w->mb[ind1] = w->mb[ind2] + area_b[b];
				w->m2[ind1] = w->m2[ind2] + area2[b];
			}
		}
	}
}

/* The sum of a statistic over a box, from its cumulative moments. */
static int64_t iw_wu_volume(const iw_wu_box* c, const int64_t* m)
{
	return m[iw_wu_cell(c->r1, c->g1, c->b1)] - m[iw_wu_cell(c->r1, c->g1, c->b0)] -
	       m[iw_wu_cell(c->r1, c->g0, c->b1)] + m[iw_wu_cell(c->r1, c->g0, c->b0)] -
	       m[iw_wu_cell(c->r0, c->g1, c->b1)] + m[iw_wu_cell(c->r0, c->g1, c->b0)] +
	       m[iw_wu_cell(c->r0, c->g0, c->b1)] - m[iw_wu_cell(c->r0, c->g0, c->b0)];
}

/* The part of a box's volume that does not depend on its upper bound along dir. */
static int64_t iw_wu_bottom(const iw_wu_box* c, int32_t dir, const int64_t* m)
{
	switch (dir)
	{
	case IW_WU_RED:
		return -m[iw_wu_cell(c->r0, c->g1, c->b1)] + m[iw_wu_cell(c->r0, c->g1, c->b0)] +
		       m[iw_wu_cell(c->r0, c->g0, c->b1)] - m[iw_wu_cell(c->r0, c->g0, c->b0)];
	case IW_WU_GREEN:
		return -m[iw_wu_cell(c->r1, c->g0, c->b1)] + m[iw_wu_cell(c->r1, c->g0, c->b0)] +
		       m[iw_wu_cell(c->r0, c->g0, c->b1)] - m[iw_wu_cell(c->r0, c->g0, c->b0)];
	default:
		return -m[iw_wu_cell(c->r1, c->g1, c->b0)] + m[iw_wu_cell(c->r1, c->g0, c->b0)] +
		       m[iw_wu_cell(c->r0, c->g1, c->b0)] - m[iw_wu_cell(c->r0, c->g0, c->b0)];
	}
}

/* The rest of a box's volume once its upper bound along dir is pos. */
static int64_t iw_wu_top(const iw_wu_box* c, int32_t dir, int32_t pos, const int64_t* m)
{
	switch (dir)
	{
	case IW_WU_RED:
		return m[iw_wu_cell(pos, c->g1, c->b1)] - m[iw_wu_cell(pos, c->g1, c->b0)] - m[iw_wu_cell(pos, c->g0, c->b1)] +
		       m[iw_wu_cell(pos, c->g0, c->b0)];
	case IW_WU_GREEN:
		return m[iw_wu_cell(c->r1, pos, c->b1)] - m[iw_wu_cell(c->r1, pos, c->b0)] - m[iw_wu_cell(c->r0, pos, c->b1)] +
		       m[iw_wu_cell(c->r0, pos, c->b0)];
	default:
		return m[iw_wu_cell(c->r1, c->g1, pos)] - m[iw_wu_cell(c->r1, c->g0, pos)] - m[iw_wu_cell(c->r0, c->g1, pos)] +
		       m[iw_wu_cell(c->r0, c->g0, pos)];
	}
}

/* The weighted variance of a box: the sum of squares less the squared means, as the legacy's Var computes it. */
static double iw_wu_variance(const iw_wu* w, const iw_wu_box* c)
{
	const double dr = (double)iw_wu_volume(c, w->mr);
	const double dg = (double)iw_wu_volume(c, w->mg);
	const double db = (double)iw_wu_volume(c, w->mb);
	const double xx = w->m2[iw_wu_cell(c->r1, c->g1, c->b1)] - w->m2[iw_wu_cell(c->r1, c->g1, c->b0)] -
	                  w->m2[iw_wu_cell(c->r1, c->g0, c->b1)] + w->m2[iw_wu_cell(c->r1, c->g0, c->b0)] -
	                  w->m2[iw_wu_cell(c->r0, c->g1, c->b1)] + w->m2[iw_wu_cell(c->r0, c->g1, c->b0)] +
	                  w->m2[iw_wu_cell(c->r0, c->g0, c->b1)] - w->m2[iw_wu_cell(c->r0, c->g0, c->b0)];

	return xx - (dr * dr + dg * dg + db * db) / (double)iw_wu_volume(c, w->wt);
}

/* The cut along dir that maximises the two halves' sums of squared means, or -1 when none is taken. */
static double iw_wu_maximize(const iw_wu* w, const iw_wu_box* c, int32_t dir, int32_t first, int32_t last, int32_t* cut,
                             int64_t whole_r, int64_t whole_g, int64_t whole_b, int64_t whole_w)
{
	const int64_t base_r = iw_wu_bottom(c, dir, w->mr);
	const int64_t base_g = iw_wu_bottom(c, dir, w->mg);
	const int64_t base_b = iw_wu_bottom(c, dir, w->mb);
	const int64_t base_w = iw_wu_bottom(c, dir, w->wt);
	double max = 0.0;
	int32_t i;

	*cut = -1;
	for (i = first; i < last; i++)
	{
		int64_t half_r = base_r + iw_wu_top(c, dir, i, w->mr);
		int64_t half_g = base_g + iw_wu_top(c, dir, i, w->mg);
		int64_t half_b = base_b + iw_wu_top(c, dir, i, w->mb);
		int64_t half_w = base_w + iw_wu_top(c, dir, i, w->wt);
		double temp;

		if (half_w == 0) continue; /* never split into an empty box */
		temp = ((double)half_r * (double)half_r + (double)half_g * (double)half_g + (double)half_b * (double)half_b) /
		       (double)half_w;
		half_r = whole_r - half_r;
		half_g = whole_g - half_g;
		half_b = whole_b - half_b;
		half_w = whole_w - half_w;
		if (half_w == 0) continue;
		temp += ((double)half_r * (double)half_r + (double)half_g * (double)half_g + (double)half_b * (double)half_b) /
		        (double)half_w;
		if (temp > max)
		{
			max = temp;
			*cut = i;
		}
	}
	return max;
}

/* Splits set1 along the axis with the best cut, leaving the lower part in set1 and the upper in set2. False when the box
   cannot be split along red, the first axis the legacy tries. */
static bool iw_wu_cut(const iw_wu* w, iw_wu_box* set1, iw_wu_box* set2)
{
	const int64_t whole_r = iw_wu_volume(set1, w->mr);
	const int64_t whole_g = iw_wu_volume(set1, w->mg);
	const int64_t whole_b = iw_wu_volume(set1, w->mb);
	const int64_t whole_w = iw_wu_volume(set1, w->wt);
	int32_t cutr = 0, cutg = 0, cutb = 0, dir;
	double maxr = iw_wu_maximize(w, set1, IW_WU_RED, set1->r0 + 1, set1->r1, &cutr, whole_r, whole_g, whole_b, whole_w);
	double maxg = iw_wu_maximize(w, set1, IW_WU_GREEN, set1->g0 + 1, set1->g1, &cutg, whole_r, whole_g, whole_b,
	                             whole_w);
	double maxb = iw_wu_maximize(w, set1, IW_WU_BLUE, set1->b0 + 1, set1->b1, &cutb, whole_r, whole_g, whole_b,
	                             whole_w);

	if (maxr >= maxg && maxr >= maxb)
	{
		dir = IW_WU_RED;
		if (cutr < 0) return false;
	}
	else if (maxg >= maxr && maxg >= maxb) dir = IW_WU_GREEN;
	else dir = IW_WU_BLUE;

	set2->r1 = set1->r1;
	set2->g1 = set1->g1;
	set2->b1 = set1->b1;
	switch (dir)
	{
	case IW_WU_RED:
		set2->r0 = set1->r1 = cutr;
		set2->g0 = set1->g0;
		set2->b0 = set1->b0;
		break;
	case IW_WU_GREEN:
		set2->g0 = set1->g1 = cutg;
		set2->r0 = set1->r0;
		set2->b0 = set1->b0;
		break;
	default:
		set2->b0 = set1->b1 = cutb;
		set2->r0 = set1->r0;
		set2->g0 = set1->g0;
		break;
	}
	set1->vol = (set1->r1 - set1->r0) * (set1->g1 - set1->g0) * (set1->b1 - set1->b0);
	set2->vol = (set2->r1 - set2->r0) * (set2->g1 - set2->g0) * (set2->b1 - set2->b0);
	return true;
}

static void iw_wu_mark(const iw_wu_box* c, int32_t label, uint8_t* tag)
{
	int32_t r, g, b;

	for (r = c->r0 + 1; r <= c->r1; r++)
		for (g = c->g0 + 1; g <= c->g1; g++)
			for (b = c->b0 + 1; b <= c->b1; b++) tag[iw_wu_cell(r, g, b)] = (uint8_t)label;
}

/* One page quantised into out, an 8-bit indexed page at the source's place with its flags, background and transparent index
   copied as the legacy's CopyExtraInfo copies them. scratch holds the histogram and is restored before return. */
static iw_status iw_wu_quantize_page(const iw_page* source, iw_arena* scratch, iw_arena* arena, iw_page* out,
                                     iw_error* error)
{
	const int32_t width = source->width;
	const int32_t height = source->height;
	const size_t pixels = (size_t)width * (size_t)height;
	const iw_arena_mark mark = iw_arena_save(scratch);
	iw_wu w;
	uint32_t* line;
	iw_wu_box cube[IW_WU_MAX_BOXES];
	double vv[IW_WU_MAX_BOXES];
	int32_t pal_size = IW_WU_START_PALETTE;
	int32_t next = 0, i, k, y, x;
	double temp;
	iw_status status;

	if (width <= 0 || height <= 0)
	{
		iw_error_set(error, IW_FAILED, "The picture has no pixels to quantise.");
		return IW_FAILED;
	}
	w.m2 = iw_arena_alloc(scratch, IW_WU_CELLS * sizeof(double), 8);
	w.wt = iw_arena_alloc(scratch, IW_WU_CELLS * sizeof(int64_t), 8);
	w.mr = iw_arena_alloc(scratch, IW_WU_CELLS * sizeof(int64_t), 8);
	w.mg = iw_arena_alloc(scratch, IW_WU_CELLS * sizeof(int64_t), 8);
	w.mb = iw_arena_alloc(scratch, IW_WU_CELLS * sizeof(int64_t), 8);
	w.qadd = iw_arena_alloc(scratch, pixels * sizeof(uint16_t), 2);
	w.tag = iw_arena_alloc(scratch, IW_WU_CELLS, 1);
	line = iw_arena_alloc(scratch, (size_t)width * sizeof(uint32_t), 4);
	if (w.m2 == NULL || w.wt == NULL || w.mr == NULL || w.mg == NULL || w.mb == NULL || w.qadd == NULL ||
	    w.tag == NULL || line == NULL)
	{
		iw_arena_restore(scratch, mark);
		iw_error_set(error, IW_RESOURCE_LIMIT, "Not enough memory to quantise the picture.");
		return IW_RESOURCE_LIMIT;
	}

	iw_wu_histogram(&w, source, width, height, line);
	iw_wu_moments(&w);

	memset(cube, 0, sizeof cube);
	memset(vv, 0, sizeof vv);
	cube[0].r0 = cube[0].g0 = cube[0].b0 = 0;
	cube[0].r1 = cube[0].g1 = cube[0].b1 = 32;
	for (i = 1; i < pal_size; i++)
	{
		if (iw_wu_cut(&w, &cube[next], &cube[i]))
		{
			/* a box of one cell is not split again */
			vv[next] = cube[next].vol > 1 ? iw_wu_variance(&w, &cube[next]) : 0;
			vv[i] = cube[i].vol > 1 ? iw_wu_variance(&w, &cube[i]) : 0;
		}
		else
		{
			vv[next] = 0.0; /* this box is not split again, and box i was not made */
			i--;
		}

		next = 0;
		temp = vv[0];
		for (k = 1; k <= i; k++)
		{
			if (vv[k] > temp)
			{
				temp = vv[k];
				next = k;
			}
		}
		if (temp <= 0.0)
		{
			pal_size = i + 1;
			break;
		}
	}

	status = iw_page_alloc(arena, IW_PF_PALETTE8, source->left, source->top, width, height, out);
	if (status != IW_OK)
	{
		iw_arena_restore(scratch, mark);
		iw_error_set(error, status, "Not enough memory to quantise the picture.");
		return status;
	}
	for (k = 0; k < pal_size; ++k)
	{
		const int64_t weight = iw_wu_volume(&cube[k], w.wt);
		uint8_t b0 = 0, b1 = 0, b2 = 0;

		iw_wu_mark(&cube[k], k, w.tag);
		if (weight != 0)
		{
			b2 = (uint8_t)(iw_wu_volume(&cube[k], w.mr) / weight);
			b1 = (uint8_t)(iw_wu_volume(&cube[k], w.mg) / weight);
			b0 = (uint8_t)(iw_wu_volume(&cube[k], w.mb) / weight);
		}
		out->palette[k] = iw_word(b0, b1, b2, 0xFF);
	}
	for (y = 0; y < height; ++y)
	{
		uint8_t* row = iw_page_row(out, y);

		for (x = 0; x < width; ++x) row[x] = w.tag[w.qadd[(size_t)y * (size_t)width + (size_t)x]];
	}
	out->time_delay_ms = source->time_delay_ms;
	out->transparent = source->transparent;
	out->background = source->background;
	out->flags = source->flags;
	iw_arena_restore(scratch, mark);
	return IW_OK;
}

/* Quantises every page of source into out, which is initialised by the caller, and carries the picture's own values and
   metadata across. The Wu tables live in a scratch arena of their own. */
static iw_status iw_quantize_image(const iw_image* source, iw_image* out, iw_progress progress, iw_error* error)
{
	iw_arena scratch;
	iw_status status = IW_OK;
	uint32_t i;
	int k;

	iw_arena_init_growable(&scratch, (size_t)1 << 20);
	for (i = 0; status == IW_OK && i < source->page_count; ++i)
	{
		iw_page page;

		if (iw_progress_cancelled(&progress))
		{
			iw_error_set(error, IW_CANCELLED, "Image encoding was cancelled.");
			status = IW_CANCELLED;
			break;
		}
		status = iw_wu_quantize_page(&source->pages[i], &scratch, &out->arena, &page, error);
		if (status == IW_OK) status = iw_image_append_page(out, &page);
	}
	iw_arena_free(&scratch);
	if (status != IW_OK) return status;

	out->flags = source->flags;
	out->orientation = source->orientation;
	out->width = source->width;
	out->height = source->height;
	out->original_width = source->original_width;
	out->original_height = source->original_height;
	out->original_format = source->original_format;
	out->x_pels_per_meter = source->x_pels_per_meter;
	out->y_pels_per_meter = source->y_pels_per_meter;
	out->loader_key = source->loader_key;
	for (k = 0; k < IW_META_COUNT; ++k) out->metadata[k] = source->metadata[k];
	return IW_OK;
}

/* A GIF: the pictures are written as indexed pages, the transparent index is alpha 0 and every other entry is opaque
   (CLoadGif::Write). When any page is not indexed, every page is quantised first, as the legacy does. The copy is made here,
   so the caller's picture is left as it was. */
static iw_status iw_encode_gif(const iw_image* image, const iw_codec_settings* settings, iw_progress progress,
                               iw_arena* arena, iw_view_u8* out, iw_error* error)
{
	iw_image work;
	iw_status status;
	uint32_t i;
	bool all_indexed = true;

	for (i = 0; i < image->page_count; ++i)
	{
		if (iw_palette_entries(image->pages[i].format) == 0) all_indexed = false;
	}
	iw_image_init(&work);
	if (all_indexed)
	{
		status = iw_image_copy(&work, image);
		if (status != IW_OK) iw_error_set(error, IW_RESOURCE_LIMIT, "Not enough memory to prepare the image.");
	}
	else status = iw_quantize_image(image, &work, progress, error);
	if (status != IW_OK)
	{
		iw_image_free(&work);
		return status;
	}
	for (i = 0; i < work.page_count; ++i)
	{
		iw_page* page = &work.pages[i];
		const uint32_t entries = iw_palette_entries(page->format);
		int64_t transparent = (page->flags & IW_PAGE_HAS_TRANSPARENT) != 0 ? (int64_t)page->transparent : -1;
		uint32_t n;

		if (transparent < 0 || transparent >= (int64_t)entries) transparent = -1;
		for (n = 0; n < entries; ++n)
		{
			if ((int64_t)n == transparent ||
			    (iw_format_has_alpha(page->format) && iw_b3(page->palette[n]) == 0 && transparent < 0))
				transparent = n;
			else page->palette[n] = (page->palette[n] & 0x00FFFFFFu) | 0xFF000000u;
		}
		if (transparent >= 0 && transparent < (int64_t)entries)
		{
			page->palette[transparent] &= 0x00FFFFFFu;
			page->flags |= IW_PAGE_HAS_TRANSPARENT;
			page->transparent = (uint32_t)transparent;
		}
	}
	status = iw_lf_encode_document(&work, LF_IMAGE_FORMAT_GIF, settings, progress, arena, out, error);
	iw_image_free(&work);
	return status;
}

iw_status iw_encode_image(const iw_image* image, const iw_loader* loader, const iw_codec_settings* settings,
                          iw_arena* arena, iw_view_u8* out, iw_progress progress, iw_error* error)
{
	if (image->page_count == 0)
	{
		iw_error_set(error, IW_FAILED, "The image has no complete frame.");
		return IW_FAILED;
	}
	if (iw_progress_cancelled(&progress))
	{
		iw_error_set(error, IW_CANCELLED, "Image encoding was cancelled.");
		return IW_CANCELLED;
	}
	switch ((iw_loader_route)loader->route)
	{
	case IW_ROUTE_JPEG:
		if (image->raw_bytes.len != 0 && iw_codec_is_jpeg(image))
		{
			/* A JPEG-to-JPEG save keeps the file's markers, through the lossless transform with no turn, and writes the
			   density in centimetres (CJpegTransformation). */
			iw_jpeg_options options;

			memset(&options, 0, sizeof options);
			options.turn = IW_JPEG_TURN_NONE;
			options.has_density = true;
			options.density_x = iw_codec_density_cm(image->x_pels_per_meter);
			options.density_y = iw_codec_density_cm(image->y_pels_per_meter);
			return iw_jpeg_transform_bytes(image->raw_bytes, &options, arena, progress, out, error);
		}
		return iw_lf_encode_document(image, LF_IMAGE_FORMAT_JPEG, settings, progress, arena, out, error);
	case IW_ROUTE_PNG: return iw_lf_encode_document(image, LF_IMAGE_FORMAT_PNG, settings, progress, arena, out, error);
	case IW_ROUTE_GIF: return iw_encode_gif(image, settings, progress, arena, out, error);
	case IW_ROUTE_BMP: return iw_lf_encode_document(image, LF_IMAGE_FORMAT_BMP, settings, progress, arena, out, error);
	case IW_ROUTE_TIFF:
		return iw_lf_encode_document(image, LF_IMAGE_FORMAT_TIFF, settings, progress, arena, out, error);
	case IW_ROUTE_WEBP:
		if (image->page_count != 1)
		{
			iw_error_set(error, IW_UNSUPPORTED, "Static WebP output requires exactly one image frame.");
			return IW_UNSUPPORTED;
		}
		if (iw_codec_has_metadata(image)) iw_log_warn(&app.log, IW_WSTR("WebP output does not carry source metadata."));
		return iw_lf_encode_webp(image, settings, progress, arena, out, error);
	case IW_ROUTE_WIC:
		iw_error_set(error, IW_UNSUPPORTED,
		             "This Windows image format is read-only; choose a supported output format.");
		return IW_UNSUPPORTED;
	case IW_ROUTE_PSD:
	case IW_ROUTE_PCX:
	case IW_ROUTE_WPG:
	case IW_ROUTE_METAFILE:
	case IW_ROUTE_COMPOUND:
		iw_error_set(error, IW_UNSUPPORTED, "This format is read-only; choose a supported output format.");
		return IW_UNSUPPORTED;
	}
	iw_error_set(error, IW_UNSUPPORTED, "This format has no writer.");
	return IW_UNSUPPORTED;
}

iw_status iw_save_image(const iw_image* image, const iw_loader* loader, const iw_codec_settings* settings,
                        iw_file_temp* output, iw_progress progress, iw_error* error)
{
	iw_arena arena;
	iw_view_u8 bytes = {NULL, 0};
	iw_status status;

	iw_arena_init_growable(&arena, 256 * 1024);
	status = iw_encode_image(image, loader, settings, &arena, &bytes, progress, error);
	if (status == IW_OK && !iw_file_temp_write(output, bytes))
	{
		iw_error_set(error, IW_FAILED, "Failed to write encoded image data.");
		status = IW_FAILED;
	}
	iw_arena_free(&arena);
	return status;
}
