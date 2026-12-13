// ImageWalker by Zac Walker
// Implements background metadata and verbose-metadata reading, comparison equality checks,
// Diffractor-parity libdesktop::ui selection-stack composition, and painting for ImageCanvas.

#include "ImageCanvas.h"
#include "DesktopServices.h"
#include "Display.h"
#include "Format.h"
#include "MediaPlayer.h"
#include "Paths.h"
#include "Retro.h"
#include "Theme.h"
#include "Work.h"

#include <algorithm>
#include <format>
#include <utility>

namespace iw
{
	namespace
	{
		// Whether what root holds, shown, has the text the selection is in.
		bool holds_selected_text(const ::ui::element& root)
		{
			if (!root.is_visible()) return false;
			if (root.element_content() == ::ui::content_kind::selectable_text)
				return static_cast<const ::ui::selectable_text&>(root).holds_selection();
			auto found = false;
			root.visit_children([&found](::ui::element& child)
			{
				if (!found) found = holds_selected_text(child);
			});
			return found;
		}
	}

	void ImageCanvas::set_verbose_metadata(const bool visible)
	{
		if (verboseMetadata_ == visible) return;
		verboseMetadata_ = visible;
		if (verboseMetadataHandler_) verboseMetadataHandler_(visible);
		rebuild_selection_stack();
		rebuild_layout();
		invalidate();
	}

	void ImageCanvas::toggle_pin(const std::filesystem::path& path)
	{
		if (path.empty()) return;
		if (!pinnedPath_.empty() && paths::equal(pinnedPath_, path)) pinnedPath_.clear();
		else pinnedPath_ = path;
		splitCompare_ = false;
		show_selection();
		notify_selection();
	}

	void ImageCanvas::clear_pin()
	{
		if (pinnedPath_.empty()) return;
		pinnedPath_.clear();
		splitCompare_ = false;
		show_selection();
		notify_selection();
	}

	bool ImageCanvas::is_pinned(const std::filesystem::path& path) const
	{
		return !pinnedPath_.empty() && !path.empty() && paths::equal(pinnedPath_, path);
	}

	void ImageCanvas::set_split_compare(const bool on)
	{
		const bool allowed = on && comparison_active() && !comparing_videos();
		if (splitCompare_ == allowed) return;
		splitCompare_ = allowed;
		if (splitCompare_) splitComparePos_ = 0.5;
		rebuild_selection_stack();
		rebuild_layout();
		invalidate();
	}

	void ImageCanvas::toggle_split_compare()
	{
		set_split_compare(!splitCompare_);
	}

	void ImageCanvas::set_stack_actions(selection_stack::Actions actions)
	{
		stackActions_ = std::move(actions);
		rebuild_selection_stack();
		rebuild_layout();
		invalidate();
	}

	const verbose::Info* ImageCanvas::cached_verbose(const std::filesystem::path& path) const
	{
		const auto found = verboseCache_.find(path);
		return found == verboseCache_.end() ? nullptr : &found->second;
	}

