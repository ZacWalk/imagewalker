// ImageWalker by Zac Walker
// Implements main-window file dialogs, clipboard commands, and dropped-file UI handling.

#include "MainWindow.h"

#include "DesktopServices.h"
#include "Format.h"
#include "Paths.h"
#include "Retro.h"
#include "TaskRename.h"
#include "Theme.h"
#include "Undo.h"
#include "Work.h"

#include <libdesktop/core/fuzzy.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <span>
#include <format>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <system_error>

namespace iw
{
	namespace
	{
		constexpr uint32_t renameValue = 1;

		std::wstring widen_message(const std::string& text)
		{
			return desktop::wide(text);
		}

		// The items as the system names them, the folders among them apart from the files.
		struct Items
		{
			std::vector<core::file_path> files;
			std::vector<core::folder_path> folders;
		};

		Items items_of(const std::span<const std::filesystem::path> paths)
		{
			Items result;
			for (const auto& path : paths)
			{
				std::error_code error;
				if (std::filesystem::is_directory(std::filesystem::symlink_status(files::native_path(path), error)))
					result.folders.push_back(desktop::folder_path(path));
				else result.files.push_back(desktop::file_path(path));
			}
			return result;
		}

		std::vector<core::file_path> file_paths(const std::span<const std::filesystem::path> paths)
		{
			std::vector<core::file_path> result;
			result.reserve(paths.size());
			for (const auto& path : paths) result.push_back(desktop::file_path(path));
			return result;
		}

		// The items go to the Recycle Bin, or Linux's Trash, all of them or none: nothing that cannot go there is
		// deleted instead.
		bool recycle(const std::span<const std::filesystem::path> paths)
		{
			const auto items = items_of(paths);
			return ::platform::delete_items(items.files, items.folders, ::platform::delete_mode::recycle_only)
			    .success();
		}

		// Copies or moves the items into folder through the system, an item whose name is taken there given a new one.
		bool transfer(const std::span<const std::filesystem::path> paths, const std::filesystem::path& folder,
		              const bool move)
		{
			if (paths.empty() || folder.empty()) return false;
			const auto items = items_of(paths);
			return ::platform::move_or_copy(items.files, items.folders, desktop::folder_path(folder), move, false)
			    .success();
		}

		std::filesystem::path choose_folder(::ui::frame& owner, const std::wstring_view title,
		                                    const std::filesystem::path& initial = {})
		{
			auto chosen = desktop::folder_path(initial);
			if (!::platform::browse_for_folder(::ui::native_window(owner), chosen, desktop::utf8(title))) return {};
			return ::platform::to_stream_path(chosen);
		}

		::ui::command_ptr menu_command(std::string text, std::function<void()> invoke, const bool enabled = true,
		                               const icon_index icon = icon_index::none)
		{
			auto command = std::make_shared<::ui::command>();
			command->text = std::move(text);
			command->invoke = std::move(invoke);
			command->enable = enabled;
			command->icon = icon;
			return command;
		}

		// Up to 6 small thumbnails composited into one horizontal strip along the top of Copy/Move, Rename, and
		// Delete dialogs, matching Diffractor's title_control2. Reuses cached canvas thumbnails first to avoid
		// unnecessary disk I/O or video probing on the UI thread.
		std::vector<::platform::modal_preview> load_dialog_previews(const ImageCanvas& canvas,
		                                                            const std::span<const std::filesystem::path> paths)
		{
			std::vector<files::DecodedImage> thumbs;
			constexpr size_t maxPreviews = 6;
			constexpr int thumbH = 68;
			constexpr int maxThumbW = 92;
			constexpr int gap = 6;
			for (const auto& path : paths)
			{
				if (thumbs.size() >= maxPreviews) break;
				if (auto cached = canvas.cached_thumbnail(path))
				{
					thumbs.push_back(std::move(*cached));
					continue;
				}
				if (files::classify(path) != files::ItemKind::image) continue;
				auto decoded = files::load_thumbnail(path, maxThumbW, thumbH);
				if (decoded.width > 0 && decoded.height > 0 && !decoded.pixels.empty())
					thumbs.push_back(std::move(decoded));
			}
			if (thumbs.empty()) return {};

			struct Placed
			{
				int x{};
				int w{};
				int h{};
				const files::DecodedImage* src{};
			};
			std::vector<Placed> placed;
			int totalW = 0;
			int maxH = 0;
			for (const auto& img : thumbs)
			{
				const double scale = (std::min)(static_cast<double>(maxThumbW) / img.width,
				                                static_cast<double>(thumbH) / img.height);
				const int w = (std::max)(1, static_cast<int>(std::lround(img.width * scale)));
				const int h = (std::max)(1, static_cast<int>(std::lround(img.height * scale)));
				if (!placed.empty()) totalW += gap;
				placed.push_back({totalW, w, h, &img});
				totalW += w;
				maxH = (std::max)(maxH, h);
			}
			const auto bgColor = theme::packed(theme::color_of(theme::Role::window)) | 0xFF000000u;
			::platform::modal_preview strip;
			strip.width = totalW;
			strip.height = maxH;
			strip.bgra_pixels.assign(static_cast<size_t>(totalW) * static_cast<size_t>(maxH), bgColor);
			for (const auto& p : placed)
			{
				const int oy = (maxH - p.h) / 2;
				for (int y = 0; y < p.h; ++y)
				{
					const int sy = (std::min)(p.src->height - 1, y * p.src->height / p.h);
					for (int x = 0; x < p.w; ++x)
					{
						const int sx = (std::min)(p.src->width - 1, x * p.src->width / p.w);
						const std::uint32_t px =
							p.src->pixels[static_cast<size_t>(sy) * static_cast<size_t>(p.src->width) +
						                  static_cast<size_t>(sx)];
						strip.bgra_pixels[static_cast<size_t>(oy + y) * static_cast<size_t>(totalW) +
						                  static_cast<size_t>(p.x + x)] = px | 0xFF000000u;
					}
				}
			}
			return {std::move(strip)};
		}

		// A name's & is its own in a menu, not a mnemonic.
		std::string menu_text(const std::wstring_view label)
		{
			std::string result;
			for (const auto character : desktop::utf8(label))
			{
				if (character == '&') result += '&';
				result += character;
			}
			return result;
		}
	}

	void MainWindow::open_folder_picker()
	{
		if (fileOperationActive_) return;
		if (task_active())
		{
			show_error(L"Close the current task before opening another folder.", L"Open folder", frame());
			return;
		}
		if (const auto path = choose_folder(frame(), L"Open folder in ImageWalker", folder_); !path.empty())
			open_folder(path);
	}

	std::vector<std::filesystem::path> MainWindow::selected_paths() const
	{
		return canvas().selected_paths();
	}

	std::vector<::ui::command_ptr> MainWindow::file_menu()
	{
		CommandContext context = build_command_context();
		// The canvas context menu always targets the canvas selection, whatever holds focus.
		context.focus = FocusTarget::canvas;
		const bool any = !fileOperationActive_ && context.selectionCount > 0;
		const bool one = !fileOperationActive_ && context.selectionCount == 1;
		const bool pasteable = !fileOperationActive_ && context.hasFolder &&
		                       (context.clipboardHasFiles || context.clipboardHasImage);
		const auto guarded = [this](std::string text, std::function<void()> invoke, const bool enabled = true,
		                            const icon_index icon = icon_index::none)
		{
			return menu_command(std::move(text), scope_.guard(std::move(invoke)), enabled, icon);
		};

		// Cut, copy, paste, rename and delete side by side along the top, as Diffractor's menus have them. Copy copies
		// text selected in the panel while it has the keyboard.
		const bool textSelected = canvas().text_selected();
		auto row = std::make_shared<::ui::command>();
		row->buttons = {guarded("Cut", [this] { copy_selected(true); }, any, icon_index::cut),
		                guarded("&Copy", [this] { copy_selected(false); }, any || textSelected, icon_index::copy),
		                guarded("&Paste", [this] { paste_files(); }, pasteable, icon_index::paste),
		                guarded("&Rename", [this] { rename_selected(); }, one, icon_index::rename),
		                guarded("&Delete", [this] { delete_selected(); }, any, icon_index::del)};
		std::vector<::ui::command_ptr> items{row, nullptr};
		items.push_back(guarded("&Open", [this]
		{
			const int item = canvas().focused_index();
			if (item >= 0 && static_cast<size_t>(item) < files_.size())
				activate_item(files_[static_cast<size_t>(item)]);
		}, one, icon_index::open_folder));
		items.push_back(guarded("Open &with...", [this] { open_with_chooser(); }, any, icon_index::open_with));
		items.push_back(
			guarded("Copy &to folder...", [this] { copy_or_move_to_folder(false); }, any, icon_index::copy_to_folder));
		items.push_back(
			guarded("&Move to folder...", [this] { copy_or_move_to_folder(true); }, any, icon_index::move_to_folder));
		items.push_back(nullptr);
		const bool hasPhoto = one && files::classify(selected_paths().front()) == files::ItemKind::image;
		if (hasPhoto)
		{
			items.push_back(guarded("Rotate &left", [this] { rotate_photo(selected_paths().front(), false); }, true,
			                        icon_index::rotate_anticlockwise));
			items.push_back(guarded("Rotate &right", [this] { rotate_photo(selected_paths().front(), true); }, true,
			                        icon_index::rotate_clockwise));
		}
		{
			auto pin = guarded("&Pin item for comparison", [this]
			{
				if (!canvas().path().empty()) canvas().toggle_pin(canvas().path());
				else canvas().clear_pin();
				refresh_commands();
			}, !canvas().path().empty(), icon_index::pin);
			pin->checkable = true;
			pin->checked = !canvas().pinned_path().empty();
			items.push_back(std::move(pin));
		}
		if (canvas().display_form() == display::Form::comparison)
		{
			auto split = guarded("&Split compare", [this]
			{
				canvas().toggle_split_compare();
				refresh_commands();
			}, true, icon_index::compare);
			split->checkable = true;
			split->checked = canvas().split_compare();
			items.push_back(std::move(split));
		}
		{
			auto verbose = guarded("Verbose &metadata", [this]
			{
				verboseMetadata_ = !verboseMetadata_;
				canvas().set_verbose_metadata(verboseMetadata_);
				refresh_commands();
			}, true, icon_index::info);
			verbose->checkable = true;
			verbose->checked = verboseMetadata_;
			items.push_back(std::move(verbose));
		}
		if (has_transfer_report())
		{
			items.push_back(nullptr);
			items.push_back(guarded("Last copy or move &results...", [this] { show_transfer_report(); }));
		}
		if (fullscreen_)
		{
			items.push_back(nullptr);
			auto properties = guarded("File &properties", [this]
			{
				canvas().set_file_properties_visible(!canvas().file_properties_visible());
				refresh_commands();
			});
			properties->checkable = true;
			properties->checked = canvas().file_properties_visible();
			items.push_back(std::move(properties));
			auto thumbnails = guarded("&Thumbnail selector", [this]
			{
				canvas().set_thumbnail_selector_visible(!canvas().thumbnail_selector_visible());
				refresh_commands();
			});
			thumbnails->checkable = true;
			thumbnails->checked = canvas().thumbnail_selector_visible();
			items.push_back(std::move(thumbnails));
		}
		return items;
	}

