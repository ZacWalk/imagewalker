// ImageWalker by Zac Walker
// The player on the canvas, as Diffractor's: a video or sound shown alone opens in it - paused, unless Autoplay plays
// it - its picture drawn in the canvas with the subtitle over it and the controls that work it under it; what follows
// one that ends, as the playback options say; and the slideshow, which steps through the photos, videos and sounds.

#include "ImageCanvas.h"
#include "DesktopServices.h"
#include "MediaDecode.h"
#include "MediaPlayer.h"
#include "Paths.h"
#include "RetroView.h"
#include "Theme.h"

#include <libdesktop/ui/app.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <utility>

namespace iw
{
	namespace
	{
		constexpr auto center = ui::TextFormat::singleLine | ui::TextFormat::center | ui::TextFormat::verticalCenter |
		                        ui::TextFormat::endEllipsis;
		// How long each photo shows in a slideshow: Diffractor's delay.
		constexpr auto slideDelay = std::chrono::seconds(3);

		bool viewable(const files::ItemKind kind)
		{
			return kind == files::ItemKind::image || media::is_media(kind);
		}

		::ui::media_stream_kind transport_kind(const media::StreamKind kind)
		{
			switch (kind)
			{
			case media::StreamKind::audio: return ::ui::media_stream_kind::audio;
			case media::StreamKind::subtitle: return ::ui::media_stream_kind::subtitle;
			default: return ::ui::media_stream_kind::video;
			}
		}

		media::StreamKind player_kind(const ::ui::media_stream_kind kind)
		{
			switch (kind)
			{
			case ::ui::media_stream_kind::audio: return media::StreamKind::audio;
			case ::ui::media_stream_kind::subtitle: return media::StreamKind::subtitle;
			default: return media::StreamKind::video;
			}
		}

		double seconds_of(const std::int64_t ticks)
		{
			return static_cast<double>(ticks) / static_cast<double>(media::ticksPerSecond);
		}

		float volume_of(const media::PlaybackOptions& options)
		{
			return static_cast<float>(options.volume) / 100.0f;
		}
	}

	void ImageCanvas::create_transport()
	{
		::ui::media_icons icons;
		icons.play = icon_index::play;
		icons.pause = icon_index::pause;
		icons.volume = icon_index::volume;
		icons.muted = icon_index::mute;
		icons.streams = icon_index::streams;
		::ui::media_text text;
		text.play_keys = "Space";
		text.mute_keys = "F7";
		text.seek_keys = ::platform::format_keyboard_accelerator(
			{{::platform::key::comma, 0}, {::platform::key::period, 0}});
		::ui::media_transport_events events;
		// The transport is the canvas's, and calls these while both are there; through the scope all the same, as a
		// control let go in the middle of its own event lasts until the event returns.
		events.play_pause = scope_.guard([this] { play_pause(); });
		events.seek = scope_.guard([this](const double seconds, const bool scrubbing)
		{
			if (!player_) return;
			player_->seek(static_cast<std::int64_t>(std::llround(seconds * static_cast<double>(media::ticksPerSecond))),
			              scrubbing);
		});
		events.volume = scope_.guard([this](const double volume)
		{
			// The slider goes to full volume; past it is the Playback menu's 200%.
			playback_.volume = static_cast<int>(std::lround(std::clamp(volume, 0.0, 1.0) * 100.0));
			if (player_) player_->volume(volume_of(playback_));
		});
		events.mute = scope_.guard([this](const bool muted)
		{
			playback_.muted = muted;
			if (player_) player_->mute(muted);
			update_transport();
		});
		events.select_stream = scope_.guard([this](const ::ui::media_stream_kind kind, const int id)
		{
			if (player_) player_->select_stream(player_kind(kind), id);
		});
		events.preview = scope_.guard([this](const double seconds) { return scrub_preview(seconds); });
		transport_ = ::ui::make_media_transport(icons, std::move(events), std::move(text));
		transport_->tooltip_frame(pane_.frame());
		transport_->is_visible(false);
	}

	bool ImageCanvas::media_preview() const
	{
		return !path_.empty() && media::is_media(displayedKind_) && !collage_active() && !comparison_active();
	}

	bool ImageCanvas::can_play_media() const
	{
		return media_preview();
	}