	void ImageCanvas::queue_verbose_metadata(const std::filesystem::path& path)
	{
		if (path.empty() || cached_verbose(path)) return;
		const auto generation = ++verboseGeneration_;
		auto deliver = scope_.guard([this, generation, path](verbose::Info info)
		{
			if (generation != verboseGeneration_) return;
			constexpr size_t cacheLimit = 64;
			if (!verboseCache_.contains(path)) verboseOrder_.push_back(path);
			verboseCache_[path] = std::move(info);
			while (verboseOrder_.size() > cacheLimit)
			{
				verboseCache_.erase(verboseOrder_.front());
				verboseOrder_.pop_front();
			}
			// Enrich cached metadata with FFmpeg stream codecs/rates when probed.
			if (const auto md = metadataCache_.find(path); md != metadataCache_.end())
			{
				const auto& v = verboseCache_[path];
				if (md->second.videoCodec.empty() && !v.videoCodec.empty())
					md->second.videoCodec = desktop::wide(v.videoCodec);
				if (md->second.pixelFormat.empty() && !v.pixelFormat.empty())
					md->second.pixelFormat = desktop::wide(v.pixelFormat);
				if (md->second.audioCodec.empty() && !v.audioCodec.empty())
					md->second.audioCodec = desktop::wide(v.audioCodec);
				if (md->second.audioSampleRate == 0 && v.audioSampleRate > 0)
					md->second.audioSampleRate = v.audioSampleRate;
				if (md->second.audioChannels == 0 && v.audioChannels > 0) md->second.audioChannels = v.audioChannels;
				if (md->second.audioSampleType.empty() && !v.audioSampleType.empty())
					md->second.audioSampleType = desktop::wide(v.audioSampleType);
				if (md->second.bitrate == 0 && v.bitrate > 0) md->second.bitrate = v.bitrate;
			}
			rebuild_selection_stack();
			rebuild_layout();
			invalidate();
		});
		work::queue(work::Queue::metadata, [deliver = std::move(deliver), path]() mutable
		{
			auto info = verbose::inspect(path, work::exit_token());
			::platform::run_ui([deliver = std::move(deliver), info = std::move(info)]() mutable
			{ deliver(std::move(info)); });
		});
	}

	void ImageCanvas::update_compare_pixel_equality()
	{
		if (!comparison_active() || compareEquality_ == selection_stack::CompareEquality::identical) return;
		const auto* primary = displayed_image();
		if (!primary || primary->pixels.empty() || comparisonImage_.pixels.empty()) return;
		const bool samePixels = primary->width == comparisonImage_.width &&
		                        primary->height == comparisonImage_.height &&
		                        primary->pixels == comparisonImage_.pixels;
		const auto next = samePixels ? selection_stack::CompareEquality::pixelsIdentical
		                             : selection_stack::CompareEquality::different;
		if (next != compareEquality_)
		{
			compareEquality_ = next;
			rebuild_selection_stack();
			rebuild_layout();
			invalidate();
		}
	}

	void ImageCanvas::queue_compare_equality()
	{
		compareEquality_ = selection_stack::CompareEquality::unknown;
		const auto generation = ++compareEqualityGen_;
		const auto indices = selected_indices();
		if (indices.size() != 2 || !comparison_active()) return;
		const auto firstPath = items_[indices[0]].path;
		const auto secondPath = items_[indices[1]].path;
		const bool sizeKnown = items_[indices[0]].hasSize && items_[indices[1]].hasSize;
		const bool sameSize = !sizeKnown || items_[indices[0]].size == items_[indices[1]].size;
		if (!sameSize)
		{
			update_compare_pixel_equality();
			return;
		}
		auto deliver = scope_.guard([this, generation](const bool identicalBytes)
		{
			if (generation != compareEqualityGen_) return;
			if (identicalBytes)
			{
				compareEquality_ = selection_stack::CompareEquality::identical;
				rebuild_selection_stack();
				rebuild_layout();
				invalidate();
			}
			else
			{
				update_compare_pixel_equality();
			}
		});
		work::queue(work::Queue::metadata, [deliver = std::move(deliver), firstPath, secondPath]() mutable
		{
			const auto stop = work::exit_token();
			std::error_code e1, e2;
			const auto s1 = std::filesystem::file_size(files::native_path(firstPath), e1);
			const auto s2 = std::filesystem::file_size(files::native_path(secondPath), e2);
			bool identical = false;
			if (!e1 && !e2 && s1 == s2)
			{
				const auto c1 = files::file_crc32c(firstPath, stop);
				const auto c2 = files::file_crc32c(secondPath, stop);
				identical = c1 != 0 && c1 == c2;
			}
			::platform::run_ui([deliver = std::move(deliver), identical]() mutable { deliver(identical); });
		});
	}

