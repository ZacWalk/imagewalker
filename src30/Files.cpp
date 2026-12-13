// ImageWalker by Zac Walker
// Implements non-UI file enumeration, metadata, and image decoding services, and publishes files through libdesktop's
// atomic writer.

#include "Files.h"
#include "DesktopServices.h"

#include "Media.h"
#include "Paths.h"
#include "Retro.h"
#include "DiagnosticLog.h"
#include "VerboseMetadata.h"
#include "Work.h"
#include <iw/imaging/Codec.h>
#include <iw/imaging/detail/FileStream.h>
#include <libfiles/decode.h>
#include <libfiles/encode.h>
#include <libfiles/exif.h>
#include <libfiles/icc.h>
#include <libfiles/media.h>
#include <libfiles/raw.h>
#include <libfiles/reader.h>
#include <libfiles/scan.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <format>
#include <fstream>
#include <limits>
#include <numeric>
#include <set>

namespace iw::files
{
	namespace
	{
		bool is_modern_libfiles_image_extension(const std::wstring_view extension)
		{
			constexpr std::array modern{L".jxl", L".avif", L".heic", L".heif", L".hif"};
			return std::ranges::any_of(modern, [extension](const wchar_t* e) { return paths::iequals(extension, e); });
		}

		ItemKind classify_extension(const std::wstring& extension)
		{
			if ((imaging::supports_extension(extension) && !imaging::is_preview_only(extension)) ||
			    is_modern_libfiles_image_extension(extension) || is_raw_extension(extension))
				return ItemKind::image;
			constexpr std::array documents{L".doc", L".docx", L".pdf", L".ppt",  L".pptx",
			                               L".rtf", L".txt",  L".xls", L".xlsx", L".csv"};
			constexpr std::array videos{L".avi",  L".m4v", L".mkv",  L".mov", L".mp4", L".mpeg", L".mpg", L".wmv",
			                            L".webm", L".mts", L".m2ts", L".asf", L".3gp",  L".3g2",  L".ts", L".flv"};
			constexpr std::array audio{L".aac", L".flac", L".m4a",  L".mp3", L".ogg",
			                           L".wav", L".wma",  L".opus", L".aif", L".aiff"};
			if (std::ranges::find(documents, extension) != documents.end()) return ItemKind::document;
			if (std::ranges::find(videos, extension) != videos.end()) return ItemKind::video;
			if (std::ranges::find(audio, extension) != audio.end()) return ItemKind::audio;
			// SID tunes and tracker modules play as sounds do, rendered as they are read.
			if (extension == L".sid" || media::is_tracker_extension(extension)) return ItemKind::audio;
			return ItemKind::other;
		}

		std::atomic<bool> showHidden{false};

		// Reparse-point directories are neither ordinary folders nor safe to walk through.
		bool skip_entry(const files::Attributes& attributes, const bool includeHidden)
		{
			if (!attributes.known) return false;
			if (!includeHidden && attributes.hidden) return true;
			return attributes.directory && attributes.reparse;
		}

	}

	void set_show_hidden(const bool value)
	{
		showHidden.store(value, std::memory_order_relaxed);
	}

	bool show_hidden()
	{
		return showHidden.load(std::memory_order_relaxed);
	}

	bool is_raw_extension(const std::wstring_view extension)
	{
		constexpr std::array rawExtensions{L".dng", L".cr2", L".cr3", L".crw", L".nef", L".nrw", L".arw", L".sr2",
		                                   L".srf", L".orf", L".ori", L".rw2", L".raf", L".pef", L".srw", L".3fr",
		                                   L".fff", L".iiq", L".mrw", L".dcr", L".erf", L".mos", L".mdc"};
		return std::ranges::any_of(rawExtensions,
		                           [extension](const wchar_t* e) { return paths::iequals(extension, e); });
	}

	bool is_supported_image(const std::filesystem::path& path)
	{
		const auto extension = paths::lowercase_extension(path);
		return (imaging::supports_extension(extension) && !imaging::is_preview_only(extension)) ||
		       is_modern_libfiles_image_extension(extension) || is_raw_extension(extension);
	}

	std::vector<ImageSaveFormat> writable_image_formats()
	{
		return {ImageSaveFormat::jpeg, ImageSaveFormat::png, ImageSaveFormat::webp, ImageSaveFormat::jxl,
		        ImageSaveFormat::avif};
	}

	const wchar_t* image_save_format_name(const ImageSaveFormat format)
	{
		switch (format)
		{
		case ImageSaveFormat::png: return L"PNG";
		case ImageSaveFormat::jpeg: return L"JPEG";
		case ImageSaveFormat::bmp: return L"BMP";
		case ImageSaveFormat::tiff: return L"TIFF";
		case ImageSaveFormat::webp: return L"WebP";
		case ImageSaveFormat::jxl: return L"JPEG XL";
		case ImageSaveFormat::avif: return L"AVIF";
		}
		return L"PNG";
	}

	const wchar_t* image_save_extension(const ImageSaveFormat format)
	{
		switch (format)
		{
		case ImageSaveFormat::png: return L".png";
		case ImageSaveFormat::jpeg: return L".jpg";
		case ImageSaveFormat::bmp: return L".bmp";
		case ImageSaveFormat::tiff: return L".tif";
		case ImageSaveFormat::webp: return L".webp";
		case ImageSaveFormat::jxl: return L".jxl";
		case ImageSaveFormat::avif: return L".avif";
		}
		return L".png";
	}

	bool is_editable_image(const std::filesystem::path& path)
	{
		if (!is_supported_image(path)) return false;
		std::error_code error;
		const auto status = std::filesystem::status(native_path(path), error);
		return !error && std::filesystem::is_regular_file(status) &&
		       (status.permissions() & std::filesystem::perms::owner_write) != std::filesystem::perms::none;
	}

	std::optional<FileSnapshot> snapshot_file(const std::filesystem::path& path)
	{
		if (path.empty()) return std::nullopt;
		std::error_code directoryError;
		const bool directory = std::filesystem::is_directory(native_path(path), directoryError);
		const auto attributes = directory ? ::platform::file_attributes(desktop::folder_path(path))
		                                  : ::platform::file_attributes(desktop::file_path(path));
		if (!attributes.exists())
		{
			if (attributes.confirmed_missing()) return FileSnapshot{};
			return std::nullopt;
		}
		if (!attributes.identity.valid) return std::nullopt;
		return FileSnapshot{true,
		                    directory,
		                    attributes.is_readonly,
		                    attributes.is_reparse,
		                    attributes.identity.volume,
		                    attributes.identity.index,
		                    attributes.size,
		                    attributes.modified,
		                    attributes.created};
	}

	bool matches_snapshot(const std::filesystem::path& path, const FileSnapshot& snapshot)
	{
		const auto current = snapshot_file(path);
		return current && *current == snapshot;
	}

	std::optional<std::array<unsigned char, 32>> file_digest(const std::filesystem::path& path,
	                                                         const std::stop_token& stop)
	{
		std::atomic_bool cancelled{false};
		const std::stop_callback cancel(stop, [&] { cancelled = true; });
		return ::platform::file_sha256(desktop::file_path(path), ::core::cancel_token(cancelled));
	}

	ItemKind classify(const std::filesystem::path& path, const bool directory)
	{
		if (directory) return ItemKind::folder;
		return classify_extension(paths::lowercase_extension(path));
	}

	std::vector<FolderItem> scan_folder_items(const std::filesystem::path& folder, const std::stop_token& stop,
	                                          const std::function<void(size_t, size_t)>& progress,
	                                          std::error_code* error)
	{
		if (error) error->clear();
		std::vector<FolderItem> result;
		try
		{
			std::error_code iterationError;
			std::filesystem::directory_iterator iterator(native_path(folder), iterationError);
			if (iterationError)
			{
				if (error) *error = iterationError;
				return result;
			}
			const std::filesystem::directory_iterator end;
			const bool includeHidden = show_hidden();
			size_t entries = 0;
			size_t images = 0;
			while (iterator != end)
			{
				if (stop.stop_requested()) return {};
				const auto& entry = *iterator;
				++entries;
				const auto attributes = files::read_attributes(entry.path());
				if (!skip_entry(attributes, includeHidden))
				{
					std::error_code entryError;
					const bool directory = attributes.known ? attributes.directory : entry.is_directory(entryError);
					entryError.clear();
					const bool regular = directory || entry.is_regular_file(entryError);
					entryError.clear();
					if (regular)
					{
						FolderItem item;
						item.path = folder / entry.path().filename();
						item.kind = classify(item.path, directory);
						if (item.kind == ItemKind::image) ++images;
						if (!directory)
						{
							const auto size = entry.file_size(entryError);
							item.hasSize = !entryError;
							item.size = entryError ? 0 : size;
							entryError.clear();
						}
						const auto modified = entry.last_write_time(entryError);
						item.hasModified = !entryError;
						if (!entryError) item.modified = modified;
						entryError.clear();
						if (media::is_media(item.kind))
						{
							if (progress) progress(entries, images);
							if (stop.stop_requested()) return {};
							try
							{
								const auto info = media::probe(item.path, stop);
								item.width = info.width;
								item.height = info.height;
								item.duration = info.duration;
								item.hasDuration = info.hasDuration;
							}
							catch (...)
							{
								diagnostics::write(L"Unable to read a media item's information.\n");
							}
						}
						result.push_back(std::move(item));
					}
				}
				if (progress && entries % 32 == 0) progress(entries, images);
				iterator.increment(iterationError);
				if (iterationError)
				{
					if (error) *error = iterationError;
					break;
				}
			}
			if (progress) progress(entries, images);
			sort_items(result, SortField::name);
		}
		catch (const std::exception&)
		{
			if (error) *error = std::make_error_code(std::errc::not_enough_memory);
			return {};
		}
		return result;
	}

