// ImageWalker by Zac Walker
// Implements pointer, keyboard, wheel, touch gesture, drag-and-drop, and context-menu handling for ImageCanvas.

#include "ImageCanvas.h"
#include "ImageCanvasInternal.h"
#include "MediaPlayer.h"
#include "RetroView.h"
#include "Theme.h"

#include <algorithm>
#include <cmath>

namespace iw
{
	using namespace canvas_detail;

	// The frame tells the canvas each time the keyboard comes to it or leaves it - to it, or to one of its controls -
	// so the last it heard is where the keyboard is.
	::platform::drop_effect ImageCanvas::drag_over(const ::platform::clipboard_data& data, ::platform::key_state,
	                                               core::pointi)
	{
		return data.has_drop_files() ? ::platform::drop_effect::copy : ::platform::drop_effect::none;
	}

	::platform::drop_effect ImageCanvas::drag_drop(::platform::clipboard_data& data, ::platform::key_state,
	                                               core::pointi)
	{
		if (!data.has_drop_files()) return ::platform::drop_effect::none;
		std::vector<std::filesystem::path> files;
		for (const auto& path : data.drop_paths()) files.push_back(::platform::to_stream_path(path));
		if (dropHandler_) dropHandler_(files);
		return ::platform::drop_effect::copy;
	}

	bool ImageCanvas::pointer(const InputEvent event, const core::pointi loc, const ::platform::key_state keys,
	                          const int wheel)
	{
		return handle_input(event, ui::mouse_input(pane_.frame(), loc, keys, leftButton_, wheel));
	}

	void ImageCanvas::on_pointer_move(const ::platform::pointer_event& e)
	{
		on_event(::ui::pointer_move_event{e});
	}

	void ImageCanvas::on_pointer_down(const ::platform::pointer_event& e)
	{
		on_event(::ui::pointer_down_event{e});
	}

	void ImageCanvas::on_pointer_up(const ::platform::pointer_event& e)
	{
		on_event(::ui::pointer_up_event{e});
	}

	void ImageCanvas::on_double_click(const ::platform::pointer_event& e)
	{
		on_event(::ui::double_click_event{e});
	}

	void ImageCanvas::on_pointer_leave(const ::platform::pointer_event& e)
	{
		on_event(::ui::pointer_leave_event{e});
	}

	void ImageCanvas::handle_pointer_move(const ::platform::pointer_event& e)
	{
		pointer(InputEvent::move, e.loc, ::platform::current_key_state());
	}

	void ImageCanvas::handle_pointer_down(const ::platform::pointer_event& e)
	{
		if (e.button == ::platform::pointer_button::left)
		{
			leftButton_ = true;
			pointer(InputEvent::leftButtonDown, e.loc, e.keys);
		}
		else if (e.button == ::platform::pointer_button::right)
		{
			pointer(InputEvent::rightButtonDown, e.loc, e.keys);
		}
	}

	void ImageCanvas::handle_pointer_up(const ::platform::pointer_event& e)
	{
		if (e.button == ::platform::pointer_button::left)
		{
			leftButton_ = false;
			pointer(InputEvent::leftButtonUp, e.loc, e.keys);
		}
		else if (e.button == ::platform::pointer_button::right)
		{
			pointer(InputEvent::rightButtonUp, e.loc, e.keys);
		}
	}

	void ImageCanvas::handle_double_click(const ::platform::pointer_event& e)
	{
		if (e.button != ::platform::pointer_button::left) return;
		leftButton_ = true;
		pointer(InputEvent::leftButtonDoubleClick, e.loc, e.keys);
	}

	void ImageCanvas::handle_pointer_leave(const ::platform::pointer_event& /*e*/)
	{
		handle_input(InputEvent::leave);
	}

	bool ImageCanvas::on_wheel(const ::platform::wheel_event& e)
	{
		if (e.axis != ::platform::wheel_axis::vertical) return false;
		return pointer(InputEvent::wheel, e.loc, e.keys, e.delta);
	}

	bool ImageCanvas::key_down(const ::platform::key key, const ::platform::key_state keys)
	{
		return handle_input(InputEvent::keyDown, {}, ui::key_input(key, keys));
	}

	void ImageCanvas::context_menu(const app::pointi screenPoint)
	{
		ui::MouseInput input;
		input.screenPoint = screenPoint;
		input.point = app::pointi(pane_.frame().screen_to_client(screenPoint));
		const auto keys = ::platform::current_key_state();
		input.control = keys.control;
		input.shift = keys.shift;
		handle_input(InputEvent::contextMenu, input);
	}