	void MainWindow::rename_selected()
	try
	{
		if (fileOperationActive_) return;
		const auto paths = selected_paths();
		if (paths.empty()) return;
		if (paths.size() > 1)
		{
			open_rename_task();
			return;
		}
		::platform::modal_field name{
			.id = renameValue,
			.label = "&New name:",
			.spec =
				::platform::modal_text_field{
					.value = desktop::utf8(paths.front().filename().wstring()),
					// The name is selected and its extension left.
					.selection = std::pair<size_t, size_t>{0, desktop::utf8(paths.front().stem().wstring()).size()},
				},
		};
		::platform::modal_definition definition;
		definition.title = "Rename";
		definition.message = desktop::utf8(
			std::format(L"Enter a new name for {}.", paths.front().filename().wstring()));
		definition.previews = load_dialog_previews(canvas(), paths);
		definition.accept = "Rename";
		definition.fields.push_back(std::move(name));
		definition.validate =
			[](const std::map<uint32_t, ::platform::modal_value>& values) -> std::optional<std::string>
		{
			const auto found = values.find(renameValue);
			const auto* value = found == values.end() ? nullptr : std::get_if<std::string>(&found->second);
			const auto path = value ? desktop::path_from_utf8(*value) : std::filesystem::path{};
			return value && !path.empty() && !path.has_parent_path()
			           ? std::nullopt
			           : std::optional<std::string>("Enter a file name without a folder path.");
		};
		const auto values = show_form(std::move(definition));
		if (!values) return;
		const auto found = values->find(renameValue);
		if (found == values->end()) return;
		const auto* text = std::get_if<std::string>(&found->second);
		if (!text) return;
		const auto value = desktop::path_from_utf8(*text).wstring();
		const std::filesystem::path newName(value);
		const auto renamed = paths.front().parent_path() / newName;
		auto plan = rename::direct_plan(paths.front(), value);
		if (!plan.can_run())
		{
			show_error(plan.blockReason, L"Rename failed", frame());
			return;
		}
		if (!plan.count(tasks::RowState::ready)) return;
		canvas().stop_media();
		auto options = rename::run_options(plan);
		options.undoLabel = L"Rename";
		statusText_ = L"Securing originals and renaming...";
		show_status();
		bool processed = false;
		{
			const FileOperationGuard guard(*this);
			processed = work::run_waiting([&]
			{
				tasks::run_plan(plan, {}, options);
				return true;
			});
		}
		if (!processed || plan.count(tasks::RowState::success) != 1)
		{
			show_error(processed ? tasks::summarize_results(plan) : L"The rename could not start.", L"Rename failed",
			           frame());
			return;
		}
		if (!plan.completionError.empty()) show_error(plan.completionError, L"Rename recovery", frame());
		const bool displayed = canvas().path() == paths.front();
		open_folder(folder_, false);
		if (displayed) canvas().load(renamed);
	}
	catch (const std::exception& error)
	{
		show_error(widen_message(error.what()), L"Rename failed", frame());
	}

	void MainWindow::delete_selected()
	{
		if (fileOperationActive_) return;
		const auto paths = selected_paths();
		if (paths.empty()) return;
		const auto wastebasket = desktop::wide(::platform::wastebasket_name());
		const auto heading = paths.size() == 1
		                         ? std::format(L"Move {} to the {}?", paths.front().filename().wstring(), wastebasket)
		                         : std::format(L"Move {} selected items to the {}?", paths.size(), wastebasket);
		::platform::modal_definition dialog;
		dialog.title = desktop::utf8(wastebasket);
		dialog.message = desktop::utf8(heading +
		                               L"\n\nImageWalker will not permanently delete items that cannot be recycled.");
		dialog.previews = load_dialog_previews(canvas(), paths);
		dialog.accept = desktop::utf8(std::format(L"Move to {}", wastebasket));
		dialog.cancel = "Cancel";
		if (!show_form(std::move(dialog))) return;
		canvas().stop_media();
		if (!recycle(paths))
			show_error(std::format(L"Not every item could be moved to the {}. Check the folder and the {}.",
			                       wastebasket, wastebasket),
			           wastebasket, frame());
		open_folder(folder_, false);
	}

	void MainWindow::delete_path(const std::filesystem::path& path)
	{
		if (fileOperationActive_ || path.empty()) return;
		const auto wastebasket = desktop::wide(::platform::wastebasket_name());
		const std::array<std::filesystem::path, 1> one{path};
		::platform::modal_definition dialog;
		dialog.title = desktop::utf8(wastebasket);
		dialog.message = desktop::utf8(
			std::format(L"Move {} to the {}?\n\nImageWalker will not permanently delete items that cannot be recycled.",
		                path.filename().wstring(), wastebasket));
		dialog.previews = load_dialog_previews(canvas(), one);
		dialog.accept = desktop::utf8(std::format(L"Move to {}", wastebasket));
		dialog.cancel = "Cancel";
		if (!show_form(std::move(dialog))) return;
		if (canvas().is_pinned(path)) canvas().clear_pin();
		canvas().stop_media();
		if (!recycle(one))
			show_error(std::format(L"The item could not be moved to the {}.", wastebasket), wastebasket, frame());
		open_folder(folder_, false);
	}

	void MainWindow::rotate_photo(const std::filesystem::path& path, const bool clockwise)
	{
		if (fileOperationActive_ || path.empty()) return;
		canvas().stop_media();
		statusText_ = clockwise ? L"Rotating clockwise..." : L"Rotating counter-clockwise...";
		show_status();
		std::wstring errorText;
		bool ok = false;
		{
			const FileOperationGuard guard(*this);
			ok = work::run_waiting([&] { return files::rotate_image_file(path, clockwise, true, &errorText); });
		}
		if (!ok)
		{
			show_error(errorText.empty() ? L"The photo could not be rotated." : errorText, L"Rotate photo", frame());
			return;
		}
		canvas().invalidate_file(path);
		open_folder(folder_, false, true, path);
	}

	void MainWindow::copy_selected(const bool cut)
	{
		// While the panel's text has the keyboard, Copy copies what is selected in it, and Cut does nothing rather than
		// cut the file being shown.
		if (build_command_context().focus == FocusTarget::canvas && canvas().text_selected())
		{
			if (!cut) canvas().copy_text_selection();
			return;
		}
		const auto paths = selected_paths();
		if (paths.empty()) return;
		const auto items = items_of(paths);
		if (!::platform::set_clipboard(items.files, items.folders, {}, cut))
			show_error(L"The clipboard could not be set.", cut ? L"Cut" : L"Copy", frame());
	}

	void MainWindow::paste_files()
	{
		if (fileOperationActive_) return;
		const auto clipboard = ::platform::clipboard();
		if (!clipboard || folder_.empty()) return;
		if (clipboard->has_drop_files())
		{
			// What was cut moves and what was copied is copied, each to a name not taken.
			if (clipboard->drop_files(desktop::folder_path(folder_), ::platform::drop_effect::none).success())
				open_folder(folder_, false);
			else show_error(L"The clipboard's files could not be pasted here.", L"Paste failed", frame());
			return;
		}
		// A picture, as top-down BGRA: a PNG with the alpha it came with, or a bitmap, opaque.
		const auto bitmap = clipboard->has_bitmap() ? clipboard->capture_bitmap() : nullptr;
		const auto surface = bitmap ? bitmap->image() : nullptr;
		if (!surface) return;
		const auto size = surface->dimensions();
		if (size.cx <= 0 || size.cy <= 0) return;
		files::DecodedImage image;
		image.width = image.originalWidth = size.cx;
		image.height = image.originalHeight = size.cy;
		image.pixels.resize(static_cast<size_t>(size.cx) * static_cast<size_t>(size.cy));
		for (int y = 0; y < size.cy; ++y)
			std::memcpy(image.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(size.cx),
			            surface->pixels_line(y), static_cast<size_t>(size.cx) * sizeof(std::uint32_t));
		const auto path = files::next_image_path(folder_, pasteImageFormat_);
		if (!path.empty() && files::save_image(image, path, pasteImageFormat_, {}, false))
		{
			open_folder(folder_, false);
			open_image(path);
		}
		else show_error(L"The clipboard image could not be saved.", L"Paste failed", frame());
	}

	void MainWindow::import_dropped_files(const std::vector<std::filesystem::path>& paths)
	{
		if (fileOperationActive_) return;
		// A thumbnail dragged a little within its own view drops back on the folder it came from;
		// like Explorer, that is not a request to copy the files onto themselves.
		const auto imported = paths::outside_folder(paths, folder_);
		if (imported.empty()) return;
		if (task_active())
		{
			show_error(L"Close the current task before importing dropped files.", L"Import files", frame());
			return;
		}
		if (transfer(imported, folder_, false)) open_folder(folder_, false);
		else show_error(L"Not every dropped item could be copied here.", L"Import files", frame());
	}

	void MainWindow::transfer_dropped_files(std::vector<std::filesystem::path> paths,
	                                        const std::filesystem::path& folder, const bool move)
	{
		if (fileOperationActive_ || paths.empty() || folder.empty()) return;
		const auto title = move ? L"Move to folder" : L"Copy to folder";
		if (task_active())
		{
			show_error(L"Close the current task before moving or copying dropped files.", title, frame());
			return;
		}
		if (move) canvas().stop_media();
		if (!transfer(paths, folder, move))
			show_error(std::format(L"Not every item could be {} to {}.", move ? L"moved" : L"copied", folder.wstring()),
			           title, frame());
		open_folder(folder_, false);
	}

	namespace
	{
		struct FolderCandidate
		{
			std::filesystem::path path;
			std::string fullPath;
			std::string name;
			std::string parent;
			std::string badge;
			std::string section;
			icon_index icon{icon_index::folder};
			int groupRank{}; // lower = shown earlier in initial predictions (0=Recent, 1=Favorite, 2=Nearby, 3=Places, 4=Other)
			int weight{};
		};

		std::filesystem::path normalize_folder(const std::filesystem::path& path)
		{
			if (path.empty()) return {};
			auto normalized = path.lexically_normal();
			auto text = normalized.wstring();
			while (text.size() > 1 && (text.back() == L'\\' || text.back() == L'/') &&
			       !(text.size() == 3 && text[1] == L':'))
				text.pop_back();
			return std::filesystem::path(std::move(text));
		}

		FolderCandidate make_folder_candidate(const std::filesystem::path& rawPath, std::string badge,
		                                      std::string section, const icon_index icon, const int groupRank,
		                                      const int weight)
		{
			FolderCandidate c;
			c.path = normalize_folder(rawPath);
			c.fullPath = desktop::utf8(c.path.wstring());
			auto name = c.path.filename().wstring();
			if (name.empty()) name = c.path.root_name().wstring();
			if (name.empty()) name = c.path.wstring();
			c.name = desktop::utf8(name);
			if (const auto parent = parent_folder(c.path)) c.parent = desktop::utf8(parent->wstring());
			c.badge = std::move(badge);
			c.section = std::move(section);
			c.icon = icon;
			c.groupRank = groupRank;
			c.weight = weight;
			return c;
		}

		bool looks_like_path(const std::string_view text)
		{
			const auto trimmed = core::trim(text);
			if (trimmed.empty()) return false;
			if (core::is_path(trimmed)) return true;
			return trimmed.find('\\') != std::string_view::npos || trimmed.find('/') != std::string_view::npos ||
			       (trimmed.size() >= 2 && trimmed[1] == ':');
		}