	int group_rank(const ItemKind kind)
	{
		switch (kind)
		{
		case ItemKind::folder: return 0;
		case ItemKind::image: return 1;
		case ItemKind::video: return 2;
		case ItemKind::audio: return 3;
		case ItemKind::document: return 4;
		case ItemKind::other: return 5;
		}
		return 5;
	}

	std::string_view group_name(const ItemKind kind)
	{
		switch (kind)
		{
		case ItemKind::folder: return "folders";
		case ItemKind::image: return "photos";
		case ItemKind::video: return "videos";
		case ItemKind::audio: return "audio";
		case ItemKind::document: return "documents";
		case ItemKind::other: return "other";
		}
		return "other";
	}

	void sort_items(std::vector<FolderItem>& items, const SortField field, const bool ascending)
	{
		if (items.size() < 2) return;
		try
		{
			struct SortKey
			{
				int group{};
				std::wstring extension;
				std::wstring name;
			};
			std::vector<SortKey> keys(items.size());
			for (size_t index = 0; index < items.size(); ++index)
			{
				auto& key = keys[index];
				key.group = group_rank(items[index].kind);
				if (items[index].kind != ItemKind::folder) key.extension = paths::lowercase_extension(items[index].path);
				key.name = items[index].path.filename().wstring();
			}
			std::vector<size_t> order(items.size());
			std::iota(order.begin(), order.end(), size_t{0});
			std::stable_sort(order.begin(), order.end(), [&](const size_t leftIndex, const size_t rightIndex)
			{
				const auto& left = items[leftIndex];
				const auto& right = items[rightIndex];
				// Grouped by type in both directions, folders first, as Diffractor lists a folder.
				if (keys[leftIndex].group != keys[rightIndex].group) return keys[leftIndex].group < keys[rightIndex].group;
				int comparison = 0;
				switch (field)
				{
				case SortField::modified:
					if (left.hasModified != right.hasModified) comparison = left.hasModified ? -1 : 1;
					else if (left.hasModified && left.modified != right.modified)
						comparison = left.modified < right.modified ? -1 : 1;
					break;
				case SortField::type:
					comparison = paths::icompare(keys[leftIndex].extension, keys[rightIndex].extension);
					break;
				case SortField::size:
					if (left.hasSize != right.hasSize) comparison = left.hasSize ? -1 : 1;
					else if (left.hasSize && left.size != right.size) comparison = left.size < right.size ? -1 : 1;
					break;
				case SortField::dimensions:
					if (left.width != right.width) comparison = left.width < right.width ? -1 : 1;
					else if (left.height != right.height) comparison = left.height < right.height ? -1 : 1;
					break;
				case SortField::duration:
					// Unknown values stay last in either direction; equal durations use natural names.
					if (left.hasDuration != right.hasDuration) return left.hasDuration;
					if (left.hasDuration && left.duration != right.duration)
						comparison = left.duration < right.duration ? -1 : 1;
					break;
				case SortField::name: break;
				}
				if (comparison == 0) comparison = paths::natural_compare(keys[leftIndex].name, keys[rightIndex].name);
				if (comparison == 0) return false;
				return ascending ? comparison < 0 : comparison > 0;
			});
			std::vector<FolderItem> sorted;
			sorted.reserve(items.size());
			for (const size_t index : order) sorted.push_back(std::move(items[index]));
			items = std::move(sorted);
		}
		catch (const std::exception&)
		{
		}
	}

	std::vector<std::filesystem::path> scan_folder(const std::filesystem::path& folder, const std::stop_token& stop,
	                                               const std::function<void(size_t, size_t)>& progress)
	{
		std::vector<std::filesystem::path> result;
		try
		{
			std::error_code iterationError;
			std::filesystem::directory_iterator iterator(native_path(folder),
			                                             std::filesystem::directory_options::skip_permission_denied,
			                                             iterationError);
			if (iterationError) return result;
			const std::filesystem::directory_iterator end;
			const bool includeHidden = show_hidden();
			size_t entries = 0;
			while (iterator != end)
			{
				if (stop.stop_requested()) return {};
				const auto& entry = *iterator;
				++entries;
				std::error_code entryError;
				if (!skip_entry(files::read_attributes(entry.path()), includeHidden) &&
				    entry.is_regular_file(entryError) && is_supported_image(entry.path()))
					result.push_back(folder / entry.path().filename());
				if (progress && entries % 32 == 0) progress(entries, result.size());
				iterator.increment(iterationError);
				if (iterationError) break;
			}
			if (progress) progress(entries, result.size());
			std::ranges::stable_sort(result, [](const std::filesystem::path& left, const std::filesystem::path& right)
			{ return paths::natural_compare(left.filename().wstring(), right.filename().wstring()) < 0; });
		}
		catch (const std::exception&)
		{
			return {};
		}
		return result;
	}

	std::filesystem::path next_image_path(const std::filesystem::path& folder, const ImageSaveFormat format)
	{
		constexpr size_t maximumAttempts = 4096;
		std::error_code error;
		for (size_t number = 1; number <= maximumAttempts; ++number)
		{
			auto candidate = folder / std::format(L"New {}{}", number, image_save_extension(format));
			const bool exists = std::filesystem::exists(native_path(candidate), error);
			if (error) return {};
			if (!exists) return candidate;
		}
		return {};
	}

	namespace
	{
		// Whether no file but primary and its sidecars has primary's stem, so a sidecar named by the stem alone is
		// primary's. Names compare as the file system tells them apart.
		bool owns_stem(const std::filesystem::path& primary,
		               const std::function<bool(const std::filesystem::path&)>& isSidecar)
		{
			const auto stem = primary.stem().native();
			const auto name = primary.filename().native();
			std::error_code error;
			std::filesystem::directory_iterator entry(native_path(primary.parent_path()), error);
			if (error) return false;
			for (const std::filesystem::directory_iterator end; entry != end; entry.increment(error))
			{
				if (error) return false;
				std::error_code typeError;
				if (entry->is_directory(typeError)) continue;
				const auto sibling = entry->path().filename();
				if (!paths::equal_native(sibling.native(), name) &&
				    paths::equal_native(sibling.stem().native(), stem) && !isSidecar(sibling))
					return false;
			}
			return !error;
		}
	}

	std::vector<std::filesystem::path> sidecar_paths(const std::filesystem::path& primary)
	{
		static constexpr std::array companions{L".xmp", L".thm", L".aae"};
		std::vector<std::filesystem::path> result;
		if (primary.empty()) return result;
		const auto folder = primary.parent_path();
		const auto stem = primary.stem().wstring();
		const auto name = primary.filename().wstring();
		if (stem.empty()) return result;
		const auto isSidecar = [](const std::filesystem::path& path)
		{
			const auto extension = paths::lowercase_extension(path);
			return std::ranges::find(companions, extension) != companions.end();
		};
		if (isSidecar(primary)) return result;
		const auto ownsStem = [&]
		{
			return owns_stem(primary, isSidecar);
		};
		std::optional<bool> stemIsUnique;
		std::error_code error;
		for (const auto* extension : companions)
		{
			// Both conventions are in use: photo.xmp beside photo.jpg, and photo.jpg.xmp.
			const auto exact = folder / (name + extension);
			const auto generic = folder / (stem + extension);
			for (const auto& candidate : {generic, exact})
			{
				if (paths::equal(candidate, primary)) continue;
				error.clear();
				if (!std::filesystem::is_regular_file(native_path(candidate), error)) continue;
				if (candidate != exact)
				{
					if (!stemIsUnique) stemIsUnique = ownsStem();
					if (!*stemIsUnique) continue;
				}
				if (std::ranges::any_of(result, [&candidate](const std::filesystem::path& found)
				{ return paths::equal(found, candidate); }))
					continue;
				result.push_back(candidate);
			}
		}
		return result;
	}