	// A pinch reaches the canvas as how far apart the fingers now are against where they started, on a scale of
	// 480 to the start, as the wheel's detents add up.
	bool ImageCanvas::on_pinch(const core::pointi loc, const int delta, const bool begins)
	{
		if (begins) pinchDistance_ = 480.0;
		else if (pinchDistance_ > 0.0) pinchDistance_ *= std::exp(static_cast<double>(delta) / 480.0);
		const auto handled = pinchDistance_ > 0.0 && !media_preview();
		if (handled)
			gesture_zoom({loc.x, loc.y}, static_cast<std::uint64_t>((std::max)(1.0, std::round(pinchDistance_))),
			             begins);
		return handled;
	}

	void ImageCanvas::pan_start(const core::pointi start)
	{
		gesture_pan({start.x, start.y}, true);
	}

	void ImageCanvas::pan(core::pointi, const core::pointi current)
	{
		gesture_pan({current.x, current.y}, false);
	}

	void ImageCanvas::pan_end(core::pointi, const core::pointi final)
	{
		gesture_pan({final.x, final.y}, false);
	}

	bool ImageCanvas::on_event(const ::ui::frame_event& event)
	{
		// A press anywhere takes the keyboard back from the panel's text, a right-click too - its menu is then about
		// the items - but for one on a text, which gives it the keyboard or offers its own.
		if (const auto* pd = std::get_if<::ui::pointer_down_event>(&event))
		{
			if (pd->button == ::platform::pointer_button::left ||
			    (pd->button == ::platform::pointer_button::right && !text_at(pd->loc)))
				release_texts();
		}

		if (std::holds_alternative<::ui::capture_lost_event>(event))
		{
			::ui::element_host::on_event(event);
			handle_input(InputEvent::captureLost);
			return true;
		}

		// Route splitter, scrollbars and selection-stack gestures cleanly through element_host without letting an
		// in-progress canvas drag (pan, marquee, split compare, etc.) be hijacked when crossing over them.
		if (!canvas_dragging())
		{
			if (const auto* pd = std::get_if<::ui::pointer_down_event>(&event))
			{
				if (pd->button == ::platform::pointer_button::left)
				{
					update_controller(pd->loc);
					if (active_controller())
					{
						pane_.frame().focus();
						hide_scroll_bubble();
						::ui::element_host::on_event(event);
						return true;
					}
				}
			}
			else if (const auto* pm = std::get_if<::ui::pointer_move_event>(&event))
			{
				if (_tracking)
				{
					::ui::element_host::on_event(event);
					return true;
				}
				update_controller(pm->loc);
				if (active_controller())
				{
					::ui::element_host::on_event(event);
					const bool overItemsRail = itemsListed_ && itemsScroller_.can_scroll() &&
					                           app::recti(itemsScroller_.scroll_bounds())
					                               .contains({pm->loc.x, pm->loc.y});
					if (overItemsRail) show_scroll_bubble({pm->loc.x, pm->loc.y});
					else hide_scroll_bubble();
					if (hoverIndex_ != -1 || hoverToggle_ != -1)
					{
						hoverIndex_ = -1;
						hoverToggle_ = -1;
						invalidate();
					}
					return true;
				}
				hide_scroll_bubble();
			}
			else if (const auto* pu = std::get_if<::ui::pointer_up_event>(&event))
			{
				if (_tracking || active_controller())
				{
					::ui::element_host::on_event(event);
					return true;
				}
			}
			else if (const auto* dc = std::get_if<::ui::double_click_event>(&event))
			{
				if (dc->button == ::platform::pointer_button::left)
				{
					update_controller(dc->loc);
					if (active_controller())
					{
						::ui::element_host::on_event(event);
						return true;
					}
				}
			}
			else if (std::holds_alternative<::ui::pointer_leave_event>(event))
			{
				if (active_controller() && !_tracking) ::ui::element_host::on_event(event);
			}
		}

		return ::ui::dispatch(event, [this](const ::ui::destroy_event&) { on_window_destroy(); },
		                      [this](const ::ui::pointer_move_event& e) { handle_pointer_move(e); },
		                      [this](const ::ui::pointer_down_event& e) { handle_pointer_down(e); },
		                      [this](const ::ui::pointer_up_event& e) { handle_pointer_up(e); },
		                      [this](const ::ui::double_click_event& e) { handle_double_click(e); },
		                      [this](const ::ui::pointer_leave_event& e) { handle_pointer_leave(e); },
		                      [this](const ::ui::wheel_event& e) -> bool { return on_wheel(e); },
		                      [this](const ::ui::gesture_event& e) -> bool
		{
			return std::visit(core::overloaded{
								  [this](const ::ui::pinch_gesture& g) { return on_pinch(g.loc, g.delta, g.begins); },
								  [this](const ::ui::pan_gesture& g)
			{
				if (g.phase == ::ui::gesture_phase::begin) pan_start(g.start);
				else if (g.phase == ::ui::gesture_phase::end) pan_end(g.start, g.current);
				else pan(g.start, g.current);
				return true;
			},
								  [](const ::ui::double_tap_gesture&) { return false; },
							  },
			                  e.detail);
		}, [this](const ::ui::key_event& e) -> bool { return key_down(e.key, e.keys); }, [this](const ::ui::tick_event&)
		{ tick(); }, [this](const ::ui::command_hover_event& e) { command_hover(e.command, e.window_bounds); });
	}

