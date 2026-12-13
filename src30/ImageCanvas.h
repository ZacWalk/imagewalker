// ImageWalker by Zac Walker
// Declares the custom DIB-rendered image and file browsing surface.

#pragma once

#include "AppLayout.h"
#include "CanvasRenderer.h"
#include "Display.h"
#include "Dpi.h"
#include "Files.h"
#include "Input.h"
#include "LoadingModel.h"
#include "Media.h"
#include "SelectionModel.h"
#include "SelectionStack.h"
#include "VerboseMetadata.h"
#include "ZoomModel.h"
#include <libdesktop/ui/elements.h>
#include <libdesktop/ui/media_controls.h>
#include <libdesktop/ui/pane.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace iw
{
	namespace media
	{
		class Player;
	}

	class RetroView;

	namespace tests
	{
		class ImageCanvasAccess;
	}

	// The window's body while it browses: the items in their groups beside what the selection shows, or it alone full
	// screen. It draws in a pane of the window's tree (ImageCanvasPane), which owns it.
	class ImageCanvas final : public ::ui::element_host
	{
		friend class tests::ImageCanvasAccess;
	public:
		enum class ItemMode
		{
			// The folder's items, in groups, beside what the selection shows.
			items,
			// What the selection shows, alone.
			single
		};

		// One run of the items, all of a kind, as Diffractor groups a folder by type: its heading, with the button
		// that turns it to details or back, and its items, [first, last), as thumbnails or as rows under column
		// headings.
		struct Group
		{
			files::ItemKind kind{files::ItemKind::other};
			int first{};
			int last{};
			bool details{};
			app::recti header;
			app::recti toggle;
			app::recti columns;
			app::recti bounds;
		};

		explicit ImageCanvas(::ui::pane& pane);
		~ImageCanvas() override;
		ImageCanvas(const ImageCanvas&) = delete;
		ImageCanvas& operator=(const ImageCanvas&) = delete;

		// The frame its pane is made with.
		static ::ui::frame_style pane_style();

		// Readies the canvas once its window is there: its type icons, the player's controls and the view of what is
		// neither a photo nor a video.
		void create();
		bool load(const std::filesystem::path& path);
		// What the selection shows as, as Diffractor decides it - full screen's one item, or two compared - and the
		// kinds of what is selected, in the order they are listed.
		display::Form display_form() const;
		std::vector<files::ItemKind> selected_kinds() const;
		// Enter with nothing selected: the item after the focus, or the first; full screen moves to the next photo,
		// video or sound.
		void select_next();

		// The video or sound on show: it opens paused in the player as it is selected, and plays from here.
		void play_media(const std::filesystem::path& path);
		bool can_play_media() const;
		bool media_playing() const;
		void play_pause();
		// , and . jump back and on through the video or sound shown by the scrubber's step, playing or paused as it
		// was, as Diffractor's do; where it cannot seek there is nothing to jump through.
		bool can_seek_steps() const;
		void seek_steps(int steps);
		void toggle_mute();
		bool muted() const { return playback_.muted; }
		// The playback options the player follows, as Diffractor's do: how loud, whether what is selected plays at
		// once, what follows what ends, whether a file resumes, and the audio output. Play and pause set Autoplay, as
		// Diffractor remembers which was done last, and the controls the volume and mute; the window saves them all.
		void set_playback(const media::PlaybackOptions& options);
		const media::PlaybackOptions& playback() const { return playback_; }
		// The audio output the sound last played through, which is the system's default where none is chosen.
		const std::string& audio_output_played() const { return playedOutput_; }
		// The subtitle shown over the picture now, or nothing.
		const std::wstring& subtitle() const { return shownSubtitle_; }
		bool stop_media();
		// A key for a Commodore 64 running in the canvas, ahead of the window's own, while the canvas has the keyboard;
		// and whether one runs, which holds the screen saver off.
		bool machine_key(::platform::key key, ::platform::key_state keys);
		bool machine_running() const;
		// Photos one after another for a few seconds each, and videos and sounds played through, from the one shown
		// to the last; anything the user does stops it.
		bool slideshow() const { return slideshow_; }
		bool can_slideshow() const;
		void set_slideshow(bool on);
		const ::ui::media_transport_ptr& transport() const { return transport_; }
		void clear_preview();
		void invalidate_file(const std::filesystem::path& path);
		void invalidate_all_files();
		// Records dimensions read by a background probe without disturbing selection or thumbnails.
		void set_item_dimensions(const std::filesystem::path& path, int width, int height);
		void set_files(std::vector<std::filesystem::path> files);
		void set_items(std::vector<files::FolderItem> items, size_t totalItemCount);
		void set_mode(ItemMode mode);
		// Which kinds of item - a bit for each files::ItemKind - are listed as details rather than as thumbnails, each
		// kind's group its own way, as Diffractor's are.
		void set_detail_kinds(std::uint32_t kinds);
		std::uint32_t detail_kinds() const { return detailKinds_; }
		// Told when a group's own button turns its kind to details or back.
		void set_detail_kinds_handler(std::function<void(std::uint32_t)> handler)
		{
			detailKindsHandler_ = std::move(handler);
		}
		// The groups the items are listed in, in order, as last laid out.
		const std::vector<Group>& groups() const { return groups_; }
		void set_fullscreen(bool fullscreen);
		void set_file_properties_visible(bool visible);
		bool file_properties_visible() const { return propertiesExpanded_; }
		void set_verbose_metadata(bool visible);
		bool verbose_metadata() const { return verboseMetadata_; }
		void set_verbose_metadata_handler(std::function<void(bool)> handler)
		{
			verboseMetadataHandler_ = std::move(handler);
		}
		void toggle_pin(const std::filesystem::path& path);
		void clear_pin();
		const std::filesystem::path& pinned_path() const { return pinnedPath_; }
		bool is_pinned(const std::filesystem::path& path) const;
		std::optional<files::DecodedImage> cached_thumbnail(const std::filesystem::path& path) const;
		void set_split_compare(bool on);
		void toggle_split_compare();
		bool split_compare() const { return splitCompare_; }
		void set_stack_actions(selection_stack::Actions actions);
		void set_thumbnail_selector_visible(bool visible);
		bool thumbnail_selector_visible() const { return thumbnailsExpanded_; }
		void set_sort(files::SortField field, bool ascending);
		void set_dpi(unsigned int dpi);
		void set_thumbnail_size(int size);
		int thumbnail_size() const { return thumbnailSize_; }

		void set_activation_handler(std::function<void(const std::filesystem::path&)> handler)
		{
			activationHandler_ = std::move(handler);
		}

		void set_selection_handler(std::function<void()> handler) { selectionHandler_ = std::move(handler); }
		void set_zoom_mode_handler(std::function<void(bool)> handler) { zoomModeHandler_ = std::move(handler); }
		struct CommandHandlers
		{
			std::function<void()> enterFullscreen{};
			std::function<void()> leaveFullscreen{};
			std::function<void()> toggleProperties{};
			std::function<void()> toggleThumbnails{};
			std::function<void(int)> resizeThumbnails{};
			std::function<void()> openWith{};
		};
		void set_command_handlers(CommandHandlers handlers) { commandHandlers_ = std::move(handlers); }

		void set_context_menu_handler(std::function<void(app::pointi)> handler)
		{
			contextMenuHandler_ = std::move(handler);
		}

		void set_drop_handler(std::function<void(const std::vector<std::filesystem::path>&)> handler)
		{
			dropHandler_ = std::move(handler);
		}

		void set_clear_filter_handler(std::function<void()> handler) { clearFilterHandler_ = std::move(handler); }

		void set_sort_handler(std::function<void(files::SortField, bool)> handler)
		{
			sortHandler_ = std::move(handler);
		}

		void set_progress_handler(std::function<void(size_t, size_t)> handler)
		{
			progressHandler_ = std::move(handler);
		}

		void set_load_error_handler(std::function<void(const std::filesystem::path&)> handler)
		{
			loadErrorHandler_ = std::move(handler);
		}

		void set_information_progress_handler(std::function<void(size_t, size_t)> handler)
		{
			informationProgressHandler_ = std::move(handler);
		}

		void set_file_drag_handler(std::function<void(std::vector<std::filesystem::path>)> handler)
		{
			fileDragHandler_ = std::move(handler);
		}

		// The pointer resting on a button the canvas draws - the player's - for the window's bubbles.
		void set_command_hover_handler(std::function<void(const ::ui::command_ptr&, core::recti)> handler)
		{
			commandHoverHandler_ = std::move(handler);
		}

		// Told the picture the selection shows - the photo, each frame of the video - or none, as it changes, and
		// whether it is a still - a photo - which another screen showing it too zooms apart from the window.
		void set_presentation_handler(std::function<void(::core::const_surface_ptr, bool)> handler);
		// Told the subtitle on show over the video as it changes, and at once the one on show now.
		void set_subtitle_handler(std::function<void(std::wstring_view)> handler);
		// Told what the canvas shows of the photo, as fractions of it, where it shows less than all of it, as that
		// changes: another screen frames it.
		void set_shown_handler(std::function<void(std::optional<::core::rectd>)> handler);
		// What another screen shows of the photo, as fractions of it, where less than all of it: framed on the photo,
		// and the frame dragged moves it - told as the drag's delta, fractions of the photo, and whether it begins.
		void set_other_shown(std::optional<::core::rectd> part);
		void set_other_shown_drag_handler(std::function<void(::core::pointd, bool)> handler)
		{
			otherShownDragHandler_ = std::move(handler);
		}
		// Where the frame round what another screen shows is drawn, in the canvas's pixels; empty where there is none.
		app::recti other_shown_frame() const;

		void set_fit(bool fit);
		bool fit() const { return primaryView_.zoom.is_fit(); }
		void zoom(double factor);
		// The scale the picture is shown at, as a percentage, and showing it at its own size.
		int zoom_percent() const;
		// The picture zoomed is fitted to the canvas, and zoomed past that, filling the canvas with the bars hidden.
		bool zoom_fits() const { return active_view().zoom.is_fit(); }
		bool zoomed_in() const { return immersive_zoom(); }
		void zoom_to_actual_size();
		bool has_displayed_image() const { return displayed_image() != nullptr; }
		// A picture is being decoded, or waits to be.
		bool loading() const { return imageInFlight_ || pendingImage_ || pendingComparison_; }
		// The items' thumbnails, or a summary's collage, are being made.
		bool thumbnails_loading() const { return thumbnailsInFlight_ || collageInFlight_; }
		bool can_zoom() const { return !media_preview() && has_displayed_image() && !retro_in_place(); }
		std::vector<std::filesystem::path> selected_paths() const;
		size_t selection_count() const { return active_selection().size(); }
		int focused_index() const { return active_selection().focus(); }
		void select_all();
		void clear_selection();
		bool cancel_transient_state();
		bool back_out();
		void select_index(int index, bool extend, bool toggle);
		void step_focus(int direction);
		// The menu a right-click at point, in the canvas's client pixels, opens.
		void context_menu(app::pointi screenPoint);

		// The panel's texts - the description and its fields, the metadata's prose - share one selection, which a
		// press on one gives the keyboard and a press anywhere else takes back, leaving what is selected shown. While
		// one has the keyboard, Copy copies what is selected in it, Select all selects all of it, and Escape clears it.
		bool text_has_keyboard() const;
		bool text_selected() const;
		bool copy_text_selection() const;
		bool select_all_text();
		bool clear_text_selection();
		void release_texts();
		// What a right-click at screenPoint on the panel's text or title offers above the files' menu.
		std::vector<::ui::command_ptr> text_commands(app::pointi screenPoint);
		// Whether a text the panel shows is at loc, in the canvas's client pixels.
		bool text_at(core::pointi loc) const;

		// frame_host / element_host
		void on_window_layout(render::measure_context& mc, core::sizei extent, bool is_minimized) override;
		void on_window_paint(render::draw_context& dc) override;
		bool on_event(const ::ui::frame_event& e) override;
		void track_menu(core::recti bounds, const std::vector<::ui::command_ptr>& commands) override;
		void controller_changed() override;
		::ui::frame& frame() const override;
		::ui::frame& owner() override;
		::ui::controller_ptr controller_from_location(core::pointi loc, ::ui::hit_test_context& ctx) override;
		void invalidate_element(const ::ui::element& e) override;
		void invalidate(::ui::host_invalid what) override;
		void on_window_destroy();
		void on_pointer_move(const ::platform::pointer_event& e);
		void on_pointer_down(const ::platform::pointer_event& e);
		void on_pointer_up(const ::platform::pointer_event& e);
		void on_double_click(const ::platform::pointer_event& e);
		void on_pointer_leave(const ::platform::pointer_event& e);
		bool on_wheel(const ::platform::wheel_event& e);
		bool on_pinch(core::pointi loc, int delta, bool begins);
		void pan_start(core::pointi start);
		void pan(core::pointi start, core::pointi current);
		void pan_end(core::pointi start, core::pointi final);
		bool key_down(::platform::key key, ::platform::key_state keys);
		// A key the canvas uses for what it is doing before the window's shortcuts: Space ends a held zoom.
		bool claims_key(::platform::key key, ::platform::key_state keys) const;
		void tick();
		void command_hover(const ::ui::command_ptr& command, core::recti bounds);
		::platform::drop_effect drag_over(const ::platform::clipboard_data& data, ::platform::key_state keys,
		                                  core::pointi loc) override;
		::platform::drop_effect drag_drop(::platform::clipboard_data& data, ::platform::key_state keys,
		                                  core::pointi loc) override;
		void visit_elements(core::function_ref<void(::ui::element&, core::pointi)> visit) override;
		void restore_surface();
		const std::filesystem::path& path() const { return path_; }
		int splitter_position() const { return splitterPosition_; }
		void set_splitter_position(int position);

	private:
		struct ThumbnailRequest
		{
			std::filesystem::path path;
			std::uint64_t generation{};
			size_t index{};
			int width{};
			int height{};
		};

		struct ThumbnailResult : ThumbnailRequest
		{
			std::vector<std::uint32_t> pixels;
			int originalWidth{};
			int originalHeight{};
			int requestedEdge{};
		};

		struct Thumbnail
		{
			int width{};
			int height{};
			std::vector<std::uint32_t> pixels;
			int originalWidth{};
			int originalHeight{};
			int requestedEdge{};
		};

		struct ImageRequest
		{
			std::filesystem::path path;
			std::uint64_t generation{};
			int width{};
			int height{};
			bool fullSize{};
			bool comparison{};
		};

		struct ImageResult : ImageRequest
		{
			files::DecodedImage image;
			files::DecodedImage half;
			files::DecodedImage quarter;
		};

		// Bounces between the UI thread and the metadata queue, one chunk of paths per trip.
		struct MetadataJob
		{
			std::uint64_t generation{};
			std::vector<std::filesystem::path> paths;
			bool aggregate{};
			size_t selectionCount{};
			size_t offset{};
			std::vector<files::Metadata> values{};
		};

		struct Property
		{
			std::wstring name;
			std::wstring value;
			int nameWidth{};
			int valueWidth{};
			// The symbol a fact is shown with where it has no name of its own.
			icon_index icon{icon_index::none};
		};

		struct RetainedImage
		{
			std::filesystem::path path;
			files::DecodedImage initial;
			files::DecodedImage full;
			files::DecodedImage half;
			files::DecodedImage quarter;
		};

		// One presented image: the pane it occupies plus its independent fit, zoom, and pan state.
		struct ImageView
		{
			app::recti bounds;
			// Where the view was last laid out with the window's bars and panes shown: what zooming past fitting is
			// measured against, as the larger pane that zooming opens would move the mark if it were measured there.
			app::recti normalBounds;
			ui::ZoomModel zoom;
			int sourceWidth{};
			int sourceHeight{};
		};

		enum class ScrollDrag
		{
			none,
			thumbnails
		};

		enum class InputEvent
		{
			leftButtonDown,
			leftButtonDoubleClick,
			rightButtonDown,
			rightButtonUp,
			leftButtonUp,
			move,
			wheel,
			leave,
			contextMenu,
			keyDown,
			captureLost
		};

		enum class ThumbnailState : std::uint8_t
		{
			none,
			queued,
			resident,
			skipped,
			evicted
		};

		// One tile of the multi-selection collage. Each cell decodes at its own size rather than
		// borrowing the thumbnail cache, which is capped far below the size a collage cell reaches.
		struct CollageCell
		{
			std::filesystem::path path;
			int index{-1};
			files::ItemKind kind{files::ItemKind::other};
			app::sizei source;
			app::recti bounds;
			files::DecodedImage image;
			ThumbnailState state{ThumbnailState::none};
		};

		bool handle_input(InputEvent event, const ui::MouseInput& mouse = {}, const ui::KeyInput& key = {});
		bool handle_left_button_down(const ui::MouseInput& mouse);
		bool handle_mouse_move(const ui::MouseInput& mouse);
		bool handle_left_button_up(const ui::MouseInput& mouse);
		bool handle_mouse_wheel(const ui::MouseInput& mouse);
		bool handle_key_down(const ui::KeyInput& key);
		bool pointer(InputEvent event, core::pointi loc, ::platform::key_state keys, int wheel = 0);
		void handle_pointer_move(const ::platform::pointer_event& e);
		void handle_pointer_down(const ::platform::pointer_event& e);
		void handle_pointer_up(const ::platform::pointer_event& e);
		void handle_double_click(const ::platform::pointer_event& e);
		void handle_pointer_leave(const ::platform::pointer_event& e);
		void gesture_zoom(app::pointi point, std::uint64_t distance, bool begin);
		void gesture_pan(app::pointi point, bool begin);
		void paint_canvas(const ui::CanvasRenderer& renderer);
		void paint_items(const ui::CanvasRenderer& renderer);
		void paint_item_scrollbar(const ui::CanvasRenderer& renderer, const ui::ScrollBar& scroll);
		void paint_properties(const ui::CanvasRenderer& renderer);
		void paint_property_panel(const ui::CanvasRenderer& renderer, const std::wstring& title,
		                          const std::vector<Property>& rows, app::recti panel, bool expanded,
		                          std::uint8_t opacity) const;
		void paint_group(const ui::CanvasRenderer& renderer, const Group& group);
		void paint_detail_row(const ui::CanvasRenderer& renderer, int index);
		void paint_tile(const ui::CanvasRenderer& renderer, int index);
		void paint_strip(const ui::CanvasRenderer& renderer);
		void paint_collage(const ui::CanvasRenderer& renderer) const;
		bool collage_active() const;
		void rebuild_collage();
		void arrange_collage();
		void queue_collage();
		void apply_collage(std::uint64_t generation, size_t cell, files::DecodedImage image);
		void rebuild_layout();
		void invalidate() const { pane_.frame().invalidate(); }
		void mark_layout_dirty() { layoutDirty_ = true; }
		void ensure_layout()
		{
			if (layoutDirty_) rebuild_layout();
		}
		int metric(const int logicalValue) const { return ui::scale_metric(logicalValue, dpi_); }
		// Lays the items out in their groups from viewport's top, scrolled by offset: each group's heading, then its
		// items as justified rows of thumbnails or as rows of details. Answers the height they take.
		int layout_groups(app::recti viewport, int offset);
		bool group_details(files::ItemKind kind) const
		{
			return ((detailKinds_ >> static_cast<unsigned>(kind)) & 1u) != 0;
		}
		// The items' scroll bar: its offset kept within the list, the bands named after the groups, the selection
		// marked, and the minimap of the items painted again.
		void set_items_offset(int offset);
		void update_items_scroller();
		void paint_items_map();
		// The item the scroll bar's point stands for - the one whose middle is nearest it - and the bubble naming it.
		int scroll_item_at(app::pointi point) const;
		void show_scroll_bubble(app::pointi point);
		void hide_scroll_bubble();
		void rebuild_properties();
		// The rows the panel shows, from what is known of the items now; rebuild_properties also asks for the rest.
		void compose_properties();
		void rebuild_selection_stack();
		void queue_verbose_metadata(const std::filesystem::path& path);
		const verbose::Info* cached_verbose(const std::filesystem::path& path) const;
		void queue_compare_equality();
		void update_compare_pixel_equality();
		void request_compare_video_frames(double position);
		// Two videos newly compared start together at 0:00, as Diffractor's do, wherever either was left.
		void restart_compared_videos();
		bool comparing_videos() const;
		void paint_compare_chrome(const ui::CanvasRenderer& renderer) const;
		void paint_zoom_overlay(const ui::CanvasRenderer& renderer) const;
		app::recti split_compare_area() const;
		std::vector<int> selected_indices() const;
		void measure_properties();
		void measure_property_panels();
		app::recti measure_property_panel(const std::wstring& title, const std::vector<Property>& rows,
		                                  app::recti available, bool rightAligned, bool expanded) const;
		const files::Metadata* cached_metadata(const std::filesystem::path& path) const;
		std::vector<Property> summary_properties(int index, std::vector<std::filesystem::path>& pending) const;
		void queue_metadata(std::vector<std::filesystem::path> paths, bool aggregate, size_t selectionCount);
		void pump_metadata(MetadataJob job);
		void apply_metadata(const MetadataJob& job);
		void trim_metadata_cache();
		int hit_test_item(app::pointi point) const;
		app::recti item_rect(int index) const;
		void invalidate_item(int index) const;
		void invalidate_image_pane() const;
		int splitter_x() const;
		void apply_splitter_x(int x, bool tracking);
		bool canvas_dragging() const;
		int media_scroll_offset() const { return mediaScroller_.scroll_offset().y; }
		app::recti media_viewport() const;
		void ensure_visible(int index);
		int spatial_neighbor(int index, int horizontal, int vertical) const;
		void notify_selection();
		void queue_thumbnails();
		void resize_strip_at(int x);
		void reset_thumbnail_cache();
		void request_image(ImageRequest request);
		void pump_image();
		void apply_image(ImageResult result);
		void retain_displayed_image();
		bool restore_retained_image(const std::filesystem::path& path, std::uint64_t generation);
		void clear_displayed_image();
		void trim_retained_images();
		void apply_thumbnail(ThumbnailResult result);
		bool update_item_dimensions(size_t index, int width, int height);
		static ThumbnailResult decode_thumbnail(const ThumbnailRequest& request);
		bool image_hit(app::pointi point) const;
		bool comparison_hit(app::pointi point) const;
		bool inspect_hit(app::pointi point) const;
		bool immersive_zoom() const;
		// Two items side by side, in Browse as in full screen, and the one on the right.
		bool comparison_active() const;
		int comparison_index() const;
		// What the selection asks the canvas to show, loaded: the item, or the pair compared.
		void show_selection();
		bool media_preview() const;
		void layout_media_preview();
		void paint_media_preview(const ui::CanvasRenderer& renderer) const;
		// A sound: its cover art where it has one, over the bars of what is heard, then its name and what plays.
		void paint_sound(const ui::CanvasRenderer& renderer) const;
		void paint_visualizer(const ui::CanvasRenderer& renderer, app::recti band) const;
		// Asks for the display's next frame while a sound's bars move, and steps them to what is heard then.
		void animate_visualizer();
		// The shape a video is drawn in, as far as it is known yet: its picture's, its metadata's or its poster's.
		app::sizei video_shape() const;
		void paint_media_overlay(const ui::CanvasRenderer& renderer) const;
		void paint_comparison_info(const ui::CanvasRenderer& renderer) const;
		// What is neither a photo nor a video, as Diffractor shows it (RetroView): made with the pane, told what is
		// shown, drawn in place of a file's icon - or a tune's panel in the player's picture area - and ticked.
		void create_retro();
		void show_retro();
		bool retro_in_place() const;
		void paint_retro(const ui::CanvasRenderer& renderer, app::recti bounds) const;
		bool paint_retro_tune(const ui::CanvasRenderer& renderer) const;
		void tick_retro();
		// Tells the presentation handler the picture on show where it is not the one last told.
		void update_presentation();
		// Tells the shown handler what the canvas shows of the photo where that is not what it last told.
		void update_shown();
		// A photo alone is on show, which another screen zooms apart and the two frame on each other.
		bool shows_photo() const;
		// Where the photo is drawn in the canvas, as paint_canvas draws it.
		app::recti photo_destination() const;
		void create_transport();
		void open_player(bool play);
		void update_transport();
		// Holds the screen saver and the system's sleep off while something plays, a slideshow runs or the canvas is
		// full screen.
		void update_screen_saver();
		// The picture a video has at a time, for the scrubber's bubble; made from the file off the UI thread.
		core::const_surface_ptr scrub_preview(double seconds);
		void step_slideshow();
		void show_slide(int index);
		int next_viewable(int from, int direction) const;
		// A video or sound that ended in Browse: the next item follows, or it plays again, as the playback options say.
		void follow_playback();
		// What follows an item that has ended, as Diffractor decides it.
		void continue_sequence(media::SequenceEnd end);
		// Whether a video or sound plays as it opens: in a slideshow, as the next of a sequence, or with Autoplay.
		bool plays_on_open() const;
		double fit_scale(bool comparison = false) const;
		double effective_scale(bool comparison) const;
		app::recti image_destination(double scale, bool comparison = false) const;
		void set_zoom(double scale, app::pointi focus);
		void step_zoom(int direction, app::pointi focus);
		void zoom_at(double factor, app::pointi focus);
		void reset_zoom(double scale);
		void pan_by(int x, int y);
		void begin_quick_zoom(app::pointi point);
		void begin_inspect_candidate(app::pointi point);
		void commit_quick_zoom();
		void update_quick_zoom(app::pointi point);
		void cancel_quick_zoom();
		void end_quick_zoom();
		void request_full_image();
		void request_comparison_image(int index);
		void select_fullscreen_item(int index, bool secondary);
		void step_fullscreen_selection(int direction, bool secondary);
		void step_displayed(int direction);
		void activate_index(int index);
		const files::DecodedImage* displayed_image() const;
		ui::SelectionModel& active_selection() { return fullscreen_ ? fullscreenSelection_ : selection_; }
		const ui::SelectionModel& active_selection() const { return fullscreen_ ? fullscreenSelection_ : selection_; }
		ImageView& active_view() { return activeComparison_ ? comparisonView_ : primaryView_; }
		const ImageView& active_view() const { return activeComparison_ ? comparisonView_ : primaryView_; }
		ImageView& view(const bool comparison) { return comparison ? comparisonView_ : primaryView_; }
		const ImageView& view(const bool comparison) const { return comparison ? comparisonView_ : primaryView_; }

		// The pane the canvas draws in, which owns it.
		::ui::pane& pane_;
		bool leftButton_{};
		double pinchDistance_{};
		std::filesystem::path path_;
		std::unique_ptr<media::Player> player_;
		// What the canvas shows itself of a Commodore 64's media, a SID tune, a tracker module or any other file.
		std::unique_ptr<RetroView> retro_;
		// The player's controls under its picture, which the canvas lays out, draws and offers to its frame.
		::ui::media_transport_ptr transport_;
		// The pictures the scrubber's bubble shows, for the video at previewsPath_.
		std::unique_ptr<::ui::media_previews> previews_;
		std::filesystem::path previewsPath_;
		app::recti mediaPicture_, mediaControls_;
		bool mediaHasPoster_{};
		// Where a sound's bars were last drawn, a frame is asked for to step them, and when they were stepped last.
		mutable app::recti visualizerBand_;
		mutable render::vertices_ptr visualizerVerts_;
		bool visualizerFrame_{};
		std::chrono::steady_clock::time_point visualizerStepped_{};
		media::PlaybackOptions playback_;
		std::string playedOutput_;
		// The end of what plays has been followed; the next item opened plays on, continuing a sequence.
		bool endFollowed_{};
		bool playNext_{};
		bool slideshow_{};
		// The screen saver is held off: something plays, a slideshow runs or the canvas is full screen.
		bool holdingScreen_{};
		// The slideshow moving the selection itself, which any other change of it stops.
		bool steppingSlideshow_{};
		std::chrono::steady_clock::time_point slideShown_{};
		// What the picture area last drew of the player: its state and subtitle, drawn again as they change.
		int shownState_{-1};
		std::wstring shownSubtitle_;
		std::function<void(const ::ui::command_ptr&, core::recti)> commandHoverHandler_;
		std::function<void(::core::const_surface_ptr, bool)> presentationHandler_;
		// Told the subtitle on show as it changes, for another screen that shows the video too.
		std::function<void(std::wstring_view)> subtitleHandler_;
		// What the canvas shows of the photo, as last told, and what another screen shows of it, with the drag of its
		// frame and where that began.
		std::function<void(std::optional<::core::rectd>)> shownHandler_;
		std::optional<::core::rectd> shownTold_;
		std::optional<::core::rectd> otherShown_;
		std::function<void(::core::pointd, bool)> otherShownDragHandler_;
		bool draggingOtherShown_{};
		app::pointi otherShownDragStart_{};
		// The picture last told: the photo's pixels, sizes and generation, or 0 for none or a video's frames.
		std::uint64_t presentedKey_{~0ull};
		std::array<files::DecodedImage, 6> typeIcons_;
		std::array<files::DecodedImage, 6> detailTypeIcons_;
		std::array<bool, 6> typeIconAlpha_{};
		std::vector<files::FolderItem> items_;
		files::DecodedImage initialImage_;
		files::DecodedImage fullImage_;
		files::DecodedImage halfImage_;
		files::DecodedImage quarterImage_;
		files::DecodedImage comparisonImage_;
		std::filesystem::path comparisonPath_;
		std::filesystem::path normalDisplayedPath_;
		std::vector<std::filesystem::path> files_;
		std::vector<Thumbnail> thumbnails_;
		std::vector<ThumbnailState> thumbnailStates_;
		std::deque<size_t> thumbnailResidency_;
		std::vector<CollageCell> collage_;
		std::deque<RetainedImage> retainedImages_;
		ui::Element rootElement_;
		ui::Element itemFlow_;
		ui::Element propertyFlow_;
		std::vector<app::recti> itemBounds_;
		app::recti imagePane_;
		app::recti propertyPanelBounds_;
		app::recti comparisonPanelBounds_;
		app::recti propertyToggleBounds_;
		app::recti comparisonPropertyToggleBounds_;
		app::recti propertyHeaderBounds_;
		app::recti comparisonPropertyHeaderBounds_;
		app::recti stripHeaderBounds_;
		app::recti stripSizeBounds_;
		app::recti stripToggleBounds_;
		app::recti mediaColumnBounds_;
		app::recti splitterBounds_;
		app::recti itemsViewport_;
		::ui::scroller mediaScroller_;
		int splitterActive_{};
		// The items' scroll bar is libdesktop's, as Diffractor's is: its bands are the groups, a blue line marks each
		// item selected, and it is a minimap of the items at one scale, each a grey block where it lies.
		::ui::scroller itemsScroller_;
		::ui::scroll_map itemsMap_;
		// The list is laid out beside the picture, so the scroll bar is there to draw and to press: not in full
		// screen, nor while a zoom fills the canvas.
		bool itemsListed_{};
		// Where the items lie in the list, as a number that changes when any of them moves, and the map last painted
		// from it and the track.
		std::uint64_t itemsLayoutKey_{};
		std::uint64_t itemsMapKey_{~0ull};
		::ui::bubble_window_ptr scrollBubble_;
		int scrollBubbleItem_{-1};
		std::vector<Group> groups_;
		std::uint32_t detailKinds_{};
		std::function<void(std::uint32_t)> detailKindsHandler_;
		int hoverToggle_{-1};
		ui::HorizontalScroll thumbnailScroll_;
		struct ThumbnailMapLayout
		{
			core::sizei extent;
			core::sizei content;
			int thumbnailSize;
			core::color32 ink;
			bool operator==(const ThumbnailMapLayout&) const = default;
		};
		::ui::scroll_map thumbnailMap_;
		std::optional<ThumbnailMapLayout> thumbnailMapLayout_;
		ui::SelectionModel selection_;
		ui::SelectionModel fullscreenSelection_;
		std::vector<Property> properties_;
		std::vector<Property> comparisonProperties_;
		// The panel's heading: the item's name, with its grade where it has one, or what the selection is.
		std::wstring propertyTitle_;
		std::optional<int> propertyRating_;
		// Two items compared in Browse: their names and facts side by side.
		display::Comparison comparison_;
		std::map<std::filesystem::path, files::Metadata> metadataCache_;
		std::deque<std::filesystem::path> metadataOrder_;
		std::map<std::filesystem::path, verbose::Info> verboseCache_;
		std::deque<std::filesystem::path> verboseOrder_;
		std::uint64_t verboseGeneration_{};
		bool verboseMetadata_{};
		std::function<void(bool)> verboseMetadataHandler_;
		::ui::elements_ptr selectionStack_;
		::ui::property_tree_state_ptr treeState_;
		selection_stack::Actions stackActions_;
		// The actions the panel was built with last, which its menu's commands run, and the item its texts' selection is
		// in: shown again, the panel keeps it, and another item starts without one.
		selection_stack::Actions builtActions_;
		std::filesystem::path textsPath_;
		int selectionStackWidth_{};
		int selectionStackHeight_{};
		app::recti selectionStackBounds_;
		std::filesystem::path pinnedPath_;
		bool splitCompare_{};
		double splitComparePos_{0.5};
		bool draggingSplitCompare_{};
		std::array<app::recti, 2> paneMarkerBounds_{};
		int paneMarkerHeight_{};
		app::recti compareScrubberBounds_;
		double compareVideoPos_{};
		bool draggingCompareScrubber_{};
		std::uint64_t compareVideoGen_{};
		// The pair of videos the scrubber was started for, first and second; empty while none are compared.
		std::array<std::filesystem::path, 2> comparedVideos_;
		selection_stack::CompareEquality compareEquality_{selection_stack::CompareEquality::unknown};
		std::uint64_t compareEqualityGen_{};
		std::array<app::recti, 4> zoomBarButtons_{}; // Fit, Out, 100%, In
		app::recti zoomNavBounds_;
		bool draggingZoomNav_{};
		ImageView primaryView_;
		ImageView comparisonView_;
		ui::LoadingModel primaryLoading_;
		ui::LoadingModel comparisonLoading_;
		int thumbnailSize_{128};
		unsigned int dpi_{ui::default_dpi};
		size_t totalItemCount_{};
		size_t thumbnailTarget_{};
		bool fullSizePending_{};
		bool decodePending_{};
		bool decodeFailed_{};
		files::ItemKind displayedKind_{files::ItemKind::other};
		int hoverIndex_{-1};
		int pressedIndex_{-1};
		int contentHeight_{};
		int stripContentWidth_{};
		int stripOffset_{};
		int imageContentHeight_{};
		int splitterPosition_{-1};
		int scrollDragOffset_{};
		int wheelAccumulator_{};
		ScrollDrag scrollDrag_{ScrollDrag::none};
		bool layoutDirty_{true};
		bool hasFocus_{};
		bool draggingStripSize_{};
		bool draggingMarquee_{};
		bool deferSingleSelection_{};
		bool draggingFiles_{};
		size_t marqueeCount_{};
		app::pointi marqueeStart_{};
		app::pointi marqueeCurrent_{};
		app::pointi fileDragStart_{};
		bool fullscreen_{};
		ui::ZoomModel normalZoom_;
		bool activeComparison_{};
		bool propertiesExpanded_{true};
		bool comparisonPropertiesExpanded_{true};
		bool thumbnailsExpanded_{true};
		bool quickZoom_{};
		double quickZoomScale_{1.0};
		double quickZoomX_{0.5};
		double quickZoomY_{0.5};
		bool panningImage_{};
		bool selectingZoom_{};
		bool suppressContextMenu_{};
		app::pointi imageDragOrigin_{};
		app::pointi imageDragPoint_{};
		app::pointi zoomSelectionStart_{};
		app::pointi zoomSelectionCurrent_{};
		std::uint64_t gestureZoomDistance_{};
		double gestureZoomStart_{};
		app::pointi gesturePanPoint_{};
		ItemMode mode_{ItemMode::items};
		files::SortField sortField_{files::SortField::name};
		bool sortAscending_{true};

		// Background work is dispatched one job at a time per queue; these track what is outstanding.
		std::optional<ImageRequest> pendingImage_;
		std::optional<ImageRequest> pendingComparison_;
		bool imageInFlight_{};
		bool thumbnailsInFlight_{};
		bool collageInFlight_{};
		std::uint64_t generation_{};
		std::uint64_t imageGeneration_{};
		std::uint64_t comparisonGeneration_{};
		std::uint64_t metadataGeneration_{};
		std::uint64_t collageGeneration_{};
		int collageDecodeSize_{};
		size_t thumbnailsComplete_{};
		std::function<void(const std::filesystem::path&)> activationHandler_;
		std::function<void()> selectionHandler_;
		std::function<void(bool)> zoomModeHandler_;
		CommandHandlers commandHandlers_;
		std::function<void(app::pointi)> contextMenuHandler_;
		std::function<void(const std::vector<std::filesystem::path>&)> dropHandler_;
		std::function<void()> clearFilterHandler_;
		std::function<void(files::SortField, bool)> sortHandler_;
		std::function<void(size_t, size_t)> progressHandler_;
		std::function<void(const std::filesystem::path&)> loadErrorHandler_;
		std::function<void(size_t, size_t)> informationProgressHandler_;
		std::function<void(std::vector<std::filesystem::path>)> fileDragHandler_;

		// What its workers' results, its player's reports and its controls' callbacks come back through: nothing once
		// the canvas has gone - a headless pump may run a completion after the canvas that asked for it. Declared last,
		// so it goes first.
		::platform::ui_scope scope_;
	};

	// The canvas in the pane it draws in, which owns it: what the window holds.
	using ImageCanvasPane = ::ui::pane_of<ImageCanvas>;
}