	std::filesystem::path unique_destination(const std::filesystem::path& proposed,
	                                         const std::function<bool(const std::filesystem::path&)>& alsoTaken)
	{
		constexpr int maximumAttempts = 4096;
		if (proposed.empty()) return {};
		std::error_code error;
		const auto taken = [&alsoTaken, &error](const std::filesystem::path& candidate)
		{
			error.clear();
			if (std::filesystem::exists(native_path(candidate), error) || error) return true;
			return alsoTaken && alsoTaken(candidate);
		};
		if (!taken(proposed)) return proposed;
		if (error) return {};

		const auto folder = proposed.parent_path();
		const auto stem = proposed.stem().wstring();
		const auto extension = proposed.extension().wstring();
		for (int number = 2; number <= maximumAttempts; ++number)
		{
			auto candidate = folder / std::format(L"{} ({}){}", stem, number, extension);
			if (!taken(candidate)) return candidate;
			if (error) return {};
		}
		return {};
	}

	namespace
	{
		// The file a review saw at a destination, as libdesktop compares the file it finds there before publishing.
		::platform::file_attributes_t reviewed_attributes(const FileSnapshot& snapshot)
		{
			::platform::file_attributes_t attributes;
			attributes.presence = ::platform::file_presence::found;
			attributes.is_readonly = snapshot.readOnly;
			attributes.is_reparse = snapshot.reparse;
			attributes.modified = snapshot.modified;
			attributes.created = snapshot.created;
			attributes.size = snapshot.size;
			attributes.identity = {snapshot.volume, snapshot.identity, true};
			return attributes;
		}

		// A commit publishes where nothing is, or over the very file a review saw, which it keeps beside it under an
		// unused -original name. A folder, a read-only file or a link is never published over.
		std::error_code commit_options(const FileSnapshot& expected, const std::function<bool()>& validate,
		                               ::platform::atomic_file_writer_options& options)
		{
			options.validate = validate;
			if (!expected.exists)
			{
				options.commit = ::platform::atomic_commit::no_replace;
				return {};
			}
			if (expected.directory || expected.readOnly || expected.reparse)
				return std::make_error_code(std::errc::operation_canceled);
			options.commit = ::platform::atomic_commit::keep_original;
			options.expected_destination = reviewed_attributes(expected);
			return {};
		}

		// A destination that is not the file reviewed is file_exists, and a commit validation refused
		// operation_canceled.
		std::error_code publication_error(const ::platform::file_op_result& result)
		{
			switch (result.code)
			{
			case ::platform::file_op_result_code::ok: return {};
			case ::platform::file_op_result_code::already_exists: return std::make_error_code(std::errc::file_exists);
			case ::platform::file_op_result_code::cancelled: return std::make_error_code(std::errc::operation_canceled);
			case ::platform::file_op_result_code::failed: break;
			}
			return result.error ? result.error : std::make_error_code(std::errc::io_error);
		}

		// Stages what fill writes beside destination, and publishes it as options ask. originalLocation names the
		// file a commit kept, or, where it failed, could not put back.
		std::error_code publish(const std::filesystem::path& destination,
		                        const ::platform::atomic_file_writer_options& options,
		                        const std::function<bool(::platform::atomic_file_writer&)>& fill,
		                        std::filesystem::path* originalLocation = nullptr)
		{
			const auto staged = ::platform::create_atomic_file_writer_result(desktop::file_path(destination), options);
			if (!staged.success()) return publication_error(staged.result);
			if (fill && !fill(*staged.writer)) return std::make_error_code(std::errc::io_error);
			const auto committed = staged.writer->commit();
			if (!committed.original_path.is_empty())
			{
				const auto original = desktop::path_from_utf8(committed.original_path.str());
				if (originalLocation) *originalLocation = original;
				if (committed.failed())
					diagnostics::write(L"The original was retained at " + original.wstring() + L"\n");
			}
			return publication_error(committed);
		}

		// A copy or a move takes the file a name holds, and never one a link leads to.
		std::error_code unlinked_source(const std::filesystem::path& source)
		{
			const auto attributes = ::platform::file_attributes(desktop::file_path(source));
			if (!attributes.exists()) return desktop::attributes_error(attributes);
			return attributes.is_reparse ? std::make_error_code(std::errc::not_supported) : std::error_code{};
		}

		std::error_code prepare_destination(const std::filesystem::path& destination, const bool overwrite)
		{
			const auto destinationAttributes = ::platform::file_attributes(desktop::file_path(destination));
			if (destinationAttributes.exists() && !overwrite) return std::make_error_code(std::errc::file_exists);
			if (!destinationAttributes.exists() && !destinationAttributes.confirmed_missing())
				return desktop::attributes_error(destinationAttributes);
			const auto folder = destination.parent_path();
			if (!folder.empty())
			{
				const auto folderAttributes = ::platform::file_attributes(desktop::folder_path(folder));
				if (!folderAttributes.exists())
				{
					if (!folderAttributes.confirmed_missing()) return desktop::attributes_error(folderAttributes);
					if (const auto created = ::platform::create_folder(desktop::folder_path(folder)); created.failed())
						return desktop::operation_error(created);
				}
			}
			return {};
		}
	}

	std::error_code copy_file_to(const std::filesystem::path& source, const std::filesystem::path& destination,
	                             const bool overwrite, const std::function<bool()>& beforeCommit)
	{
		if (const auto prepared = prepare_destination(destination, overwrite)) return prepared;
		if (paths::equal(source, destination)) return std::make_error_code(std::errc::invalid_argument);
		const auto expected = overwrite ? snapshot_file(destination) : std::optional<FileSnapshot>{FileSnapshot{}};
		if (!expected) return std::make_error_code(std::errc::io_error);
		if (const auto refused = unlinked_source(source)) return refused;
		::platform::atomic_file_writer_options options;
		if (const auto refused = commit_options(*expected, beforeCommit, options)) return refused;
		options.copy_of = desktop::file_path(source);
		return publish(destination, options, {});
	}

	std::error_code move_file_to(const std::filesystem::path& source, const std::filesystem::path& destination,
	                             const bool overwrite, const std::function<bool()>& beforeCommit)
	{
		if (const auto prepared = prepare_destination(destination, overwrite)) return prepared;
		if (paths::equal(source, destination)) return std::make_error_code(std::errc::invalid_argument);
		const auto expected = overwrite ? snapshot_file(destination) : std::optional<FileSnapshot>{FileSnapshot{}};
		if (!expected) return std::make_error_code(std::errc::io_error);
		::platform::atomic_file_writer_options options;
		if (const auto refused = commit_options(*expected, beforeCommit, options)) return refused;
		// Pinned, the file moved is the one named here, whatever takes its name meanwhile; where another holds it open
		// without sharing delete access, the pin is refused, saying so.
		const auto pinned = ::platform::open_file_lock_result(desktop::file_path(source),
		                                                      ::platform::file_lock_mode::rename_delete);
		if (!pinned.success())
		{
			if (const auto refused = unlinked_source(source)) return refused;
			return publication_error(pinned.result);
		}
		if (const auto refused = unlinked_source(source)) return refused;
		return publication_error(::platform::move_file(pinned.file, desktop::file_path(destination), options));
	}

	namespace
	{
		struct NameDate
		{
			int year{};
			int month{};
			int day{};
			int hour{};
			int minute{};
			int second{};
			bool known{};
		};

		// EXIF DateTimeOriginal is "YYYY:MM:DD HH:MM:SS"; anything shorter is not trusted.
		NameDate parse_exif_date(const std::wstring& text)
		{
			NameDate result;
			if (text.size() < 19) return result;
			const auto number = [&text](const size_t offset, const size_t length)
			{
				int value = 0;
				for (size_t index = 0; index < length; ++index)
				{
					const wchar_t character = text[offset + index];
					if (character < L'0' || character > L'9') return -1;
					value = value * 10 + (character - L'0');
				}
				return value;
			};
			result.year = number(0, 4);
			result.month = number(5, 2);
			result.day = number(8, 2);
			result.hour = number(11, 2);
			result.minute = number(14, 2);
			result.second = number(17, 2);
			result.known = result.year > 0 && result.month > 0 && result.day > 0 && result.hour >= 0 &&
			               result.minute >= 0 && result.second >= 0;
			return result;
		}