	void ImageCanvas::gesture_zoom(const app::pointi point, const std::uint64_t distance, const bool begin)
	{
		if (media_preview()) return;
		if (begin)
		{
			activeComparison_ = comparison_hit(point);
			gestureZoomDistance_ = distance;
			const auto& active = active_view();
			gestureZoomStart_ = active.zoom.effective_scale(active.bounds);
		}
		else if (gestureZoomDistance_)
			set_zoom(gestureZoomStart_ * static_cast<double>(distance) / static_cast<double>(gestureZoomDistance_),
			         point);
	}

	void ImageCanvas::gesture_pan(const app::pointi point, const bool begin)
	{
		if (media_preview()) return;
		if (begin) gesturePanPoint_ = point;
		else if (!active_view().zoom.is_fit())
		{
			pan_by(point.x - gesturePanPoint_.x, point.y - gesturePanPoint_.y);
			gesturePanPoint_ = point;
		}
	}

	bool ImageCanvas::handle_left_button_down(const ui::MouseInput& mouse)
	{
		pane_.frame().focus();
		const app::pointi point = mouse.point;
		const bool control = mouse.control;
		const bool shift = mouse.shift;
		if (stripSizeBounds_.contains(point))
		{
			draggingStripSize_ = true;
			pane_.frame().capture_pointer(true);
			resize_strip_at(point.x);
			return 1;
		}
		if (stripToggleBounds_.contains(point))
		{
			if (commandHandlers_.toggleThumbnails) commandHandlers_.toggleThumbnails();
			else set_thumbnail_selector_visible(!thumbnailsExpanded_);
			return 0;
		}
		if (propertyHeaderBounds_.contains(point) ||
		    (!fullscreen_ && comparisonPropertyHeaderBounds_.contains(point)))
		{
			if (fullscreen_)
			{
				propertiesExpanded_ = !propertiesExpanded_;
				rebuild_layout();
				invalidate();
			}
			else if (commandHandlers_.toggleProperties) commandHandlers_.toggleProperties();
			else set_file_properties_visible(!file_properties_visible());
			return 0;
		}
		if (comparisonPropertyHeaderBounds_.contains(point))
		{
			comparisonPropertiesExpanded_ = !comparisonPropertiesExpanded_;
			rebuild_layout();
			invalidate();
			return 0;
		}
		if (fullscreen_ && thumbnailScroll_.visible() && thumbnailScroll_.track.contains(point))
		{
			if (thumbnailScroll_.thumb.contains(point))
			{
				scrollDrag_ = ScrollDrag::thumbnails;
				scrollDragOffset_ = point.x - thumbnailScroll_.thumb.x;
				pane_.frame().capture_pointer(true);
			}
			else
			{
				thumbnailScroll_.set_thumb_position(point.x - thumbnailScroll_.thumb.width / 2);
				stripOffset_ = thumbnailScroll_.offset;
				rebuild_layout();
				invalidate();
			}
			return 0;
		}
		if (fullscreen_ && !immersive_zoom())
		{
			const int fullscreenItem = hit_test_item(point);
			if (fullscreenItem >= 0)
			{
				select_fullscreen_item(fullscreenItem, control);
				return 0;
			}
		}
		if (files_.empty() && totalItemCount_ > 0 && itemsViewport_.contains(point) && clearFilterHandler_)
		{
			clearFilterHandler_();
			return 0;
		}
		// A press on the picture of a video or sound plays or pauses it, as a player's does.
		if (media_preview() && mediaPicture_.contains(point))
		{
			play_pause();
			return 0;
		}
		// The frame round what another screen shows is dragged to move what that screen shows.
		if (otherShownDragHandler_ && other_shown_frame().contains(point) && primaryView_.bounds.contains(point))
		{
			draggingOtherShown_ = true;
			otherShownDragStart_ = point;
			otherShownDragHandler_({}, true);
			pane_.frame().capture_pointer(true);
			pane_.frame().set_cursor(::platform::cursor::size_all);
			return 0;
		}
		// Zoom overlay toolbar buttons (Fit, Out, 100%, In) and navigator thumbnail pan.
		if (immersive_zoom())
		{
			if (zoomBarButtons_[0].contains(point))
			{
				set_fit(true);
				return 0;
			}
			if (zoomBarButtons_[1].contains(point))
			{
				zoom(1.0 / 1.25);
				return 0;
			}
			if (zoomBarButtons_[2].contains(point))
			{
				zoom_to_actual_size();
				return 0;
			}
			if (zoomBarButtons_[3].contains(point))
			{
				zoom(1.25);
				return 0;
			}
			if (!zoomNavBounds_.is_empty() && zoomNavBounds_.contains(point))
			{
				draggingZoomNav_ = true;
				pane_.frame().capture_pointer(true);
				const auto& zv = active_view();
				const auto dest = image_destination(effective_scale(activeComparison_), activeComparison_);
				const double fx = std::clamp((point.x - zoomNavBounds_.x) /
				                                 static_cast<double>(zoomNavBounds_.width),
				                             0.0, 1.0);
				const double fy = std::clamp((point.y - zoomNavBounds_.y) /
				                                 static_cast<double>(zoomNavBounds_.height),
				                             0.0, 1.0);
				const int targetX = dest.x + static_cast<int>(std::lround(fx * dest.width));
				const int targetY = dest.y + static_cast<int>(std::lround(fy * dest.height));
				pan_by(zv.bounds.x + zv.bounds.width / 2 - targetX, zv.bounds.y + zv.bounds.height / 2 - targetY);
				return 0;
			}
		}
		// Comparison A / B pane markers.
		if (comparison_active() && !splitCompare_ && !immersive_zoom())
		{
			for (int i = 0; i < 2; ++i)
			{
				if (paneMarkerBounds_[static_cast<size_t>(i)].contains(point))
				{
					activeComparison_ = (i == 1);
					invalidate();
					return 0;
				}
			}
		}
		// Split / curtain comparison drag.
		if (comparison_active() && splitCompare_ && !immersive_zoom() && split_compare_area().contains(point))
		{
			draggingSplitCompare_ = true;
			const auto area = split_compare_area();
			splitComparePos_ = std::clamp((point.x - area.x) / static_cast<double>((std::max)(1, area.width)), 0.0,
			                              1.0);
			pane_.frame().capture_pointer(true);
			pane_.frame().set_cursor(::platform::cursor::left_right);
			invalidate();
			return 0;
		}
		// Video pair comparison dual-track scrubber.
		if (comparison_active() && comparing_videos() && !immersive_zoom() &&
		    compareScrubberBounds_.contains(point))
		{
			draggingCompareScrubber_ = true;
			compareVideoPos_ = std::clamp((point.x - compareScrubberBounds_.x) /
			                                  static_cast<double>((std::max)(1, compareScrubberBounds_.width)),
			                              0.0, 1.0);
			pane_.frame().capture_pointer(true);
			request_compare_video_frames(compareVideoPos_);
			invalidate();
			return 0;
		}
		if (image_hit(point) || comparison_hit(point))
		{
			activeComparison_ = comparison_hit(point);
			if (control)
			{
				selectingZoom_ = true;
				zoomSelectionStart_ = zoomSelectionCurrent_ = point;
				pane_.frame().capture_pointer(true);
			}
			else if (shift) step_zoom(1, point);
			else if (!active_view().zoom.is_fit())
			{
				panningImage_ = true;
				imageDragOrigin_ = point;
				imageDragPoint_ = {};
				pane_.frame().capture_pointer(true);
				pane_.frame().set_cursor(::platform::cursor::size_all);
			}
			else begin_inspect_candidate(point);
			return 0;
		}
		if (itemsListed_ && itemsViewport_.contains(point))
		{
			const auto group = std::ranges::find_if(groups_, [point](const Group& value)
			{ return value.toggle.contains(point) || (value.details && value.columns.contains(point)); });
			if (group != groups_.end() && group->toggle.contains(point))
			{
				// The group turns to details or back where it is, its heading staying under the pointer.
				const auto kind = group->kind;
				const int headerY = group->header.y;
				const std::uint32_t kinds = detailKinds_ ^ (1u << static_cast<unsigned>(kind));
				detailKinds_ = kinds;
				rebuild_layout();
				if (const auto moved = std::ranges::find(groups_, kind, &Group::kind); moved != groups_.end())
					set_items_offset(itemsScroller_.scroll_offset().y + moved->header.y - headerY);
				queue_thumbnails();
				invalidate();
				if (detailKindsHandler_) detailKindsHandler_(kinds);
				return 0;
			}
			if (group != groups_.end())
			{
				for (const auto& cell : detail_cells(group->kind, group->columns, metric(180), metric(84)))
					if (cell.bounds.contains(point) && sortHandler_)
					{
						const auto field = detail_fields[static_cast<size_t>(cell.column)];
						sortHandler_(field, sortField_ == field ? !sortAscending_ : true);
						break;
					}
				return 0;
			}
		}
		const int index = hit_test_item(point);
		pressedIndex_ = index;
		if (index >= 0)
		{
			fileDragStart_ = point;
			deferSingleSelection_ = !control && !shift && active_selection().contains(index) &&
			                        active_selection().size() > 1;
			if (!deferSingleSelection_) active_selection().click(index, control, shift);
			notify_selection();
			pane_.frame().capture_pointer(true);
		}
		else
		{
			draggingMarquee_ = true;
			marqueeStart_ = marqueeCurrent_ = point;
			active_selection().begin_marquee(control || shift);
			active_selection().marquee(itemFlow_.children, {point.x, point.y, 0, 0});
			notify_selection();
			pane_.frame().capture_pointer(true);
		}
		invalidate();
		return 0;
	}

