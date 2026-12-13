// ImageWalker by Zac Walker
// Declares non-UI file enumeration, metadata, and image decoding services.

#pragma once
#include <iw/imaging/Codec.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace iw::files
{
	enum class ItemKind
	{
		folder,
		image,
		document,
		video,
		audio,
		other
	};

	enum class SortField
	{
		name,
		modified,
		type,
		size,
		dimensions,
		duration
	};

	// ImageWalker 3.0's own output formats: matches Diffractor's JPEG, PNG, WebP, JPEG XL, and AVIF
	// set (keeping historical numeric values for saved PasteImageFormat settings and internal BMP/TIFF).
	enum class ImageSaveFormat
	{
		png = 0,
		jpeg = 1,
		bmp = 2,
		tiff = 3,
		webp = 4,
		jxl = 5,
		avif = 6
	};

	struct Metadata
	{
		std::uintmax_t size{};
		std::filesystem::file_time_type modified{};
		std::wstring camera;
		std::wstring cameraMake;
		std::wstring cameraModel;
		// The capture date as EXIF writes it, "2024:05:01 14:30:00", which rename tokens read.
		std::wstring dateTaken;
		std::wstring exposure;
		std::wstring aperture;
		std::wstring iso;
		std::wstring focalLength;
		std::wstring focalLength35mm;
		// The colour profile's name, which read_metadata leaves to read_colour_profile: only a view shows it.
		std::wstring colourProfile;
		std::wstring colourMapping;
		std::wstring pixelFormat;
		int bitDepth{};
		bool hdr{};
		std::wstring hdrTransfer;
		bool gainMap{};
		bool animated{};
		std::uint16_t orientation{1};
		bool hasSize{};
		bool hasModified{};
		std::int64_t duration{}; // Media Foundation 100-nanosecond units.
		int videoWidth{};
		int videoHeight{};
		double frameRate{};
		std::wstring codec;
		std::wstring videoCodec;
		std::int64_t bitrate{};
		std::wstring audioCodec;
		int audioSampleRate{};
		int audioChannels{};
		std::wstring audioSampleType;
		std::wstring mediaError;
		bool hasDuration{};
		bool hasVideo{};
		bool hasAudio{};
		// What the file says of what it holds, as libfiles reads it for photos and recordings alike.
		std::wstring title;
		// 1 to 5 stars, 0 for none and -1 for rejected; absent where the file keeps none.
		std::optional<int> rating;
		std::wstring label;
		std::wstring lens;
		// Where it was taken: the position, and the place's names, city first.
		std::optional<double> latitude;
		std::optional<double> longitude;
		std::wstring place;
		std::wstring city;
		std::wstring state;
		std::wstring country;
		std::vector<std::wstring> keywords;
		std::vector<std::wstring> people;
		std::wstring description;
		std::wstring comment;
		std::wstring synopsis;
		std::wstring artist;
		std::wstring albumArtist;
		std::wstring album;
		std::wstring genre;
		std::wstring composer;
		std::wstring performer;
		std::wstring publisher;
		std::wstring encoder;
		std::wstring show;
		int season{};
		int episode{};
		int track{};
		int disc{};
		int year{};
		std::wstring copyrightNotice;
		std::wstring copyrightCreator;
		std::wstring copyrightCredit;
		std::wstring copyrightSource;
		std::wstring copyrightUrl;
		// What Windows' Explorer shows first of a photo's title, comment and subject: its own XP tags, else the EXIF
		// ones it reads next.
		std::wstring windowsTitle;
		std::wstring windowsComment;
		std::wstring windowsSubject;
		std::wstring retroSystem;
		std::wstring retroGame;
		std::vector<std::wstring> retroContents;
		// A photo's own pixels, upright; zero where they were not read.
		int width{};
		int height{};
		// When it was taken, as the camera's clock read it: seconds from 1970, for ordering and ranges; zero unknown.
		std::int64_t taken{};
	};

	struct FolderItem
	{
		std::filesystem::path path;
		ItemKind kind{ItemKind::other};
		std::uintmax_t size{};
		std::filesystem::file_time_type modified{};
		int width{};
		int height{};
		bool hasSize{};
		bool hasModified{};
		std::int64_t duration{};
		bool hasDuration{};
	};

	using imaging::DecodedImage;
	using imaging::CarryMetadata;
	using imaging::SaveOptions;
	struct FileSnapshot
	{
		bool exists{};
		bool directory{};
		bool readOnly{};
		bool reparse{};
		std::uint64_t volume{};
		std::uint64_t identity{};
		std::uint64_t size{};
		std::uint64_t modified{};
		// When the file was made, which a commit published over it holds it to as well. == leaves it out: a copy Undo
		// restores is made anew, with the content, size and times the file had.
		std::uint64_t created{};
		bool operator==(const FileSnapshot& other) const
		{
			return exists == other.exists && directory == other.directory && readOnly == other.readOnly &&
			       reparse == other.reparse && volume == other.volume && identity == other.identity &&
			       size == other.size && modified == other.modified;
		}
	};

	std::optional<FileSnapshot> snapshot_file(const std::filesystem::path& path);
	bool matches_snapshot(const std::filesystem::path& path, const FileSnapshot& snapshot);
	std::optional<std::array<unsigned char, 32>> file_digest(const std::filesystem::path& path,
	                                                         const std::stop_token& stop = {});

	using imaging::native_path;
	bool is_supported_image(const std::filesystem::path& path);
	bool is_editable_image(const std::filesystem::path& path);
	ItemKind classify(const std::filesystem::path& path, bool directory = false);

	// Enumeration policy for hidden and system entries. Defaults to false, matching Explorer.
	void set_show_hidden(bool showHidden);
	bool show_hidden();

	std::vector<FolderItem> scan_folder_items(const std::filesystem::path& folder, const std::stop_token& stop,
	                                          const std::function<void(size_t, size_t)>& progress = {},
	                                          std::error_code* error = nullptr);
	void sort_items(std::vector<FolderItem>& items, SortField field, bool ascending = true);
	// The groups Browse lists a folder's items in, as Diffractor groups a folder by type: folders, photos, videos,
	// sounds, documents, then everything else. sort_items orders items by their group before anything else.
	int group_rank(ItemKind kind);
	// A group's heading, as Diffractor names it, in UTF-8.
	std::string_view group_name(ItemKind kind);
	std::vector<std::filesystem::path> scan_folder(const std::filesystem::path& folder, const std::stop_token& stop,
	                                               const std::function<void(size_t, size_t)>& progress = {});
	Metadata read_metadata(const std::filesystem::path& path);

	// One of Windows' texts that is not the photo's own, as the description section lists it beside the photo's.
	struct WindowsDifference
	{
		std::string_view name;
		std::string_view id;
		std::wstring text;
	};

	// Diffractor's prop::windows_differences: Windows' title, subject and comment where each is another text than the
	// photo's own title, description and comment - not merely Windows' line breaks or the space around it.
	std::vector<WindowsDifference> windows_differences(const Metadata& metadata);
	std::wstring read_colour_profile(const std::filesystem::path& path);
	// The upright dimensions: a photo stored on its side reports its height as its width.
	bool read_dimensions(const std::filesystem::path& path, int& width, int& height);
	// The EXIF orientation (1 to 8) the decoder leaves to the reader to apply; 1 when there is
	// none. HEIF reports 1 because its decoder applies the container's rotation itself.
	using imaging::read_orientation;
	// Turns pixels stored with an EXIF orientation into their upright presentation, swapping the
	// dimensions for orientations 5 to 8. Other values change nothing. False, leaving the image
	// unchanged, when the turned copy cannot be allocated or the image is malformed.
	using imaging::orient_upright;
	// The pixels as the file holds them, for an editor or a converter that carries the photo's profile into what it
	// writes.
	DecodedImage load_image(const std::filesystem::path& path);
	DecodedImage load_image_for_area(const std::filesystem::path& path, int maximumWidth, int maximumHeight);
	// The photo as it is shown, within maximumWidth by maximumHeight, or whole where both are 0: its colours mapped to
	// sRGB where its profile describes others. Thumbnails are shown the same way.
	DecodedImage load_shown_image(const std::filesystem::path& path, int maximumWidth, int maximumHeight);
	DecodedImage load_thumbnail(const std::filesystem::path& path, int maximumWidth, int maximumHeight);
	using imaging::downsample_bgra_2x;
	std::vector<ImageSaveFormat> writable_image_formats();
	const wchar_t* image_save_format_name(ImageSaveFormat format);
	const wchar_t* image_save_extension(ImageSaveFormat format);
	bool is_raw_extension(std::wstring_view extension);

	std::wstring in_place_edit_block_reason(const std::filesystem::path& path, ImageSaveFormat outputFormat);
	// Rotates a photo 90 degrees clockwise or anti-clockwise (losslessly for JPEG when MCU-aligned).
	bool rotate_image_file(const std::filesystem::path& path, bool clockwise, bool keepBackup = true,
	                       std::wstring* errorOut = nullptr);
	// Fast CRC32C of a file's bytes for comparison equality checks; 0 on read failure.
	std::uint32_t file_crc32c(const std::filesystem::path& path, const std::stop_token& stop = {});

	// Returns an empty path when the bounded search finds no unused name.
	std::filesystem::path next_image_path(const std::filesystem::path& folder, ImageSaveFormat format);
	bool save_image(const DecodedImage& image, const std::filesystem::path& path, ImageSaveFormat format,
	                const SaveOptions& options = {}, bool overwrite = false,
	                const std::function<bool()>& beforeCommit = {}, const std::optional<FileSnapshot>& expected = {},
	                std::filesystem::path* originalLocation = nullptr);

	struct StagedStream
	{
		std::function<std::int64_t()> size;
		std::function<bool(std::int64_t, std::span<std::uint8_t>)> read;
		std::function<bool(std::int64_t, std::span<const std::uint8_t>)> write;
	};

	std::error_code write_staged_file(const std::filesystem::path& path, const FileSnapshot& expected,
	                                 const std::function<bool(const StagedStream&)>& writer,
	                                 const std::function<bool()>& beforeCommit,
	                                 std::filesystem::path* originalLocation = nullptr);

	// Companion files that must move, copy, and rename with their primary. Only existing ones.
	std::vector<std::filesystem::path> sidecar_paths(const std::filesystem::path& primary);

	// The Auto-rename generator: the proposed path when it is free, otherwise "stem (2).ext" and
	// upwards. Bounded, and returns an empty path rather than an occupied one.
	std::filesystem::path unique_destination(const std::filesystem::path& proposed,
	                                         const std::function<bool(const std::filesystem::path&)>& alsoTaken = {});

	// Never overwrite unless asked to. Both create the destination folder when it is missing.
	std::error_code copy_file_to(const std::filesystem::path& source, const std::filesystem::path& destination,
	                             bool overwrite, const std::function<bool()>& beforeCommit = {});
	std::error_code move_file_to(const std::filesystem::path& source, const std::filesystem::path& destination,
	                             bool overwrite, const std::function<bool()>& beforeCommit = {});

	// Expands a rename template into a bare name, without an extension. A run of '#' is the
	// zero-padded sequence number; "{token}" is a metadata substitution and an unknown token is empty.
	std::wstring expand_tokens(std::wstring_view templateText, const Metadata& metadata,
	                           const std::filesystem::path& path, int sequence);

	// What the file system says of a name itself, not of what a link points at: whether it is hidden, a folder,
	// or a link or other reparse point. known is false where nothing could be read.
	struct Attributes
	{
		bool known{};
		bool hidden{};
		bool directory{};
		bool reparse{};
	};

	Attributes read_attributes(const std::filesystem::path& path);

	// A name no concurrently running instance will pick: 32 random hexadecimal digits.
	std::wstring unique_suffix();

	// A 32-bit BMP the executable embeds, by its file name, as straight-alpha BGRA rows from the top; empty where
	// it is not there or not such a bitmap.
	DecodedImage embedded_bitmap(std::string_view name, bool* hasAlpha = nullptr);
}