		// Collects extra filesystem candidates off the UI thread: siblings of current folder, subfolders of user
		// places and top recents/favorites, and system drives.
		std::vector<FolderCandidate> scan_background_folders(const std::filesystem::path& currentFolder,
		                                                     const std::vector<std::filesystem::path>& placePaths,
		                                                     const std::vector<std::filesystem::path>& seedRoots)
		{
			std::vector<FolderCandidate> out;
			const auto stop = work::exit_token();
			if (stop.stop_requested()) return out;

			// Siblings of current folder (e.g., moving from 2026\Day1 to 2026\Day2).
			if (const auto parent = parent_folder(currentFolder))
			{
				if (const auto siblings = folders::list_subfolders(*parent, stop))
				{
					size_t count = 0;
					for (const auto& sib : *siblings)
					{
						if (paths::equal(sib.path, currentFolder)) continue;
						out.push_back(
							make_folder_candidate(sib.path, "Sibling", "Nearby", icon_index::folder, 2, 7600));
						if (++count >= 64) break;
					}
				}
			}

			// Immediate subfolders of top recents and favorites so typing a child name matches immediately.
			std::vector<std::filesystem::path> scanned;
			const auto already_scanned = [&scanned](const std::filesystem::path& p)
			{
				return std::ranges::any_of(scanned, [&p](const auto& s) { return paths::equal(s, p); });
			};
			for (const auto& root : seedRoots)
			{
				if (stop.stop_requested()) break;
				if (root.empty() || already_scanned(root)) continue;
				scanned.push_back(root);
				if (const auto children = folders::list_subfolders(root, stop))
				{
					size_t count = 0;
					for (const auto& child : *children)
					{
						out.push_back(make_folder_candidate(child.path, {}, "Other", icon_index::folder, 4, 4600));
						if (++count >= 48) break;
					}
				}
			}

			// Immediate subfolders of user places (matching Diffractor's read_destination_places).
			for (const auto& place : placePaths)
			{
				if (stop.stop_requested()) break;
				if (place.empty() || already_scanned(place)) continue;
				scanned.push_back(place);
				if (const auto children = folders::list_subfolders(place, stop))
				{
					size_t count = 0;
					for (const auto& child : *children)
					{
						out.push_back(make_folder_candidate(child.path, {}, "Places", icon_index::folder, 4, 4000));
						if (++count >= 48) break;
					}
				}
			}

			// Drives / filesystem roots.
			if (!stop.stop_requested())
			{
				for (const auto& root : folders::folder_roots())
					out.push_back(make_folder_candidate(root.path, "Drive", "Drives", icon_index::hard_drive, 4, 2400));
			}

			return out;
		}

		// Live child/sibling folders for a typed filesystem path.
		std::vector<FolderCandidate> scan_path_children(const std::string& rawQuery)
		{
			std::vector<FolderCandidate> out;
			const auto trimmed = std::string(core::trim(rawQuery));
			if (trimmed.empty()) return out;
			const auto stop = work::exit_token();
			if (stop.stop_requested()) return out;

			const auto typedPath = desktop::path_from_utf8(trimmed);
			std::vector<std::filesystem::path> toList;
			const bool endsSep = trimmed.back() == '\\' || trimmed.back() == '/';
			std::error_code ec;
			if (std::filesystem::is_directory(files::native_path(typedPath), ec) && !ec) toList.push_back(typedPath);
			if (!endsSep)
			{
				if (const auto parent = parent_folder(typedPath))
				{
					ec.clear();
					if (std::filesystem::is_directory(files::native_path(*parent), ec) && !ec)
						toList.push_back(*parent);
				}
			}

			for (const auto& dir : toList)
			{
				if (stop.stop_requested()) break;
				if (const auto children = folders::list_subfolders(dir, stop))
				{
					size_t count = 0;
					for (const auto& child : *children)
					{
						out.push_back(make_folder_candidate(child.path, {}, "Folder", icon_index::folder, 4, 3200));
						if (++count >= 128) break;
					}
				}
			}
			return out;
		}

		::ui::search_dialog_results rank_folder_candidates(const std::string& rawQuery, const bool initial,
		                                                   const bool move, const std::filesystem::path& currentFolder,
		                                                   const std::vector<FolderCandidate>& base,
		                                                   const std::vector<FolderCandidate>& extra,
		                                                   const std::vector<FolderCandidate>& live,
		                                                   std::string& topPathOut)
		{
			topPathOut.clear();
			struct Merged
			{
				FolderCandidate info;
				int score{};
				core::fuzzy::item_spans spans;
			};

			// Deduplicate by normalized path, preserving highest-priority badge/icon and summing relevance weight.
			std::vector<FolderCandidate> unique;
			unique.reserve(base.size() + extra.size() + live.size());
			const auto merge_list = [&](const std::vector<FolderCandidate>& list)
			{
				for (const auto& c : list)
				{
					if (c.path.empty()) continue;
					const auto found = std::ranges::find_if(unique, [&c](const FolderCandidate& existing)
					{ return paths::equal(existing.path, c.path); });
					if (found == unique.end())
					{
						unique.push_back(c);
					}
					else
					{
						if (c.groupRank < found->groupRank)
						{
							found->groupRank = c.groupRank;
							found->badge = c.badge;
							found->section = c.section;
							found->icon = c.icon;
						}
						found->weight = (std::max)(found->weight, c.weight) + (std::min)(found->weight, c.weight) / 4;
					}
				}
			};
			merge_list(base);
			merge_list(extra);
			merge_list(live);

			const auto trimmed = std::string(core::trim(rawQuery));
			const bool showInitial = initial || trimmed.empty();

			std::vector<Merged> ranked;
			ranked.reserve(unique.size());

			if (showInitial)
			{
				for (const auto& c : unique)
				{
					// Avoid cluttering top suggestions with the exact folder the user is already viewing.
					if (!currentFolder.empty() && paths::equal(c.path, currentFolder)) continue;
					// Initial list focuses on the high-signal groups (Recent, Favorites, Nearby, Places, Drives).
					if (c.groupRank >= 4 && c.badge.empty()) continue;
					ranked.push_back({c, c.weight, {}});
				}
				std::ranges::sort(ranked, [](const Merged& a, const Merged& b)
				{
					if (a.info.groupRank != b.info.groupRank) return a.info.groupRank < b.info.groupRank;
					if (a.score != b.score) return a.score > b.score;
					return core::icmp(a.info.fullPath, b.info.fullPath) < 0;
				});
				if (ranked.size() > 28) ranked.resize(28);
			}
			else
			{
				const bool pathQuery = looks_like_path(trimmed);
				const auto query = core::fuzzy::prepare(trimmed);
				core::fuzzy::scratch scratch;
				constexpr char sep = std::filesystem::path::preferred_separator == L'\\' ? '\\' : '/';

				std::string typedParent;
				std::string typedLeaf;
				bool endsSep = false;
				if (pathQuery)
				{
					endsSep = trimmed.back() == '\\' || trimmed.back() == '/';
					const auto lastSlash = trimmed.find_last_of("\\/");
					if (lastSlash != std::string::npos)
					{
						typedParent = trimmed.substr(0, lastSlash == 0 ? 1 : lastSlash);
						if (typedParent.size() == 2 && typedParent[1] == ':') typedParent.push_back(sep);
						typedLeaf = trimmed.substr(lastSlash + 1);
					}
				}
				const auto leafQuery = !typedLeaf.empty() ? core::fuzzy::prepare(typedLeaf) : core::fuzzy::query{};

				for (const auto& c : unique)
				{
					core::fuzzy::item_spans spans;
					int matchScore = 0;

					if (pathQuery)
					{
						const bool startsPath = core::fuzzy::starts_with_folded(c.fullPath, trimmed);
						const bool directChildOfTyped = endsSep &&
						                                core::fuzzy::starts_with_folded(c.parent, typedParent) &&
						                                c.parent.size() <= typedParent.size() + 1;
						const bool inTypedParent = !typedParent.empty() &&
						                           core::fuzzy::starts_with_folded(c.parent, typedParent) &&
						                           c.parent.size() <= typedParent.size() + 1;

						if (directChildOfTyped)
						{
							matchScore = (1 << 22);
						}
						else if (inTypedParent && !leafQuery.empty())
						{
							const auto leafScore = core::fuzzy::score_item(leafQuery, c.name, {}, scratch, &spans, sep);
							if (leafScore > 0) matchScore = (1 << 21) + leafScore;
						}
						else if (startsPath)
						{
							matchScore = (1 << 20);
							if (c.fullPath.size() == trimmed.size()) matchScore += (1 << 19);
							// Highlight matched prefix inside parent/name cleanly.
							if (trimmed.size() <= c.parent.size())
								spans.description.push_back({0, static_cast<uint32_t>(trimmed.size())});
							else
							{
								if (!c.parent.empty())
									spans.description.push_back({0, static_cast<uint32_t>(c.parent.size())});
								const auto parentPrefix = c.parent.empty() ? size_t{0} : c.parent.size() + 1;
								if (trimmed.size() > parentPrefix)
								{
									const auto leafLen = (std::min)(c.name.size(), trimmed.size() - parentPrefix);
									if (leafLen > 0) spans.label.push_back({0, static_cast<uint32_t>(leafLen)});
								}
							}
						}
						else
						{
							matchScore = core::fuzzy::score_item(query, c.name, c.parent, scratch, &spans, sep);
						}
					}
					else
					{
						// Match every word either cleanly in the folder's own name (substring or fuzzy) or as a
						// contiguous substring in the parent path, avoiding noisy scattered-letter matches across
						// unrelated ancestor directories.
						bool allMatched = !query.terms.empty();
						int totalScore = 0;
						std::vector<uint32_t> labelPositions;
						std::vector<uint32_t> parentPositions;
						for (const auto& term : query.terms)
						{
							if (const auto sub = core::ifind(c.name, term.text); sub != std::string_view::npos)
							{
								const bool wordStart = sub == 0 ||
								                       !std::isalnum(static_cast<unsigned char>(c.name[sub - 1]));
								totalScore += sub == 0 ? core::fuzzy::label_prefix_score
								                       : (wordStart ? core::fuzzy::label_score + 4096
								                                    : core::fuzzy::label_score);
								for (size_t k = 0; k < term.text.size(); ++k)
									labelPositions.push_back(static_cast<uint32_t>(sub + k));
								continue;
							}
							if (const auto subParent = core::ifind(c.parent, term.text);
							    subParent != std::string_view::npos)
							{
								totalScore += 2048;
								for (size_t k = 0; k < term.text.size(); ++k)
									parentPositions.push_back(static_cast<uint32_t>(subParent + k));
								continue;
							}
							std::vector<uint32_t> fuzzyPos;
							const int nameFuzzy = core::fuzzy::score(c.name, term, scratch, &fuzzyPos);
							if (nameFuzzy > 0)
							{
								totalScore += nameFuzzy;
								labelPositions.insert(labelPositions.end(), fuzzyPos.begin(), fuzzyPos.end());
								continue;
							}
							allMatched = false;
							break;
						}
						if (allMatched && totalScore > 0)
						{
							std::ranges::sort(labelPositions);
							labelPositions.erase(std::ranges::unique(labelPositions).begin(), labelPositions.end());
							std::ranges::sort(parentPositions);
							parentPositions.erase(std::ranges::unique(parentPositions).begin(), parentPositions.end());
							core::fuzzy::to_spans(labelPositions, spans.label);
							core::fuzzy::to_spans(parentPositions, spans.description);
							matchScore = totalScore;
							if (core::icmp(c.name, trimmed) == 0) matchScore += (1 << 20);
							else if (core::fuzzy::starts_with_folded(c.name, trimmed)) matchScore += (1 << 18);
						}
					}

					if (matchScore <= 0) continue;
					ranked.push_back({c, matchScore + c.weight * 4, std::move(spans)});
				}

				std::ranges::sort(ranked, [](const Merged& a, const Merged& b)
				{
					if (a.score != b.score) return a.score > b.score;
					if (a.info.fullPath.size() != b.info.fullPath.size())
						return a.info.fullPath.size() < b.info.fullPath.size();
					return core::icmp(a.info.fullPath, b.info.fullPath) < 0;
				});
				if (ranked.size() > 32) ranked.resize(32);
			}

			::ui::search_dialog_results out;
			out.items.reserve(ranked.size());
			for (auto& entry : ranked)
			{
				::ui::search_dialog_item item;
				item.icon = entry.info.icon;
				item.text = entry.info.name;
				item.text_spans = std::move(entry.spans.label);
				item.description = entry.info.parent;
				item.description_spans = std::move(entry.spans.description);
				item.detail = entry.info.badge;
				if (showInitial) item.section = entry.info.section;
				item.edit_text = entry.info.fullPath;
				item.value = entry.info.fullPath;
				out.items.push_back(std::move(item));
			}

			if (!out.items.empty())
			{
				topPathOut = out.items.front().value;
				// Highlight the Enter target whenever the user typed a search term (not a literal path) or an exact
				// match to an existing folder, without overriding an incomplete/new custom path the user is typing.
				if (!showInitial)
				{
					const bool pathQuery = looks_like_path(trimmed);
					const auto typedPath = desktop::path_from_utf8(trimmed).lexically_normal();
					if (!pathQuery || paths::equal(desktop::path_from_utf8(topPathOut), typedPath)) out.selected = 0;
				}
			}
			else if (!trimmed.empty())
			{
				const auto typedPath = desktop::path_from_utf8(trimmed);
				out.message = typedPath.is_absolute()
				                  ? std::format("No existing matching folder — press {} to create {}",
				                                move ? "Move" : "Copy", trimmed)
				                  : "No matching folders. Type a full path or choose Browse.";
			}
			else
			{
				out.message = "Type a folder name or path, or choose Browse.";
			}
			return out;
		}