	bool ImageCanvas::media_playing() const
	{
		return player_ && media_preview() && player_->status().state == media::PlaybackState::playing;
	}

	bool ImageCanvas::can_seek_steps() const
	{
		if (!player_ || !media_preview()) return false;
		const auto& status = player_->status();
		return status.canSeek && status.duration > 0 &&
		       (media::can_play(status.state) || status.state == media::PlaybackState::playing);
	}

	void ImageCanvas::seek_steps(const int steps)
	{
		if (!steps || !can_seek_steps()) return;
		const auto& status = player_->status();
		const auto step = static_cast<std::int64_t>(
			std::llround(::ui::default_media_seek_step * static_cast<double>(media::ticksPerSecond)));
		player_->seek(std::clamp(status.position + steps * step, std::int64_t{}, status.duration));
		update_transport();
	}

	void ImageCanvas::open_player(const bool play)
	{
		if (!media_preview()) return;
		if (player_ && paths::equal(player_->path(), path_))
		{
			const auto state = player_->status().state;
			if (state != media::PlaybackState::error && state != media::PlaybackState::closed)
			{
				if (play) player_->play();
				update_transport();
				return;
			}
		}
		// The player is the canvas's, and reports on the UI thread while both are there: through the scope, so nothing
		// reaches the canvas while its members go.
		if (!player_)
			player_ = media::create_player(pane_.frame(), scope_.guard([this](const media::PlaybackStatus& status)
			{
				if (!status.audioOutput.empty()) playedOutput_ = status.audioOutput;
				update_transport();
				// The picture area says what the player is doing until it shows a picture: opening, or why it cannot.
				if (static_cast<int>(status.state) != shownState_)
				{
					shownState_ = static_cast<int>(status.state);
					if (retro::is_rendered(path_) && status.state != media::PlaybackState::opening)
					{
						rebuild_selection_stack();
						rebuild_layout();
					}
					invalidate_image_pane();
				}
			}));
		// Each frame shown here is shown on another screen too, where one shows the selection.
		player_->set_picture_handler(scope_.guard([this](const ::core::const_surface_ptr& picture)
		{
			if (!presentationHandler_) return;
			// Neither a photo's key nor none's, so whatever shows next is told.
			presentedKey_ = 1;
			presentationHandler_(picture, false);
		}));
		player_->bounds(mediaPicture_);
		player_->volume(volume_of(playback_));
		player_->mute(playback_.muted);
		player_->audio_output(playback_.audioOutput);
		media::OpenOptions options;
		options.autoplay = play;
		options.resume = playback_.resume;
		options.chooseSubtitles = true;
		shownState_ = -1;
		shownSubtitle_.clear();
		if (subtitleHandler_) subtitleHandler_({});
		player_->open(path_, options);
		update_transport();
	}

	void ImageCanvas::play_media(const std::filesystem::path& path)
	{
		if (!paths::equal(path_, path) || !media_preview()) load(path);
		open_player(true);
		invalidate_image_pane();
	}

	void ImageCanvas::play_pause()
	{
		// Play is the player's alone: it never starts a slideshow, but stops one, as the key that started what plays.
		// It is remembered as Autoplay, as Diffractor remembers it: pausing turns Autoplay off, so the next file opens
		// paused, and playing turns it on, so the next plays.
		if (slideshow_)
		{
			if (media_playing()) playback_.autoPlay = false;
			set_slideshow(false);
			return;
		}
		if (!media_preview()) return;
		if (player_ && player_->status().state == media::PlaybackState::playing)
		{
			player_->pause();
			playback_.autoPlay = false;
		}
		else
		{
			open_player(true);
			playback_.autoPlay = true;
		}
		update_transport();
	}

	void ImageCanvas::toggle_mute()
	{
		playback_.muted = !playback_.muted;
		if (player_) player_->mute(playback_.muted);
		update_transport();
		if (!mediaControls_.is_empty()) pane_.frame().invalidate(mediaControls_);
	}

	void ImageCanvas::set_playback(const media::PlaybackOptions& options)
	{
		playback_ = options;
		playback_.volume = std::clamp(playback_.volume, 0, static_cast<int>(std::lround(media::loudestVolume * 100)));
		if (player_)
		{
			player_->volume(volume_of(playback_));
			player_->mute(playback_.muted);
			player_->audio_output(playback_.audioOutput);
		}
		update_transport();
		if (!mediaControls_.is_empty()) pane_.frame().invalidate(mediaControls_);
	}

