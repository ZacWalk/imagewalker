// ImageWalker by Zac Walker
// Implements the canvas lifecycle, viewport zoom and pan, selection state, second-screen presentation, and
// primary image painting.

#include "ImageCanvas.h"
#include "ImageCanvasInternal.h"
#include "DesktopServices.h"
#include "MediaDecode.h"
#include "MediaPlayer.h"
#include "OtherScreen.h"
#include "Paths.h"
#include "RetroView.h"
#include "Theme.h"
#include "Work.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace iw
{
	using namespace canvas_detail;

	ImageCanvas::ImageCanvas(::ui::pane& pane) : pane_(pane)
	{
		mediaScroller_.moves_pixels = false;
		mediaScroller_.changed_func = [this]
		{
			rebuild_layout();
			queue_thumbnails();
			invalidate();
		};
		itemsScroller_.moves_pixels = false;
		itemsScroller_.changed_func = [this]
		{
			rebuild_layout();
			queue_thumbnails();
			invalidate();
		};
	}

	::ui::frame_style ImageCanvas::pane_style()
	{
		return theme::pane_style();
	}

	ImageCanvas::~ImageCanvas()
	{
		reset_controller();
		selectionStack_.reset();
		if (holdingScreen_) ::platform::enable_screen_saver(true);
		if (scrollBubble_) scrollBubble_->hide();
		scrollBubble_.reset();
	}

	void ImageCanvas::create()
	{
		// The type icons, by kind, in the order files::ItemKind names them.
		constexpr std::array resources{"folder.bmp", "photo.bmp", "document.bmp",
		                               "video.bmp",  "audio.bmp", "other.bmp"};
		for (size_t index = 0; index < resources.size(); ++index)
		{
			bool hasAlpha = false;
			typeIcons_[index] = files::embedded_bitmap(resources[index], &hasAlpha);
			typeIconAlpha_[index] = hasAlpha;
			detailTypeIcons_[index] = typeIcons_[index];
			while (detailTypeIcons_[index].width > 32 || detailTypeIcons_[index].height > 32)
				detailTypeIcons_[index] = files::downsample_bgra_2x(detailTypeIcons_[index]);
		}
		create_transport();
		create_retro();
	}

	void ImageCanvas::restore_surface()
	{
		thumbnailMap_.free_graphics_resources();
		itemsMap_.free_graphics_resources();
		visualizerVerts_.reset();
		itemsMapKey_ = ~0ull;
		rebuild_layout();
		queue_thumbnails();
		invalidate();
	}

	void ImageCanvas::set_dpi(const unsigned int dpi)
	{
		const unsigned int value = dpi ? dpi : ui::default_dpi;
		if (dpi_ == value) return;
		dpi_ = value;

		const int detailSize = metric(32);
		for (size_t index = 0; index < typeIcons_.size(); ++index)
		{
			detailTypeIcons_[index] = typeIcons_[index];
			while (detailTypeIcons_[index].width / 2 >= detailSize && detailTypeIcons_[index].height / 2 >= detailSize)
				detailTypeIcons_[index] = files::downsample_bgra_2x(detailTypeIcons_[index]);
		}

		reset_thumbnail_cache();
		rebuild_layout();
		queue_thumbnails();
		invalidate();
	}

	void ImageCanvas::set_splitter_position(const int position)
	{
		splitterPosition_ = position;
		rebuild_layout();
		invalidate();
	}

	void ImageCanvas::apply_splitter_x(const int x, const bool /*tracking*/)
	{
		const app::recti client = ui::client_rect(pane_.frame());
		const int minimumPane = metric(180);
		const int physical = std::clamp(x, minimumPane, (std::max)(minimumPane, client.width - minimumPane));
		const int logical = ui::unscale_metric(physical, dpi_);
		if (logical == splitterPosition_) return;
		splitterPosition_ = logical;
		rebuild_layout();
		invalidate();
	}

	app::recti ImageCanvas::media_viewport() const
	{
		if (immersive_zoom() || fullscreen_) return imagePane_;
		if (mode_ == ItemMode::single && mediaScroller_.can_scroll())
		{
			const int sw = mediaScroller_.scroll_bounds().width();
			return {imagePane_.x, imagePane_.y, (std::max)(0, imagePane_.width - sw), imagePane_.height};
		}
		return imagePane_;
	}

	bool ImageCanvas::canvas_dragging() const
	{
		return draggingSplitCompare_ || draggingCompareScrubber_ || draggingZoomNav_ || draggingOtherShown_ ||
		       panningImage_ || selectingZoom_ || draggingStripSize_ || draggingMarquee_ ||
		       scrollDrag_ != ScrollDrag::none || quickZoom_ || pressedIndex_ >= 0;
	}

	bool ImageCanvas::image_hit(const app::pointi point) const
	{
		return !collage_active() && !media_preview() && displayed_image() && primaryView_.bounds.contains(point);
	}

	bool ImageCanvas::comparison_hit(const app::pointi point) const
	{
		return comparison_active() && !comparisonImage_.pixels.empty() && comparisonView_.bounds.contains(point);
	}

	bool ImageCanvas::inspect_hit(const app::pointi point) const
	{
		const bool comparison = comparison_hit(point);
		if (!comparison && !image_hit(point)) return false;
		const auto& target = view(comparison);
		return target.zoom.is_fit() && target.zoom.destination(target.bounds).contains(point);
	}

	bool ImageCanvas::immersive_zoom() const
	{
		if (collage_active()) return false;
		// Past what fits the pane the picture had before it was zoomed: the window gives it all its room then, and
		// measured against that room instead, a step of zoom would fit it again and the bars come back and forth.
		const auto exceedsFit = [](const ImageView& value)
		{
			return !value.zoom.is_fit() &&
			       value.zoom.effective_scale(value.normalBounds) > value.zoom.fit_scale(value.normalBounds) + 1e-9;
		};
		return quickZoom_ || exceedsFit(primaryView_) || (comparison_active() && exceedsFit(comparisonView_));
	}

	double ImageCanvas::fit_scale(const bool comparison) const
	{
		const auto& value = view(comparison);
		return value.zoom.fit_scale(value.bounds);
	}

	double ImageCanvas::effective_scale(const bool comparison) const
	{
		if (quickZoom_ && activeComparison_ == comparison) return quickZoomScale_;
		const auto& value = view(comparison);
		return value.zoom.effective_scale(value.bounds);
	}

	app::recti ImageCanvas::image_destination(const double scale, const bool comparison) const
	{
		const auto& value = view(comparison);
		const bool quick = quickZoom_ && activeComparison_ == comparison;
		if (!quick) return value.zoom.destination_at_scale(value.bounds, scale);
		const int width = (std::max)(1, static_cast<int>(std::lround(value.sourceWidth * scale)));
		const int height = (std::max)(1, static_cast<int>(std::lround(value.sourceHeight * scale)));
		const double positionX = quickZoomX_;
		const double positionY = quickZoomY_;
		const int x = width > value.bounds.width
		                  ? value.bounds.x + static_cast<int>(positionX * (value.bounds.width - width))
		                  : value.bounds.x + (value.bounds.width - width) / 2;
		const int y = height > value.bounds.height
		                  ? value.bounds.y + static_cast<int>(positionY * (value.bounds.height - height))
		                  : value.bounds.y + (value.bounds.height - height) / 2;
		return {x, y, width, height};
	}

	void ImageCanvas::set_zoom(const double scale, const app::pointi focus)
	{
		if (media_preview()) return;
		const bool comparison = comparison_active() && activeComparison_;
		if (comparison && comparisonImage_.pixels.empty()) return;
		if (!comparison && (collage_active() || !displayed_image())) return;
		auto& value = view(comparison);
		const auto sourcePoint = value.zoom.source_at(value.bounds, focus);
		value.zoom.set_explicit(scale, value.bounds, focus);
		rebuild_layout();
		value.zoom.set_explicit_at_source(scale, value.bounds, focus, sourcePoint);
		if (zoomModeHandler_) zoomModeHandler_(immersive_zoom());
		pane_.frame().set_cursor(immersive_zoom() ? ::platform::cursor::size_all : ::platform::cursor::normal);
		if (comparison) request_comparison_image(comparison_index());
		else request_full_image();
		invalidate();
	}

	void ImageCanvas::zoom_at(const double factor, const app::pointi focus)
	{
		step_zoom(factor >= 1.0 ? 1 : -1, focus);
	}

	void ImageCanvas::step_zoom(const int direction, const app::pointi focus)
	{
		const bool comparison = comparison_active() && activeComparison_;
		if ((comparison && comparisonImage_.pixels.empty()) ||
		    (!comparison && (collage_active() || !displayed_image())))
			return;
		auto& value = view(comparison);
		const auto sourcePoint = value.zoom.source_at(value.bounds, focus);
		// Stepped against the view at fit while the window shows its bars, and against all the room it has once
		// zoomed past that; zooming out past fit fits the picture again rather than leaving it a fraction short.
		const auto viewport = immersive_zoom() || value.normalBounds.width <= 0 ? value.bounds : value.normalBounds;
		const double before = value.zoom.effective_scale(viewport);
		const double normalFit = value.zoom.fit_scale(value.normalBounds);
		value.zoom.step(direction, viewport, focus);
		if (direction < 0 && !value.zoom.is_fit() && before > normalFit + 1e-9 &&
		    value.zoom.explicit_scale() <= normalFit + 1e-9)
			value.zoom.set_fit();
		if (value.zoom.is_fit())
		{
			rebuild_layout();
		}
		else
		{
			const double target = value.zoom.explicit_scale();
			rebuild_layout();
			value.zoom.set_explicit_at_source(target, value.bounds, focus, sourcePoint);
			if (comparison) request_comparison_image(comparison_index());
			else request_full_image();
		}
		if (zoomModeHandler_) zoomModeHandler_(immersive_zoom());
		pane_.frame().set_cursor(immersive_zoom() ? ::platform::cursor::size_all : ::platform::cursor::normal);
		invalidate();
	}

	void ImageCanvas::reset_zoom(const double scale)
	{
		const app::recti bounds = active_view().bounds;
		set_zoom(scale, {bounds.x + bounds.width / 2, bounds.y + bounds.height / 2});
		active_view().zoom.set_center(0.5, 0.5);
		invalidate();
	}

	void ImageCanvas::pan_by(const int x, const int y)
	{
		auto& value = active_view();
		value.zoom.pan_by(value.bounds, x, y);
		invalidate();
	}

	void ImageCanvas::begin_quick_zoom(const app::pointi point)
	{
		activeComparison_ = comparison_hit(point);
		if (!image_hit(point) && !activeComparison_) return;
		const app::recti fittedImage = image_destination(fit_scale(activeComparison_), activeComparison_);
		if (!fittedImage.contains(point)) return;
		quickZoomScale_ = 1.0;
		quickZoomX_ = std::clamp(static_cast<double>(point.x - fittedImage.x) / (std::max)(1, fittedImage.width), 0.0,
		                         1.0);
		quickZoomY_ = std::clamp(static_cast<double>(point.y - fittedImage.y) / (std::max)(1, fittedImage.height), 0.0,
		                         1.0);
		quickZoom_ = true;
		if (activeComparison_) request_comparison_image(comparison_index());
		else request_full_image();
		rebuild_layout();
		if (zoomModeHandler_) zoomModeHandler_(true);
		pane_.frame().set_cursor(::platform::cursor::size_all);
		invalidate();
	}

	void ImageCanvas::begin_inspect_candidate(const app::pointi point)
	{
		if (!inspect_hit(point)) return;
		activeComparison_ = comparison_hit(point);
		pane_.frame().capture_pointer(true);
		begin_quick_zoom(point);
	}

	void ImageCanvas::commit_quick_zoom()
	{
		if (!quickZoom_) return;
		auto& value = active_view();
		const app::recti bounds = value.bounds;
		value.zoom.set_explicit(quickZoomScale_, bounds, {bounds.x + bounds.width / 2, bounds.y + bounds.height / 2});
		value.zoom.set_center(quickZoomX_, quickZoomY_);
		quickZoom_ = false;
		rebuild_layout();
		if (zoomModeHandler_) zoomModeHandler_(immersive_zoom());
		pane_.frame().set_cursor(::platform::cursor::size_all);
		invalidate();
	}

	void ImageCanvas::update_quick_zoom(const app::pointi point)
	{
		if (!quickZoom_) return;
		const app::recti bounds = active_view().bounds;
		quickZoomX_ = std::clamp(static_cast<double>(point.x - bounds.x) / (std::max)(1, bounds.width), 0.0, 1.0);
		quickZoomY_ = std::clamp(static_cast<double>(point.y - bounds.y) / (std::max)(1, bounds.height), 0.0, 1.0);
		pane_.frame().set_cursor(::platform::cursor::zoom);
		invalidate();
	}

	void ImageCanvas::cancel_quick_zoom()
	{
		if (!quickZoom_) return;
		quickZoom_ = false;
		rebuild_layout();
		if (zoomModeHandler_) zoomModeHandler_(immersive_zoom());
		pane_.frame().set_cursor(immersive_zoom() ? ::platform::cursor::size_all : ::platform::cursor::normal);
		invalidate();
	}

	void ImageCanvas::end_quick_zoom()
	{
		pane_.frame().capture_pointer(false);
		cancel_quick_zoom();
	}

	void ImageCanvas::set_files(std::vector<std::filesystem::path> files)
	{
		std::vector<files::FolderItem> items;
		items.reserve(files.size());
		for (auto& path : files) items.push_back({std::move(path), files::ItemKind::image});
		const size_t total = items.size();
		set_items(std::move(items), total);
	}

	void ImageCanvas::set_items(std::vector<files::FolderItem> items, const size_t totalItemCount)
	{
		std::vector<std::filesystem::path> selectedPaths;
		for (const int index : selection_.selected())
			if (index >= 0 && static_cast<size_t>(index) < files_.size()) selectedPaths.push_back(files_[index]);
		const auto path_at = [this](const int index)
		{
			return index >= 0 && index < static_cast<int>(files_.size()) ? files_[index] : std::filesystem::path{};
		};
		const auto focusedPath = path_at(selection_.focus());
		const auto fullscreenPrimaryPath = path_at(fullscreenSelection_.focus());
		const auto fullscreenSecondaryPath = path_at(fullscreenSelection_.secondary());
		items_ = std::move(items);
		files_.clear();
		files_.reserve(items_.size());
		for (const auto& item : items_) files_.push_back(item.path);
		totalItemCount_ = totalItemCount;
		itemBounds_.assign(files_.size(), {});
		hide_scroll_bubble();
		reset_thumbnail_cache();
		const auto index_of = [this](const std::filesystem::path& value)
		{
			const auto found = std::ranges::find_if(files_, [&value](const std::filesystem::path& candidate)
			{ return paths::equal(candidate, value); });
			return found == files_.end() ? -1 : static_cast<int>(found - files_.begin());
		};
		std::vector<int> selectedIndices;
		for (const auto& selectedPath : selectedPaths)
			if (const int index = index_of(selectedPath); index >= 0) selectedIndices.push_back(index);
		selection_.restore(static_cast<int>(files_.size()), selectedIndices, index_of(focusedPath));
		fullscreenSelection_.reset(static_cast<int>(files_.size()));
		// A refresh in full screen keeps the photo on show, and any comparison, as the selection.
		if (const int primary = index_of(fullscreenPrimaryPath); fullscreen_ && primary >= 0)
		{
			fullscreenSelection_.compare_select(primary, false);
			if (const int secondary = index_of(fullscreenSecondaryPath); secondary >= 0)
				fullscreenSelection_.compare_select(secondary, true);
		}
		// The shown file may have been moved, renamed or deleted; showing it would leave commands
		// acting on a different item from the one on screen.
		if (!path_.empty() && index_of(path_) < 0)
		{
			stop_media();
			std::error_code error;
			if (!std::filesystem::exists(files::native_path(path_), error) && !error) clear_displayed_image();
		}
		rebuild_properties();
		rebuild_collage();
		rebuild_layout();
		if (zoomModeHandler_) zoomModeHandler_(immersive_zoom());
		queue_thumbnails();
		if (progressHandler_) progressHandler_(mode_ == ItemMode::single ? thumbnailTarget_ : 0, thumbnailTarget_);
		invalidate();
	}

	void ImageCanvas::set_mode(const ItemMode mode)
	{
		mode_ = mode;
		rebuild_layout();
		ensure_visible(selection_.focus());
		queue_thumbnails();
		if (zoomModeHandler_) zoomModeHandler_(immersive_zoom());
		if (progressHandler_) progressHandler_(mode_ == ItemMode::single ? thumbnailTarget_ : 0, thumbnailTarget_);
		invalidate();
	}

	void ImageCanvas::set_detail_kinds(const std::uint32_t kinds)
	{
		if (detailKinds_ == kinds) return;
		detailKinds_ = kinds;
		rebuild_layout();
		ensure_visible(selection_.focus());
		queue_thumbnails();
		invalidate();
	}

	void ImageCanvas::set_fullscreen(const bool fullscreen)
	{
		if (fullscreen_ == fullscreen) return;
		// The video or sound on show plays on where full screen shows it too; anything else it shows loads afresh.
		if (fullscreen)
		{
			normalDisplayedPath_ = path_;
			normalZoom_ = primaryView_.zoom;
		}
		fullscreen_ = fullscreen;
		update_screen_saver();
		stripOffset_ = 0;
		comparisonImage_ = {};
		comparisonPath_.clear();
		comparedVideos_ = {};
		comparisonView_.sourceWidth = comparisonView_.sourceHeight = 0;
		comparisonView_.zoom.set_source({});
		++comparisonGeneration_;
		pendingComparison_.reset();
		if (fullscreen_)
		{
			fullscreenSelection_.reset(static_cast<int>(files_.size()));
			// What the browser selected goes full screen: its first photo, video or sound, and a pair compared stays
			// compared.
			std::vector<int> shown;
			for (const int index : selection_.selected())
				if (index >= 0 && index < static_cast<int>(items_.size()) && is_viewable(items_[index].kind))
					shown.push_back(index);
			if (shown.empty())
			{
				const auto displayed = std::ranges::find_if(files_, [this](const std::filesystem::path& value)
				{ return paths::equal(value, path_); });
				if (displayed != files_.end() && is_viewable(items_[displayed - files_.begin()].kind))
					shown.push_back(static_cast<int>(displayed - files_.begin()));
			}
			if (shown.empty())
				if (const int first = next_viewable(-1, 1); first >= 0) shown.push_back(first);
			if (!shown.empty())
			{
				fullscreenSelection_.compare_select(shown.front(), false);
				load(files_[shown.front()]);
				if (shown.size() == 2 && display::comparable(items_[shown[0]].kind, items_[shown[1]].kind))
					select_fullscreen_item(shown[1], true);
			}
			else stop_media();
		}
		else
		{
			activeComparison_ = false;
			primaryView_.zoom = normalZoom_;
			if (!normalDisplayedPath_.empty()) load(normalDisplayedPath_);
			show_selection();
		}
		rebuild_properties();
		rebuild_collage();
		rebuild_layout();
		queue_thumbnails();
		if (selectionHandler_) selectionHandler_();
		invalidate();
	}

	void ImageCanvas::set_file_properties_visible(const bool visible)
	{
		if (propertiesExpanded_ == visible && comparisonPropertiesExpanded_ == visible) return;
		propertiesExpanded_ = visible;
		comparisonPropertiesExpanded_ = visible;
		rebuild_layout();
		invalidate();
	}

	void ImageCanvas::set_thumbnail_selector_visible(const bool visible)
	{
		if (thumbnailsExpanded_ == visible) return;
		thumbnailsExpanded_ = visible;
		rebuild_layout();
		queue_thumbnails();
		invalidate();
	}

	void ImageCanvas::select_fullscreen_item(const int index, bool secondary)
	{
		if (index < 0 || index >= static_cast<int>(items_.size()) || !is_viewable(items_[index].kind)) return;
		// Only like is compared with like: anything else shown beside the photo replaces it.
		const int primary = fullscreenSelection_.focus();
		if (secondary && (primary < 0 || primary >= static_cast<int>(items_.size()) ||
		                  !display::comparable(items_[primary].kind, items_[index].kind)))
			secondary = false;
		fullscreenSelection_.compare_select(index, secondary);
		if (secondary)
		{
			if (index == fullscreenSelection_.focus())
			{
				comparisonImage_ = {};
				comparisonPath_.clear();
				activeComparison_ = false;
			}
			else
			{
				activeComparison_ = true;
				if (!paths::equal(comparisonPath_, files_[index]))
				{
					comparisonImage_ = {};
					comparisonView_.zoom.set_fit();
					comparisonView_.sourceWidth = comparisonView_.sourceHeight = 0;
					comparisonView_.zoom.set_source({});
				}
				request_comparison_image(index);
			}
		}
		else
		{
			activeComparison_ = false;
			comparisonImage_ = {};
			comparisonPath_.clear();
			comparisonView_.sourceWidth = comparisonView_.sourceHeight = 0;
			comparisonView_.zoom.set_source({});
			load(files_[index]);
		}
		restart_compared_videos();
		ensure_visible(index);
		notify_selection();
	}

	void ImageCanvas::step_fullscreen_selection(const int direction, const bool secondary)
	{
		int index = secondary ? fullscreenSelection_.secondary() : fullscreenSelection_.focus();
		if (index < 0) index = fullscreenSelection_.focus();
		const int primary = fullscreenSelection_.focus();
		for (int candidate = index + direction; candidate >= 0 && candidate < static_cast<int>(items_.size());
		     candidate += direction)
			if (secondary ? primary >= 0 && display::comparable(items_[primary].kind, items_[candidate].kind)
			              : is_viewable(items_[candidate].kind))
			{
				select_fullscreen_item(candidate, secondary);
				return;
			}
	}

	void ImageCanvas::set_sort(const files::SortField field, const bool ascending)
	{
		sortField_ = field;
		sortAscending_ = ascending;
		invalidate();
	}

	void ImageCanvas::set_fit(const bool fit)
	{
		const bool comparison = comparison_active() && activeComparison_;
		// A collage has no one image to scale, and an explicit scale would size the pane to the
		// focused image instead of to the cells.
		if (!comparison && collage_active()) return;
		auto& value = view(comparison);
		if (fit)
		{
			value.zoom.set_fit();
			mediaScroller_.reset();
		}
		else
			value.zoom.set_explicit(1.0, value.bounds,
			                        {value.bounds.x + value.bounds.width / 2,
			                         value.bounds.y + value.bounds.height / 2});
		if (!fit)
		{
			if (comparison_active() && activeComparison_) request_comparison_image(comparison_index());
			else request_full_image();
		}
		rebuild_layout();
		if (zoomModeHandler_) zoomModeHandler_(immersive_zoom());
		queue_thumbnails();
		invalidate();
	}

	void ImageCanvas::zoom(const double factor)
	{
		const app::recti bounds = active_view().bounds;
		step_zoom(factor >= 1.0 ? 1 : -1, {bounds.x + bounds.width / 2, bounds.y + bounds.height / 2});
	}

	bool ImageCanvas::cancel_transient_state()
	{
		if (quickZoom_)
		{
			end_quick_zoom();
			return true;
		}
		if (selectingZoom_ || panningImage_)
		{
			selectingZoom_ = false;
			panningImage_ = false;
			pane_.frame().capture_pointer(false);
			invalidate();
			return true;
		}
		return false;
	}

	// Escape, as Diffractor unwinds it: what was turned on last comes off first - a press under way, text selected in the
	// panel while it has the keyboard, a Commodore 64 running, the slideshow, a zoom, full screen - and last what plays
	// pauses.
	bool ImageCanvas::back_out()
	{
		if (escape_controller()) return true;
		if (clear_text_selection()) return true;
		if (cancel_transient_state()) return true;
		if (retro_ && retro_->stop_machine()) return true;
		if (slideshow_)
		{
			set_slideshow(false);
			return true;
		}
		if (splitCompare_)
		{
			set_split_compare(false);
			return true;
		}
		if (!active_view().zoom.is_fit())
		{
			set_fit(true);
			return true;
		}
		if (!pinnedPath_.empty())
		{
			clear_pin();
			return true;
		}
		if (fullscreen_ && commandHandlers_.leaveFullscreen)
		{
			commandHandlers_.leaveFullscreen();
			return true;
		}
		if (media_playing())
		{
			player_->pause();
			update_transport();
			return true;
		}
		return false;
	}

	// bounds are the canvas's client pixels, as its elements draw them; the menu opens where they are on the screen.
	void ImageCanvas::track_menu(const core::recti bounds, const std::vector<::ui::command_ptr>& commands)
	{
		pane_.frame().track_menu(bounds.offset(pane_.frame().client_to_screen({})), commands);
	}

	void ImageCanvas::controller_changed()
	{
		pane_.frame().set_cursor(_cursor);
	}

	::ui::frame& ImageCanvas::frame() const
	{
		return pane_.frame();
	}

	::ui::frame& ImageCanvas::owner()
	{
		return pane_.frame();
	}

	::ui::controller_ptr ImageCanvas::controller_from_location(const core::pointi loc, ::ui::hit_test_context& ctx)
	{
		if (!immersive_zoom() && !fullscreen_)
		{
			if (mode_ != ItemMode::single && !splitterBounds_.is_empty() &&
			    ctx.occluded(static_cast<core::recti>(splitterBounds_)))
			{
				const int thickness = metric(render::measure_context::base_scroll_width);
				return std::make_unique<::ui::splitter_controller>(
					*this, static_cast<core::recti>(splitterBounds_), thickness, false,
					::ui::splitter_controller::callbacks{
						.read_position = [this] { return splitter_x(); },
						.apply_position = [this](const int x, const bool tracking) { apply_splitter_x(x, tracking); },
						.current_bounds = [this] { return static_cast<core::recti>(splitterBounds_); },
						.on_active_changed =
							[this](const bool active)
				{
					splitterActive_ += active ? 1 : -1;
					invalidate();
				},
					});
			}
			if (mediaScroller_.can_scroll() && ctx.occluded(mediaScroller_.scroll_bounds()))
				return std::make_unique<::ui::scroll_controller>(*this, mediaScroller_, mediaScroller_.scroll_bounds());
			if (itemsListed_ && itemsScroller_.can_scroll() && ctx.occluded(itemsScroller_.scroll_bounds()))
				return std::make_unique<::ui::scroll_controller>(*this, itemsScroller_, itemsScroller_.scroll_bounds());
		}

		if (!selectionStack_ || immersive_zoom()) return nullptr;
		if (fullscreen_ && !propertiesExpanded_) return nullptr;
		const core::pointi offset{0, fullscreen_ ? 0 : -media_scroll_offset()};
		const auto clip = fullscreen_ ? static_cast<core::recti>(selectionStackBounds_)
		                              : static_cast<core::recti>(media_viewport());
		if (!clip.contains(loc)) return nullptr;
		return selectionStack_->controller_from_location(*this, loc, offset, ctx);
	}

	void ImageCanvas::invalidate_element(const ::ui::element& e)
	{
		const core::pointi offset{0, fullscreen_ ? 0 : -media_scroll_offset()};
		const auto r = e.invalidate_bounds(offset);
		if (r.is_empty()) pane_.frame().invalidate();
		else pane_.frame().invalidate(r);
	}

	void ImageCanvas::invalidate(const ::ui::host_invalid what)
	{
		if (what == ::ui::host_invalid::layout) rebuild_layout();
		pane_.frame().invalidate();
	}

	void ImageCanvas::on_window_destroy()
	{
		reset_controller();
		selectionStack_.reset();
		stop_media();
		if (retro_) retro_->clear();
		if (scrollBubble_) scrollBubble_->hide();
		scrollBubble_.reset();
	}

	void ImageCanvas::on_window_layout(render::measure_context& mc, const core::sizei extent, const bool is_minimized)
	{
		if (is_minimized) return;
		_extent = extent;
		set_dpi(ui::measure_dpi(mc));
		if (splitterPosition_ < 0) splitterPosition_ = ui::unscale_metric(extent.cx * 3 / 5, dpi_);
		rebuild_layout();
		if (transport_ && transport_->is_visible()) transport_->layout(mc, static_cast<core::recti>(mediaControls_));
		queue_thumbnails();
		invalidate();
	}

	void ImageCanvas::visit_elements(core::function_ref<void(::ui::element&, core::pointi)> visit)
	{
		if (player_)
			if (auto* const element = player_->element(); element && element->is_visible()) visit(*element, {});
		// Offered hidden too, so the frame lets go of a control of it that had the keyboard or the pointer.
		if (transport_) visit(*transport_, {});
		if (retro_) retro_->visit(visit);
		if (selectionStack_ && !immersive_zoom() && (!fullscreen_ || propertiesExpanded_))
			visit(*selectionStack_, {0, fullscreen_ ? 0 : -media_scroll_offset()});
	}

	void ImageCanvas::on_window_paint(render::draw_context& dc)
	{
		// The frame keeps the colours it was made with, so what libdesktop draws here - the scroll bar, the player's
		// controls - takes the theme as it is now, which Settings or the system can change while the window is open.
		const auto colors = theme::frame_colors();
		dc.colors.background = colors.background;
		dc.colors.foreground = colors.foreground;
		dc.colors.selected = colors.selected;
		const ui::CanvasRenderer renderer(dc);
		paint_canvas(renderer);
		if (auto* const c = active_controller()) c->draw(dc);
		// The video is drawn over the canvas, where the player was told it goes, its subtitle over it and its
		// controls under it.
		if (player_ && media_preview())
			if (const auto& element = player_->element(); element && element->is_visible())
			{
				element->layout(dc, static_cast<core::recti>(player_->bounds()));
				element->render(dc, {});
			}
		if (media_preview()) paint_media_overlay(renderer);
		if (fullscreen_ && media_preview() && !immersive_zoom()) paint_properties(renderer);
		if (transport_ && transport_->is_visible())
		{
			transport_->layout(dc, static_cast<core::recti>(mediaControls_));
			transport_->render(dc, {});
		}
		update_presentation();
		update_shown();
	}

	void ImageCanvas::set_presentation_handler(std::function<void(::core::const_surface_ptr, bool)> handler)
	{
		presentationHandler_ = std::move(handler);
		presentedKey_ = ~0ull;
		if (!presentationHandler_) return;
		if (player_ && media_preview() && player_->picture())
		{
			presentedKey_ = 1;
			presentationHandler_(player_->picture(), false);
		}
		else update_presentation();
	}

	void ImageCanvas::set_subtitle_handler(std::function<void(std::wstring_view)> handler)
	{
		subtitleHandler_ = std::move(handler);
		if (subtitleHandler_) subtitleHandler_(shownSubtitle_);
	}

	void ImageCanvas::set_shown_handler(std::function<void(std::optional<::core::rectd>)> handler)
	{
		shownHandler_ = std::move(handler);
		shownTold_.reset();
		if (shownHandler_) shownHandler_(shownTold_);
		update_shown();
	}

	void ImageCanvas::set_other_shown(const std::optional<::core::rectd> part)
	{
		otherShown_ = part;
		invalidate();
	}

	bool ImageCanvas::shows_photo() const
	{
		return displayedKind_ == files::ItemKind::image && displayed_image() && !collage_active() && !media_preview() &&
		       !comparison_active() && !retro_in_place();
	}

	app::recti ImageCanvas::photo_destination() const
	{
		const bool quick = quickZoom_ && !activeComparison_;
		double scale = quick ? quickZoomScale_ : primaryView_.zoom.effective_scale(primaryView_.bounds);
		if (primaryView_.zoom.is_fit() && !quick) scale = fit_scale();
		return image_destination(scale, false);
	}

	app::recti ImageCanvas::other_shown_frame() const
	{
		if (!otherShown_ || !shows_photo()) return {};
		const auto destination = photo_destination();
		const auto& part = *otherShown_;
		const int left = destination.x + static_cast<int>(std::lround(part.X * destination.width));
		const int top = destination.y + static_cast<int>(std::lround(part.Y * destination.height));
		const int right = destination.x + static_cast<int>(std::lround((part.X + part.Width) * destination.width));
		const int bottom = destination.y + static_cast<int>(std::lround((part.Y + part.Height) * destination.height));
		return {left, top, right - left, bottom - top};
	}

	void ImageCanvas::update_shown()
	{
		if (!shownHandler_) return;
		std::optional<::core::rectd> shown;
		if (shows_photo())
		{
			const auto destination = photo_destination();
			const auto& view = primaryView_.bounds;
			const int left = (std::max)(view.x, destination.x);
			const int top = (std::max)(view.y, destination.y);
			const int right = (std::min)(view.right(), destination.right());
			const int bottom = (std::min)(view.bottom(), destination.bottom());
			if (destination.width > 0 && destination.height > 0 &&
			    (right - left < destination.width - 1 || bottom - top < destination.height - 1))
				shown = ::core::rectd{(left - destination.x) / static_cast<double>(destination.width),
				                      (top - destination.y) / static_cast<double>(destination.height),
				                      (std::max)(0, right - left) / static_cast<double>(destination.width),
				                      (std::max)(0, bottom - top) / static_cast<double>(destination.height)};
		}
		const auto same = shown.has_value() == shownTold_.has_value() &&
		                  (!shown || (shown->X == shownTold_->X && shown->Y == shownTold_->Y &&
		                              shown->Width == shownTold_->Width && shown->Height == shownTold_->Height));
		if (same) return;
		shownTold_ = shown;
		shownHandler_(shown);
	}

	void ImageCanvas::update_presentation()
	{
		if (!presentationHandler_) return;
		// A video's frames are told as its player shows them.
		if (media_preview() && player_ && player_->picture()) return;
		// A photo, or a video's poster until it plays; a collage of several, a folder's or a document's icon, none. A
		// photo is shown there from the best of its decodes, which is all of it once that is read, as it can be zoomed
		// there on a screen larger than the window.
		const bool picture = displayedKind_ == files::ItemKind::image || displayedKind_ == files::ItemKind::video;
		const files::DecodedImage* image = nullptr;
		if (picture && !collage_active())
		{
			image = displayed_image();
			if (displayedKind_ == files::ItemKind::image)
				for (const auto* candidate : {&initialImage_, &quarterImage_, &halfImage_, &fullImage_})
					if (!candidate->pixels.empty() &&
					    (!image || static_cast<size_t>(candidate->width) * candidate->height >
					                   static_cast<size_t>(image->width) * image->height))
						image = candidate;
		}
		const std::uint64_t key = image && !image->pixels.empty() && image->width > 0 && image->height > 0
		                              ? mix(mix(mix(reinterpret_cast<std::uintptr_t>(image->pixels.data()),
		                                            image->width),
		                                        image->height),
		                                    static_cast<std::int64_t>(imageGeneration_)) |
		                                    2
		                              : 0;
		if (key == presentedKey_) return;
		presentedKey_ = key;
		if (!key)
		{
			presentationHandler_(nullptr, false);
			return;
		}
		auto surface = std::make_shared<core::surface>();
		if (surface->assign(
				core::packed_view(image->pixels.data(), image->width, image->height, core::pixel_format::bgra8)))
			presentationHandler_(std::move(surface), displayedKind_ == files::ItemKind::image);
		// The rest of a photo is read for the other screen, which shows the best of it.
		if (displayedKind_ == files::ItemKind::image && image != &fullImage_) request_full_image();
	}

	void ImageCanvas::paint_canvas(const ui::CanvasRenderer& renderer)
	{
		const app::recti client = ui::client_rect(pane_.frame());
		const int clientWidth = client.width;
		const int clientHeight = client.height;
		ensure_layout();
		const color panelColor = theme::color_of(theme::Role::window);
		renderer.fill({0, 0, clientWidth, clientHeight}, panelColor);
		renderer.clip(immersive_zoom() ? imagePane_ : media_viewport());
		const bool showPrimary = !comparison_active() || !immersive_zoom() || !activeComparison_;
		const bool showSplitOverlay = comparison_active() && splitCompare_ && !immersive_zoom() && displayed_image() &&
		                              !comparisonImage_.pixels.empty();
		const bool showCollage = collage_active() && !collage_.empty();
		if (media_preview()) paint_media_preview(renderer);
		else if (showPrimary && showCollage) paint_collage(renderer);
		else if (showPrimary && retro_in_place()) paint_retro(renderer, primaryView_.bounds);
		else if (showPrimary && !showSplitOverlay && displayed_image())
		{
			const auto* image = displayed_image();
			const app::recti destination = photo_destination();
			const bool alpha = displayedKind_ != files::ItemKind::image &&
			                   typeIconAlpha_[static_cast<size_t>(displayedKind_)];
			renderer.image({image->width, image->height, image->pixels, alpha, imageGeneration_}, destination);
			// Where another screen shows less than all of the photo, a frame round what it shows, to drag it by.
			if (const auto frame = other_shown_frame(); frame.width > 0 && frame.height > 0 && renderer.context())
				draw_shown_frame(*renderer.context(), static_cast<core::recti>(frame));
		}
		else if (showPrimary && !showSplitOverlay)
		{
			if (primaryView_.sourceWidth > 0 && primaryView_.sourceHeight > 0)
			{
				const app::recti placeholder = primaryView_.zoom.destination(primaryView_.bounds);
				renderer.fill(placeholder, theme::color_of(theme::Role::face));
				renderer.outline(placeholder, theme::color_of(theme::Role::shadow));
			}
			const std::wstring_view message = primaryLoading_.failure() == ui::LoadingModel::Failure::unreadable
			                                      ? L"This image could not be read"
			                                  : path_.empty() ? L"Select an item to preview"
			                                                  : L"Loading image...";
			renderer.text(message, primaryView_.bounds, theme::color_of(theme::Role::windowText),
			              ui::TextFormat::center | ui::TextFormat::verticalCenter | ui::TextFormat::singleLine);
		}
		const bool showComparison = comparison_active() && (!immersive_zoom() || activeComparison_);
		if (showSplitOverlay)
		{
			const auto area = split_compare_area();
			const int splitX = area.x +
			                   static_cast<int>(std::lround(std::clamp(splitComparePos_, 0.0, 1.0) * area.width));
			const auto* primary = displayed_image();
			const auto primaryDest = photo_destination();
			double compScale = comparisonView_.zoom.is_fit()
			                       ? fit_scale(true)
			                       : comparisonView_.zoom.effective_scale(comparisonView_.bounds);
			const auto compDest = image_destination(compScale, true);

			renderer.clip({area.x, area.y, (std::max)(0, splitX - area.x), area.height});
			renderer.image({primary->width, primary->height, primary->pixels, false, imageGeneration_}, primaryDest);
			renderer.reset_clip();
			renderer.clip({splitX, area.y, (std::max)(0, area.right() - splitX), area.height});
			renderer.image({comparisonImage_.width, comparisonImage_.height, comparisonImage_.pixels, false,
			                comparisonGeneration_},
			               compDest);
			renderer.reset_clip();
		}
		else if (showComparison && !comparisonImage_.pixels.empty())
		{
			double scale = quickZoom_ && activeComparison_
			                   ? quickZoomScale_
			                   : comparisonView_.zoom.effective_scale(comparisonView_.bounds);
			if (comparisonView_.zoom.is_fit() && !(quickZoom_ && activeComparison_)) scale = fit_scale(true);
			const app::recti destination = image_destination(scale, true);
			renderer.image({comparisonImage_.width, comparisonImage_.height, comparisonImage_.pixels, false,
			                comparisonGeneration_},
			               destination);
		}
		else if (showComparison && comparisonLoading_.failure() == ui::LoadingModel::Failure::unreadable)
			renderer.text(L"This image could not be read", comparisonView_.bounds,
			              theme::color_of(theme::Role::windowText),
			              ui::TextFormat::center | ui::TextFormat::verticalCenter | ui::TextFormat::singleLine);
		if (comparison_active()) paint_compare_chrome(renderer);
		if (fullscreen_) renderer.reset_clip();
		// Over a video full screen the panel is drawn over the player's picture, after it.
		if (!immersive_zoom() && !(fullscreen_ && media_preview())) paint_properties(renderer);
		if (!fullscreen_) renderer.reset_clip();
		if (immersive_zoom()) paint_zoom_overlay(renderer);
		if (!immersive_zoom() && !fullscreen_ && renderer.context()) mediaScroller_.draw_scroll(*renderer.context());
		if (!immersive_zoom() && (fullscreen_ || mode_ != ItemMode::single))
		{
			if (!fullscreen_ && !splitterBounds_.is_empty() && splitterActive_ == 0 && renderer.context())
				::ui::draw_splitter_handle(*renderer.context(), static_cast<core::recti>(splitterBounds_),
				                           metric(render::measure_context::base_scroll_width), false, false);
			paint_items(renderer);
			if (draggingMarquee_)
			{
				renderer.outline({(std::min)(marqueeStart_.x, marqueeCurrent_.x),
				                  (std::min)(marqueeStart_.y, marqueeCurrent_.y),
				                  std::abs(marqueeCurrent_.x - marqueeStart_.x),
				                  std::abs(marqueeCurrent_.y - marqueeStart_.y)},
				                 theme::color_of(theme::Role::highlight));
			}
		}
		if (selectingZoom_)
			renderer.outline({(std::min)(zoomSelectionStart_.x, zoomSelectionCurrent_.x),
			                  (std::min)(zoomSelectionStart_.y, zoomSelectionCurrent_.y),
			                  std::abs(zoomSelectionCurrent_.x - zoomSelectionStart_.x),
			                  std::abs(zoomSelectionCurrent_.y - zoomSelectionStart_.y)},
			                 theme::color_of(theme::Role::highlight));

		const auto& feedbackView = active_view();
		if (media_preview() || retro_in_place() || showCollage || feedbackView.bounds.is_empty() ||
		    feedbackView.sourceWidth <= 0 || feedbackView.sourceHeight <= 0)
			return;
		const bool temporary = quickZoom_;
		const bool provisional = activeComparison_ ? comparisonLoading_.provisional() : primaryLoading_.provisional();
		// Match Diffractor: do not clutter unzoomed photos or comparisons with a static "Fit" badge.
		if (!temporary && feedbackView.zoom.is_fit() && !provisional) return;
		const double feedbackScale = effective_scale(activeComparison_);
		const std::wstring zoomText = !temporary && feedbackView.zoom.is_fit() ? L"Fit"
		                              : std::abs(feedbackScale - 1.0) < 0.0005
		                                  ? L"100% (1:1)"
		                                  : std::format(L"{}%", static_cast<int>(std::lround(feedbackScale * 100.0)));
		const app::sizei zoomTextSize = renderer.measure_text(zoomText);
		const int feedbackPadding = metric(7);
		app::recti zoomBadge{feedbackView.bounds.right() - zoomTextSize.width - feedbackPadding * 2 - metric(8),
		                     feedbackView.bounds.y + metric(8), zoomTextSize.width + feedbackPadding * 2,
		                     (std::max)(metric(24), zoomTextSize.height + feedbackPadding)};
		const auto overlay = theme::color_of(theme::Role::face);
		const auto foreground = theme::color_of(theme::Role::windowText);
		if (temporary || !feedbackView.zoom.is_fit())
		{
			renderer.fill(zoomBadge, temporary ? theme::color_of(theme::Role::checked) : overlay);
			renderer.outline(zoomBadge, theme::color_of(theme::Role::shadow));
			renderer.text(zoomText, zoomBadge, foreground,
			              ui::TextFormat::center | ui::TextFormat::verticalCenter | ui::TextFormat::singleLine);
		}
		if (provisional)
		{
			constexpr std::wstring_view improvingText = L"Improving...";
			const int qualityWidth = (std::max)(zoomBadge.width,
			                                    renderer.measure_text(improvingText).width + feedbackPadding * 2);
			const int top = (temporary || !feedbackView.zoom.is_fit()) ? zoomBadge.bottom() + metric(4)
			                                                           : feedbackView.bounds.y + metric(8);
			const app::recti qualityBadge{zoomBadge.right() - qualityWidth, top, qualityWidth, metric(22)};
			renderer.fill(qualityBadge, overlay);
			renderer.text(improvingText, qualityBadge, foreground,
			              ui::TextFormat::center | ui::TextFormat::verticalCenter | ui::TextFormat::singleLine);
		}
	}

	std::optional<files::DecodedImage> ImageCanvas::cached_thumbnail(const std::filesystem::path& path) const
	{
		if (path.empty()) return std::nullopt;
		for (size_t i = 0; i < items_.size() && i < thumbnails_.size(); ++i)
		{
			if (paths::equal(items_[i].path, path) && thumbnails_[i].width > 0 && thumbnails_[i].height > 0 &&
			    !thumbnails_[i].pixels.empty())
			{
				files::DecodedImage img;
				img.width = img.originalWidth = thumbnails_[i].width;
				img.height = img.originalHeight = thumbnails_[i].height;
				img.pixels = thumbnails_[i].pixels;
				return img;
			}
		}
		return std::nullopt;
	}

	void ImageCanvas::select_index(const int index, const bool extend, const bool toggle)
	{
		active_selection().click(index, toggle, extend);
		ensure_visible(index);
		invalidate();
		notify_selection();
	}

	void ImageCanvas::select_all()
	{
		active_selection().select_all();
		invalidate();
		notify_selection();
	}

	void ImageCanvas::clear_selection()
	{
		active_selection().clear();
		invalidate();
		notify_selection();
	}

	std::vector<std::filesystem::path> ImageCanvas::selected_paths() const
	{
		std::vector<std::filesystem::path> result;
		const auto& selected = active_selection();
		result.reserve(selected.size());
		for (const int index : selected.selected())
			if (index >= 0 && index < static_cast<int>(files_.size())) result.push_back(files_[index]);
		return result;
	}

	void ImageCanvas::ensure_visible(const int index)
	{
		const app::recti item = item_rect(index);
		if (item.is_empty()) return;
		if (fullscreen_)
		{
			if (item.x < itemsViewport_.x) stripOffset_ -= itemsViewport_.x - item.x;
			else if (item.right() > itemsViewport_.right()) stripOffset_ += item.right() - itemsViewport_.right();
			stripOffset_ = std::clamp(stripOffset_, 0, (std::max)(0, stripContentWidth_ - itemsViewport_.width));
			rebuild_layout();
			queue_thumbnails();
			return;
		}
		if (!itemsListed_) return;
		// The first of a group brings its heading with it.
		int top = item.y;
		if (const auto group = std::ranges::find_if(groups_,
		                                            [index](const Group& value) { return value.first == index; });
		    group != groups_.end())
			top = group->header.y;
		int offset = itemsScroller_.scroll_offset().y;
		if (top < itemsViewport_.y) offset -= itemsViewport_.y - top;
		else if (item.bottom() > itemsViewport_.bottom()) offset += item.bottom() - itemsViewport_.bottom();
		set_items_offset(offset);
	}

	void ImageCanvas::step_focus(const int direction)
	{
		if (files_.empty()) return;
		if (fullscreen_)
		{
			step_fullscreen_selection(direction, false);
			return;
		}
		const int index = active_selection().move_focus(direction);
		ensure_visible(index);
		notify_selection();
	}

	void ImageCanvas::notify_selection()
	{
		// Anything else the user selects ends a slideshow, which moves the selection itself.
		if (slideshow_ && !steppingSlideshow_) set_slideshow(false);
		if (!fullscreen_) show_selection();
		// A video or sound no longer shown alone stops playing.
		if (player_ && !media_preview()) stop_media();
		// So does a Commodore 64, which a comparison or a collage does not show.
		if (retro_ && !retro_in_place()) retro_->stop_machine();
		rebuild_properties();
		rebuild_collage();
		mediaScroller_.reset();
		rebuild_layout();
		update_transport();
		if (selectionHandler_) selectionHandler_();
	}

	std::vector<int> ImageCanvas::selected_indices() const
	{
		std::vector<int> result;
		const auto valid = [this](const int index)
		{
			return index >= 0 && index < static_cast<int>(items_.size());
		};
		if (fullscreen_)
		{
			// The item on show first, then the one compared with it.
			if (const int focus = fullscreenSelection_.focus(); valid(focus) && fullscreenSelection_.contains(focus))
				result.push_back(focus);
			if (const int secondary = fullscreenSelection_.secondary(); valid(secondary)) result.push_back(secondary);
			return result;
		}
		// Read up to the last selected, rather than through the whole folder.
		const auto wanted = selection_.size();
		for (int index = 0; index < static_cast<int>(items_.size()) && result.size() < wanted; ++index)
			if (selection_.contains(index)) result.push_back(index);
		// Pin workflow (matching Diffractor): pinning item A holds it so clicking comparable item B compares [A, B].
		if (!pinnedPath_.empty() && result.size() == 1)
		{
			const auto found = std::ranges::find_if(items_, [this](const files::FolderItem& item)
			{ return paths::equal(item.path, pinnedPath_); });
			if (found != items_.end())
			{
				const int pinnedIdx = static_cast<int>(found - items_.begin());
				if (pinnedIdx != result.front() &&
				    display::comparable(items_[pinnedIdx].kind, items_[result.front()].kind))
				{
					return {pinnedIdx, result.front()};
				}
			}
		}
		return result;
	}

	bool ImageCanvas::comparing_videos() const
	{
		const auto indices = selected_indices();
		return indices.size() == 2 && items_[indices[0]].kind == files::ItemKind::video &&
		       items_[indices[1]].kind == files::ItemKind::video;
	}

	app::recti ImageCanvas::split_compare_area() const
	{
		return primaryView_.bounds;
	}

	void ImageCanvas::request_compare_video_frames(const double position)
	{
		const auto indices = selected_indices();
		if (indices.size() != 2 || !comparing_videos()) return;
		const auto pathA = items_[indices[0]].path;
		const auto pathB = items_[indices[1]].path;
		const auto durA = items_[indices[0]].hasDuration ? items_[indices[0]].duration : 0;
		const auto durB = items_[indices[1]].hasDuration ? items_[indices[1]].duration : 0;
		const auto maxDur = (std::max)(durA, durB);
		if (maxDur <= 0) return;
		const auto targetTicks = static_cast<std::int64_t>(std::llround(std::clamp(position, 0.0, 1.0) * maxDur));
		const auto generation = ++compareVideoGen_;
		const ::core::sizei limit{(std::max)(320, primaryView_.bounds.width),
		                          (std::max)(240, primaryView_.bounds.height)};
		auto deliver = scope_.guard([this, generation](files::DecodedImage imgA, files::DecodedImage imgB)
		{
			if (generation != compareVideoGen_ || !comparing_videos()) return;
			if (!imgA.pixels.empty())
			{
				initialImage_ = std::move(imgA);
				primaryView_.sourceWidth = initialImage_.width;
				primaryView_.sourceHeight = initialImage_.height;
				primaryView_.zoom.set_source({initialImage_.width, initialImage_.height});
				++imageGeneration_;
			}
			if (!imgB.pixels.empty())
			{
				comparisonImage_ = std::move(imgB);
				comparisonView_.sourceWidth = comparisonImage_.width;
				comparisonView_.sourceHeight = comparisonImage_.height;
				comparisonView_.zoom.set_source({comparisonImage_.width, comparisonImage_.height});
				// The frame is all the pane is to show: the poster it replaces is no longer waited for.
				comparisonLoading_.begin(++comparisonGeneration_, 0, 0, false);
			}
			invalidate();
		});
		work::queue(work::Queue::image,
		            [deliver = std::move(deliver), pathA, pathB, durA, durB, targetTicks, limit]() mutable
		{
			const auto grab = [&](const std::filesystem::path& p, const std::int64_t dur) -> files::DecodedImage
			{
				const auto stop = work::exit_token();
				media::VideoReader reader;
				if (!reader.open(p, stop)) return {};
				const auto t = dur > 0 ? (std::min)(targetTicks, dur) : targetTicks;
				const auto surf = media::picture_at(reader, t, limit, stop);
				if (!surf) return {};
				const auto dims = surf->dimensions();
				if (dims.cx <= 0 || dims.cy <= 0) return {};
				files::DecodedImage out;
				out.width = out.originalWidth = dims.cx;
				out.height = out.originalHeight = dims.cy;
				out.pixels.resize(static_cast<size_t>(dims.cx) * static_cast<size_t>(dims.cy));
				for (int y = 0; y < dims.cy; ++y)
					std::memcpy(out.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(dims.cx),
					            surf->pixels_line(y), static_cast<size_t>(dims.cx) * sizeof(std::uint32_t));
				return out;
			};
			auto a = grab(pathA, durA);
			auto b = grab(pathB, durB);
			::platform::run_ui([deliver = std::move(deliver), a = std::move(a), b = std::move(b)]() mutable
			{ deliver(std::move(a), std::move(b)); });
		});
	}

	void ImageCanvas::restart_compared_videos()
	{
		const auto indices = selected_indices();
		if (!comparing_videos())
		{
			comparedVideos_ = {};
			return;
		}
		const std::array pair{files_[indices[0]], files_[indices[1]]};
		if (paths::equal(pair[0], comparedVideos_[0]) && paths::equal(pair[1], comparedVideos_[1])) return;
		comparedVideos_ = pair;
		compareVideoPos_ = 0;
		// Frames still on their way for the pair before are dropped, and both are read afresh from their start at the
		// size their panes show, so neither keeps a frame it was scrubbed to.
		++compareVideoGen_;
		request_compare_video_frames(0);
	}

	void ImageCanvas::paint_compare_chrome(const ui::CanvasRenderer& renderer) const
	{
		auto* const dc = renderer.context();
		if (!dc) return;
		const auto fg = theme::color_of(theme::Role::windowText);
		const auto accent = theme::color_of(theme::Role::highlight);

		// A / B pane markers (Diffractor side_by_side_control parity).
		if (immersive_zoom() && !splitCompare_)
		{
			const std::string_view letter = activeComparison_ ? "B" : "A";
			const auto extent = dc->measure_text(letter, render::font_face::title,
			                                     render::text_style::single_line_center, 200);
			const int side = (std::max)(extent.cx, extent.cy);
			const core::recti r(imagePane_.right() - dc->padding2 - side, imagePane_.y + dc->padding2,
			                    imagePane_.right() - dc->padding2, imagePane_.y + dc->padding2 + extent.cy);
			dc->draw_rounded_rect(r.inflate(dc->padding1), core::color(0, 0.55f), dc->padding1);
			dc->draw_text(letter, r, render::font_face::title, render::text_style::single_line_center,
			              core::color(0x00FFFFFF, 1.0f), {});
		}
		else if (!splitCompare_ && paneMarkerHeight_ > 0)
		{
			const int underline = (std::max)(2, metric(2));
			for (int i = 0; i < 2; ++i)
			{
				const auto r = static_cast<core::recti>(paneMarkerBounds_[static_cast<size_t>(i)]);
				if (r.is_empty()) continue;
				const bool active = (i == 1) == activeComparison_;
				const std::string_view letter = i == 0 ? "A" : "B";
				dc->draw_text(letter, r, render::font_face::title, render::text_style::single_line_center,
				              core::color(theme::packed(fg), active ? 1.0f : 0.48f), {});
				if (active)
				{
					const int w = (std::max)(metric(22), underline * 8);
					const int cx = r.center().x;
					dc->draw_rect({cx - w / 2, r.bottom - underline, cx + w / 2, r.bottom},
					              core::color(theme::packed(accent), 1.0f));
				}
			}
		}

		// Split / curtain comparison vertical divider & arrows.
		if (splitCompare_ && !immersive_zoom())
		{
			const auto area = split_compare_area();
			const int splitX = area.x +
			                   static_cast<int>(std::lround(std::clamp(splitComparePos_, 0.0, 1.0) * area.width));
			dc->draw_rect({splitX - 1, area.y, splitX + 1, area.bottom()}, core::color(0, 0.85f));
			const int iconSize = (std::max)(dc->padding2, dc->scroll_width);
			const int iconTop = area.bottom() - iconSize - dc->padding1;
			::ui::draw_icon(*dc, icon_index::small_left, {splitX - iconSize, iconTop, splitX, iconTop + iconSize},
			                core::color(0x00FFFFFF, 0.95f), {});
			::ui::draw_icon(*dc, icon_index::small_right, {splitX, iconTop, splitX + iconSize, iconTop + iconSize},
			                core::color(0x00FFFFFF, 0.95f), {});
		}

		// Video pair comparison dual-track scrubber.
		if (!compareScrubberBounds_.is_empty() && comparing_videos() && !immersive_zoom())
		{
			const auto indices = selected_indices();
			if (indices.size() == 2)
			{
				const auto durA = items_[indices[0]].hasDuration ? items_[indices[0]].duration : media::ticksPerSecond;
				const auto durB = items_[indices[1]].hasDuration ? items_[indices[1]].duration : media::ticksPerSecond;
				const auto maxDur = (std::max)({durA, durB, media::ticksPerSecond});
				const auto s = static_cast<core::recti>(compareScrubberBounds_);
				const int gap = metric(4);
				const int rowH = (std::max)(6, (s.height() - gap) / 2);
				const core::color trackBg = ::ui::style::is_light() ? core::color(0, 0.10f) : core::color(0, 0.35f);
				const core::color barCol(theme::packed(accent), 0.7f);
				const std::array durs{durA, durB};
				for (int row = 0; row < 2; ++row)
				{
					const int top = s.top + row * (rowH + gap);
					const int barW = (std::max)(4, static_cast<int>(
													   std::lround(static_cast<double>(durs[static_cast<size_t>(row)]) /
					                                               static_cast<double>(maxDur) * s.width())));
					dc->draw_rounded_rect({s.left, top, s.left + barW, top + rowH}, trackBg, metric(2));
					const int filled = (std::min)(barW, static_cast<int>(std::lround(compareVideoPos_ * s.width())));
					if (filled > 0)
						dc->draw_rounded_rect({s.left, top, s.left + filled, top + rowH}, barCol, metric(2));
				}
				const int headX = s.left + static_cast<int>(std::lround(compareVideoPos_ * s.width()));
				dc->draw_rect({headX - 1, s.top - metric(2), headX + 1, s.bottom + metric(2)},
				              core::color(theme::packed(fg), 0.9f));
			}
		}
	}

	void ImageCanvas::paint_zoom_overlay(const ui::CanvasRenderer& renderer) const
	{
		auto* const dc = renderer.context();
		if (!dc || media_preview() || retro_in_place() || collage_active()) return;
		const auto& zv = active_view();
		if (zv.bounds.is_empty() || zv.sourceWidth <= 0 || zv.sourceHeight <= 0) return;

		// Floating zoom bar (Fit, Out, 100%, In).
		if (!zoomBarButtons_[0].is_empty())
		{
			const core::recti bar(zoomBarButtons_[0].x - metric(6), zoomBarButtons_[0].y - metric(4),
			                      zoomBarButtons_[3].right() + metric(6), zoomBarButtons_[0].bottom() + metric(4));
			dc->draw_rounded_rect(bar, core::color(0, 0.65f), metric(6));
			constexpr std::array icons{icon_index::fit, icon_index::zoom_out, icon_index::actual_size,
			                           icon_index::zoom_in};
			for (size_t i = 0; i < icons.size(); ++i)
			{
				::ui::draw_icon(*dc, icons[i], static_cast<core::recti>(zoomBarButtons_[i]),
				                core::color(0x00FFFFFF, 0.95f), {});
			}
		}

		// Corner navigator thumbnail with viewport frame.
		const auto* img = activeComparison_ ? (comparisonImage_.pixels.empty() ? nullptr : &comparisonImage_)
		                                    : displayed_image();
		if (!zoomNavBounds_.is_empty() && img && !img->pixels.empty())
		{
			const auto nav = static_cast<core::recti>(zoomNavBounds_);
			dc->draw_rounded_rect(nav.inflate(metric(4)), core::color(0, 0.65f), metric(4));
			renderer.image({img->width, img->height, img->pixels, false,
			                activeComparison_ ? comparisonGeneration_ : imageGeneration_},
			               zoomNavBounds_);
			const auto dest = image_destination(effective_scale(activeComparison_), activeComparison_);
			if (dest.width > 0 && dest.height > 0)
			{
				const double fx0 = std::clamp((zv.bounds.x - dest.x) / static_cast<double>(dest.width), 0.0, 1.0);
				const double fy0 = std::clamp((zv.bounds.y - dest.y) / static_cast<double>(dest.height), 0.0, 1.0);
				const double fx1 = std::clamp((zv.bounds.right() - dest.x) / static_cast<double>(dest.width), 0.0, 1.0);
				const double fy1 = std::clamp((zv.bounds.bottom() - dest.y) / static_cast<double>(dest.height), 0.0,
				                              1.0);
				const core::recti vp(nav.left + ::core::round(fx0 * nav.width()),
				                     nav.top + ::core::round(fy0 * nav.height()),
				                     nav.left + ::core::round(fx1 * nav.width()),
				                     nav.top + ::core::round(fy1 * nav.height()));
				const auto accent = core::color(theme::packed(theme::color_of(theme::Role::highlight)), 1.0f);
				dc->draw_border(vp, vp.inflate(metric(2)), accent, accent);
			}
		}
	}

	std::vector<files::ItemKind> ImageCanvas::selected_kinds() const
	{
		std::vector<files::ItemKind> kinds;
		for (const int index : selected_indices()) kinds.push_back(items_[index].kind);
		return kinds;
	}

	display::Form ImageCanvas::display_form() const
	{
		// More than two are a summary whatever they are, which is asked often enough not to look at each.
		if (active_selection().size() > 2) return display::Form::summary;
		auto kinds = selected_kinds();
		// Nothing selected shows what was opened, if anything.
		if (kinds.empty() && !path_.empty()) kinds.push_back(displayedKind_);
		return display::choose(kinds);
	}

	bool ImageCanvas::comparison_active() const
	{
		return display_form() == display::Form::comparison;
	}

	int ImageCanvas::comparison_index() const
	{
		const auto indices = selected_indices();
		return indices.size() == 2 ? indices[1] : -1;
	}

	void ImageCanvas::show_selection()
	{
		const auto indices = selected_indices();
		switch (display_form())
		{
		case display::Form::comparison:
		{
			if (!paths::equal(path_, files_[indices[0]])) load(files_[indices[0]]);
			if (!paths::equal(comparisonPath_, files_[indices[1]]))
			{
				comparisonImage_ = {};
				comparisonView_.zoom.set_fit();
				comparisonView_.sourceWidth = items_[indices[1]].width;
				comparisonView_.sourceHeight = items_[indices[1]].height;
				comparisonView_.zoom.set_source({comparisonView_.sourceWidth, comparisonView_.sourceHeight});
				activeComparison_ = false;
			}
			rebuild_layout();
			request_comparison_image(indices[1]);
			break;
		}
		case display::Form::summary:
		case display::Form::none: break;
		default:
			if (indices.empty()) open_player(plays_on_open());
			else if (!paths::equal(path_, files_[indices.front()])) load(files_[indices.front()]);
			// Back from a comparison to the one item, which shows in the player again.
			else open_player(plays_on_open());
			break;
		}
		restart_compared_videos();
	}

	void ImageCanvas::select_next()
	{
		if (items_.empty()) return;
		if (fullscreen_)
		{
			step_fullscreen_selection(1, false);
			return;
		}
		const int count = static_cast<int>(items_.size());
		const int focus = selection_.focus();
		const int next = selection_.size() == 0 ? (focus >= 0 && focus < count ? focus : 0)
		                                        : (std::min)(focus + 1, count - 1);
		selection_.navigate(next, false, false);
		ensure_visible(next);
		notify_selection();
		invalidate();
	}

	int ImageCanvas::zoom_percent() const
	{
		const auto& value = active_view();
		return static_cast<int>(std::lround(value.zoom.effective_scale(value.bounds) * 100.0));
	}

	void ImageCanvas::zoom_to_actual_size()
	{
		const auto bounds = active_view().bounds;
		set_zoom(1.0, {bounds.x + bounds.width / 2, bounds.y + bounds.height / 2});
		active_view().zoom.set_center(0.5, 0.5);
		invalidate();
	}

	int ImageCanvas::spatial_neighbor(const int index, const int horizontal, const int vertical) const
	{
		if (itemFlow_.children.empty()) return -1;
		if (index < 0 || index >= static_cast<int>(itemFlow_.children.size())) return 0;
		if (horizontal)
		{
			const int count = static_cast<int>(itemFlow_.children.size());
			return (index + (horizontal < 0 ? -1 : 1) + count) % count;
		}
		const auto current = item_rect(index);
		const int centerX = current.x + current.width / 2;
		const int centerY = current.y + current.height / 2;
		if (std::abs(vertical) == 2)
		{
			const int targetY = centerY + (vertical < 0 ? -itemsViewport_.height : itemsViewport_.height);
			int best = index;
			int score = INT_MAX;
			for (const auto& candidate : itemFlow_.children)
			{
				const int candidateX = candidate.bounds.x + candidate.bounds.width / 2;
				const int candidateY = candidate.bounds.y + candidate.bounds.height / 2;
				const int value = std::abs(candidateY - targetY) * 4 + std::abs(candidateX - centerX);
				if (value < score)
				{
					score = value;
					best = candidate.id;
				}
			}
			return best;
		}
		int targetRow = vertical < 0 ? INT_MIN : INT_MAX;
		for (const auto& candidate : itemFlow_.children)
		{
			if (candidate.id == index) continue;
			const int row = candidate.bounds.y;
			if (vertical < 0 && row < current.y) targetRow = (std::max)(targetRow, row);
			if (vertical > 0 && row > current.y) targetRow = (std::min)(targetRow, row);
		}
		if (targetRow == INT_MIN || targetRow == INT_MAX) return index;
		int best = index;
		std::int64_t distance = (std::numeric_limits<std::int64_t>::max)();
		for (const auto& candidate : itemFlow_.children)
		{
			if (candidate.bounds.y != targetRow) continue;
			const int candidateX = candidate.bounds.x + candidate.bounds.width / 2;
			const int candidateY = candidate.bounds.y + candidate.bounds.height / 2;
			const auto deltaX = static_cast<std::int64_t>(candidateX) - centerX;
			const auto deltaY = static_cast<std::int64_t>(candidateY) - centerY;
			const auto candidateDistance = deltaX * deltaX + deltaY * deltaY;
			if (candidateDistance < distance)
			{
				distance = candidateDistance;
				best = candidate.id;
			}
		}
		return best;
	}
}