	void ImageCanvas::rebuild_selection_stack()
	{
		reset_controller();
		selectionStack_.reset();
		selectionStackHeight_ = 0;

		if (!treeState_)
		{
			treeState_ = std::make_shared<::ui::property_tree_state>();
			treeState_->invalidate = scope_.guard([this]
			{
				rebuild_layout();
				invalidate();
			});
		}

		selection_stack::Input input;
		input.compact = fullscreen_;
		input.verboseMetadata = verboseMetadata_;
		input.comparing = comparison_active();
		input.equality = compareEquality_;
		input.pinnedPath = pinnedPath_;

		const auto indices = selected_indices();
		input.totalSelected = indices.size();
		if (indices.empty())
		{
			if (!path_.empty())
			{
				files::FolderItem item{path_, displayedKind_};
				if (const auto found = std::ranges::find_if(items_, [this](const files::FolderItem& v)
				{ return paths::equal(v.path, path_); });
				    found != items_.end())
					item = *found;
				if (item.kind == files::ItemKind::image && (item.width <= 0 || item.height <= 0))
				{
					item.width = primaryView_.sourceWidth;
					item.height = primaryView_.sourceHeight;
				}
				input.items.push_back(item);
				input.metadata.push_back(cached_metadata(path_));
				input.totalSelected = 1;
				input.verbose = cached_verbose(path_);
			}
		}
		else
		{
			constexpr size_t limit = 64;
			for (size_t i = 0; i < indices.size() && i < limit; ++i)
			{
				auto item = items_[indices[i]];
				if (indices.size() == 1 && item.kind == files::ItemKind::image && (item.width <= 0 || item.height <= 0))
				{
					item.width = primaryView_.sourceWidth;
					item.height = primaryView_.sourceHeight;
				}
				input.items.push_back(item);
				input.metadata.push_back(cached_metadata(item.path));
			}
			if (indices.size() == 1) input.verbose = cached_verbose(items_[indices[0]].path);
		}

		// With nothing shown, no text has the keyboard, and the next item starts without a selection.
		if (input.items.empty())
		{
			treeState_->texts = std::make_shared<::ui::selectable_texts>();
			textsPath_.clear();
			return;
		}

		// The texts keep their selection while the panel is rebuilt for the same item, and start without one for another.
		const auto shownPath = input.items.size() == 1 ? input.items.front().path : std::filesystem::path{};
		if (!treeState_->texts || !paths::equal(shownPath, textsPath_))
		{
			treeState_->texts = std::make_shared<::ui::selectable_texts>();
			textsPath_ = shownPath;
		}

		// If a playing SID tune or tracker module is already loaded in memory before the async metadata pass
		// finishes, overlay its live details so the selection panel shows its title, chip/type, and bank at once.
		std::optional<files::Metadata> liveRetroMeta;
		if (input.items.size() == 1 && retro::is_rendered(input.items[0].path))
		{
			const auto& p = input.items[0].path;
			const auto* existing = input.metadata[0];
			if (const auto sid = retro::playing_sid(p))
			{
				const auto details = sid->details();
				files::Metadata merged = existing ? *existing : files::Metadata{};
				if (merged.title.empty() && !details.title.empty()) merged.title = desktop::wide(details.title);
				if (merged.artist.empty() && !details.author.empty()) merged.artist = desktop::wide(details.author);
				if (merged.codec.empty()) merged.codec = desktop::wide(lib64::host::sid_chip_name(details.chip_8580));
				liveRetroMeta = std::move(merged);
				input.metadata[0] = &*liveRetroMeta;
			}
			else if (const auto tracker = retro::playing_tracker(p))
			{
				if (const auto details = tracker->details())
				{
					files::Metadata merged = existing ? *existing : files::Metadata{};
					if (merged.title.empty() && !details->title.empty()) merged.title = desktop::wide(details->title);
					if (merged.artist.empty() && !details->artist.empty())
						merged.artist = desktop::wide(details->artist);
					if (merged.codec.empty() && !details->type.empty()) merged.codec = desktop::wide(details->type);
					liveRetroMeta = std::move(merged);
					input.metadata[0] = &*liveRetroMeta;
				}
			}
		}

		auto actions = stackActions_;
		actions.togglePin = scope_.guard([this](const std::filesystem::path& p) { toggle_pin(p); });
		actions.isPinned = [this](const std::filesystem::path& p)
		{
			return is_pinned(p);
		};
		actions.toggleSlideshow = scope_.guard([this] { set_slideshow(!slideshow_); });
		actions.isSlideshow = [this]
		{
			return slideshow_;
		};
		actions.toggleSplitCompare = scope_.guard([this] { toggle_split_compare(); });
		actions.isSplitCompare = [this]
		{
			return splitCompare_;
		};
		actions.toggleVerboseMetadata = scope_.guard([this] { set_verbose_metadata(!verboseMetadata_); });
		actions.unselectItem = scope_.guard([this](const std::filesystem::path& p)
		{
			if (is_pinned(p))
			{
				clear_pin();
				return;
			}
			const auto found = std::ranges::find_if(items_, [&p](const files::FolderItem& v)
			{ return paths::equal(v.path, p); });
			if (found == items_.end()) return;
			const int idx = static_cast<int>(found - items_.begin());
			if (active_selection().contains(idx))
			{
				active_selection().click(idx, true, false);
				notify_selection();
			}
		});
		actions.selectStream = scope_.guard([this](const verbose::StreamKind kind, const int streamId)
		{
			if (!player_) return;
			media::StreamKind mk = media::StreamKind::video;
			if (kind == verbose::StreamKind::audio) mk = media::StreamKind::audio;
			else if (kind == verbose::StreamKind::subtitle) mk = media::StreamKind::subtitle;
			player_->select_stream(mk, streamId);
			update_transport();
		});
		actions.copyText = [](const std::string& text)
		{
			::platform::set_clipboard(text);
		};
		actions.openUrl = [](const std::string& url)
		{
			::platform::open(url);
		};

		builtActions_ = actions;
		selectionStack_ = selection_stack::build(input, actions, treeState_);
		// Made again without the text the selection is in - full screen's panel shows no description - it gives the
		// keyboard back to the items.
		if (!selectionStack_ || !holds_selected_text(*selectionStack_)) release_texts();
	}