	bool ImageCanvas::plays_on_open() const
	{
		// Autoplay starts what opens rather than what is open already: a video paused stays so as what is selected
		// around it changes.
		const auto state = player_ ? player_->status().state : media::PlaybackState::closed;
		const bool open = player_ && paths::equal(player_->path(), path_) && state != media::PlaybackState::closed &&
		                  state != media::PlaybackState::error;
		return slideshow_ || playNext_ || (playback_.autoPlay && !open);
	}

	bool ImageCanvas::stop_media()
	{
		// A Commodore 64 running stops with what plays: a task, a move or an undo takes the canvas from it.
		const bool machine = retro_ && retro_->stop_machine();
		// The previews' reader holds the file open, as the player does.
		previews_.reset();
		previewsPath_.clear();
		if (!player_) return machine;
		player_.reset();
		shownState_ = -1;
		shownSubtitle_.clear();
		if (subtitleHandler_) subtitleHandler_({});
		if (transport_) transport_->scrubber()->hide_bubble();
		update_transport();
		invalidate_image_pane();
		return true;
	}

	void ImageCanvas::update_transport()
	{
		if (!transport_) return;
		::ui::media_transport_state state;
		// The slider goes to full volume, where the Playback menu's 200% shows too.
		state.volume = (std::min)(static_cast<double>(playback_.volume) / 100.0, 1.0);
		state.muted = playback_.muted;
		if (media_preview())
		{
			// What the file's metadata says until the player has it open.
			state.can_play = true;
			const auto* metadata = cached_metadata(path_);
			if (metadata && metadata->hasDuration) state.end = seconds_of(metadata->duration);
			state.has_audio = displayedKind_ == files::ItemKind::audio || (metadata && metadata->hasAudio);
			if (player_)
			{
				const auto& status = player_->status();
				state.playing = status.state == media::PlaybackState::playing;
				state.can_seek = status.canSeek;
				if (status.hasDuration) state.end = seconds_of(status.duration);
				state.position = seconds_of(status.position);
				if (status.state != media::PlaybackState::opening && status.state != media::PlaybackState::closed)
					state.has_audio = status.hasAudio;
				for (const auto& stream : status.streams)
					state.streams.push_back(
						{transport_kind(stream.kind), stream.index, desktop::utf8(stream.name), stream.selected});
			}
		}
		transport_->update(state);
		update_screen_saver();
		animate_visualizer();
	}

	// The screen saver, and with it the system's sleep, waits while something plays, a slideshow runs, a Commodore 64
	// runs or the canvas is full screen, as Diffractor's does.
	void ImageCanvas::update_screen_saver()
	{
		const bool hold = media_playing() || slideshow_ || fullscreen_ || machine_running();
		if (hold == holdingScreen_) return;
		holdingScreen_ = hold;
		::platform::enable_screen_saver(!hold);
	}

	core::const_surface_ptr ImageCanvas::scrub_preview(const double seconds)
	{
		if (!media_preview() || displayedKind_ != files::ItemKind::video || !transport_) return {};
		if (!previews_ || !paths::equal(previewsPath_, path_))
		{
			const auto& state = transport_->state();
			// A picture for each of a few hundred steps along the timeline, and none closer than a tenth of a second.
			const auto step = (std::max)(0.1, (state.end - state.start) / 300.0);
			auto make = [path = path_, reader = std::shared_ptr<media::VideoReader>(),
			             tried = false](const double at, const std::stop_token& stop) mutable -> core::const_surface_ptr
			{
				if (!std::exchange(tried, true))
				{
					auto opened = std::make_shared<media::VideoReader>();
					if (opened->open(path, stop)) reader = std::move(opened);
				}
				if (!reader) return nullptr;
				const auto ticks = std::llround(at * static_cast<double>(media::ticksPerSecond));
				return media::picture_at(*reader, static_cast<std::int64_t>(ticks), {320, 320}, stop);
			};
			previewsPath_ = path_;
			auto ready = scope_.guard([this]
			{
				if (transport_) transport_->preview_ready();
			});
			previews_ = std::make_unique<::ui::media_previews>(std::move(make), std::move(ready), step);
		}
		return previews_->at(seconds);
	}