	bool ImageCanvas::handle_mouse_move(const ui::MouseInput& mouse)
	{
		const int x = mouse.point.x;
		const int y = mouse.point.y;
		if (quickZoom_)
		{
			update_quick_zoom({x, y});
			return 0;
		}
		if (draggingSplitCompare_)
		{
			const auto area = split_compare_area();
			splitComparePos_ = std::clamp((x - area.x) / static_cast<double>((std::max)(1, area.width)), 0.0, 1.0);
			pane_.frame().set_cursor(::platform::cursor::left_right);
			invalidate();
			return 0;
		}
		if (draggingCompareScrubber_)
		{
			compareVideoPos_ = std::clamp((x - compareScrubberBounds_.x) /
			                                  static_cast<double>((std::max)(1, compareScrubberBounds_.width)),
			                              0.0, 1.0);
			request_compare_video_frames(compareVideoPos_);
			invalidate();
			return 0;
		}
		if (draggingZoomNav_ && !zoomNavBounds_.is_empty())
		{
			const auto& zv = active_view();
			const auto dest = image_destination(effective_scale(activeComparison_), activeComparison_);
			const double fx = std::clamp((x - zoomNavBounds_.x) / static_cast<double>(zoomNavBounds_.width), 0.0,
			                             1.0);
			const double fy = std::clamp((y - zoomNavBounds_.y) / static_cast<double>(zoomNavBounds_.height), 0.0,
			                             1.0);
			const int targetX = dest.x + static_cast<int>(std::lround(fx * dest.width));
			const int targetY = dest.y + static_cast<int>(std::lround(fy * dest.height));
			pan_by(zv.bounds.x + zv.bounds.width / 2 - targetX, zv.bounds.y + zv.bounds.height / 2 - targetY);
			return 0;
		}
		if (draggingOtherShown_)
		{
			const auto destination = photo_destination();
			if (otherShownDragHandler_ && destination.width > 0 && destination.height > 0)
				otherShownDragHandler_({(x - otherShownDragStart_.x) / static_cast<double>(destination.width),
				                        (y - otherShownDragStart_.y) / static_cast<double>(destination.height)},
				                       false);
			pane_.frame().set_cursor(::platform::cursor::size_all);
			return 0;
		}
		if (panningImage_)
		{
			const int ramp = metric(120);
			const app::pointi offset{ui::ZoomModel::accelerated_pan_offset(x - imageDragOrigin_.x, ramp),
			                         ui::ZoomModel::accelerated_pan_offset(y - imageDragOrigin_.y, ramp)};
			pan_by(offset.x - imageDragPoint_.x, offset.y - imageDragPoint_.y);
			imageDragPoint_ = offset;
			pane_.frame().set_cursor(::platform::cursor::size_all);
			return 0;
		}
		if (selectingZoom_)
		{
			zoomSelectionCurrent_ = {x, y};
			invalidate();
			return 0;
		}
		if (pressedIndex_ >= 0 && mouse.leftButton)
		{
			const app::sizei threshold{4, 4};
			if (std::abs(x - fileDragStart_.x) >= threshold.width ||
			    std::abs(y - fileDragStart_.y) >= threshold.height)
				draggingFiles_ = true;
			if (draggingFiles_)
			{
				auto paths = selected_paths();
				draggingFiles_ = false;
				deferSingleSelection_ = false;
				pressedIndex_ = -1;
				pane_.frame().capture_pointer(false);
				if (fileDragHandler_ && !paths.empty()) fileDragHandler_(std::move(paths));
				return 0;
			}
		}
		if (draggingStripSize_)
		{
			resize_strip_at(x);
			return 1;
		}
		if (scrollDrag_ == ScrollDrag::thumbnails)
		{
			thumbnailScroll_.set_thumb_position(x - scrollDragOffset_);
			stripOffset_ = thumbnailScroll_.offset;
			rebuild_layout();
			queue_thumbnails();
			invalidate();
			return 0;
		}
		if (draggingMarquee_)
		{
			marqueeCurrent_ = {x, y};
			const app::recti area{(std::min)(marqueeStart_.x, marqueeCurrent_.x),
			                      (std::min)(marqueeStart_.y, marqueeCurrent_.y),
			                      std::abs(marqueeCurrent_.x - marqueeStart_.x),
			                      std::abs(marqueeCurrent_.y - marqueeStart_.y)};
			active_selection().marquee(itemFlow_.children, area);
			notify_selection();
			invalidate();
			return 0;
		}
		const int prevHoverIndex = hoverIndex_;
		const int prevHoverToggle = hoverToggle_;
		hoverIndex_ = hit_test_item({x, y});
		hoverToggle_ = -1;
		if (itemsListed_)
			for (size_t index = 0; index < groups_.size(); ++index)
				if (groups_[index].toggle.contains({x, y}))
				{
					hoverToggle_ = static_cast<int>(index);
					break;
				}
		if (hoverToggle_ >= 0) pane_.frame().set_cursor(::platform::cursor::link);
		else if (otherShownDragHandler_ && other_shown_frame().contains({x, y}) &&
		         primaryView_.bounds.contains({x, y}))
			pane_.frame().set_cursor(::platform::cursor::size_all);
		else if (immersive_zoom()) pane_.frame().set_cursor(::platform::cursor::size_all);
		else if (inspect_hit({x, y})) pane_.frame().set_cursor(::platform::cursor::zoom);
		else pane_.frame().set_cursor(::platform::cursor::normal);
		if (hoverIndex_ != prevHoverIndex || hoverToggle_ != prevHoverToggle) invalidate();
		return 0;
	}