		NameDate local_date(const std::filesystem::file_time_type time)
		{
			NameDate result;
			const auto utc = std::chrono::clock_cast<std::chrono::system_clock>(time);
			const auto local = std::chrono::current_zone()->to_local(utc);
			const auto days = std::chrono::floor<std::chrono::days>(local);
			const std::chrono::year_month_day date{days};
			const std::chrono::hh_mm_ss clock{std::chrono::floor<std::chrono::seconds>(local - days)};
			result.year = static_cast<int>(date.year());
			result.month = static_cast<int>(static_cast<unsigned>(date.month()));
			result.day = static_cast<int>(static_cast<unsigned>(date.day()));
			result.hour = static_cast<int>(clock.hours().count());
			result.minute = static_cast<int>(clock.minutes().count());
			result.second = static_cast<int>(clock.seconds().count());
			result.known = true;
			return result;
		}

		std::wstring wide(const std::string& utf8)
		{
			return desktop::wide(utf8);
		}

		// As EXIF writes a date, "YYYY:MM:DD HH:MM:SS", by the camera's clock whatever zone the file states, as
		// Diffractor shows it; as much of it as the file gives.
		std::wstring exif_text(const libfiles::date& d)
		{
			if (!d.valid()) return {};
			if (d.has_time)
				return std::format(L"{:04}:{:02}:{:02} {:02}:{:02}:{:02}", d.year, d.month, d.day, d.hour, d.minute,
				                   d.second);
			if (d.day != 0) return std::format(L"{:04}:{:02}:{:02}", d.year, d.month, d.day);
			if (d.month != 0) return std::format(L"{:04}:{:02}", d.year, d.month);
			return std::format(L"{:04}", d.year);
		}

		// The camera's clock time as seconds from 1970, read as if it were UTC: an order, not an instant.
		std::int64_t taken_seconds(const libfiles::date& d)
		{
			if (!d.valid()) return 0;
			const std::chrono::year_month_day day{std::chrono::year{d.year},
			                                      std::chrono::month{static_cast<unsigned>((std::max)(1, d.month))},
			                                      std::chrono::day{static_cast<unsigned>((std::max)(1, d.day))}};
			if (!day.ok()) return 0;
			const auto seconds = std::chrono::sys_days{day}.time_since_epoch() + std::chrono::hours{d.hour} +
			                     std::chrono::minutes{d.minute} + std::chrono::seconds{d.second};
			return std::chrono::duration_cast<std::chrono::seconds>(seconds).count();
		}

		// What libfiles reads of a photo's or a recording's own description of itself.
		void add_properties(Metadata& result, const libfiles::properties& properties)
		{
			const auto make = wide(properties.camera_make);
			const auto model = wide(properties.camera_model);
			result.cameraMake = make;
			result.cameraModel = model;
			result.camera = make.empty() ? model : model.empty() ? make : make + L" " + model;
			result.dateTaken = exif_text(properties.created);
			result.taken = taken_seconds(properties.created);

			// Under a second as 1/n, as a camera shows it, and otherwise in seconds.
			if (properties.exposure_time > 0.0 && properties.exposure_time < 1.0)
				result.exposure = std::format(L"1/{:.0f} s", 1.0 / properties.exposure_time);
			else if (properties.exposure_time >= 1.0)
				result.exposure = std::format(L"{:.1f} s", properties.exposure_time);
			if (properties.f_number > 0.0) result.aperture = std::format(L"f/{:.1f}", properties.f_number);
			if (properties.iso_speed > 0) result.iso = std::format(L"ISO {}", properties.iso_speed);
			if (properties.focal_length > 0.0) result.focalLength = std::format(L"{:.1f} mm", properties.focal_length);
			if (properties.focal_length_35mm > 0)
				result.focalLength35mm = std::format(L"{} mm", properties.focal_length_35mm);
			if (properties.orientation) result.orientation = *properties.orientation;

			result.title = wide(properties.title);
			result.rating = properties.rating;
			result.label = wide(properties.label);
			result.lens = wide(properties.lens);
			if (properties.location)
			{
				result.latitude = properties.location->latitude;
				result.longitude = properties.location->longitude;
			}
			result.city = wide(properties.city);
			result.state = wide(properties.state);
			result.country = wide(properties.country);
			result.place.clear();
			for (const auto* part : {&properties.city, &properties.state, &properties.country})
				if (!part->empty()) result.place += (result.place.empty() ? L"" : L", ") + wide(*part);
			for (const auto& keyword : properties.keywords) result.keywords.push_back(wide(keyword));
			for (const auto& person : properties.people)
				if (!person.empty()) result.people.push_back(wide(person));
			result.description = wide(properties.description);
			result.synopsis = wide(properties.synopsis);
			if (!properties.comments.empty()) result.comment = wide(properties.comments.front().text);
			result.artist = wide(properties.artist);
			result.albumArtist = wide(properties.album_artist);
			result.album = wide(properties.album);
			result.genre = wide(properties.genre);
			result.composer = wide(properties.composer);
			result.performer = wide(properties.performer);
			result.publisher = wide(properties.publisher);
			result.encoder = wide(properties.encoder);
			result.show = wide(properties.show);
			result.season = properties.season;
			result.episode = properties.episode;
			result.track = properties.track;
			result.disc = properties.disc;
			result.year = properties.year;
			result.copyrightNotice = wide(properties.copyright);
			for (const auto& creator : properties.creators)
				if (!creator.empty())
					result.copyrightCreator += (result.copyrightCreator.empty() ? L"" : L"; ") + wide(creator);
			result.copyrightCredit = wide(properties.credit);
			result.copyrightSource = wide(properties.source);
			result.copyrightUrl = wide(properties.copyright_url);
		}

		// Explorer reads Windows' own tags first, then the EXIF ones they stand in for, from the block the properties
		// are read from.
		void add_windows_text(Metadata& result, const libfiles::scan_result& scanned)
		{
			auto exif = scanned.tiff_metadata;
			if (!exif && !scanned.metadata.exif.empty()) exif = libfiles::read_exif(scanned.metadata.exif);
			if (!exif) return;

			result.windowsTitle = wide(exif->title);
			result.windowsComment = wide(exif->windows_comment.empty() ? exif->comment : exif->windows_comment);
			result.windowsSubject = wide(exif->windows_subject.empty() ? exif->description : exif->windows_subject);
		}

		// Windows breaks a line with a carriage return as well, and neither that nor the space around a text makes it
		// another.
		bool same_windows_text(std::wstring_view a, std::wstring_view b)
		{
			a = ::core::trim(a);
			b = ::core::trim(b);
			auto i = a.begin();
			auto j = b.begin();

			while (true)
			{
				while (i != a.end() && *i == L'\r') ++i;
				while (j != b.end() && *j == L'\r') ++j;
				if (i == a.end() || j == b.end()) return i == a.end() && j == b.end();
				if (*i != *j) return false;
				++i;
				++j;
			}
		}

		std::wstring month_name(const int month, const bool shortForm)
		{
			static constexpr std::array full{L"January",   L"February", L"March",    L"April",
			                                 L"May",       L"June",     L"July",     L"August",
			                                 L"September", L"October",  L"November", L"December"};
			static constexpr std::array abbr{L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
			                                 L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
			if (month < 1 || month > 12) return {};
			return shortForm ? abbr[static_cast<size_t>(month - 1)] : full[static_cast<size_t>(month - 1)];
		}

		std::wstring token_value(const std::wstring_view token, const Metadata& metadata,
		                         const std::filesystem::path& path, const NameDate& date)
		{
			const auto is = [token](const wchar_t* name)
			{
				return paths::iequals(token, name);
			};
			if (is(L"name") || is(L"file") || is(L"filename")) return path.stem().wstring();
			if (is(L"ext")) return paths::lowercase_extension(path);
			if (is(L"folder")) return path.parent_path().filename().wstring();
			if (is(L"camera")) return metadata.camera;
			if (is(L"camera.manufacturer")) return metadata.cameraMake;
			if (is(L"lens")) return metadata.lens;
			if (is(L"iso")) return metadata.iso;
			if (is(L"aperture")) return metadata.aperture;
			if (is(L"exposure")) return metadata.exposure;
			if (is(L"focal-length")) return metadata.focalLength;
			if (is(L"title")) return metadata.title;
			if (is(L"rating")) return metadata.rating ? std::to_wstring(*metadata.rating) : std::wstring{};
			if (is(L"label")) return metadata.label;
			if (is(L"description")) return metadata.description;
			if (is(L"comment")) return metadata.comment;
			if (is(L"synopsis")) return metadata.synopsis;
			if (is(L"place")) return metadata.city.empty() ? metadata.place : metadata.city;
			if (is(L"state")) return metadata.state;
			if (is(L"country")) return metadata.country;
			if (is(L"tags"))
			{
				std::wstring joined;
				for (const auto& kw : metadata.keywords) joined += (joined.empty() ? L"" : L" ") + kw;
				return joined;
			}
			if (is(L"artist")) return metadata.albumArtist.empty() ? metadata.artist : metadata.albumArtist;
			if (is(L"album.artist")) return metadata.albumArtist;
			if (is(L"album")) return metadata.album;
			if (is(L"genre")) return metadata.genre;
			if (is(L"composer")) return metadata.composer;
			if (is(L"performer")) return metadata.performer;
			if (is(L"publisher")) return metadata.publisher;
			if (is(L"encoder")) return metadata.encoder;
			if (is(L"show")) return metadata.show;
			if (is(L"season")) return metadata.season > 0 ? std::format(L"{:02}", metadata.season) : std::wstring{};
			if (is(L"episode")) return metadata.episode > 0 ? std::format(L"{:02}", metadata.episode) : std::wstring{};
			if (is(L"video.codec")) return metadata.videoCodec;
			if (is(L"audio.codec")) return metadata.audioCodec;
			if (is(L"pixel.format")) return metadata.pixelFormat;
			if (is(L"bitrate"))
				return metadata.bitrate > 0 ? wide(verbose::format_bitrate(metadata.bitrate)) : std::wstring{};
			if (is(L"copyright.creator")) return metadata.copyrightCreator;
			if (is(L"copyright.credit")) return metadata.copyrightCredit;
			if (is(L"copyright.notice")) return metadata.copyrightNotice;
			if (is(L"copyright.source")) return metadata.copyrightSource;
			if (is(L"copyright.url")) return metadata.copyrightUrl;
			if (!date.known) return {};
			if (is(L"created")) return std::format(L"{:04}-{:02}-{:02}", date.year, date.month, date.day);
			if (is(L"year")) return std::format(L"{:04}", date.year);
			if (is(L"month")) return std::format(L"{:02}", date.month);
			if (is(L"month.text")) return month_name(date.month, false);
			if (is(L"month.short")) return month_name(date.month, true);
			if (is(L"day")) return std::format(L"{:02}", date.day);
			if (is(L"time")) return std::format(L"{:02}{:02}{:02}", date.hour, date.minute, date.second);
			return {};
		}
	}