	// Only a text the panel shows has the keyboard: the panel hidden - zoomed in, or full screen without its details -
	// leaves Copy, Select all and Escape to the items.
	bool ImageCanvas::text_has_keyboard() const
	{
		return treeState_ && treeState_->texts && treeState_->texts->focused && selectionStack_ && !immersive_zoom() &&
		       !(fullscreen_ && !propertiesExpanded_) && holds_selected_text(*selectionStack_);
	}

	bool ImageCanvas::text_at(const core::pointi loc) const
	{
		if (!selectionStack_ || immersive_zoom() || (fullscreen_ && !propertiesExpanded_)) return false;
		const auto clip = fullscreen_ ? static_cast<core::recti>(selectionStackBounds_)
		                              : static_cast<core::recti>(media_viewport());
		const core::pointi offset{0, fullscreen_ ? 0 : -media_scroll_offset()};
		return clip.contains(loc) && static_cast<bool>(::ui::selectable_text_at(*selectionStack_, loc, offset));
	}

	bool ImageCanvas::text_selected() const
	{
		return text_has_keyboard() && treeState_->texts->has_selection();
	}

	bool ImageCanvas::copy_text_selection() const
	{
		if (!text_selected()) return false;
		::platform::set_clipboard(treeState_->texts->selected_text());
		return true;
	}

	bool ImageCanvas::select_all_text()
	{
		if (!text_has_keyboard()) return false;
		treeState_->texts->select_all();
		invalidate();
		return true;
	}

	bool ImageCanvas::clear_text_selection()
	{
		if (!text_has_keyboard() || !treeState_->texts->clear()) return false;
		invalidate();
		return true;
	}

	void ImageCanvas::release_texts()
	{
		if (treeState_ && treeState_->texts && treeState_->texts->release()) invalidate();
	}

	std::vector<::ui::command_ptr> ImageCanvas::text_commands(const app::pointi screenPoint)
	{
		if (!selectionStack_ || immersive_zoom() || (fullscreen_ && !propertiesExpanded_)) return {};
		const core::pointi loc = pane_.frame().screen_to_client(screenPoint);
		const core::pointi offset{0, fullscreen_ ? 0 : -media_scroll_offset()};
		const auto clip = fullscreen_ ? static_cast<core::recti>(selectionStackBounds_)
		                              : static_cast<core::recti>(media_viewport());
		if (!clip.contains(loc)) return {};
		return selection_stack::context_commands(*selectionStack_, loc, offset, builtActions_,
		                                         scope_.guard([this] { invalidate(); }));
	}