	bool ImageCanvas::handle_left_button_up(const ui::MouseInput& mouse)
	{
		if (quickZoom_)
		{
			end_quick_zoom();
			return 0;
		}
		if (draggingSplitCompare_)
		{
			draggingSplitCompare_ = false;
			pane_.frame().capture_pointer(false);
			return 0;
		}
		if (draggingCompareScrubber_)
		{
			draggingCompareScrubber_ = false;
			pane_.frame().capture_pointer(false);
			return 0;
		}
		if (draggingZoomNav_)
		{
			draggingZoomNav_ = false;
			pane_.frame().capture_pointer(false);
			return 0;
		}
		if (draggingOtherShown_)
		{
			draggingOtherShown_ = false;
			pane_.frame().capture_pointer(false);
			return 0;
		}
		if (panningImage_)
		{
			panningImage_ = false;
			pane_.frame().capture_pointer(false);
			return 0;
		}
		if (selectingZoom_)
		{
			selectingZoom_ = false;
			pane_.frame().capture_pointer(false);
			const app::recti selection{(std::min)(zoomSelectionStart_.x, zoomSelectionCurrent_.x),
			                           (std::min)(zoomSelectionStart_.y, zoomSelectionCurrent_.y),
			                           std::abs(zoomSelectionCurrent_.x - zoomSelectionStart_.x),
			                           std::abs(zoomSelectionCurrent_.y - zoomSelectionStart_.y)};
			if (selection.width >= metric(8) && selection.height >= metric(8))
			{
				const app::pointi center{selection.x + selection.width / 2, selection.y + selection.height / 2};
				const auto& active = active_view();
				const app::recti bounds = active.bounds;
				const double scale = active.zoom.effective_scale(active.bounds) *
				                     (std::min)(static_cast<double>(bounds.width) / selection.width,
				                                static_cast<double>(bounds.height) / selection.height);
				set_zoom(scale, center);
				pan_by(bounds.x + bounds.width / 2 - center.x, bounds.y + bounds.height / 2 - center.y);
			}
			invalidate();
			return 0;
		}
		if (draggingStripSize_)
		{
			resize_strip_at(mouse.point.x);
			draggingStripSize_ = false;
			pane_.frame().capture_pointer(false);
			return 1;
		}
		if (scrollDrag_ != ScrollDrag::none)
		{
			scrollDrag_ = ScrollDrag::none;
			pane_.frame().capture_pointer(false);
		}
		if (draggingMarquee_)
		{
			draggingMarquee_ = false;
			draggingStripSize_ = false;
			pane_.frame().capture_pointer(false);
		}
		if (deferSingleSelection_ && pressedIndex_ >= 0)
		{
			active_selection().click(pressedIndex_, false, false);
			notify_selection();
		}
		const bool hadPressed = pressedIndex_ >= 0;
		deferSingleSelection_ = false;
		pressedIndex_ = -1;
		if (hadPressed) pane_.frame().capture_pointer(false);
		invalidate();
		return 0;
	}