		using TransferStamp = files::FileSnapshot;

		struct TransferPart
		{
			std::filesystem::path source;
			std::filesystem::path destination;
			TransferStamp sourceStamp;
			TransferStamp destinationStamp;
		};

		struct TransferRow
		{
			std::filesystem::path source;
			std::filesystem::path destination;
			std::vector<std::filesystem::path> sidecars;
			std::vector<std::filesystem::path> selected;
			std::vector<TransferPart> parts;
		};

		struct TransferPathLess
		{
			bool operator()(const std::filesystem::path& left, const std::filesystem::path& right) const
			{
				return paths::compare_native(left.native(), right.native()) < 0;
			}
		};

		using TransferParents = std::map<std::filesystem::path, TransferStamp, TransferPathLess>;

		struct TransferReport
		{
			// The window it was made in, while that window is there.
			::ui::frame_id owner = 0;
			std::wstring title;
			std::wstring summary;
			std::vector<std::wstring> results;
		};

		std::vector<TransferReport> transferReports;

		TransferStamp transfer_stamp(const std::filesystem::path& path, std::error_code& error)
		{
			error.clear();
			const auto native = files::native_path(path);
			const auto status = std::filesystem::symlink_status(native, error);
			if (error == std::errc::no_such_file_or_directory || status.type() == std::filesystem::file_type::not_found)
			{
				error.clear();
				return {};
			}
			if (error) return {};
			const auto attributes = files::read_attributes(path);
			if (!attributes.known || attributes.reparse ||
			    (!std::filesystem::is_directory(status) && !std::filesystem::is_regular_file(status)))
			{
				error = std::make_error_code(std::errc::operation_not_supported);
				return {};
			}
			const auto stamp = files::snapshot_file(path);
			if (!stamp || !stamp->exists)
			{
				error = std::make_error_code(std::errc::io_error);
				return {};
			}
			return *stamp;
		}

		std::error_code transfer_parent_check(std::filesystem::path path)
		{
			while (!path.empty())
			{
				std::error_code error;
				const auto stamp = transfer_stamp(path, error);
				if (error) return error;
				if (stamp.exists && !stamp.directory) return std::make_error_code(std::errc::not_a_directory);
				const auto parent = path.parent_path();
				if (parent == path) break;
				path = parent;
			}
			return {};
		}

		bool remember_transfer_parents(std::filesystem::path path, TransferParents& parents)
		{
			while (!path.empty())
			{
				std::error_code error;
				const auto stamp = transfer_stamp(path, error);
				if (error || (stamp.exists && !stamp.directory)) return false;
				parents.try_emplace(path, stamp);
				const auto parent = path.parent_path();
				if (parent == path) break;
				path = parent;
			}
			return true;
		}

		bool transfer_parents_unchanged(const TransferParents& parents, const bool allowContentChanges)
		{
			for (const auto& [path, expected] : parents)
			{
				std::error_code error;
				auto current = transfer_stamp(path, error);
				if (error) return false;
				if (allowContentChanges)
				{
					current.modified = expected.modified;
					current.size = expected.size;
				}
				if (current != expected) return false;
			}
			return true;
		}

		bool transfer_parent_chain_unchanged(std::filesystem::path path, const TransferParents& parents)
		{
			while (!path.empty())
			{
				const auto expected = parents.find(path);
				if (expected == parents.end()) return false;
				std::error_code error;
				auto current = transfer_stamp(path, error);
				if (error) return false;
				// Our own file writes change directory timestamps, but never its identity.
				current.modified = expected->second.modified;
				current.size = expected->second.size;
				if (current != expected->second) return false;
				const auto parent = path.parent_path();
				if (parent == path) break;
				path = parent;
			}
			return true;
		}

		bool qualified_transfer_folder(const std::filesystem::path& path)
		{
			if (!path.is_absolute() || path.native().find(L'\0') != std::wstring::npos) return false;
			for (const auto& component : path.relative_path())
				if (!component.empty() && component != L"." && component != L".." &&
				    paths::validate_file_name(component.wstring()) != paths::NameProblem::none)
					return false;
			return true;
		}

		std::filesystem::path transfer_companion_target(const std::filesystem::path& source,
		                                                const std::filesystem::path& sidecar,
		                                                const std::filesystem::path& destination)
		{
			const auto name = sidecar.filename().wstring();
			const auto primaryName = source.filename().wstring();
			const bool fullName = name.size() > primaryName.size() &&
			                      paths::iequals(name.substr(0, primaryName.size()), primaryName) &&
			                      name[primaryName.size()] == L'.';
			return destination.parent_path() /
			       ((fullName ? destination.filename().wstring() : destination.stem().wstring()) +
			        sidecar.extension().wstring());
		}

		std::error_code collect_transfer_parts(TransferRow& row, const bool move)
		{
			std::vector<std::filesystem::path> pending{row.source};
			pending.insert(pending.end(), row.sidecars.begin(), row.sidecars.end());
			while (!pending.empty())
			{
				const auto source = pending.back();
				pending.pop_back();
				std::error_code error;
				const auto stamp = transfer_stamp(source, error);
				if (error) return error;
				if (!stamp.exists) return std::make_error_code(std::errc::no_such_file_or_directory);
				if (move && stamp.readOnly && !stamp.directory)
					return std::make_error_code(std::errc::permission_denied);
				if (error) return error;
				row.parts.push_back({source, {}, stamp, {}});
				if (!stamp.directory) continue;
				std::filesystem::directory_iterator iterator(files::native_path(source), error), end;
				while (!error && iterator != end)
				{
					pending.push_back(source / iterator->path().filename());
					iterator.increment(error);
				}
				if (error) return error;
			}
			std::ranges::stable_sort(row.parts, [](const TransferPart& left, const TransferPart& right)
			{ return left.sourceStamp.directory && !right.sourceStamp.directory; });
			return {};
		}

		void set_transfer_destinations(TransferRow& row, const std::filesystem::path& destination)
		{
			row.destination = destination;
			for (auto& part : row.parts)
			{
				if (paths::equal(part.source, row.source)) part.destination = destination;
				else if (paths::contains(row.source, part.source))
					part.destination = destination / part.source.lexically_relative(row.source);
				else part.destination = transfer_companion_target(row.source, part.source, destination);
			}
		}

		bool path_in(const std::vector<std::filesystem::path>& pathsToCheck, const std::filesystem::path& path)
		{
			return std::ranges::any_of(pathsToCheck, [&path](const auto& value) { return paths::equal(value, path); });
		}

		std::vector<std::filesystem::path> open_with_selection(std::vector<std::filesystem::path> selected,
		                                                       const std::filesystem::path& focused,
		                                                       std::wstring& failure,
		                                                       const bool requireSameType = false)
		{
			if (selected.empty())
			{
				failure = L"Select a file first.";
				return {};
			}
			const auto extension = paths::lowercase_extension(selected.front());
			for (const auto& path : selected)
			{
				std::error_code error;
				if (!path.is_absolute() || !std::filesystem::is_regular_file(files::native_path(path), error) ||
				    error || (requireSameType && !paths::iequals(paths::lowercase_extension(path), extension)))
				{
					failure = requireSameType ? L"Select local files of one type for a registered application."
					                          : L"Select local files to open with an application or configured tool.";
					return {};
				}
			}
			const auto focus = std::ranges::find_if(selected, [&focused](const auto& path)
			{ return paths::equal(path, focused); });
			if (focus != selected.end()) std::rotate(selected.begin(), focus, focus + 1);
			return selected;
		}

		std::string open_with_key(const std::wstring_view identity)
		{
			std::uint64_t hash = 14695981039346656037ull;
			for (const auto character : identity)
			{
				hash ^= static_cast<std::uint64_t>(towlower(character));
				hash *= 1099511628211ull;
			}
			return "entry-" + std::to_string(hash);
		}

		// How often an Open with entry was chosen, which ranks it.
		int open_with_uses(const std::string_view key)
		{
			return ::platform::settings()->get("OpenWith", key, 0);
		}

		void record_open_with_use(const std::string_view key)
		{
			const auto count = (std::max)(0, open_with_uses(key));
			::platform::settings()->write("OpenWith", key,
			                              count == (std::numeric_limits<int>::max)() ? count : count + 1);
		}

		bool launch_configured_tool(const tools::InstalledTool& tool,
		                            const std::vector<std::filesystem::path>& selected)
		{
			if (selected.empty()) return false;
			std::error_code error;
			const auto attributes = files::read_attributes(tool.executable);
			const auto items = tools::accepts_multiple_items(tool)
			                       ? std::span<const std::filesystem::path>(selected)
			                       : std::span<const std::filesystem::path>(selected.data(), 1);
			// Each argument goes to the tool as it is, so nothing is quoted; Windows' command line still has its limit.
			std::vector<std::string> arguments;
			auto length = tool.executable.native().size() + 3;
			for (const auto& argument : tools::build_arguments(tool, items))
			{
				length += argument.size() + 3;
				arguments.push_back(desktop::utf8(argument));
			}
			// A linked program is taken as discovery found it - the alternatives system's, Snap's.
			return tool.executable.is_absolute() && attributes.known &&
			       std::filesystem::is_regular_file(files::native_path(tool.executable), error) && !error &&
			       std::ranges::all_of(items, [&error](const auto& item)
			{ return std::filesystem::is_regular_file(files::native_path(item), error) && !error; }) &&
			       tools::declaration_is_usable({tool.executable.filename().wstring(), tool.invoke}) &&
			       length < 32767 && ::platform::launch(desktop::file_path(tool.executable), arguments);
		}
	}

	bool MainWindow::has_transfer_report() const
	{
		return std::ranges::any_of(transferReports,
		                           [this](const TransferReport& report) { return report.owner == frame().id(); });
	}