	void ImageCanvas::pump_metadata(MetadataJob job)
	{
		if (job.generation != metadataGeneration_) return;
		if (informationProgressHandler_) informationProgressHandler_(job.offset, job.paths.size());
		if (job.offset >= job.paths.size())
		{
			apply_metadata(job);
			rebuild_layout();
			invalidate();
			return;
		}
		auto next = scope_.guard([this](MetadataJob read) { pump_metadata(std::move(read)); });
		work::queue(work::Queue::metadata, [next, job = std::move(job)]() mutable
		{
			constexpr size_t chunk = 8;
			const size_t end = (std::min)(job.offset + chunk, job.paths.size());
			for (; job.offset < end; ++job.offset)
			{
				files::Metadata value;
				try
				{
					value = files::read_metadata(job.paths[job.offset]);
					if (value.colourProfile.empty())
						value.colourProfile = files::read_colour_profile(job.paths[job.offset]);
				}
				catch (...)
				{
				}
				job.values.push_back(std::move(value));
			}
			::platform::run_ui([next, job = std::move(job)]() mutable { next(std::move(job)); });
		});
	}

	const files::Metadata* ImageCanvas::cached_metadata(const std::filesystem::path& path) const
	{
		const auto found = metadataCache_.find(path);
		return found == metadataCache_.end() ? nullptr : &found->second;
	}

	void ImageCanvas::rebuild_properties()
	{
		compose_properties();
		constexpr size_t metadataLimit = 64;
		const auto indices = selected_indices();
		std::vector<std::filesystem::path> wanted;
		if (indices.empty())
		{
			if (!path_.empty()) wanted.push_back(path_);
		}
		else
			for (const int index : indices)
			{
				if (wanted.size() >= metadataLimit) break;
				wanted.push_back(files_[index]);
			}
		// Queue verbose metadata inspection for any single displayed item so the toggle appears accurately.
		if (indices.size() == 1) queue_verbose_metadata(files_[indices[0]]);
		else if (indices.empty() && !path_.empty()) queue_verbose_metadata(path_);
		if (indices.size() == 2 && comparison_active()) queue_compare_equality();

		std::erase_if(wanted, [this](const std::filesystem::path& path) { return cached_metadata(path) != nullptr; });
		queue_metadata(std::move(wanted), indices.size() > 2, indices.size());
	}

	void ImageCanvas::compose_properties()
	{
		properties_.clear();
		comparisonProperties_.clear();
		propertyTitle_.clear();
		propertyRating_.reset();
		comparison_ = {};
		const auto rows_of = [](const display::Panel& panel)
		{
			std::vector<Property> rows;
			rows.reserve(panel.rows.size());
			for (const auto& row : panel.rows) rows.push_back({{}, row.text, 0, 0, row.icon});
			return rows;
		};
		const auto indices = selected_indices();
		if (indices.size() == 2 && comparison_active())
		{
			const auto& first = items_[indices[0]];
			const auto& second = items_[indices[1]];
			comparison_ = display::compare(first, cached_metadata(first.path), second, cached_metadata(second.path));
			for (const auto& line : comparison_.lines)
			{
				properties_.push_back({line.label, line.first});
				comparisonProperties_.push_back({line.label, line.second});
			}
			propertyTitle_ = comparison_.names[0];
			rebuild_selection_stack();
			return;
		}
		if (indices.size() > 1)
		{
			std::vector<files::FolderItem> chosen;
			std::vector<const files::Metadata*> known;
			chosen.reserve(indices.size());
			known.reserve(indices.size());
			for (const int index : indices)
			{
				chosen.push_back(items_[index]);
				known.push_back(cached_metadata(items_[index].path));
			}
			const auto panel = display::summary(chosen, known, indices.size());
			propertyTitle_ = panel.title;
			properties_ = rows_of(panel);
			rebuild_selection_stack();
			return;
		}
		if (!path_.empty())
		{
			files::FolderItem item{path_, displayedKind_};
			if (const auto found = std::ranges::find_if(items_, [this](const files::FolderItem& value)
			{ return paths::equal(value.path, path_); });
			    found != items_.end())
				item = *found;
			if (item.kind == files::ItemKind::image && (item.width <= 0 || item.height <= 0))
			{
				item.width = primaryView_.sourceWidth;
				item.height = primaryView_.sourceHeight;
			}
			const auto panel = display::single(item, cached_metadata(path_));
			propertyTitle_ = panel.title;
			propertyRating_ = panel.rating;
			properties_ = rows_of(panel);
		}
		rebuild_selection_stack();
	}