	bool ImageCanvas::handle_mouse_wheel(const ui::MouseInput& mouse)
	{
		const app::pointi point = mouse.point;
		if (fullscreen_ && !immersive_zoom() && itemsViewport_.contains({point.x, point.y}))
		{
			stripOffset_ = std::clamp(stripOffset_ - mouse.wheelDelta / 120 * 96, 0, thumbnailScroll_.maximum());
			rebuild_layout();
			queue_thumbnails();
			invalidate();
			return 0;
		}
		if (quickZoom_)
		{
			quickZoomScale_ = std::clamp(quickZoomScale_ * (mouse.wheelDelta > 0 ? 1.25 : 0.8), 0.05, 16.0);
			update_quick_zoom({point.x, point.y});
			return 0;
		}
		if (mouse.control)
		{
			activeComparison_ = comparison_hit({point.x, point.y});
			step_zoom(mouse.wheelDelta > 0 ? 1 : -1, {point.x, point.y});
			return 0;
		}
		if (immersive_zoom())
		{
			step_focus(mouse.wheelDelta > 0 ? -1 : 1);
			return 0;
		}
		if (image_hit({point.x, point.y}))
		{
			step_focus(mouse.wheelDelta > 0 ? -1 : 1);
			return 0;
		}
		if (point.x < mediaColumnBounds_.right() || mode_ == ItemMode::single)
		{
			if (mediaScroller_.can_scroll()) mediaScroller_.offset(*this, 0, -mouse.wheelDelta * metric(72) / 120);
		}
		else if (itemsListed_)
			set_items_offset(itemsScroller_.scroll_offset().y - mouse.wheelDelta * metric(72) / 120);
		return 0;
	}