	void MainWindow::show_transfer_report() const
	{
		const auto report = std::ranges::find_if(transferReports, [this](const TransferReport& value)
		{ return value.owner == frame().id(); });
		if (report == transferReports.end()) return;
		::platform::modal_choice_field resultListSpec;
		for (size_t index = 0; index < report->results.size(); ++index)
			resultListSpec.choices.emplace_back(desktop::utf8(report->results[index]),
			                                    static_cast<std::int64_t>(index));
		::platform::modal_definition dialog;
		dialog.title = desktop::utf8(report->title + L" results");
		dialog.message = desktop::utf8(report->summary);
		dialog.fields.push_back({.id = 1, .label = "&Per-item results:", .spec = std::move(resultListSpec)});
		dialog.accept = "Close";
		dialog.cancel.clear();
		show_form(std::move(dialog));
	}

	void MainWindow::copy_or_move_to_folder(const bool move)
	try
	{
		if (fileOperationActive_) return;
		const std::wstring title = move ? L"Move to folder" : L"Copy to folder";
		if (task_active())
		{
			show_error(L"Close the current task before transferring items.", title, frame());
			return;
		}
		auto selected = selected_paths();
		const int previousFocus = canvas().focused_index();
		const auto sourceFolder = folder_;
		if (selected.empty())
		{
			show_error(L"Select the items to transfer first.", title, frame());
			return;
		}
		for (auto& path : selected)
		{
			path = path.lexically_normal();
			if (const auto error = transfer_parent_check(path.parent_path()))
			{
				show_error(path.wstring() + L": " + widen_message(error.message()), title, frame());
				return;
			}
		}
		std::vector<TransferRow> rows;
		TransferParents sourceParents;
		std::vector<std::filesystem::path> companions;
		for (const auto& path : selected)
		{
			std::error_code error;
			const auto stamp = transfer_stamp(path, error);
			if (!path.is_absolute() || error || !stamp.exists || transfer_parent_check(path.parent_path()))
			{
				show_error(path.filename().wstring() + L" cannot be transferred. Nothing was changed.", title, frame());
				return;
			}
			if (!remember_transfer_parents(path.parent_path(), sourceParents))
			{
				show_error(L"A source folder could not be inspected. Nothing was changed.", title, frame());
				return;
			}
			for (const auto& other : selected)
				if (stamp.directory && paths::contains(path, other))
				{
					show_error(L"Select a folder or its contents, not both. Nothing was changed.", title, frame());
					return;
				}
			if (stamp.directory) continue;
			for (const auto& companion : files::sidecar_paths(path))
			{
				if (path_in(companions, companion))
				{
					show_error(L"Two selected files share a sidecar. Transfer them separately.", title, frame());
					return;
				}
				companions.push_back(companion);
			}
		}
		std::uintmax_t totalSize = 0;
		for (const auto& path : selected)
		{
			if (path_in(companions, path)) continue;
			TransferRow row;
			row.source = path;
			row.selected.push_back(path);
			std::error_code statusError;
			if (!std::filesystem::is_directory(files::native_path(path), statusError))
				row.sidecars = files::sidecar_paths(path);
			for (const auto& sidecar : row.sidecars)
				if (path_in(selected, sidecar)) row.selected.push_back(sidecar);
			if (const auto error = collect_transfer_parts(row, move))
			{
				show_error(path.filename().wstring() + L": " + widen_message(error.message()) +
				               L". Nothing was changed.",
				           title, frame());
				return;
			}
			for (const auto& part : row.parts)
			{
				if (!part.sourceStamp.directory)
					totalSize += (std::min)(static_cast<std::uintmax_t>(part.sourceStamp.size),
					                        (std::numeric_limits<std::uintmax_t>::max)() - totalSize);
				else sourceParents.try_emplace(part.source, part.sourceStamp);
			}
			rows.push_back(std::move(row));
		}

		// Build immediate in-memory folder predictions: recents, favorites, current subfolders, parent, navigation
		// history, expanded tree rows, and user places.
		std::vector<FolderCandidate> baseCandidates;
		std::vector<std::filesystem::path> placePaths;
		std::vector<std::filesystem::path> seedRoots;
		for (size_t i = 0; i < recentTransferFolders_.size(); ++i)
		{
			const int bonus = (std::max)(0, 20 - static_cast<int>(i)) * 200;
			baseCandidates.push_back(make_folder_candidate(recentTransferFolders_[i], "Recent", "Recent",
			                                               icon_index::folder, 0, 10000 + bonus));
			if (i < 6) seedRoots.push_back(recentTransferFolders_[i]);
		}
		for (const auto& shortcut : shortcuts_)
		{
			if (is_place_folder(shortcut)) continue;
			baseCandidates.push_back(
				make_folder_candidate(shortcut, "Favorite", "Favorites", icon_index::star_filled, 1, 9000));
			if (seedRoots.size() < 12) seedRoots.push_back(shortcut);
		}
		for (const auto& item : collection_.visible_items())
		{
			if (item.kind != files::ItemKind::folder) continue;
			baseCandidates.push_back(
				make_folder_candidate(item.path, "Subfolder", "Nearby", icon_index::folder, 2, 8200));
		}
		if (const auto parent = parent_folder(folder_))
			baseCandidates.push_back(make_folder_candidate(*parent, "Parent", "Nearby", icon_index::folder, 2, 7000));
		{
			const auto& visited = history_.entries();
			int rank = 0;
			for (auto it = visited.rbegin(); it != visited.rend() && rank < 16; ++it, ++rank)
			{
				if (paths::equal(*it, folder_)) continue;
				baseCandidates.push_back(
					make_folder_candidate(*it, "Visited", "Recent", icon_index::folder, 0, 6400 - rank * 120));
			}
		}
		for (const auto& row : folder_tree().view().model().rows())
		{
			if (!row.folder) continue;
			baseCandidates.push_back(
				make_folder_candidate(row.folder->path, row.folder->drive ? "Drive" : "", "Other",
			                          row.folder->drive ? icon_index::hard_drive : icon_index::folder, 4, 3400));
		}
		for (const auto& place : places_)
		{
			placePaths.push_back(place.path);
			baseCandidates.push_back(make_folder_candidate(place.path, "Place", "Places", icon_index::folder, 3, 5400));
		}
		{
			const auto local = ::platform::local_folders();
			const std::array<::core::folder_path, 5> extraPlaces{::platform::known_path(::platform::known_folder::home),
			                                                     local.onedrive_pictures, local.onedrive_video,
			                                                     local.onedrive_music, local.dropbox_photos};
			for (const auto& p : extraPlaces)
			{
				if (p.is_empty()) continue;
				const auto fsPath = ::platform::to_stream_path(p);
				placePaths.push_back(fsPath);
				baseCandidates.push_back(make_folder_candidate(fsPath, "Place", "Places", icon_index::folder, 3, 5000));
			}
		}

		struct FolderSearchState
		{
			std::mutex mutex;
			std::vector<FolderCandidate> base;
			std::vector<FolderCandidate> extra;
			bool extraLoaded{};
			bool extraStarted{};
			// UI-thread only
			std::string topMatch;
			std::string lastQueryText;
			bool lastQueryInitial{true};
			std::string liveQueryText;
			std::vector<FolderCandidate> live;
			std::function<void(::ui::search_dialog_results)> lastDeliver;
			::ui::search_dialog_query lastQuery;
		};
		auto searchState = std::make_shared<FolderSearchState>();
		searchState->base = std::move(baseCandidates);

		const std::filesystem::path seededFolder = !recentTransferFolders_.empty()
		                                               ? recentTransferFolders_.front()
		                                               : std::filesystem::path(lastTransferFolder_);
		const std::string seeded = desktop::utf8(seededFolder.wstring());

		::ui::search_dialog_definition definition;
		definition.title = desktop::utf8(title);
		definition.icon = move ? icon_index::move_to_folder : icon_index::copy_to_folder;
		definition.message = desktop::utf8(std::format(L"{} will be {} to a folder ({}).",
		                                               selected.size() == 1 ? selected.front().filename().wstring()
		                                                                    : std::format(L"{} items", selected.size()),
		                                               move ? L"moved" : L"copied", format::size(totalSize)));
		definition.previews = load_dialog_previews(canvas(), selected);
		definition.initial_text = seeded;
		definition.placeholder = "Type a folder name or path...";
		definition.select_all_initial = true;
		definition.auto_select_first = false;
		definition.select_updates_edit = true;
		definition.click_accepts = false;
		definition.show_browse_button = true;
		definition.browse_icon = icon_index::folder;
		definition.browse_tooltip = "Browse for folder...";
		definition.on_browse = [this](::ui::frame& dialog, const std::string_view current)
		{
			const auto start = !current.empty() ? desktop::path_from_utf8(current) : folder_;
			const auto chosen = choose_folder(dialog, L"Choose the destination folder", start);
			return chosen.empty() ? std::string{} : desktop::utf8(chosen.wstring());
		};
		definition.checkbox_label = "&Open the destination folder afterwards";
		definition.checkbox_value = openDestinationAfterTransfer_;
		definition.accept = move ? "Move" : "Copy";
		definition.cancel = "Cancel";
		definition.width = 640;
		definition.rows_shown = 14;
		definition.on_tab = [searchState](const std::string_view /*text*/,
		                                  const ::ui::search_dialog_item* chosen) -> std::optional<std::string>
		{
			std::string target = chosen ? chosen->edit_text : searchState->topMatch;
			if (target.empty()) return std::nullopt;
			constexpr char sep = std::filesystem::path::preferred_separator == L'\\' ? '\\' : '/';
			if (target.back() != '\\' && target.back() != '/') target.push_back(sep);
			return target;
		};
		definition.search = [searchState, move, currentFolder = folder_, placePaths = std::move(placePaths),
		                     seedRoots = std::move(seedRoots)](const ::ui::search_dialog_query& query,
		                                                       std::function<void(::ui::search_dialog_results)> deliver)
		{
			searchState->lastQueryText = query.text;
			searchState->lastQueryInitial = query.initial;
			searchState->lastQuery = query;
			searchState->lastDeliver = deliver;
			if (searchState->liveQueryText != query.text)
			{
				searchState->liveQueryText.clear();
				searchState->live.clear();
			}

			std::vector<FolderCandidate> extraSnapshot;
			bool needBackgroundScan = false;
			{
				const std::lock_guard lock(searchState->mutex);
				extraSnapshot = searchState->extra;
				if (!searchState->extraStarted)
				{
					searchState->extraStarted = true;
					needBackgroundScan = true;
				}
			}

			// Immediate zero-latency delivery from in-memory snapshot.
			auto immediate = rank_folder_candidates(query.text, query.initial, move, currentFolder, searchState->base,
			                                        extraSnapshot, searchState->live, searchState->topMatch);
			deliver(std::move(immediate));

			if (needBackgroundScan)
			{
				work::queue(work::Queue::shell, [searchState, move, currentFolder, placePaths, seedRoots]
				{
					auto scanned = scan_background_folders(currentFolder, placePaths, seedRoots);
					{
						const std::lock_guard lock(searchState->mutex);
						searchState->extra = std::move(scanned);
						searchState->extraLoaded = true;
					}
					::platform::run_ui([searchState, move, currentFolder]
					{
						if (!searchState->lastDeliver || searchState->lastQuery.overtaken()) return;
						std::vector<FolderCandidate> extraCopy;
						{
							const std::lock_guard lock(searchState->mutex);
							extraCopy = searchState->extra;
						}
						const auto& liveForQuery = searchState->liveQueryText == searchState->lastQueryText
						                               ? searchState->live
						                               : std::vector<FolderCandidate>{};
						auto refreshed = rank_folder_candidates(searchState->lastQueryText,
						                                        searchState->lastQueryInitial, move, currentFolder,
						                                        searchState->base, extraCopy, liveForQuery,
						                                        searchState->topMatch);
						searchState->lastDeliver(std::move(refreshed));
					});
				});
			}

			if (!query.initial && looks_like_path(query.text))
			{
				work::queue(work::Queue::shell,
				            [searchState, move, currentFolder, query, deliver = std::move(deliver)]() mutable
				{
					if (query.overtaken()) return;
					auto live = scan_path_children(query.text);
					if (query.overtaken() || live.empty()) return;
					::platform::run_ui([searchState, move, currentFolder, query, deliver = std::move(deliver),
					                    live = std::move(live)]() mutable
					{
						if (query.overtaken()) return;
						searchState->liveQueryText = query.text;
						searchState->live = std::move(live);
						std::vector<FolderCandidate> extraCopy;
						{
							const std::lock_guard lock(searchState->mutex);
							extraCopy = searchState->extra;
						}
						auto refreshed = rank_folder_candidates(query.text, false, move, currentFolder,
						                                        searchState->base, extraCopy, searchState->live,
						                                        searchState->topMatch);
						deliver(std::move(refreshed));
					});
				});
			}
		};
		const auto resolve_destination = [searchState](const std::string_view text,
		                                               const ::ui::search_dialog_item* chosen) -> std::filesystem::path
		{
			if (chosen && !chosen->value.empty()) return desktop::path_from_utf8(chosen->value).lexically_normal();
			auto typed = desktop::path_from_utf8(core::trim(text)).lexically_normal();
			if (qualified_transfer_folder(typed)) return typed;
			if (!searchState->topMatch.empty())
				return desktop::path_from_utf8(searchState->topMatch).lexically_normal();
			return {};
		};
		definition.validate =
			[resolve_destination](const std::string_view text,
		                          const ::ui::search_dialog_item* chosen) -> std::optional<std::string>
		{
			const auto resolved = resolve_destination(text, chosen);
			return qualified_transfer_folder(resolved)
			           ? std::nullopt
			           : std::optional<std::string>(
							 "Enter a full destination folder path or choose a matching folder.");
		};

		const auto picked = ::ui::show_search_dialog(frame(), std::move(definition));
		searchState->lastDeliver = {};
		if (!picked) return;
		openDestinationAfterTransfer_ = picked->checkbox_value;
		const auto destination = resolve_destination(picked->text, picked->selected ? &*picked->selected : nullptr);
		if (!qualified_transfer_folder(destination))
		{
			show_error(L"Enter a full destination folder path.", title, frame());
			return;
		}
		if (const auto error = transfer_parent_check(destination))
		{
			show_error(L"The destination is not a usable folder: " + widen_message(error.message()), title, frame());
			return;
		}
		for (const auto& row : rows)
		{
			std::error_code error;
			const auto sourceIdentity = std::filesystem::weakly_canonical(files::native_path(row.source), error);
			if (error)
			{
				show_error(widen_message(error.message()), title, frame());
				return;
			}
			const auto destinationIdentity = std::filesystem::weakly_canonical(files::native_path(destination), error);
			if (error)
			{
				show_error(widen_message(error.message()), title, frame());
				return;
			}
			if (std::filesystem::is_directory(files::native_path(row.source), error) &&
			    (paths::equal(sourceIdentity, destinationIdentity) ||
			     paths::contains(sourceIdentity, destinationIdentity)))
			{
				show_error(L"A folder cannot be transferred into itself or one of its children.", title, frame());
				return;
			}
		}

		// The survey runs before the folder is created, so cancelling here leaves nothing behind.
		TransferParents destinationParents;
		if (!remember_transfer_parents(destination, destinationParents))
		{
			show_error(L"The destination folder could not be inspected. Nothing was changed.", title, frame());
			return;
		}
		std::vector<std::filesystem::path> collisions;
		std::set<std::filesystem::path, TransferPathLess> claimed;
		for (auto& row : rows)
		{
			set_transfer_destinations(row, destination / row.source.filename());
			std::filesystem::path collision;
			std::vector<std::filesystem::path> nonDirectoryTargets;
			for (auto& part : row.parts)
			{
				std::error_code error;
				if (std::ranges::any_of(nonDirectoryTargets,
				                        [&part](const auto& path) { return paths::contains(path, part.destination); }))
					part.destinationStamp = {};
				else part.destinationStamp = transfer_stamp(part.destination, error);
				if (error)
				{
					show_error(part.destination.wstring() + L": " + widen_message(error.message()), title, frame());
					return;
				}
				if (part.sourceStamp.directory && part.destinationStamp.exists && !part.destinationStamp.directory)
					nonDirectoryTargets.push_back(part.destination);
				if (collision.empty() && (part.destinationStamp.exists || claimed.contains(part.destination)))
					collision = part.destination;
				claimed.insert(part.destination);
			}
			if (!collision.empty()) collisions.push_back(collision);
		}

		bool replaceExisting = false;
		if (!collisions.empty())
		{
			bool canReplace = true;
			std::set<std::filesystem::path, TransferPathLess> sourceSet;
			for (const auto& row : rows)
				for (const auto& part : row.parts) sourceSet.insert(part.source);
			std::set<std::filesystem::path, TransferPathLess> seenTargets;
			for (const auto& row : rows)
				for (const auto& part : row.parts)
				{
					std::error_code sameError;
					if (part.sourceStamp.directory || part.destinationStamp.directory ||
					    seenTargets.contains(part.destination) || sourceSet.contains(part.destination) ||
					    (part.destinationStamp.exists &&
					     std::filesystem::equivalent(files::native_path(part.source),
					                                 files::native_path(part.destination), sameError)))
						canReplace = false;
					seenTargets.insert(part.destination);
				}

			const auto heading = collisions.size() == 1
			                         ? std::format(L"{} already exists in the destination.",
			                                       collisions.front().filename().wstring())
			                         : std::format(L"{} items already exist in the destination.", collisions.size());
			std::vector<std::pair<int, std::wstring>> buttons{{1, L"Auto-rename"}};
			if (canReplace) buttons.emplace_back(2, L"Replace");
			buttons.emplace_back(3, L"Cancel");
			const int chosen = ask(
				title, heading,
				canReplace ? L"Auto-rename gives incoming files new names and keeps what is there. Replace "
							 L"overwrites the existing files (recoverable with Undo)."
						   : L"Use new names for the incoming files and keep everything already in the destination.",
				buttons, 1, true);
			if (chosen != 1 && !(canReplace && chosen == 2)) return;
			replaceExisting = canReplace && chosen == 2;
		}

		claimed.clear();
		std::set<std::filesystem::path, TransferPathLess> sources;
		for (const auto& row : rows)
			for (const auto& part : row.parts) sources.insert(part.source);
		for (auto& row : rows)
		{
			if (!replaceExisting)
			{
				const auto target = files::unique_destination(row.destination,
				                                              [&](const std::filesystem::path& candidate)
				{
					if (claimed.contains(candidate)) return true;
					for (const auto& sidecar : row.sidecars)
					{
						const auto companion = transfer_companion_target(row.source, sidecar, candidate);
						std::error_code error;
						if (transfer_stamp(companion, error).exists || error || claimed.contains(companion))
							return true;
					}
					return false;
				});
				if (target.empty())
				{
					show_error(L"No free name is available for " + row.source.filename().wstring(), title, frame());
					return;
				}
				set_transfer_destinations(row, target);
				for (auto& part : row.parts) part.destinationStamp = {};
			}
			std::error_code identityError;
			const auto targetIdentity = std::filesystem::weakly_canonical(files::native_path(row.destination),
			                                                              identityError);
			if (identityError)
			{
				show_error(widen_message(identityError.message()), title, frame());
				return;
			}
			for (const auto& source : rows)
			{
				const auto sourceIdentity = std::filesystem::weakly_canonical(files::native_path(source.source),
				                                                              identityError);
				if (identityError)
				{
					show_error(widen_message(identityError.message()), title, frame());
					return;
				}
				if (paths::equal(targetIdentity, sourceIdentity) || paths::contains(targetIdentity, sourceIdentity))
				{
					show_error(L"A destination contains a selected source. Choose Auto-rename or another folder.",
					           title, frame());
					return;
				}
			}
			for (const auto& part : row.parts)
			{
				if (claimed.contains(part.destination))
				{
					show_error(L"Two selected items have the same destination. Choose Auto-rename.", title, frame());
					return;
				}
				if (part.destinationStamp.exists && part.destinationStamp.directory != part.sourceStamp.directory)
				{
					show_error(L"A file and folder have the same destination name. Choose Auto-rename.", title,
					           frame());
					return;
				}
				std::error_code sameError;
				if (sources.contains(part.destination) ||
				    (part.destinationStamp.exists &&
				     std::filesystem::equivalent(files::native_path(part.source), files::native_path(part.destination),
				                                 sameError)))
				{
					show_error(L"A destination is one of the selected source items. Choose Auto-rename.", title,
					           frame());
					return;
				}
				claimed.insert(part.destination);
			}
		}

		size_t succeeded = 0;
		std::wstring firstFailure;
		std::vector<std::wstring> results;
		std::vector<std::filesystem::path> transferred;
		std::wstring preparationFailure;
		if (move) canvas().stop_media();
		statusText_ = move ? L"Moving files..." : L"Copying files...";
		show_status();
		bool processed = false;
		{
			const FileOperationGuard guard(*this);
			processed = work::run_waiting([&]
			{
				// Recheck the reviewed paths before creating anything.
				if (!transfer_parents_unchanged(sourceParents, true) ||
				    !transfer_parents_unchanged(destinationParents, true))
				{
					preparationFailure = L"A source or destination folder changed. Review the transfer again.";
					return false;
				}
				for (const auto& row : rows)
				{
					std::error_code typeError;
					if (!std::filesystem::is_directory(files::native_path(row.source), typeError))
					{
						const auto companionsNow = files::sidecar_paths(row.source);
						if (companionsNow.size() != row.sidecars.size() ||
						    !std::ranges::all_of(row.sidecars, [&companionsNow](const auto& path)
						{ return path_in(companionsNow, path); }))
						{
							preparationFailure = L"The sidecar set changed. Review the transfer again: " +
							                     row.source.wstring();
							return false;
						}
					}
					for (const auto& part : row.parts)
					{
						std::error_code error;
						const auto source = transfer_stamp(part.source, error);
						if (error || source != part.sourceStamp)
						{
							preparationFailure = L"A source changed. Review the transfer again: " +
							                     part.source.wstring();
							return false;
						}
						const auto target = transfer_stamp(part.destination, error);
						if (error || target != part.destinationStamp ||
						    transfer_parent_check(part.destination.parent_path()))
						{
							preparationFailure = L"A destination changed. Review the transfer again: " +
							                     part.destination.wstring();
							return false;
						}
					}
				}
				auto journal = undo::history().begin(title);
				std::error_code error;
				for (auto& [path, stamp] : destinationParents)
					if (!stamp.exists)
					{
						if (!journal->protect_directory(path, preparationFailure)) return false;
						if (!std::filesystem::create_directory(files::native_path(path), error))
						{
							preparationFailure =
								error ? widen_message(error.message())
									  : L"A destination folder appeared after review. Review the transfer again.";
							return false;
						}
						stamp = transfer_stamp(path, error);
						if (error || !stamp.exists || !stamp.directory)
						{
							preparationFailure = L"The destination folder changed while it was created.";
							return false;
						}
						if (!journal->completed({path}, preparationFailure)) return false;
					}

				for (auto& row : rows)
				{
					std::wstring failure;
					std::vector<std::filesystem::path> completedFiles;
					try
					{
						std::vector<std::filesystem::path> protectedFiles;
						for (const auto& part : row.parts)
						{
							if (part.sourceStamp.directory)
							{
								if (move && !journal->protect_directory(part.source, failure)) break;
								if (!part.destinationStamp.exists &&
								    !journal->protect_directory(part.destination, failure))
									break;
							}
							else
							{
								protectedFiles.push_back(part.destination);
								if (move) protectedFiles.push_back(part.source);
							}
						}
						const bool protectedRow = failure.empty() && journal->protect(protectedFiles, failure);
						if (!protectedRow && failure.empty())
							failure = L"Recovery copies could not be secured before transfer.";
						for (auto& part : row.parts)
						{
							if (!protectedRow || !failure.empty()) break;
							if (!transfer_parent_chain_unchanged(part.source.parent_path(), sourceParents) ||
							    !transfer_parent_chain_unchanged(part.destination.parent_path(), destinationParents))
							{
								failure = L"A source or destination folder was replaced after review.";
								break;
							}
							error = transfer_parent_check(part.destination.parent_path());
							if (error)
							{
								failure = widen_message(error.message());
								break;
							}
							const auto now = transfer_stamp(part.destination, error);
							if (error || now != part.destinationStamp)
							{
								failure = L"A destination changed after review: " +
								          part.destination.filename().wstring();
								break;
							}
							if (part.sourceStamp.directory)
							{
								const auto sourceNow = transfer_stamp(part.source, error);
								if (error || sourceNow != part.sourceStamp)
								{
									failure = L"A source folder changed: " + part.source.filename().wstring();
									break;
								}
								if (!now.exists &&
								    !std::filesystem::create_directory(files::native_path(part.destination), error))
								{
									if (!error) error = std::make_error_code(std::errc::file_exists);
								}
								if (!error)
								{
									const auto created = transfer_stamp(part.destination, error);
									if (!error && created.exists && created.directory &&
									    (!now.exists || created == now))
									{
										destinationParents.insert_or_assign(part.destination, created);
										if (!now.exists && !journal->completed({part.destination}, failure))
											error = std::make_error_code(std::errc::io_error);
									}
									else if (!error) error = std::make_error_code(std::errc::state_not_recoverable);
								}
							}
							else
							{
								error = transfer_parent_check(part.source.parent_path());
								if (error)
								{
									failure = L"A source folder changed: " + widen_message(error.message());
									break;
								}
								const auto sourceNow = transfer_stamp(part.source, error);
								if (error || sourceNow != part.sourceStamp)
								{
									failure = L"A source changed: " + part.source.filename().wstring();
									break;
								}
								const auto beforeCommit = [&]
								{
									std::error_code observedError;
									const auto source = transfer_stamp(part.source, observedError);
									if (observedError || source != part.sourceStamp ||
									    !transfer_parent_chain_unchanged(part.source.parent_path(), sourceParents))
									{
										failure = L"A source changed before the output could be committed.";
										return false;
									}
									const auto target = transfer_stamp(part.destination, observedError);
									if (observedError || target != part.destinationStamp ||
									    !transfer_parent_chain_unchanged(part.destination.parent_path(),
									                                     destinationParents))
									{
										failure = L"A destination changed before the output could be committed.";
										return false;
									}
									return true;
								};
								const auto outcome = undo::transfer_file(*journal, part.source, part.destination, move,
								                                         replaceExisting, beforeCommit);
								error = outcome.error;
								if (!outcome.detail.empty()) failure = outcome.detail;
								if (outcome.destinationCompleted)
								{
									completedFiles.push_back(part.destination);
									if (paths::equal(part.destination.parent_path(), destination) &&
									    !path_in(transferred, part.destination))
										transferred.push_back(part.destination);
								}
								if (outcome.sourceRemoved) completedFiles.push_back(part.source);
							}
							if (error)
							{
								if (failure.empty())
									failure = part.source.filename().wstring() + L": " + widen_message(error.message());
								break;
							}
							if (paths::equal(part.destination.parent_path(), destination) &&
							    !path_in(transferred, part.destination))
								transferred.push_back(part.destination);
						}
						if (move && failure.empty())
							for (auto part = row.parts.rbegin(); part != row.parts.rend(); ++part)
							{
								if (!part->sourceStamp.directory) continue;
								if (!transfer_parent_chain_unchanged(part->source, sourceParents))
								{
									failure = L"A source folder changed before it could be removed.";
									break;
								}
								if (!journal->remove_directory(part->source, failure)) break;
							}
					}
					catch (const std::exception& exception)
					{
						failure = widen_message(exception.what());
					}
					catch (...)
					{
						failure = L"The transfer failed unexpectedly.";
					}
					if (!completedFiles.empty())
					{
						std::wstring recordError;
						if (!journal->completed(completedFiles, {}, recordError))
						{
							if (!failure.empty()) failure += L" ";
							failure += recordError;
						}
					}
					if (failure.empty())
					{
						succeeded += row.selected.size();
					}
					else if (firstFailure.empty()) firstFailure = row.source.filename().wstring() + L": " + failure;
					for (const auto& path : row.selected)
					{
						const auto target = paths::equal(path, row.source)
						                        ? row.destination
						                        : transfer_companion_target(row.source, path, row.destination);
						results.push_back(path.filename().wstring() +
						                  (failure.empty() ? L": Success — " + target.wstring()
						                                   : L": Failed (may be partially transferred) — " + failure));
					}
				}
				std::wstring journalError;
				if (!journal->finish(journalError))
				{
					if (firstFailure.empty()) firstFailure = journalError;
					results.push_back(L"Undo recovery: " + journalError);
				}
				return true;
			});
		}
		if (!processed)
		{
			show_error(preparationFailure.empty() ? L"The transfer could not start. No selected item was transferred."
			                                      : preparationFailure,
			           title, frame());
			return;
		}

		record_recent_transfer_folder(destination);
		save_settings();
		statusText_ = firstFailure.empty()
		                  ? std::format(L"{} of {} item{} {}", succeeded, selected.size(),
		                                selected.size() == 1 ? L"" : L"s", move ? L"moved" : L"copied")
		                  : std::format(L"{} of {} transferred - {}", succeeded, selected.size(), firstFailure);
		update_status_surface();
		std::erase_if(transferReports, [this](const TransferReport& report)
		{ return !::ui::find_frame(report.owner) || report.owner == frame().id(); });
		transferReports.push_back({frame().id(), title, statusText_, std::move(results)});
		show_transfer_report();

		const bool openDestination = openDestinationAfterTransfer_;
		const bool destinationIsSource = paths::equal(destination, sourceFolder);
		if (openDestination)
		{
			if (!open_folder(destination)) return;
		}
		else if (!open_folder(sourceFolder, false)) return;
		const auto scanGeneration = folderScanGeneration_->load();
		const auto expectedFolder = folder_;
		auto desiredSelection = openDestination || (move && destinationIsSource) ? std::move(transferred) : selected;
		// Called on the UI thread once the folder's scan has posted its collection: nothing once the window has gone.
		auto select = scope_.guard([this, scanGeneration, expectedFolder, previousFocus, openDestination, move,
		                            destinationIsSource, desiredSelection = std::move(desiredSelection)]
		{
			if (*folderScanGeneration_ != scanGeneration || !paths::equal(folder_, expectedFolder)) return;
			if (openDestination || !move || destinationIsSource)
			{
				canvas().clear_selection();
				bool first = true;
				for (size_t index = 0; index < files_.size(); ++index)
					if (path_in(desiredSelection, files_[index]))
					{
						canvas().select_index(static_cast<int>(index), false, !first);
						first = false;
					}
			}
			else if (!files_.empty())
			{
				// The moved photo is gone; show the item that takes its place, as navigation would.
				const int index = std::clamp(previousFocus, 0, static_cast<int>(files_.size()) - 1);
				canvas().select_index(index, false, false);
				canvas().load(files_[index]);
			}
		});
		// The folder queue is serial: its scan posts the collection before this selection callback.
		work::queue(work::Queue::folder, [select] { ::platform::run_ui(select); });
	}
	catch (const std::exception& exception)
	{
		show_error(widen_message(exception.what()), move ? L"Move to folder" : L"Copy to folder", frame());
	}
	catch (...)
	{
		show_error(L"The transfer could not be completed.", move ? L"Move to folder" : L"Copy to folder", frame());
	}