	void ImageCanvas::queue_metadata(std::vector<std::filesystem::path> paths, const bool aggregate,
	                                 const size_t selectionCount)
	{
		const size_t total = paths.size();
		MetadataJob job{++metadataGeneration_, std::move(paths), aggregate, selectionCount};
		job.values.reserve(total);
		if (total == 0)
		{
			if (informationProgressHandler_) informationProgressHandler_(0, 0);
			return;
		}
		pump_metadata(std::move(job));
	}

	void ImageCanvas::apply_metadata(const MetadataJob& result)
	{
		constexpr size_t cacheLimit = 512;
		for (size_t index = 0; index < result.paths.size() && index < result.values.size(); ++index)
		{
			if (!metadataCache_.contains(result.paths[index])) metadataOrder_.push_back(result.paths[index]);
			metadataCache_[result.paths[index]] = result.values[index];
		}
		while (metadataOrder_.size() > cacheLimit)
		{
			metadataCache_.erase(metadataOrder_.front());
			metadataOrder_.pop_front();
		}
		compose_properties();
		update_transport();
	}

	void ImageCanvas::paint_properties(const ui::CanvasRenderer& renderer)
	{
		auto* const dc = renderer.context();
		if (!dc) return;

		if (fullscreen_)
		{
			if (!propertiesExpanded_ || !selectionStack_) return;
			const auto client = ui::client_rect(pane_.frame());
			const int maxW = (std::min)(metric(460), (std::max)(metric(220), client.width - metric(32)));
			const auto measured = selectionStack_->measure(*dc, maxW);
			const int h = (std::min)(measured.cy, (std::max)(metric(100), client.height / 2));
			int bottomY = client.height - metric(16);
			if (thumbnailsExpanded_ && !stripHeaderBounds_.is_empty())
				bottomY = (std::min)(bottomY, stripHeaderBounds_.y - metric(8));
			if (!mediaControls_.is_empty()) bottomY = (std::min)(bottomY, mediaControls_.y - metric(8));
			const core::recti overlayRect(metric(12), bottomY - h, metric(12) + maxW, bottomY);
			selectionStackBounds_ = {overlayRect.left, overlayRect.top, overlayRect.width(), overlayRect.height()};
			selectionStack_->layout(*dc, overlayRect);
			dc->draw_rounded_rect(overlayRect, core::color(theme::packed(theme::color_of(theme::Role::window)), 0.84f),
			                      dc->padding1);
			selectionStack_->render(*dc, {});
			return;
		}

		if (!selectionStack_ || selectionStackBounds_.is_empty()) return;
		const auto availW = (std::max)(metric(160), selectionStackBounds_.width);
		const auto measured = selectionStack_->measure(*dc, availW);
		if (measured.cy != selectionStackHeight_ || availW != selectionStackWidth_)
		{
			selectionStackWidth_ = availW;
			selectionStackHeight_ = measured.cy;
			rebuild_layout();
			invalidate();
		}
		const core::recti rect(selectionStackBounds_.x, selectionStackBounds_.y, selectionStackBounds_.right(),
		                       selectionStackBounds_.y + selectionStackHeight_);
		selectionStack_->layout(*dc, rect);
		selectionStack_->render(*dc, {0, -media_scroll_offset()});
	}
}