	bool ImageCanvas::handle_key_down(const ui::KeyInput& key)
	{
		const bool control = key.control;
		const bool shift = key.shift;
		const bool plain = !control && !shift && !key.alt;
		const bool activeFit = active_view().zoom.is_effectively_fit(active_view().bounds);
		const app::recti activeBounds = active_view().bounds;
		if (quickZoom_ && plain && key.key == ::platform::key::space)
		{
			commit_quick_zoom();
			pane_.frame().capture_pointer(false);
			return 1;
		}
		if (!key.alt && fullscreen_ && (control || activeFit) &&
		    (key.key == ::platform::key::left || key.key == ::platform::key::right))
		{
			step_fullscreen_selection(key.key == ::platform::key::left ? -1 : 1, control);
			return 0;
		}
		if (control && key.key == ::platform::key::d1)
		{
			const app::pointi center{activeBounds.x + activeBounds.width / 2,
			                         activeBounds.y + activeBounds.height / 2};
			set_zoom(1.0, center);
			active_view().zoom.set_center(0.5, 0.5);
			invalidate();
			return 0;
		}
		if (control && key.key == ::platform::key::d0)
		{
			if (active_view().zoom.is_fit())
				set_zoom(active_view().zoom.explicit_scale(),
				         {activeBounds.x + activeBounds.width / 2, activeBounds.y + activeBounds.height / 2});
			else set_fit(true);
			return 0;
		}
		if (control && (key.key == ::platform::key::numpad_add || key.key == ::platform::key::numpad_subtract))
		{
			zoom(key.key == ::platform::key::numpad_add ? 1.25 : 0.8);
			return 0;
		}
		if (!activeFit && (key.key == ::platform::key::left || key.key == ::platform::key::right ||
		                   key.key == ::platform::key::up || key.key == ::platform::key::down))
		{
			pan_by(key.key == ::platform::key::left    ? metric(48)
			       : key.key == ::platform::key::right ? -metric(48)
			                                           : 0,
			       key.key == ::platform::key::up     ? metric(48)
			       : key.key == ::platform::key::down ? -metric(48)
			                                          : 0);
			return 0;
		}
		if (!activeFit && (key.key == ::platform::key::page_up || key.key == ::platform::key::page_down))
		{
			pan_by(0, key.key == ::platform::key::page_up ? activeBounds.height : -activeBounds.height);
			return 0;
		}
		if (!activeFit && (key.key == ::platform::key::home || key.key == ::platform::key::end))
		{
			const double edge = key.key == ::platform::key::home ? 0.0 : 1.0;
			active_view().zoom.set_center(edge, edge);
			invalidate();
			return 0;
		}
		if (control && !shift && !key.alt && key.key == ::platform::key::space && active_selection().focus() >= 0)
		{
			active_selection().click(active_selection().focus(), true, false);
			notify_selection();
			invalidate();
			return 0;
		}
		// Enter and Space are the window's, as Diffractor's: they open, go full screen, play and pause.
		if (plain && key.key == ::platform::key::escape) return back_out() ? 1 : 0;
		if (plain && key.key == ::platform::key::z && displayed_image())
		{
			const auto& zoom = active_view().zoom;
			if (zoom.is_fit())
				set_zoom(zoom.explicit_scale(),
				         {activeBounds.x + activeBounds.width / 2, activeBounds.y + activeBounds.height / 2});
			else set_fit(true);
			return 1;
		}
		int next = -1;
		if (key.key == ::platform::key::left) next = spatial_neighbor(active_selection().focus(), -1, 0);
		if (key.key == ::platform::key::right) next = spatial_neighbor(active_selection().focus(), 1, 0);
		if (key.key == ::platform::key::up) next = spatial_neighbor(active_selection().focus(), 0, -1);
		if (key.key == ::platform::key::down) next = spatial_neighbor(active_selection().focus(), 0, 1);
		if (key.key == ::platform::key::home && !files_.empty()) next = 0;
		if (key.key == ::platform::key::end && !files_.empty()) next = static_cast<int>(files_.size()) - 1;
		if (key.key == ::platform::key::page_up) next = spatial_neighbor(active_selection().focus(), 0, -2);
		if (key.key == ::platform::key::page_down) next = spatial_neighbor(active_selection().focus(), 0, 2);
		if (next >= 0)
		{
			if (fullscreen_) select_fullscreen_item(next, control);
			else
			{
				active_selection().navigate(next, control, shift);
				ensure_visible(next);
				notify_selection();
			}
			invalidate();
			return 0;
		}
		return 0;
	}