	void ImageCanvas::layout_media_preview()
	{
		mediaPicture_ = mediaControls_ = {};
		if (transport_) transport_->is_visible(false);
		if (!media_preview())
		{
			visualizerBand_ = {};
			if (player_) player_->bounds({});
			return;
		}
		const auto view = fullscreen_ ? primaryView_.bounds : primaryView_.bounds.intersection(media_viewport());
		if (view.width < metric(120) || view.height < metric(80))
		{
			if (player_) player_->bounds({});
			return;
		}
		const auto controls = metric(40);
		const auto gap = metric(fullscreen_ ? 4 : 8);
		mediaPicture_ = {view.x, view.y, view.width, (std::max)(0, view.height - controls - gap)};
		// In a window a video's picture takes its own shape, with its controls under it, the two centred as one.
		if (!fullscreen_ && displayedKind_ == files::ItemKind::video)
		{
			if (const auto shape = video_shape(); !shape.is_empty())
			{
				const auto fitted = ui::fit_centered(shape, mediaPicture_);
				const auto top = view.y + (std::max)(0, (view.height - fitted.height - gap - controls) / 2);
				mediaPicture_ = {view.x, top, view.width, fitted.height};
			}
		}
		mediaControls_ = {view.x + metric(4), mediaPicture_.bottom() + gap, (std::max)(0, view.width - metric(8)),
		                  controls};
		if (transport_) transport_->is_visible(true);
		// A sound's cover art is the canvas's to draw, over its bars.
		if (player_) player_->bounds(displayedKind_ == files::ItemKind::audio ? app::recti{} : mediaPicture_);
	}

	app::sizei ImageCanvas::video_shape() const
	{
		if (player_ && player_->picture())
		{
			const auto dimensions = player_->picture()->dimensions();
			return {dimensions.cx, dimensions.cy};
		}
		if (const auto* metadata = cached_metadata(path_);
		    metadata && metadata->videoWidth > 0 && metadata->videoHeight > 0)
			return {metadata->videoWidth, metadata->videoHeight};
		if (mediaHasPoster_) return {initialImage_.width, initialImage_.height};
		return {};
	}

	void ImageCanvas::paint_media_preview(const ui::CanvasRenderer& renderer) const
	{
		if (mediaPicture_.is_empty()) return;
		const auto text = theme::color_of(theme::Role::windowText);
		const auto secondary = theme::color_of(theme::Role::grayText);
		const auto* status = player_ ? &player_->status() : nullptr;
		const bool failed = status && status->state == media::PlaybackState::error;
		const bool opening = status && status->state == media::PlaybackState::opening;
		// Full screen a video stands on black, as a player shows one; in a window the picture and its controls stand
		// on the pane, as a photo does.
		if (fullscreen_ && displayedKind_ == files::ItemKind::video) renderer.fill(mediaPicture_, color{0, 0, 0, 255});
		// A SID tune's or a tracker module's panel, as it plays.
		if (paint_retro_tune(renderer)) return;
		if (displayedKind_ == files::ItemKind::audio)
		{
			paint_sound(renderer);
			return;
		}
		visualizerBand_ = {};
		// The player's own element draws its picture over this.
		if (player_ && player_->picture()) return;
		const auto area = mediaPicture_.inflate(-metric(14));
		if (area.is_empty()) return;
		if (mediaHasPoster_ && !failed)
		{
			const auto& poster = initialImage_;
			renderer.image({poster.width, poster.height, poster.pixels, false, imageGeneration_},
			               ui::fit_centered({poster.width, poster.height}, area));
			return;
		}
		// A video with no picture yet: its symbol, its name, and what the player is doing.
		files::FolderItem item{path_, displayedKind_};
		const auto* metadata = cached_metadata(path_);
		const auto y = area.y + area.height / 2;
		renderer.icon(icon_index::video, {area.x, y - metric(60), area.width, metric(32)}, secondary);
		renderer.text(display::title_of(item, metadata), {area.x, y - metric(22), area.width, metric(22)}, text,
		              center);
		std::wstring hint;
		if (failed) hint = status->error;
		else if (opening) hint = L"Opening...";
		else if (status && !status->notice.empty()) hint = status->notice;
		else if (!media_playing()) hint = L"Press Space to play";
		renderer.text(hint, {area.x, y + metric(2), area.width, metric(20)}, failed ? text : secondary, center);
	}