	void MainWindow::show_open_with_menu(const app::pointi screenPoint)
	{
		if (fileOperationActive_) return;
		if (task_active())
		{
			show_error(L"Close the current task before opening selected items.", L"Open with", frame());
			return;
		}
		std::wstring failure;
		const auto focus = canvas().focused_index();
		const auto selected = open_with_selection(selected_paths(),
		                                          focus >= 0 && static_cast<size_t>(focus) < files_.size()
		                                              ? files_[focus]
		                                              : std::filesystem::path{},
		                                          failure);
		if (selected.empty())
		{
			show_error(failure, L"Open with", frame());
			return;
		}
		const auto extension = paths::lowercase_extension(selected.front());

		std::vector<::ui::command_ptr> items;
		const auto append = [&](const std::wstring& label, std::function<void()> invoke)
		{
			items.push_back(menu_command(menu_text(label), scope_.guard(std::move(invoke))));
		};

		if (std::ranges::all_of(selected, [&extension](const auto& path)
		{ return paths::iequals(paths::lowercase_extension(path), extension); }))
		{
			auto handlers = ::platform::assoc_handlers(desktop::utf8(extension));
			if (handlers.size() > 32) handlers.resize(32);
			for (auto& handler : handlers)
			{
				const auto name = desktop::wide(handler.name);
				append(std::format(L"Open with {}", name), [this, invoke = handler.invoke, name, selected]
				{
					std::wstring error;
					if (open_with_selection(selected, selected.front(), error, true).empty() || !invoke ||
					    !invoke(file_paths(selected), {}))
						show_error(L"Failed to open selected items", L"Open with", frame());
					else record_open_with_use(open_with_key(L"app:" + name));
				});
			}
		}

		const auto configured = tools::tools_for(tools_.installed(), selected);
		if (!configured.empty()) items.push_back(nullptr);
		for (const auto* tool : configured)
		{
			const auto label = selected.size() > 1 && !tools::accepts_multiple_items(*tool)
			                       ? std::format(L"Open with {} (first item only)", tool->name)
			                       : std::format(L"Open with {}", tool->name);
			append(label, [this, tool = *tool, selected]
			{
				std::wstring error;
				if (open_with_selection(selected, selected.front(), error).empty() ||
				    !launch_configured_tool(tool, selected))
					show_error(L"Failed to open selected items", L"Open with", frame());
				else
					record_open_with_use(
						open_with_key(L"configured:" + tool.executable.wstring() + L"|" + tool.invoke));
			});
		}

		items.push_back(nullptr);
		append(L"Open with...", [this] { open_with_chooser(); });
		frame().track_menu(core::recti(screenPoint, core::sizei{}), items);
	}