	std::wstring expand_tokens(const std::wstring_view templateText, const Metadata& metadata,
	                           const std::filesystem::path& path, const int sequence)
	{
		auto date = parse_exif_date(metadata.dateTaken);
		if (!date.known && metadata.hasModified) date = local_date(metadata.modified);

		std::wstring result;
		result.reserve(templateText.size() + 8);
		for (size_t index = 0; index < templateText.size();)
		{
			const wchar_t character = templateText[index];
			if (character == L'#')
			{
				size_t width = 0;
				while (index + width < templateText.size() && templateText[index + width] == L'#') ++width;
				result += std::format(L"{:0{}}", sequence, width);
				index += width;
				continue;
			}
			if (character == L'{')
			{
				const auto close = templateText.find(L'}', index + 1);
				if (close != std::wstring_view::npos)
				{
					result += token_value(templateText.substr(index + 1, close - index - 1), metadata, path, date);
					index = close + 1;
					continue;
				}
			}
			result.push_back(character);
			++index;
		}
		return result;
	}
	namespace
	{
		void apply_scanned_image_metadata(const libfiles::scan_result& scanned, Metadata& result)
		{
			imaging::detail::native_dimensions(scanned, result.width, result.height);
			result.hdr = scanned.hdr;
			result.gainMap = scanned.gain_map;
			result.animated = scanned.animated;
			result.bitDepth = scanned.picture.bit_depth;
			result.pixelFormat = wide(scanned.pixel_format);
			if (scanned.colour_transfer == 16) result.hdrTransfer = L"PQ";
			else if (scanned.colour_transfer == 18) result.hdrTransfer = L"HLG";
			if (scanned.orientation) result.orientation = *scanned.orientation;
			if (scanned.metadata.icc.empty()) return;

			if (const auto summary = libfiles::summarize_icc(scanned.metadata.icc))
			{
				if (!summary->name.empty()) result.colourProfile = wide(summary->name);
				else if (summary->primaries != "custom") result.colourProfile = wide(summary->primaries);
			}
			if (scanned.hdr)
			{
				result.colourMapping = L"HDR";
				return;
			}
			switch (libfiles::icc_srgb_mapping(scanned.metadata.icc))
			{
			case libfiles::srgb_mapping::mapped: result.colourMapping = L"mapped to sRGB"; break;
			case libfiles::srgb_mapping::srgb: result.colourMapping = L"sRGB"; break;
			case libfiles::srgb_mapping::unmapped:
			default: result.colourMapping = L"unmapped"; break;
			}
		}

		void apply_raw_metadata(const std::filesystem::path& path, Metadata& result)
		{
			const auto raw = libfiles::scan_raw(native_path(path), libfiles::scan_intent::index, nullptr);
			if (!raw.success) return;

			const bool swapped = raw.orientation >= 5 && raw.orientation <= 8;
			result.width = static_cast<int>(swapped ? raw.height : raw.width);
			result.height = static_cast<int>(swapped ? raw.width : raw.height);
			result.orientation = raw.orientation;
			result.pixelFormat = wide(raw.pixel_format);
			if (!raw.camera_make.empty()) result.cameraMake = wide(raw.camera_make);
			if (!raw.camera_model.empty()) result.cameraModel = wide(raw.camera_model);
			result.camera = result.cameraMake.empty()    ? result.cameraModel
			                : result.cameraModel.empty() ? result.cameraMake
			                                             : result.cameraMake + L" " + result.cameraModel;
			if (raw.iso_speed > 0) result.iso = std::format(L"ISO {}", raw.iso_speed);
			if (raw.f_number > 0.0f) result.aperture = std::format(L"f/{:.1f}", raw.f_number);
			if (raw.focal_length > 0.0f) result.focalLength = std::format(L"{:.1f} mm", raw.focal_length);
			if (raw.exposure_time > 0.0f && raw.exposure_time < 1.0f)
				result.exposure = std::format(L"1/{:.0f} s", 1.0 / raw.exposure_time);
			else if (raw.exposure_time >= 1.0f) result.exposure = std::format(L"{:.1f} s", raw.exposure_time);
			if (raw.gps)
			{
				result.latitude = raw.gps->latitude;
				result.longitude = raw.gps->longitude;
			}
			if (!raw.xmp.empty()) add_properties(result, libfiles::properties_from_xmp(raw.xmp));
		}

		void apply_media_stream_metadata(const std::filesystem::path& path, Metadata& result)
		{
			const auto input = imaging::open_file_stream(path);
			if (!input) return;
			try
			{
				libfiles::reader reader(*input);
				const auto media = libfiles::scan_media(reader);
				if (!media.success) return;
				if (media.bit_rate > 0) result.bitrate = static_cast<std::int64_t>(media.bit_rate);
				for (const auto& s : media.streams)
				{
					if (s.kind == libfiles::media_stream_kind::video && result.videoCodec.empty())
					{
						result.videoCodec = wide(s.codec);
						result.pixelFormat = wide(s.video.pixel_format());
						result.bitDepth = s.video.bit_depth;
						if (const auto hdrT = s.video.hdr_transfer(); !hdrT.empty())
						{
							result.hdr = true;
							result.hdrTransfer = wide(std::string(hdrT));
						}
					}
					else if (s.kind == libfiles::media_stream_kind::audio && result.audioCodec.empty())
					{
						result.audioCodec = wide(s.codec);
						result.audioSampleRate = static_cast<int>(s.audio.sample_rate);
						result.audioChannels = static_cast<int>(s.audio.channels);
						if (s.audio.bits_per_sample > 0)
							result.audioSampleType =
								std::format(L"{}bit{}", s.audio.bits_per_sample, s.audio.float_samples ? L" float" : L"");
					}
				}
			}
			catch (...)
			{
			}
		}
	}

	std::vector<WindowsDifference> windows_differences(const Metadata& metadata)
	{
		const std::tuple<std::string_view, std::string_view, const std::wstring&, const std::wstring&> candidates[] = {
			{"Windows title", "windows_title", metadata.windowsTitle, metadata.title},
			{"Windows subject", "windows_subject", metadata.windowsSubject, metadata.description},
			{"Windows comment", "windows_comment", metadata.windowsComment, metadata.comment},
		};

		std::vector<WindowsDifference> result;

		for (const auto& [name, id, windows, own] : candidates)
		{
			if (!::core::trim(std::wstring_view(windows)).empty() && !same_windows_text(windows, own))
				result.push_back({name, id, windows});
		}

		return result;
	}