	// Diffractor's audio_control panel: cover art (when present) over the 64-bar vertex-buffer spectrum,
	// drawn inside libdesktop's common stack panel with the band keeping at least half the height.
	void ImageCanvas::paint_sound(const ui::CanvasRenderer& renderer) const
	{
		visualizerBand_ = {};
		auto* const dc = renderer.context();
		if (!dc) return;
		const auto panel = static_cast<core::recti>(mediaPicture_.inflate(-metric(8)));
		if (panel.is_empty()) return;

		::ui::draw_panel_background(*dc, panel);
		const render::scoped_clip clip(*dc, panel);

		const auto pad = ::core::round(::ui::panel_element::content_padding * dc->scale_factor);
		const auto inner = panel.inflate(-pad);
		if (inner.is_empty()) return;

		const auto* status = player_ ? &player_->status() : nullptr;
		const bool failed = status && status->state == media::PlaybackState::error;
		const bool hasArt = mediaHasPoster_ && !failed && initialImage_.width > 0 && initialImage_.height > 0;
		const int artMost = ::core::round((fullscreen_ ? 420.0 : 320.0) * dc->scale_factor);
		const int artWanted = hasArt ? (std::min)({::core::mul_div(initialImage_.height, inner.width(),
		                                                           initialImage_.width),
		                                           ::core::mul_div(inner.width(), 3, 5), artMost})
		                             : 0;
		const int bandMost = ::core::round((fullscreen_ ? 420.0 : 300.0) * dc->scale_factor);
		const int bandWanted = std::clamp(inner.width() / 2, ::core::round(96.0 * dc->scale_factor), bandMost);
		// Band keeps at least half the panel's height; cover art gives way first, as in Diffractor's audio_control.
		const int bandHeight = (std::min)(bandWanted, (std::max)(inner.height() / 2, inner.height() - artWanted - pad));
		const int artSpace = (std::max)(0, inner.height() - bandHeight - pad);

		core::recti bandRect(inner.left, inner.bottom - bandHeight, inner.right, inner.bottom);
		if (hasArt && artSpace > 0 && artWanted > 0)
		{
			const app::recti artLimit{inner.left, inner.top, inner.width(), artSpace};
			const auto& poster = initialImage_;
			renderer.image({poster.width, poster.height, poster.pixels, false, imageGeneration_},
			               ui::fit_centered({poster.width, poster.height}, artLimit));
		}
		else
		{
			bandRect = inner;
		}

		const auto inset = (std::max)(4, bandRect.height() / 10);
		const auto barsRect = bandRect.inflate(0, -inset);
		visualizerBand_ = {barsRect.left, barsRect.top, barsRect.width(), barsRect.height()};
		paint_visualizer(renderer, visualizerBand_);

		if (failed)
		{
			const auto text = theme::color_of(theme::Role::windowText);
			renderer.text(status->error, {bandRect.left, bandRect.top, bandRect.width(), metric(24)}, text, center);
		}
	}

	// Diffractor's exact 64-bar vertex-buffer visualizer via libdesktop's ui::audio_spectrum.
	void ImageCanvas::paint_visualizer(const ui::CanvasRenderer& renderer, const app::recti band) const
	{
		auto* const dc = renderer.context();
		if (!dc || band.is_empty()) return;
		const auto rect = static_cast<core::recti>(band);
		::ui::audio_spectrum::draw_resting_line(*dc, rect, dc->colors.alpha);
		if (!player_) return;
		if (!visualizerVerts_) visualizerVerts_ = dc->create_vertices();
		if (visualizerVerts_)
		{
			player_->scope()->render(visualizerVerts_, rect, {}, dc->colors.alpha);
			dc->draw_vertices(visualizerVerts_);
		}
	}