	void MainWindow::record_recent_transfer_folder(const std::filesystem::path& folder)
	{
		const auto normalized = normalize_folder(folder);
		if (normalized.empty()) return;
		lastTransferFolder_ = normalized.wstring();
		std::erase_if(recentTransferFolders_,
		              [&normalized](const auto& existing) { return paths::equal(existing, normalized); });
		recentTransferFolders_.insert(recentTransferFolders_.begin(), normalized);
		if (recentTransferFolders_.size() > 20) recentTransferFolders_.resize(20);
	}

	void MainWindow::open_with_chooser()
	{
		if (fileOperationActive_) return;
		if (task_active())
		{
			show_error(L"Close the current task before opening selected items.", L"Open with", frame());
			return;
		}
		std::wstring failure;
		const auto focus = canvas().focused_index();
		const auto selected = open_with_selection(selected_paths(),
		                                          focus >= 0 && static_cast<size_t>(focus) < files_.size()
		                                              ? files_[focus]
		                                              : std::filesystem::path{},
		                                          failure);
		if (selected.empty())
		{
			show_error(failure, L"Open with", frame());
			return;
		}
		const auto extension = paths::lowercase_extension(selected.front());

		struct Entry
		{
			std::string name;
			std::string description;
			std::string badge;
			icon_index icon{icon_index::app};
			std::string key;
			std::function<bool()> invoke;
			int weight{};
			int uses{};
		};
		std::vector<Entry> entries;
		if (std::ranges::all_of(selected, [&extension](const auto& path)
		{ return paths::iequals(paths::lowercase_extension(path), extension); }))
		{
			auto handlers = ::platform::assoc_handlers(desktop::utf8(extension));
			if (handlers.size() > 32) handlers.resize(32);
			for (auto& handler : handlers)
			{
				const auto name = desktop::wide(handler.name);
				const auto key = open_with_key(L"app:" + name);
				const int uses = open_with_uses(key);
				entries.push_back({handler.name,
				                   {},
				                   "App",
				                   icon_index::app,
				                   key,
				                   [this, invoke = handler.invoke, selected]
				{
					std::wstring error;
					return !open_with_selection(selected, selected.front(), error, true).empty() && invoke &&
					       invoke(file_paths(selected), {});
				},
				                   handler.weight + 20,
				                   uses});
			}
		}
		for (const auto* tool : tools::tools_for(tools_.installed(), selected))
		{
			const auto key = open_with_key(L"configured:" + tool->executable.wstring() + L"|" + tool->invoke);
			const int uses = open_with_uses(key);
			const auto desc = selected.size() > 1 && !tools::accepts_multiple_items(*tool)
			                      ? std::string("First item only")
			                      : desktop::utf8(tool->executable.filename().wstring());
			entries.push_back({desktop::utf8(tool->name), desc, "Tool", icon_index::tools, key,
			                   [this, tool = *tool, selected]
			{
				std::wstring error;
				return !open_with_selection(selected, selected.front(), error).empty() &&
				       launch_configured_tool(tool, selected);
			}, 15, uses});
		}
		const auto appendCommand = [&](std::string name, std::string description, const icon_index icon,
		                               const wchar_t* identity, std::function<void()> command)
		{
			const auto key = open_with_key(identity);
			const int uses = open_with_uses(key);
			entries.push_back({std::move(name), std::move(description), "Tool", icon, key,
			                   [this, selected, command = std::move(command)]
			{
				const auto current = selected_paths();
				if (current.size() != selected.size() ||
				    !std::ranges::all_of(selected, [&current](const auto& path) { return path_in(current, path); }))
					return false;
				command();
				return true;
			}, 10, uses});
		};

		const bool writable = std::ranges::all_of(selected, [](const auto& path)
		{
			const auto stamp = files::snapshot_file(path);
			return stamp && stamp->exists && !stamp->readOnly;
		});
		const bool singleEditablePhoto = writable && selected.size() == 1 && files::is_editable_image(selected.front());
		const bool singleEditableMedia = writable && selected.size() == 1 && !retro::is_rendered(selected.front()) &&
		                                 (files::classify(selected.front()) == files::ItemKind::video ||
		                                  files::classify(selected.front()) == files::ItemKind::audio);

		if (singleEditablePhoto)
			appendCommand("Photo Edit", "Crop, straighten, colour, exposure", icon_index::edit, L"internal:edit",
			              [this] { open_edit_task(); });
		else if (singleEditableMedia)
			appendCommand("Media Edit", "Trim, rotate or repair media", icon_index::trim, L"internal:edit",
			              [this] { open_edit_task(); });
		if (std::ranges::all_of(selected, [](const auto& path) { return files::is_supported_image(path); }))
			appendCommand("Convert or Resize", "JPEG, PNG, WebP, JPEG XL, AVIF", icon_index::convert,
			              L"internal:convert", [this] { open_convert_task(); });
		if (writable)
			appendCommand("Batch Rename", "Rename selected items with a pattern", icon_index::rename,
			              L"internal:rename", [this] { open_rename_task(); });
		appendCommand("Copy to folder", "Copy selected items to another folder", icon_index::copy_to_folder,
		              L"internal:copy", [this] { copy_or_move_to_folder(false); });
		if (writable)
			appendCommand("Move to folder", "Move selected items to another folder", icon_index::move_to_folder,
			              L"internal:move", [this] { copy_or_move_to_folder(true); });
		if (singleEditablePhoto)
		{
			appendCommand("Rotate left", "Rotate 90 degrees counter-clockwise", icon_index::rotate_anticlockwise,
			              L"internal:rotate_left", [this, path = selected.front()] { rotate_photo(path, false); });
			appendCommand("Rotate right", "Rotate 90 degrees clockwise", icon_index::rotate_clockwise,
			              L"internal:rotate_right", [this, path = selected.front()] { rotate_photo(path, true); });
		}
		if (selected.size() == 1)
			appendCommand("Show in file browser", "Reveal selected file in its folder", icon_index::open_folder,
			              L"internal:show_in_folder", [this] { show_in_file_browser(); });

		::ui::search_dialog_definition definition;
		definition.title = "Open with app or tool";
		definition.icon = icon_index::open_with;
		definition.message = desktop::utf8(
			selected.size() == 1 ? std::format(L"Choose what opens {}.", selected.front().filename().wstring())
								 : std::format(L"Choose what opens {} selected files. The first item is {}.",
		                                       selected.size(), selected.front().filename().wstring()));
		definition.previews = load_dialog_previews(canvas(), selected);
		definition.placeholder = "Type to search apps and tools...";
		definition.auto_select_first = true;
		definition.select_updates_edit = false;
		definition.click_accepts = true;
		definition.accept = "Open";
		definition.cancel = "Cancel";
		definition.width = 580;
		definition.rows_shown = 14;
		definition.search = [&entries](const ::ui::search_dialog_query& query,
		                               const std::function<void(::ui::search_dialog_results)>& deliver)
		{
			struct Ranked
			{
				size_t index{};
				int score{};
				core::fuzzy::item_spans spans;
			};
			const auto trimmed = std::string(core::trim(query.text));
			std::vector<Ranked> ranked;
			ranked.reserve(entries.size());

			if (trimmed.empty())
			{
				for (size_t i = 0; i < entries.size(); ++i)
					ranked.push_back({i, entries[i].uses * 100 + entries[i].weight, {}});
				std::ranges::sort(ranked, [&entries](const Ranked& a, const Ranked& b)
				{
					if (a.score != b.score) return a.score > b.score;
					return core::icmp(entries[a.index].name, entries[b.index].name) < 0;
				});
			}
			else
			{
				const auto prepared = core::fuzzy::prepare(trimmed);
				core::fuzzy::scratch scratch;
				for (size_t i = 0; i < entries.size(); ++i)
				{
					const auto& e = entries[i];
					// Match every term cleanly in the app/tool name (substring or fuzzy) or as a contiguous substring
					// in its description or badge, avoiding scattered false hits across unrelated descriptions.
					bool allMatched = !prepared.terms.empty();
					int score = 0;
					std::vector<uint32_t> namePos;
					std::vector<uint32_t> descPos;
					for (const auto& term : prepared.terms)
					{
						if (const auto sub = core::ifind(e.name, term.text); sub != std::string_view::npos)
						{
							const bool wordStart = sub == 0 ||
							                       !std::isalnum(static_cast<unsigned char>(e.name[sub - 1]));
							score += sub == 0
							             ? core::fuzzy::label_prefix_score
							             : (wordStart ? core::fuzzy::label_score + 4096 : core::fuzzy::label_score);
							for (size_t k = 0; k < term.text.size(); ++k)
								namePos.push_back(static_cast<uint32_t>(sub + k));
							continue;
						}
						if (const auto subDesc = core::ifind(e.description, term.text);
						    subDesc != std::string_view::npos)
						{
							score += 4096;
							for (size_t k = 0; k < term.text.size(); ++k)
								descPos.push_back(static_cast<uint32_t>(subDesc + k));
							continue;
						}
						if (core::ifind(e.badge, term.text) != std::string_view::npos)
						{
							score += 1024;
							continue;
						}
						std::vector<uint32_t> fuzzyPos;
						if (const int nameFuzzy = core::fuzzy::score(e.name, term, scratch, &fuzzyPos); nameFuzzy > 0)
						{
							score += nameFuzzy;
							namePos.insert(namePos.end(), fuzzyPos.begin(), fuzzyPos.end());
							continue;
						}
						allMatched = false;
						break;
					}
					if (!allMatched || score <= 0) continue;
					core::fuzzy::item_spans spans;
					std::ranges::sort(namePos);
					namePos.erase(std::ranges::unique(namePos).begin(), namePos.end());
					std::ranges::sort(descPos);
					descPos.erase(std::ranges::unique(descPos).begin(), descPos.end());
					core::fuzzy::to_spans(namePos, spans.label);
					core::fuzzy::to_spans(descPos, spans.description);
					if (core::icmp(e.name, trimmed) == 0) score += (1 << 20);
					else if (core::fuzzy::starts_with_folded(e.name, trimmed)) score += (1 << 18);
					ranked.push_back({i, score + e.uses * 40 + e.weight, std::move(spans)});
				}
				std::ranges::sort(ranked, [&entries](const Ranked& a, const Ranked& b)
				{
					if (a.score != b.score) return a.score > b.score;
					return core::icmp(entries[a.index].name, entries[b.index].name) < 0;
				});
			}

			::ui::search_dialog_results out;
			out.items.reserve(ranked.size());
			for (auto& r : ranked)
			{
				const auto& e = entries[r.index];
				::ui::search_dialog_item item;
				item.icon = e.icon;
				item.text = e.name;
				item.text_spans = std::move(r.spans.label);
				item.description = e.description;
				item.description_spans = std::move(r.spans.description);
				item.detail = e.badge;
				item.edit_text = e.name;
				item.value = std::to_string(r.index);
				out.items.push_back(std::move(item));
			}
			if (out.items.empty()) out.message = "No matching apps or tools.";
			deliver(std::move(out));
		};
		definition.validate = [](const std::string_view /*text*/,
		                         const ::ui::search_dialog_item* chosen) -> std::optional<std::string>
		{
			return chosen ? std::nullopt : std::optional<std::string>("Choose an app or tool from the search results.");
		};

		const auto picked = ::ui::show_search_dialog(frame(), std::move(definition));
		if (!picked || !picked->selected) return;
		size_t chosenIndex = entries.size();
		try
		{
			chosenIndex = static_cast<size_t>(std::stoull(picked->selected->value));
		}
		catch (...)
		{
			return;
		}
		if (chosenIndex >= entries.size()) return;
		auto& entry = entries[chosenIndex];
		if (entry.invoke()) record_open_with_use(entry.key);
		else show_error(L"Failed to open selected items", L"Open with", frame());
	}
}