	Metadata read_metadata(const std::filesystem::path& path)
	{
		Metadata result;
		std::error_code error;
		result.size = std::filesystem::file_size(native_path(path), error);
		result.hasSize = !error;
		error.clear();
		result.modified = std::filesystem::last_write_time(native_path(path), error);
		result.hasModified = !error;
		const auto kind = classify(path);
		const auto add_scan_properties = [&result](const libfiles::properties_result& read)
		{
			add_properties(result, read.values);
			if (!read && read.code != libfiles::error::unsupported)
				::core::log("file metadata", read.diagnostic);
		};
		const auto read_file_properties = [&]
		{
			const auto input = imaging::open_file_stream(path);
			if (!input)
			{
				::core::log("file metadata", "The file could not be opened");
				return;
			}
			libfiles::reader reader(*input);
			if (kind == ItemKind::image)
			{
				const auto scanned = libfiles::scan(reader);
				if (scanned.error_code != libfiles::error::unsupported)
				{
					apply_scanned_image_metadata(scanned, result);
					add_scan_properties(libfiles::read_properties(scanned));
					add_windows_text(result, scanned);
					return;
				}
				if (is_raw_extension(paths::lowercase_extension(path)))
				{
					apply_raw_metadata(path, result);
					return;
				}
			}
			add_scan_properties(libfiles::read_properties(reader));
		};
		if (media::is_media(kind))
		{
			const auto info = media::probe(path);
			result.duration = info.duration;
			result.hasDuration = info.hasDuration;
			result.videoWidth = info.width;
			result.videoHeight = info.height;
			result.frameRate = info.frameRate;
			result.codec = info.codec;
			result.mediaError = info.error;
			result.hasVideo = info.hasVideo;
			result.hasAudio = info.hasAudio;
			if (info.error.empty())
			{
				read_file_properties();
				apply_media_stream_metadata(path, result);
			}
			// A tune's probe is of the stream its render makes, which says nothing of the tune.
			if (retro::is_rendered(path)) retro::describe(path, result);
			return result;
		}
		read_file_properties();
		if (kind == ItemKind::image && result.width == 0)
			imaging::detail::platform_dimensions(path, result.width, result.height);
		return result;
	}
	std::wstring read_colour_profile(const std::filesystem::path& path)
	{
		if (classify(path) != ItemKind::image) return {};
		const auto profile = imaging::read_colour_profile(path);
		if (!profile) return {};

		// The name the profile gives itself, or failing that the gamut libfiles recognises in its colorants.
		if (!profile->name.empty()) return wide(profile->name);
		return profile->primaries == "custom" ? std::wstring{} : wide(profile->primaries);
	}
	bool read_dimensions(const std::filesystem::path& path, int& width, int& height)
	{
		if (classify(path) == ItemKind::video)
		{
			const auto info = media::probe(path);
			if (info.width <= 0 || info.height <= 0) return false;
			width = info.width;
			height = info.height;
			return true;
		}
		const auto ext = paths::lowercase_extension(path);
		if (is_modern_libfiles_image_extension(ext))
		{
			if (const auto input = imaging::open_file_stream(path))
			{
				libfiles::reader reader(*input);
				const auto scanned = libfiles::scan(reader);
				if (scanned.success && scanned.width > 0 && scanned.height > 0)
				{
					const auto ori = scanned.container_transform ? std::uint16_t{1}
					                                             : scanned.orientation.value_or(1);
					const bool swapped = ori >= 5 && ori <= 8;
					width = static_cast<int>(swapped ? scanned.height : scanned.width);
					height = static_cast<int>(swapped ? scanned.width : scanned.height);
					return true;
				}
			}
		}
		if (is_raw_extension(ext))
		{
			const auto raw = libfiles::scan_raw(native_path(path), libfiles::scan_intent::index, nullptr);
			if (raw.success && raw.width > 0 && raw.height > 0)
			{
				const bool swapped = raw.orientation >= 5 && raw.orientation <= 8;
				width = static_cast<int>(swapped ? raw.height : raw.width);
				height = static_cast<int>(swapped ? raw.width : raw.height);
				return true;
			}
		}
		return imaging::read_dimensions(path, width, height);
	}

	namespace
	{
		class DecodedImageSink final : public libfiles::image_sink
		{
		public:
			DecodedImage image;
			bool hasAlpha = false;
			std::stop_token stop;
			static constexpr std::uint64_t maxPixels = 16000ull * 16000ull;

			bool accept(const libfiles::frame_info& frame) override
			{
				if (stop.stop_requested()) return false;
				return frame.width > 0 && frame.height > 0 &&
				       static_cast<std::uint64_t>(frame.width) * frame.height <= maxPixels;
			}

			libfiles::pixel_buffer allocate(const libfiles::frame_info& frame) override
			{
				if (!accept(frame)) return {};
				if (frame.format != libfiles::pixel_format::bgrx8 && frame.format != libfiles::pixel_format::bgra8)
					return {};
				image.width = static_cast<int>(frame.width);
				image.height = static_cast<int>(frame.height);
				image.originalWidth = static_cast<int>(frame.source_width ? frame.source_width : frame.width);
				image.originalHeight = static_cast<int>(frame.source_height ? frame.source_height : frame.height);
				image.pixels.resize(static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height));
				hasAlpha = frame.format == libfiles::pixel_format::bgra8;
				return {reinterpret_cast<std::uint8_t*>(image.pixels.data()),
				        static_cast<std::size_t>(frame.width) * sizeof(std::uint32_t)};
			}

			bool cancelled() override { return stop.stop_requested(); }
		};

		DecodedImage decode_libfiles_still(const std::filesystem::path& path, const int width, const int height,
		                                   const bool thumbnail, const bool shown)
		{
			const auto stop = work::exit_token();
			const auto ext = paths::lowercase_extension(path);

			if (is_raw_extension(ext))
			{
				DecodedImageSink sink;
				sink.stop = stop;
				const auto raw = libfiles::load_raw(native_path(path), sink, thumbnail || width > 0);
				if (!raw.success) return {};
				if (!raw.jpeg.empty())
				{
					libfiles::memory_stream stream(raw.jpeg);
					libfiles::reader reader(stream);
					DecodedImageSink jpegSink;
					jpegSink.stop = stop;
					libfiles::decode_options options;
					if (width > 0 && height > 0)
					{
						options.target_width = static_cast<std::uint32_t>(width);
						options.target_height = static_cast<std::uint32_t>(height);
						options.fit_within_target = true;
					}
					options.map_to_srgb = shown;
					const auto decoded = libfiles::decode(reader, jpegSink, options);
					if (!decoded.success || jpegSink.image.pixels.empty()) return {};
					const auto ori = raw.orientation ? raw.orientation : decoded.frame.orientation;
					if (ori > 1) orient_upright(jpegSink.image, ori);
					return std::move(jpegSink.image);
				}
				if (!sink.image.pixels.empty())
				{
					if (!sink.hasAlpha)
						for (auto& px : sink.image.pixels) px |= 0xFF000000u;
					if (raw.orientation > 1) orient_upright(sink.image, raw.orientation);
					return std::move(sink.image);
				}
				return {};
			}

			const auto input = imaging::open_file_stream(path);
			if (!input) return {};
			libfiles::reader reader(*input);
			DecodedImageSink sink;
			sink.stop = stop;
			libfiles::decode_options options;
			if (width > 0 && height > 0)
			{
				options.target_width = static_cast<std::uint32_t>(width);
				options.target_height = static_cast<std::uint32_t>(height);
				options.fit_within_target = true;
			}
			options.map_to_srgb = shown;
			options.heif_thumbnail = thumbnail;
			auto decoded = libfiles::decode(reader, sink, options);
			if (!decoded.success && thumbnail)
			{
				// Fall back to primary image when no embedded HEIF thumbnail exists.
				options.heif_thumbnail = false;
				sink = {};
				sink.stop = stop;
				decoded = libfiles::decode(reader, sink, options);
			}
			if (!decoded.success || sink.image.pixels.empty()) return {};
			if (!sink.hasAlpha)
				for (auto& px : sink.image.pixels) px |= 0xFF000000u;
			if (!decoded.frame.transformed && decoded.frame.orientation > 1)
				orient_upright(sink.image, decoded.frame.orientation);
			return std::move(sink.image);
		}

		DecodedImage decode_photo(const std::filesystem::path& path, const int width, const int height,
		                          const bool thumbnail, const bool shown)
		{
			const auto ext = paths::lowercase_extension(path);
			if (is_modern_libfiles_image_extension(ext) || is_raw_extension(ext))
			{
				auto modern = decode_libfiles_still(path, width, height, thumbnail, shown);
				if (!modern.pixels.empty()) return modern;
			}
			imaging::DecodeOptions options;
			options.maximumWidth = width;
			options.maximumHeight = height;
			options.thumbnail = thumbnail;
			options.mapToSrgb = shown;
			options.stop = work::exit_token();
			auto result = imaging::decode(path, options);
			if (!result && result.error != imaging::ImageError::cancelled) diagnostics::write(result.message);
			return std::move(result.image);
		}
	}