	bool ImageCanvas::handle_input(const InputEvent event, const ui::MouseInput& mouse, const ui::KeyInput& key)
	{
		switch (event)
		{
		case InputEvent::leftButtonDown: return handle_left_button_down(mouse);
		case InputEvent::leftButtonDoubleClick:
		{
			const int index = hit_test_item(mouse.point);
			if (index >= 0 && activationHandler_) activationHandler_(files_[index]);
			return 0;
		}
		case InputEvent::rightButtonDown:
		{
			const app::pointi point = mouse.point;
			if (mouse.shift && (image_hit(point) || comparison_hit(point)))
			{
				activeComparison_ = comparison_hit(point);
				suppressContextMenu_ = true;
				step_zoom(-1, point);
				return 0;
			}
			const int index = hit_test_item(point);
			if (index >= 0 && !active_selection().contains(index))
			{
				// The context menu acts on this item, so it is the one on show, as after a left click.
				if (fullscreen_) select_fullscreen_item(index, false);
				else
				{
					active_selection().click(index, false, false);
					notify_selection();
				}
				invalidate();
			}
			return 0;
		}
		case InputEvent::rightButtonUp: return 0;
		case InputEvent::move: return handle_mouse_move(mouse);
		case InputEvent::leave:
		{
			const bool changed = hoverIndex_ != -1 || hoverToggle_ != -1;
			hoverIndex_ = -1;
			hoverToggle_ = -1;
			hide_scroll_bubble();
			if (changed) invalidate();
			return 0;
		}
		case InputEvent::leftButtonUp: return handle_left_button_up(mouse);
		case InputEvent::captureLost:
			if (quickZoom_) end_quick_zoom();
			draggingSplitCompare_ = false;
			draggingCompareScrubber_ = false;
			draggingZoomNav_ = false;
			panningImage_ = false;
			draggingOtherShown_ = false;
			selectingZoom_ = false;
			draggingFiles_ = false;
			draggingStripSize_ = false;
			draggingMarquee_ = false;
			deferSingleSelection_ = false;
			pressedIndex_ = -1;
			scrollDrag_ = ScrollDrag::none;
			invalidate();
			return 0;
		case InputEvent::wheel: return handle_mouse_wheel(mouse);
		case InputEvent::keyDown: return handle_key_down(key);
		case InputEvent::contextMenu:
			if (suppressContextMenu_)
			{
				suppressContextMenu_ = false;
				return 0;
			}
			if (contextMenuHandler_) contextMenuHandler_(mouse.screenPoint);
			return 0;
		}
		return 0;
	}
}