	void ImageCanvas::animate_visualizer()
	{
		if (visualizerFrame_ || !player_ || displayedKind_ != files::ItemKind::audio || visualizerBand_.is_empty())
			return;
		if (!media_playing() && player_->scope()->at_rest()) return;
		visualizerFrame_ = true;
		const auto asked = ::platform::request_frame(scope_.guard([this]
		{
			visualizerFrame_ = false;
			if (!player_ || visualizerBand_.is_empty()) return;
			const auto now = std::chrono::steady_clock::now();
			const auto elapsed = visualizerStepped_ == std::chrono::steady_clock::time_point{}
			                         ? 1.0 / 60.0
			                         : std::chrono::duration<double>(now - visualizerStepped_).count();
			visualizerStepped_ = now;
			if (player_->scope()->step(player_->now(), std::clamp(elapsed, 0.0, 0.1)))
				pane_.frame().invalidate(static_cast<core::recti>(visualizerBand_));
			animate_visualizer();
		}));
		if (!asked) visualizerFrame_ = false;
	}

	// The subtitle on show, over the foot of the picture: white on a dark band, as players show them.
	void ImageCanvas::paint_media_overlay(const ui::CanvasRenderer& renderer) const
	{
		if (!player_ || mediaPicture_.is_empty() || shownSubtitle_.empty()) return;
		std::vector<std::wstring_view> lines;
		for (std::wstring_view rest = shownSubtitle_; !rest.empty();)
		{
			const auto end = rest.find(L'\n');
			if (const auto line = rest.substr(0, end); !line.empty()) lines.push_back(line);
			rest = end == std::wstring_view::npos ? std::wstring_view{} : rest.substr(end + 1);
		}
		if (lines.empty()) return;
		const int lineHeight = renderer.measure_text(L"Ag").height + metric(2);
		int widest = 0;
		for (const auto line : lines) widest = (std::max)(widest, renderer.measure_text(line).width);
		const int width = (std::min)(widest + metric(24), mediaPicture_.width - metric(16));
		const int height = lineHeight * static_cast<int>(lines.size()) + metric(8);
		const app::recti band{mediaPicture_.x + (mediaPicture_.width - width) / 2,
		                      mediaPicture_.bottom() - height - metric(16), width, height};
		renderer.blend_fill(band, color{0, 0, 0, 168});
		for (size_t index = 0; index < lines.size(); ++index)
			renderer.text(lines[index],
			              {band.x + metric(8), band.y + metric(4) + static_cast<int>(index) * lineHeight,
			               band.width - metric(16), lineHeight},
			              color{255, 255, 255}, center);
	}

	bool ImageCanvas::claims_key(const ::platform::key key, const ::platform::key_state keys) const
	{
		// Copying from a document shown takes its text rather than the file.
		if (retro_ && retro_->claims_key(key, keys)) return true;
		return quickZoom_ && key == ::platform::key::space && !keys.control && !keys.shift && !keys.alt;
	}

	void ImageCanvas::command_hover(const ::ui::command_ptr& command, const core::recti bounds)
	{
		if (commandHoverHandler_) commandHoverHandler_(command, bounds);
	}

	void ImageCanvas::tick()
	{
		if (player_ && media_preview())
		{
			auto subtitle = player_->subtitle();
			if (subtitle != shownSubtitle_)
			{
				shownSubtitle_ = std::move(subtitle);
				if (!mediaPicture_.is_empty()) pane_.frame().invalidate(mediaPicture_);
				if (subtitleHandler_) subtitleHandler_(shownSubtitle_);
			}
		}
		animate_visualizer();
		if (slideshow_) step_slideshow();
		else follow_playback();
		tick_retro();
	}

	void ImageCanvas::follow_playback()
	{
		const bool ended = player_ && media_preview() && player_->status().state == media::PlaybackState::ended;
		if (!ended) endFollowed_ = false;
		// A menu or a command acts on the selection: what ends meanwhile waits at its end until it has gone.
		if (!ended || endFollowed_ || ::ui::is_command_active()) return;
		endFollowed_ = true;
		media::SequenceEnd end;
		end.playable = true;
		end.mediaEnded = true;
		end.repeat = playback_.repeat;
		end.autoAdvance = playback_.autoAdvance;
		continue_sequence(end);
	}