	DecodedImage load_image(const std::filesystem::path& path)
	{
		return decode_photo(path, 0, 0, false, false);
	}
	DecodedImage load_image_for_area(const std::filesystem::path& path, int width, int height)
	{
		return decode_photo(path, width, height, false, false);
	}
	DecodedImage load_shown_image(const std::filesystem::path& path, const int width, const int height)
	{
		return decode_photo(path, width, height, false, true);
	}
	DecodedImage load_thumbnail(const std::filesystem::path& path, int width, int height)
	{
		if (classify(path) == ItemKind::video) return media::poster(path, width, height);
		return decode_photo(path, width, height, true, true);
	}

	std::wstring in_place_edit_block_reason(const std::filesystem::path& path, const ImageSaveFormat outputFormat)
	{
		constexpr auto unreadable = L"The original could not be checked for features the edited copy cannot preserve. "
									L"Use Save as to keep the original.";
		const auto input = imaging::open_file_stream(path);
		if (!input || input->size() < 16) return unreadable;

		try
		{
			libfiles::reader reader(*input);
			const auto format = libfiles::detect_image_format(reader.view(0, 16));
			using Format = libfiles::image_format;
			const auto expected = [outputFormat]
			{
				switch (outputFormat)
				{
				case ImageSaveFormat::jpeg: return Format::jpeg;
				case ImageSaveFormat::png: return Format::png;
				case ImageSaveFormat::tiff: return Format::tiff;
				case ImageSaveFormat::bmp: return Format::bmp;
				case ImageSaveFormat::webp: return Format::webp;
				case ImageSaveFormat::jxl: return Format::jxl;
				case ImageSaveFormat::avif: return Format::heif;
				}
				return Format::unknown;
			}();
			if (format != expected)
				return L"The original's format does not match its filename. Use Save as to keep the original.";

			if (format == Format::tiff)
			{
				const auto probe = ::platform::probe_image_file(desktop::file_path(path));
				if (!probe) return unreadable;
				if (probe->frame_count > 1)
					return L"Saving over this TIFF would discard additional pages. Use Save as to keep the original.";
			}
			const auto scan = libfiles::scan(reader);
			if (!scan.success) return unreadable;
			if (scan.animated)
				return L"Saving over this image would discard its animation. Use Save as to keep the original.";
			if (scan.hdr || scan.gain_map || scan.picture.bit_depth > 8)
				return L"Saving over this photo would discard HDR or higher bit depth. Use Save as to keep the original.";
		}
		catch (const libfiles::read_error&)
		{
			return unreadable;
		}
		return {};
	}

	namespace
	{
		bool has_transparent_pixels(const DecodedImage& image)
		{
			return std::ranges::any_of(image.pixels, [](const std::uint32_t px) { return (px >> 24) != 0xFFu; });
		}

		libfiles::metadata_blocks load_carry_metadata(const SaveOptions& options, const int width, const int height)
		{
			libfiles::metadata_blocks blocks;
			if (options.carry == CarryMetadata::none || options.metadataSource.empty()) return blocks;
			const auto input = imaging::open_file_stream(options.metadataSource);
			if (!input) return blocks;
			try
			{
				libfiles::reader reader(*input);
				auto scanned = libfiles::scan(reader);
				if (!scanned.success) return blocks;
				if (!scanned.metadata.icc.empty() && libfiles::icc_declares_rgb(scanned.metadata.icc))
					blocks.icc = std::move(scanned.metadata.icc);
				if (options.carry == CarryMetadata::all)
				{
					blocks.exif = std::move(scanned.metadata.exif);
					blocks.xmp = std::move(scanned.metadata.xmp);
					blocks.iptc = std::move(scanned.metadata.iptc);
					blocks.photoshop = std::move(scanned.metadata.photoshop);
					if (!blocks.exif.empty())
					{
						using libfiles::exif_directory;
						const libfiles::exif_number updates[] = {
							{exif_directory::primary, 0x0112, 1},
							{exif_directory::thumbnail, 0x0112, 1},
							{exif_directory::exif, 0xa002, static_cast<std::uint32_t>(width)},
							{exif_directory::exif, 0xa003, static_cast<std::uint32_t>(height)},
							{exif_directory::interoperability, 0x1001, static_cast<std::uint32_t>(width)},
							{exif_directory::interoperability, 0x1002, static_cast<std::uint32_t>(height)},
						};
						libfiles::set_exif_numbers(blocks.exif, updates);
					}
				}
			}
			catch (...)
			{
			}
			return blocks;
		}

		bool encode_modern(const DecodedImage& image, const ImageSaveFormat format, const SaveOptions& options,
		                   ::platform::atomic_file_writer& output)
		{
			if (image.width <= 0 || image.height <= 0 ||
			    static_cast<std::uint64_t>(image.width) * static_cast<std::uint64_t>(image.height) >
			        image.pixels.size())
				return false;
			libfiles::image_view view;
			view.pixels = reinterpret_cast<const std::uint8_t*>(image.pixels.data());
			view.width = static_cast<std::uint32_t>(image.width);
			view.height = static_cast<std::uint32_t>(image.height);
			view.stride = static_cast<std::size_t>(image.width) * sizeof(std::uint32_t);
			view.format = has_transparent_pixels(image) ? libfiles::pixel_format::bgra8 : libfiles::pixel_format::bgrx8;
			view.orientation = 1;

			const auto blocks = load_carry_metadata(options, image.width, image.height);
			libfiles::embedded_metadata meta(blocks);

			const auto encoded = [&]() -> libfiles::result<libfiles::encoded>
			{
				if (format == ImageSaveFormat::jxl)
				{
					libfiles::jxl_options jxl;
					jxl.quality = std::clamp(options.quality, 1, 100);
					jxl.lossless = options.lossless;
					return libfiles::encode_jxl(view, meta, jxl);
				}
				if (format == ImageSaveFormat::avif)
				{
					libfiles::avif_options avif;
					avif.quality = std::clamp(options.quality, 1, 100);
					avif.lossless = options.lossless;
					return libfiles::encode_avif(view, meta, avif);
				}
				libfiles::webp_options webp;
				webp.quality = std::clamp(options.quality, 1, 100);
				webp.lossless = options.lossless;
				webp.exact = options.lossless;
				return libfiles::encode_webp(view, meta, webp);
			}();
			if (!encoded)
			{
				diagnostics::write(desktop::wide(std::string(encoded.message())) + L"\n");
				return false;
			}
			return output.write(encoded->data).success();
		}

		imaging::ImageSaveFormat to_imaging_format(const ImageSaveFormat format)
		{
			switch (format)
			{
			case ImageSaveFormat::png: return imaging::ImageSaveFormat::png;
			case ImageSaveFormat::jpeg: return imaging::ImageSaveFormat::jpeg;
			case ImageSaveFormat::bmp: return imaging::ImageSaveFormat::bmp;
			case ImageSaveFormat::tiff: return imaging::ImageSaveFormat::tiff;
			case ImageSaveFormat::webp:
			default: return imaging::ImageSaveFormat::webp;
			}
		}
	}

	bool save_image(const DecodedImage& image, const std::filesystem::path& path, ImageSaveFormat format,
	                const SaveOptions& options, const bool overwrite, const std::function<bool()>& beforeCommit,
	                const std::optional<FileSnapshot>& expected, std::filesystem::path* originalLocation)
	{
		const auto reviewed = overwrite ? (expected ? expected : snapshot_file(path))
		                                : std::optional<FileSnapshot>{FileSnapshot{}};
		::platform::atomic_file_writer_options commit;
		if (path.empty() || !reviewed || commit_options(*reviewed, beforeCommit, commit)) return false;
		bool encoded = true;
		const auto error = publish(path, commit, [&](::platform::atomic_file_writer& output)
		{
			if (format == ImageSaveFormat::jxl || format == ImageSaveFormat::avif || format == ImageSaveFormat::webp)
			{
				encoded = encode_modern(image, format, options, output);
				return encoded;
			}
			const auto result = imaging::encode(image, to_imaging_format(format), options,
			                                    [&output](const auto bytes) { return output.write(bytes).success(); });
			for (const auto& warning : result.warnings) diagnostics::write(warning);
			if (!result) diagnostics::write(result.message);
			encoded = static_cast<bool>(result);
			return encoded;
		}, originalLocation);
		if (error && encoded && error != std::errc::file_exists && error != std::errc::operation_canceled)
			diagnostics::write(std::format(L"Could not save an image (error {}).\n", error.value()));
		return !error;
	}