	// What follows an item that has ended: the next photo, video or sound - round to the first after the last with
	// Repeat all - the same item again, or the end, where a video or sound rests at its start, as Diffractor leaves it.
	void ImageCanvas::continue_sequence(media::SequenceEnd end)
	{
		const int current = active_selection().focus();
		end.canNext = current >= 0 && current < static_cast<int>(items_.size());
		int next = -1;
		if (end.canNext && end.repeat != media::Repeat::one && (end.slideshow || end.autoAdvance))
		{
			next = next_viewable(current, 1);
			end.hasNext = next >= 0;
			if (next < 0 && end.repeat == media::Repeat::all)
			{
				next = next_viewable(-1, 1);
				end.hasWrapped = next >= 0;
				end.wrappedIsCurrent = next == current;
			}
		}
		// What cannot play is never held on: playing it again would fail again.
		const bool failed = player_ && player_->status().state == media::PlaybackState::error;
		auto advance = media::advance(end);
		if (advance == media::Advance::hold && failed) advance = media::Advance::stop;
		switch (advance)
		{
		case media::Advance::hold:
			// Played again from its start, or a photo shown for another delay.
			if (end.mediaEnded && player_) player_->play();
			else slideShown_ = std::chrono::steady_clock::now();
			break;
		case media::Advance::advance:
			playNext_ = true;
			show_slide(next);
			playNext_ = false;
			break;
		case media::Advance::stop:
			if (end.mediaEnded && player_ && !failed) player_->seek(0);
			if (slideshow_) set_slideshow(false);
			break;
		case media::Advance::none: break;
		}
	}

	int ImageCanvas::next_viewable(const int from, const int direction) const
	{
		for (int index = from + direction; index >= 0 && index < static_cast<int>(items_.size()); index += direction)
			if (viewable(items_[index].kind)) return index;
		return -1;
	}

	bool ImageCanvas::can_slideshow() const
	{
		return std::ranges::any_of(items_, [](const files::FolderItem& item) { return viewable(item.kind); });
	}

	void ImageCanvas::set_slideshow(const bool on)
	{
		if (slideshow_ == on) return;
		if (!on)
		{
			slideshow_ = false;
			if (player_ && player_->status().state == media::PlaybackState::playing) player_->pause();
			update_transport();
			if (selectionHandler_) selectionHandler_();
			invalidate();
			return;
		}
		// From the item on show where it is a photo, video or sound, else the next one that is.
		const int focus = active_selection().focus();
		int start = focus >= 0 && focus < static_cast<int>(items_.size()) && viewable(items_[focus].kind)
		                ? focus
		                : next_viewable(focus, 1);
		if (start < 0) start = next_viewable(-1, 1);
		if (start < 0) return;
		slideshow_ = true;
		update_screen_saver();
		show_slide(start);
		// What was on show already plays from where it is.
		if (media_preview()) open_player(true);
		if (selectionHandler_) selectionHandler_();
	}

	void ImageCanvas::show_slide(const int index)
	{
		steppingSlideshow_ = true;
		if (fullscreen_) select_fullscreen_item(index, false);
		else
		{
			selection_.navigate(index, false, false);
			ensure_visible(index);
			notify_selection();
		}
		steppingSlideshow_ = false;
		slideShown_ = std::chrono::steady_clock::now();
		invalidate();
	}

	// A photo shows for the delay and a video or sound plays to its end; then the next, and after the last the
	// slideshow stops - unless Repeat all goes round to the first, or Repeat one shows the same item again.
	void ImageCanvas::step_slideshow()
	{
		if (path_.empty() || !viewable(displayedKind_) || collage_active() || comparison_active())
		{
			set_slideshow(false);
			return;
		}
		media::SequenceEnd end;
		end.slideshow = true;
		end.repeat = playback_.repeat;
		end.autoAdvance = playback_.autoAdvance;
		if (media_preview())
		{
			if (!player_)
			{
				open_player(true);
				return;
			}
			const auto state = player_->status().state;
			end.playable = true;
			end.mediaEnded = state == media::PlaybackState::ended || state == media::PlaybackState::error;
			if (state == media::PlaybackState::ready || state == media::PlaybackState::stopped) player_->play();
		}
		else
		{
			end.photo = true;
			end.photoElapsed = std::chrono::steady_clock::now() - slideShown_ >= slideDelay;
		}
		// A menu or a command acts on the selection, so the slideshow never moves it while one is open.
		if (!(end.mediaEnded || end.photoElapsed) || ::ui::is_command_active()) return;
		continue_sequence(end);
	}
}