	bool rotate_image_file(const std::filesystem::path& path, const bool clockwise, const bool keepBackup,
	                       std::wstring* errorOut)
	{
		const auto fail = [&](std::wstring message)
		{
			if (errorOut) *errorOut = std::move(message);
			return false;
		};
		const auto snapshot = snapshot_file(path);
		if (!snapshot || !snapshot->exists || snapshot->directory || snapshot->readOnly || snapshot->reparse)
			return fail(L"This file cannot be rotated in place.");

		const auto ext = paths::lowercase_extension(path);
		// Try lossless DCT turn for JPEG first.
		if (paths::iequals(ext, L".jpg") || paths::iequals(ext, L".jpeg"))
		{
			std::ifstream file(native_path(path), std::ios::binary);
			if (!file) return fail(L"The file could not be read.");
			const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
			file.close();
			libfiles::jpeg_transformer transformer;
			libfiles::jpeg_encoder encoder;
			libfiles::jpeg_transform_options options;
			options.transform = clockwise ? libfiles::jpeg_transform::rotate90 : libfiles::jpeg_transform::rotate270;
			options.policy = libfiles::jpeg_transform_policy::perfect;
			const auto turned = transformer.transform(bytes, encoder, options);
			if (!turned.data.empty())
			{
				::platform::atomic_file_writer_options commit;
				if (keepBackup)
				{
					if (commit_options(*snapshot, {}, commit)) return fail(L"Cannot replace this file.");
				}
				else
				{
					commit.commit = ::platform::atomic_commit::replace;
					commit.expected_destination = reviewed_attributes(*snapshot);
				}
				const auto err = publish(path, commit, [&](::platform::atomic_file_writer& out)
				{ return out.write(turned.data).success(); });
				if (err) return fail(L"Could not write the rotated JPEG.");
				return true;
			}
		}

		std::optional<ImageSaveFormat> fmt;
		if (paths::iequals(ext, L".jpg") || paths::iequals(ext, L".jpeg")) fmt = ImageSaveFormat::jpeg;
		else if (paths::iequals(ext, L".png")) fmt = ImageSaveFormat::png;
		else if (paths::iequals(ext, L".webp")) fmt = ImageSaveFormat::webp;
		else if (paths::iequals(ext, L".jxl")) fmt = ImageSaveFormat::jxl;
		else if (paths::iequals(ext, L".avif")) fmt = ImageSaveFormat::avif;
		if (!fmt) return fail(L"This file format cannot be rotated in place.");

		if (const auto blocked = in_place_edit_block_reason(path, *fmt); !blocked.empty()) return fail(blocked);

		auto image = load_image(path);
		if (image.width <= 0 || image.height <= 0) return fail(L"Could not decode the photo to rotate it.");
		DecodedImage rotated;
		rotated.width = rotated.originalWidth = image.height;
		rotated.height = rotated.originalHeight = image.width;
		rotated.pixels.resize(image.pixels.size());
		for (int y = 0; y < image.height; ++y)
		{
			for (int x = 0; x < image.width; ++x)
			{
				const int dx = clockwise ? (image.height - 1 - y) : y;
				const int dy = clockwise ? x : (image.width - 1 - x);
				rotated.pixels[static_cast<size_t>(dy) * rotated.width + dx] =
					image.pixels[static_cast<size_t>(y) * image.width + x];
			}
		}
		SaveOptions options;
		options.quality = 90;
		options.metadataSource = path;
		options.carry = CarryMetadata::all;
		if (!save_image(rotated, path, *fmt, options, true, {}, snapshot))
			return fail(L"Could not save the rotated photo.");
		return true;
	}

	std::uint32_t file_crc32c(const std::filesystem::path& path, const std::stop_token& stop)
	{
		std::ifstream file(native_path(path), std::ios::binary);
		if (!file) return 0;
		std::array<std::uint8_t, 65536> buffer{};
		std::uint32_t crc = 0;
		while (file)
		{
			if (stop.stop_requested()) return 0;
			file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
			const auto count = static_cast<size_t>(file.gcount());
			if (count == 0) break;
			crc = ::core::crc32c(crc, buffer.data(), count);
		}
		return crc;
	}

	std::error_code write_staged_file(const std::filesystem::path& path, const FileSnapshot& expected,
	                                 const std::function<bool(const StagedStream&)>& writer,
	                                 const std::function<bool()>& beforeCommit, std::filesystem::path* originalLocation)
	{
		if (!matches_snapshot(path, expected)) return std::make_error_code(std::errc::state_not_recoverable);
		::platform::atomic_file_writer_options commit;
		if (const auto refused = commit_options(expected, beforeCommit, commit)) return refused;
		return publish(path, commit, [&writer](::platform::atomic_file_writer& output)
		{
			const StagedStream stream{[&output]
			{
				const auto size = output.size();
				return size <= INT64_MAX ? static_cast<std::int64_t>(size) : std::int64_t{-1};
			}, [&output](const std::int64_t offset, const std::span<std::uint8_t> bytes)
			{ return offset >= 0 && output.read_at(static_cast<std::uint64_t>(offset), bytes).success(); },
			                          [&output](const std::int64_t offset, const std::span<const std::uint8_t> bytes)
			{ return offset >= 0 && output.write_at(static_cast<std::uint64_t>(offset), bytes).success(); }};
			return writer(stream);
		}, originalLocation);
	}

	Attributes read_attributes(const std::filesystem::path& path)
	{
		Attributes result;
		std::error_code error;
		const bool directory = std::filesystem::is_directory(native_path(path), error);
		const auto attributes = directory ? ::platform::file_attributes(desktop::folder_path(path))
		                                  : ::platform::file_attributes(desktop::file_path(path));
		if (!attributes.exists()) return result;
		result.known = true;
		result.hidden = attributes.is_hidden;
		result.directory = directory;
		result.reparse = attributes.is_reparse;
		return result;
	}

	std::wstring unique_suffix()
	{
		std::array<std::uint8_t, 16> bytes{};
		if (!::core::generate_random_bytes(bytes.data(), bytes.size())) return {};
		std::wstring result;
		for (const auto byte : bytes) result += std::format(L"{:02x}", byte);
		return result;
	}

	DecodedImage embedded_bitmap(const std::string_view name, bool* hasAlpha)
	{
		if (hasAlpha) *hasAlpha = false;
		const auto bytes = ::platform::embedded_resource_data(name);
		// BI_RGB leaves the high byte unused in ordinary BMPs. These embedded assets use it for straight alpha.
		const auto invalid = [name]
		{
			diagnostics::write(L"Invalid embedded bitmap: " + desktop::wide(name) + L"\n");
			return DecodedImage{};
		};
		// The BMP file and info headers, read as the little-endian fields they are.
		constexpr size_t fileHeader = 14;
		constexpr size_t infoHeader = 40;
		if (bytes.size() < fileHeader + infoHeader) return invalid();
		const auto u16 = [&bytes](const size_t at)
		{
			return static_cast<std::uint16_t>(bytes[at] | bytes[at + 1] << 8);
		};
		const auto u32 = [&bytes](const size_t at)
		{
			return static_cast<std::uint32_t>(bytes[at]) | static_cast<std::uint32_t>(bytes[at + 1]) << 8 |
			       static_cast<std::uint32_t>(bytes[at + 2]) << 16 | static_cast<std::uint32_t>(bytes[at + 3]) << 24;
		};
		const auto offset = u32(10);
		const auto width = static_cast<std::int32_t>(u32(18));
		const auto signedHeight = static_cast<std::int32_t>(u32(22));
		if (u16(0) != 0x4d42 || u32(14) != infoHeader || width <= 0 || signedHeight == 0 ||
		    signedHeight == (std::numeric_limits<std::int32_t>::min)() || u16(26) != 1 || u16(28) != 32 ||
		    u32(30) != 0 || offset < fileHeader + infoHeader || offset > bytes.size())
			return invalid();
		const int height = std::abs(signedHeight);
		const auto pixels = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height);
		if (pixels > (bytes.size() - offset) / sizeof(std::uint32_t)) return invalid();
		DecodedImage result;
		result.width = result.originalWidth = width;
		result.height = result.originalHeight = height;
		result.pixels.resize(static_cast<size_t>(pixels));
		const auto stride = static_cast<size_t>(width) * sizeof(std::uint32_t);
		for (int y = 0; y < height; ++y)
		{
			const int row = signedHeight < 0 ? y : height - y - 1;
			std::memcpy(result.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(width),
			            bytes.data() + offset + static_cast<size_t>(row) * stride, stride);
		}
		const bool alpha = std::ranges::any_of(result.pixels, [](const std::uint32_t p) { return (p >> 24) != 0xff; });
		if (hasAlpha) *hasAlpha = alpha;
		for (auto& pixel : result.pixels)
			if ((pixel >> 24) == 0) pixel = 0;
		return result;
	}
}