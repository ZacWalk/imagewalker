// ImageWalker by Zac Walker
// Implements Diffractor's selection panel stack on libdesktop::ui elements, adapting cleanly to
// ImageWalker's Light, Dark, and High Contrast themes.

#include "SelectionStack.h"

#include "DesktopServices.h"
#include "Display.h"
#include "Format.h"
#include "Icons.h"
#include "Media.h"
#include "Paths.h"
#include "RetroView.h"

#include <libdesktop/ui/compose.h>
#include <libdesktop/ui/table_element.h>
#include <libdesktop/ui/text/table_layout.h>

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <format>
#include <map>

namespace iw::selection_stack
{
	namespace
	{
		// Diffractor's rank highlight colour (warm amber) adapted to read cleanly on Light and Dark themes.
		core::color32 rank_background()
		{
			return ::ui::style::is_light() ? ::core::bgr(0x00C89B28) : ::core::bgr(0x00997711);
		}

		std::string utf8(const std::wstring_view text)
		{
			return desktop::utf8(text);
		}

		std::string join_parts(std::initializer_list<std::string> parts, const std::string_view sep = "  \xC2\xB7  ")
		{
			std::string result;
			for (const auto& part : parts)
			{
				if (part.empty()) continue;
				if (!result.empty()) result += sep;
				result += part;
			}
			return result;
		}

		// Inline clickable icon (with optional label) matching Diffractor's action/command links.
		class IconActionElement final : public ::ui::element
		{
			icon_index icon_;
			std::string label_;
			std::function<void()> invoke_;
			bool checked_{};
			bool danger_{};

		public:
			IconActionElement(const icon_index icon, std::string label, std::function<void()> invoke,
			                  const bool checked = false, const bool danger = false) :
				::ui::element(::ui::element_style::can_invoke |
			                  (checked ? ::ui::element_style::checked : ::ui::element_style::none)),
				icon_(icon), label_(std::move(label)), invoke_(std::move(invoke)), checked_(checked), danger_(danger)
			{
				padding = {4, 3};
				margin = {1, 1};
				update_background_color();
			}

			::core::sizei measure(render::measure_context& mc, const int widthLimit) const override
			{
				const int iconSize = icon_ != icon_index::none ? mc.icon_cxy : 0;
				const int textW = label_.empty() ? 0
				                                 : mc.measure_text(label_, render::font_face::dialog,
				                                                   render::text_style::single_line, widthLimit)
				                                       .cx;
				const int gap = iconSize > 0 && textW > 0 ? mc.padding1 : 0;
				const int h = (std::max)(iconSize, mc.text_line_height(render::font_face::dialog));
				return {(std::min)(widthLimit, iconSize + gap + textW), h};
			}

			void render(render::draw_context& dc, const ::core::pointi offset) const override
			{
				const auto r = bounds.offset(offset);
				if (r.is_empty()) return;
				if (checked_)
				{
					render_background(dc, offset,
					                  core::color(::ui::style::colors.view_selected_background,
					                              dc.colors.alpha * (::ui::style::is_light() ? 0.25f : 0.45f)));
				}
				else
				{
					render_background(dc, offset);
				}

				const auto ink = danger_
				                     ? core::color(::ui::style::tone_text(::ui::style::tone::failed), dc.colors.alpha)
				                     : core::color(dc.colors.foreground, dc.colors.alpha);
				int x = r.left;
				if (icon_ != icon_index::none)
				{
					::ui::draw_icon(dc, icon_, {x, r.top, x + dc.icon_cxy, r.bottom}, ink, {});
					x += dc.icon_cxy + (label_.empty() ? 0 : dc.padding1);
				}
				if (!label_.empty())
				{
					dc.draw_text(label_, {x, r.top, r.right, r.bottom}, render::font_face::dialog,
					             render::text_style::single_line, ink, {});
				}
			}

			void dispatch_event(const ::ui::element_event& event) override
			{
				if (event.type == ::ui::element_event_type::invoke && invoke_) invoke_();
			}

			::ui::controller_ptr controller_from_location(::ui::element_host& host, const ::core::pointi loc,
			                                              const ::core::pointi offset,
			                                              ::ui::hit_test_context& ctx) override
			{
				return ::ui::default_controller_from_location(*this, host, loc, offset, ctx);
			}
		};

		// A web or mail address in a title, which a click opens.
		class TitleLinkController final : public ::ui::controller
		{
			std::function<void(const std::string&)> open_;
			std::string url_;
			bool pressed_{};

		public:
			TitleLinkController(::ui::element_host& host, const ::ui::element& title, const ::core::recti bounds,
			                    std::function<void(const std::string&)> open, std::string url) :
				::ui::controller(host, title, bounds), open_(std::move(open)), url_(std::move(url))
			{
			}

			::platform::cursor cursor() const override { return ::platform::cursor::link; }

			bool on_event(const ::ui::controller_event& event) override
			{
				return ::ui::dispatch(event, [this](const ::ui::pointer_down_event& e)
				{ pressed_ = e.button == ::platform::pointer_button::left; }, [this](const ::ui::pointer_up_event& e)
				{
					if (e.button != ::platform::pointer_button::left || !pressed_) return;
					pressed_ = false;
					if (_bounds.contains(e.loc) && open_) open_(url_);
				}, [this](const ::ui::escape_event&) -> bool { return std::exchange(pressed_, false); });
			}
		};

		// Single-line title that elides cleanly with an ellipsis when action icons compete for space. The web and mail
		// addresses in it are links where the whole title shows, which a click opens.
		class ElidedTitleElement final : public ::ui::text_element_base
		{
			std::function<void(const std::string&)> open_;
			std::vector<::core::url_range> links_;
			mutable std::vector<std::pair<size_t, ::core::recti>> linkBounds_;

			// Draws the title with its addresses in the links' colour, keeping where each is; false where it cannot be
			// shaped to find them.
			bool draw_with_links(render::draw_context& dc, const ::core::recti r, const ::core::pointi offset,
			                     const ::core::color ink) const
			{
				const auto layout = dc.create_text_layout(_font);
				if (!layout) return false;
				std::vector<size_t> offsets;
				offsets.reserve(links_.size() * 2);
				for (const auto& link : links_)
				{
					offsets.push_back(link.start);
					offsets.push_back(link.end);
				}
				layout->update(_text, render::text_style::single_line);
				const auto xs = layout->offset_xs(offsets, 100000);
				if (xs.size() != offsets.size()) return false;

				const ::core::color linkInk(::ui::link_foreground_color(), dc.colors.alpha);
				std::vector<render::text_highlight_t> highlights;
				for (size_t i = 0; i < links_.size(); ++i)
				{
					const auto& link = links_[i];
					highlights.push_back(
						{static_cast<uint32_t>(link.start), static_cast<uint32_t>(link.end - link.start), linkInk});
					const ::core::recti drawn(r.left + xs[i * 2], r.top, r.left + xs[i * 2 + 1], r.bottom);
					linkBounds_.emplace_back(i, drawn.offset(-offset));
				}
				dc.draw_text(_text, highlights, r, _font, render::text_style::single_line, ink, {});
				return true;
			}

		public:
			ElidedTitleElement(std::string text, const render::font_face font, const ::ui::element_options& options,
			                   std::function<void(const std::string&)> open = {}) :
				::ui::text_element_base(text, options), open_(std::move(open))
			{
				_font = font;
				_text_style = render::text_style::single_line;
				if (open_) links_ = ::core::url_ranges(_text);
			}

			[[nodiscard]] std::string link_url(const size_t index) const
			{
				return _text.substr(links_[index].start, links_[index].end - links_[index].start);
			}

			core::sizei measure(render::measure_context& mc, const int widthLimit) const override
			{
				const auto ext = mc.measure_text(_text, _font, render::text_style::single_line,
				                                 (std::max)(1, widthLimit));
				return {(std::min)(ext.cx, (std::max)(0, widthLimit)), (std::max)(ext.cy, mc.text_line_height(_font))};
			}

			void render(render::draw_context& dc, const ::core::pointi offset) const override
			{
				linkBounds_.clear();
				const auto r = bounds.offset(offset);
				if (r.is_empty() || _text.empty()) return;
				const auto shown = ::ui::table_layout::fit_text(dc, _text, r.width(), _font);
				const auto ink = ::core::color(dc.colors.foreground, dc.colors.alpha);
				// The addresses are links only where the whole title shows, so where each is can be found.
				if (links_.empty() || shown != _text || !draw_with_links(dc, r, offset, ink))
					dc.draw_text(shown, r, _font, render::text_style::single_line, ink, {});
			}

			// The address under loc, or -1.
			[[nodiscard]] int link_at(const ::core::pointi loc, const ::core::pointi offset) const
			{
				for (const auto& [index, link] : linkBounds_)
					if (link.offset(offset).contains(loc)) return static_cast<int>(index);
				return -1;
			}

			[[nodiscard]] size_t link_count() const noexcept { return links_.size(); }

			::ui::controller_ptr controller_from_location(::ui::element_host& host, const ::core::pointi loc,
			                                              const ::core::pointi offset,
			                                              ::ui::hit_test_context& ctx) override
			{
				for (const auto& [index, link] : linkBounds_)
				{
					const auto drawn = link.offset(offset);
					if (is_visible() && drawn.contains(loc))
						return std::make_unique<TitleLinkController>(host, *this, drawn, open_, link_url(index));
					ctx.passed_over(drawn);
				}
				return nullptr;
			}
		};

		// The description's link button, as Diffractor's: the one address the text holds opened, or a choice of several.
		class LinkButtonElement final : public ::ui::element
		{
			std::vector<std::string> urls_;
			std::function<void(const std::string&)> open_;
			mutable ::core::recti drawn_;

		public:
			LinkButtonElement(std::vector<std::string> urls, std::function<void(const std::string&)> open) :
				::ui::element(::ui::element_style::can_invoke), urls_(std::move(urls)), open_(std::move(open))
			{
				padding = {4, 3};
				margin = {1, 1};
				update_background_color();
			}

			::core::sizei measure(render::measure_context& mc, const int /*widthLimit*/) const override
			{
				return {mc.icon_cxy, (std::max)(mc.icon_cxy, mc.text_line_height(render::font_face::dialog))};
			}

			void render(render::draw_context& dc, const ::core::pointi offset) const override
			{
				drawn_ = bounds.offset(offset);
				if (drawn_.is_empty()) return;
				render_background(dc, offset);
				::ui::draw_icon(dc, icon_index::link,
				                {drawn_.left, drawn_.top, drawn_.left + dc.icon_cxy, drawn_.bottom},
				                ::core::color(dc.colors.foreground, dc.colors.alpha), {});
			}

			void dispatch_event(const ::ui::element_event& event) override
			{
				if (event.type != ::ui::element_event_type::invoke || urls_.empty() || !open_) return;
				if (urls_.size() == 1 || !event.host)
				{
					open_(urls_.front());
					return;
				}
				std::vector<::ui::command_ptr> menu;
				for (const auto& url : urls_)
				{
					auto c = std::make_shared<::ui::command>();
					c->icon = icon_index::link;
					c->text = ::ui::escape_mnemonic(url);
					c->invoke = [open = open_, url]
					{
						open(url);
					};
					menu.push_back(std::move(c));
				}
				event.host->track_menu(drawn_, menu);
			}

			::ui::controller_ptr controller_from_location(::ui::element_host& host, const ::core::pointi loc,
			                                              const ::core::pointi offset,
			                                              ::ui::hit_test_context& ctx) override
			{
				drawn_ = bounds.offset(offset);
				return ::ui::default_controller_from_location(*this, host, loc, offset, ctx);
			}
		};

		::ui::command_ptr menu_command(std::string text, const icon_index icon, std::function<void()> invoke)
		{
			auto c = std::make_shared<::ui::command>();
			c->text = std::move(text);
			c->icon = icon;
			c->invoke = std::move(invoke);
			return c;
		}

		// What a link offers in a menu: to open it, and to copy its address.
		std::vector<::ui::command_ptr> link_commands(const std::string& url, const Actions& actions)
		{
			std::vector<::ui::command_ptr> result;
			if (actions.openUrl)
				result.push_back(
					menu_command("Open link", icon_index::link, [open = actions.openUrl, url] { open(url); }));
			if (actions.copyText)
				result.push_back(
					menu_command("Copy link address", icon_index::copy, [copy = actions.copyText, url] { copy(url); }));
			return result;
		}

		// The links of the selectable texts an element holds open through the window's own, as its link button does.
		void open_links_with(::ui::element& e, const Actions& actions)
		{
			if (!actions.openUrl) return;
			if (e.element_content() == ::ui::content_kind::selectable_text)
			{
				static_cast<::ui::selectable_text&>(e).open_links_with(
					[open = actions.openUrl](const std::string_view url) { open(std::string(url)); });
				return;
			}
			e.visit_children([&actions](::ui::element& child) { open_links_with(child, actions); });
		}

		// A rank-highlighted value badge (larger dimensions/size, later date in comparison), matching Diffractor.
		class RankTextElement final : public ::ui::text_element_base
		{
			bool ranked_{};

		public:
			RankTextElement(const std::string_view value, const bool ranked) :
				::ui::text_element_base(value, ::ui::element_style::none), ranked_(ranked)
			{
				if (ranked_)
				{
					padding = {4, 1};
					background_color = core::color(rank_background(), 1.0f);
					_foreground_clr = 0x00FFFFFF;
				}
			}

			void render(render::draw_context& dc, const ::core::pointi offset) const override
			{
				if (ranked_) render_background(dc, offset);
				::ui::text_element_base::render(dc, offset);
			}
		};

		// A bullet row: an icon column beside wrapping inline elements, matching Diffractor's bullet_element.
		class BulletRow final : public ::ui::elements
		{
			icon_index icon_;

		public:
			BulletRow(const icon_index icon, std::vector<::ui::element_ptr> parts) :
				::ui::elements(::ui::flex_item::stretch), icon_(icon)
			{
				padding(0);
				margin(0);
				flex_container.direction = ::ui::flex_direction::row;
				flex_container.wrap = ::ui::flex_wrap::wrap;
				flex_container.align_items = ::ui::flex_align::center;
				flex_container.gap = {8, 2};
				for (auto& part : parts)
					if (part) add(std::move(part));
			}

			::core::sizei measure(render::measure_context& mc, const int widthLimit) const override
			{
				const int iconCol = mc.icon_cxy + mc.padding2;
				const auto inner = ::ui::elements::measure(mc, (std::max)(1, widthLimit - iconCol));
				return {widthLimit, (std::max)(mc.icon_cxy, inner.cy)};
			}

			void layout(render::measure_context& mc, const ::core::recti boundsIn) override
			{
				const int iconCol = mc.icon_cxy + mc.padding2;
				bounds = boundsIn;
				const ::core::recti childBounds{boundsIn.left + iconCol, boundsIn.top, boundsIn.right, boundsIn.bottom};
				::ui::elements::layout(mc, childBounds);
				bounds = boundsIn;
			}

			void render(render::draw_context& dc, const ::core::pointi offset) const override
			{
				const auto r = bounds.offset(offset);
				const auto dim = core::color(dc.colors.foreground, dc.colors.alpha * 0.65f);
				::ui::draw_icon(dc, icon_, {r.left, r.top, r.left + dc.icon_cxy, r.top + dc.icon_cxy}, dim, {});
				::ui::elements::render(dc, offset);
			}
		};

		::ui::flex_item_layout flex_title_grow()
		{
			::ui::flex_item_layout item;
			item.grow = 1.0f;
			item.shrink = 1.0f;
			item.basis = 0;
			return item;
		}

		// Section header row: title on the left, optional action buttons (Copy, Open URL) on the right.
		::ui::element_ptr make_section_header(const std::string_view title, std::vector<::ui::element_ptr> buttons = {})
		{
			auto row = std::make_unique<::ui::elements>(::ui::flex_item::stretch);
			row->padding(0);
			row->margin(0);
			row->flex_container.direction = ::ui::flex_direction::row;
			row->flex_container.wrap = ::ui::flex_wrap::no_wrap;
			row->flex_container.align_items = ::ui::flex_align::center;
			row->flex_container.gap = {6, 0};

			auto heading = std::make_unique<::ui::text_element>(title, render::font_face::title,
			                                                    render::text_style::single_line, flex_title_grow());
			row->add(std::move(heading));
			for (auto& btn : buttons)
				if (btn) row->add(std::move(btn));
			return row;
		}

		std::unique_ptr<::ui::panel_element> make_section_panel(::ui::element_ptr header, ::ui::element_ptr body)
		{
			auto panel = std::make_unique<::ui::panel_element>(::ui::flex_item::stretch);
			panel->flex_container.direction = ::ui::flex_direction::column;
			panel->flex_container.wrap = ::ui::flex_wrap::no_wrap;
			panel->flex_container.align_items = ::ui::flex_align::stretch;
			panel->flex_container.gap = {0, 4};
			if (header) panel->add(std::move(header));
			if (body) panel->add(std::move(body));
			return panel;
		}

		::ui::element_ptr make_same_as_first()
		{
			auto el = std::make_unique<::ui::text_element>("=", render::font_face::dialog,
			                                               render::text_style::single_line, ::ui::element_style::none);
			el->foreground_color(::ui::style::tone_text(::ui::style::tone::muted));
			return el;
		}

		std::string format_pixels_fact(const files::FolderItem& item, const files::Metadata* md)
		{
			int w = md && md->width > 0 ? md->width : md && md->videoWidth > 0 ? md->videoWidth : item.width;
			int h = md && md->height > 0 ? md->height : md && md->videoHeight > 0 ? md->videoHeight : item.height;
			if (w <= 0 || h <= 0) return {};
			const double mp = static_cast<double>(w) * static_cast<double>(h) / 1e6;
			if (item.kind == files::ItemKind::image && mp >= 0.1) return std::format("{} x {} ({:.1f} MP)", w, h, mp);
			return std::format("{} x {}", w, h);
		}

		std::string format_coding_fact(const files::Metadata* md)
		{
			if (!md) return {};
			std::vector<std::string> parts;
			if (md->bitDepth > 8) parts.push_back(std::format("{}-bit", md->bitDepth));
			if (md->hdr) parts.push_back(md->hdrTransfer.empty() ? "HDR" : "HDR " + utf8(md->hdrTransfer));
			if (md->gainMap) parts.push_back("Gain map");
			if (md->animated) parts.push_back("Animated");
			if (!md->colourProfile.empty())
			{
				auto prof = utf8(md->colourProfile);
				if (!md->colourMapping.empty() && md->colourMapping != L"sRGB")
					prof += " (" + utf8(md->colourMapping) + ")";
				parts.push_back(std::move(prof));
			}
			std::string out;
			for (const auto& p : parts)
			{
				if (!out.empty()) out += "  \xC2\xB7  ";
				out += p;
			}
			return out;
		}

		std::string format_media_fact(const files::FolderItem& item, const files::Metadata* md)
		{
			std::string fps;
			if (md && md->frameRate > 0.0) fps = std::format("{:.3g} fps", md->frameRate);
			std::string dur;
			if (md && md->hasDuration) dur = utf8(media::duration_text(md->duration));
			else if (item.hasDuration) dur = utf8(media::duration_text(item.duration));
			const std::string codec = md && !md->videoCodec.empty() ? utf8(md->videoCodec)
			                          : md && !md->codec.empty()    ? utf8(md->codec)
			                                                        : std::string{};
			const std::string pixFmt = md && !md->pixelFormat.empty() ? utf8(md->pixelFormat) : std::string{};
			const std::string bitrate = md && md->bitrate > 0 ? verbose::format_bitrate(md->bitrate) : std::string{};
			return join_parts({format_pixels_fact(item, md), dur, fps, codec, pixFmt, bitrate, format_coding_fact(md)});
		}

		std::string format_audio_fact(const files::Metadata* md)
		{
			if (!md) return {};
			return join_parts({verbose::format_sample_rate(md->audioSampleRate), utf8(md->audioSampleType),
			                   verbose::format_channels(md->audioChannels), utf8(md->audioCodec)});
		}

		std::string format_camera_fact(const files::Metadata* md)
		{
			if (!md) return {};
			std::string focal = utf8(md->focalLength);
			if (!md->focalLength35mm.empty() && md->focalLength35mm != md->focalLength)
				focal += focal.empty() ? utf8(md->focalLength35mm) + " eq" : " (" + utf8(md->focalLength35mm) + " eq)";
			return join_parts(
				{utf8(md->camera), utf8(md->lens), utf8(md->exposure), utf8(md->aperture), utf8(md->iso), focal});
		}

		std::string format_album_fact(const files::Metadata* md)
		{
			if (!md) return {};
			std::string ep;
			if (!md->show.empty())
			{
				ep = utf8(md->show);
				if (md->season > 0 && md->episode > 0) ep += std::format(" S{:02}E{:02}", md->season, md->episode);
				else if (md->episode > 0) ep += std::format(" E{:02}", md->episode);
			}
			return join_parts(
				{utf8(md->album), ep, md->year > 0 ? std::to_string(md->year) : std::string{}, utf8(md->genre)});
		}

		std::string format_artist_fact(const files::Metadata* md)
		{
			if (!md) return {};
			const std::string albumArtist = md->albumArtist != md->artist ? utf8(md->albumArtist) : std::string{};
			return join_parts(
				{utf8(md->artist), albumArtist, utf8(md->composer), utf8(md->performer), utf8(md->publisher)});
		}

		std::string format_retro_fact(const files::Metadata* md)
		{
			if (!md) return {};
			return join_parts({utf8(md->retroSystem), utf8(md->retroGame)});
		}

		std::string format_copyright_fact(const files::Metadata* md)
		{
			if (!md) return {};
			return join_parts({utf8(md->copyrightNotice), utf8(md->copyrightCreator), utf8(md->copyrightCredit),
			                   utf8(md->copyrightSource), utf8(md->copyrightUrl)});
		}

		std::string format_people_fact(const files::Metadata* md)
		{
			if (!md || md->people.empty()) return {};
			std::string out;
			for (size_t i = 0; i < md->people.size(); ++i)
			{
				if (i > 0) out += ", ";
				out += utf8(md->people[i]);
			}
			return out;
		}

		std::string format_location_fact(const files::Metadata* md)
		{
			if (!md) return {};
			std::string gps;
			if (md->latitude && md->longitude) gps = utf8(display::position_text(*md->latitude, *md->longitude));
			return join_parts({utf8(md->place), gps});
		}

		std::string format_tags_fact(const files::Metadata* md)
		{
			if (!md || md->keywords.empty()) return {};
			constexpr size_t shown = 6;
			std::string out;
			for (size_t i = 0; i < md->keywords.size() && i < shown; ++i)
			{
				if (i > 0) out += ", ";
				out += utf8(md->keywords[i]);
			}
			if (md->keywords.size() > shown) out += std::format(" +{}", md->keywords.size() - shown);
			return out;
		}

		std::string format_size_fact(const files::FolderItem& item, const files::Metadata* md)
		{
			if (item.kind == files::ItemKind::folder) return {};
			if (md && md->hasSize) return utf8(format::size(md->size));
			return item.hasSize ? utf8(format::size(item.size)) : std::string{};
		}

		std::string format_modified_fact(const files::FolderItem& item, const files::Metadata* md)
		{
			if (md && md->hasModified) return utf8(format::modified(md->modified));
			return item.hasModified ? utf8(format::modified(item.modified)) : std::string{};
		}

		std::string format_taken_fact(const files::Metadata* md)
		{
			return md && md->taken ? utf8(display::taken_text(md->taken)) : std::string{};
		}

		std::string single_line_preview(const std::string_view text)
		{
			std::string result;
			result.reserve(text.size());
			bool pendingSpace = false;
			for (const auto ch : text)
			{
				if (static_cast<std::uint8_t>(ch) <= ' ')
				{
					pendingSpace = !result.empty();
					continue;
				}
				if (pendingSpace)
				{
					result += ' ';
					pendingSpace = false;
				}
				result += ch;
			}
			return result;
		}

		void append_bullet(::ui::panel_element& panel, const icon_index icon, const std::string& text)
		{
			if (text.empty()) return;
			std::vector<::ui::element_ptr> parts;
			parts.push_back(std::make_unique<::ui::text_element>(text, render::font_face::dialog,
			                                                     render::text_style::multiline,
			                                                     ::ui::element_style::none));
			panel.add(std::make_unique<BulletRow>(icon, std::move(parts)));
		}

		void add_description_section(::ui::elements& stack, const files::Metadata* md, const Actions& actions,
		                             const ::ui::property_tree_state_ptr& treeState)
		{
			if (!md) return;
			struct Field
			{
				std::string_view name;
				std::string_view id;
				std::string text;
				bool duplicate{};
			};
			std::vector<Field> fields;
			const auto addField = [&](const std::string_view name, const std::string_view id, const std::wstring& value)
			{
				auto text = utf8(value);
				if (text.empty()) return;
				const bool dup = std::ranges::any_of(fields, [&text](const Field& f) { return f.text == text; });
				fields.push_back({name, id, std::move(text), dup});
			};
			addField("Description", "description", md->description);
			addField("Synopsis", "synopsis", md->synopsis);
			addField("Comment", "comment", md->comment);
			// Windows' own title, subject or comment, where Explorer shows another text than the photo's own, follows
			// them, as Diffractor lists it.
			for (const auto& d : files::windows_differences(*md)) fields.push_back({d.name, d.id, utf8(d.text)});
			if (fields.empty()) return;

			const std::string_view title = fields.size() == 1 ? fields.front().name : "Description";
			std::string allText;
			std::string copyText;
			for (const auto& f : fields)
			{
				if (!allText.empty()) allText += '\n';
				allText += f.text;
				if (fields.size() > 1)
				{
					copyText += f.name;
					copyText += ":\n";
				}
				copyText += f.text;
				copyText += '\n';
			}

			std::vector<::ui::element_ptr> buttons;
			if (auto urls = ::core::url_extract_all(allText); !urls.empty() && actions.openUrl)
			{
				buttons.push_back(std::make_unique<LinkButtonElement>(std::move(urls), actions.openUrl));
			}
			if (actions.copyText)
			{
				buttons.push_back(std::make_unique<IconActionElement>(icon_index::copy, "",
				                                                      [copy = actions.copyText,
				                                                       text = std::move(copyText)] { copy(text); }));
			}

			// Read rather than edited, the text is selected and copied as text is, and the addresses in it open.
			::ui::element_ptr body;
			if (fields.size() == 1)
			{
				body = std::make_unique<::ui::selectable_text>(fields.front().text, treeState->texts,
				                                               std::format("description/{}", fields.front().id));
			}
			else
			{
				std::vector<::ui::property_tree_row> rows;
				rows.reserve(fields.size());
				for (size_t i = 0; i < fields.size(); ++i)
				{
					auto& row = rows.emplace_back();
					row.key = std::string(fields[i].name);
					row.value = fields[i].duplicate ? "Same as above" : single_line_preview(fields[i].text);
					row.detail = fields[i].text;
					row.id = std::format("description/{}", fields[i].id);
					row.prose = true;
					row.open_by_default = (i == 0);
				}
				body = std::make_unique<::ui::property_tree_element>(std::move(rows), treeState,
				                                                     ::ui::flex_item::stretch);
			}

			open_links_with(*body, actions);
			stack.add(make_section_panel(make_section_header(title, std::move(buttons)), std::move(body)));
		}

		void add_streams_section(::ui::elements& stack, const verbose::Info& info, const Actions& actions)
		{
			if (info.streams.empty()) return;
			auto table = std::make_unique<::ui::table_element>(::ui::flex_item::stretch);
			table->no_shrink_col[0] = true;
			table->no_shrink_col[1] = true;
			table->no_shrink_col[4] = true;
			table->headings({{"#", true, true, true},
			                 {"Type", true, true, false},
			                 {"Title", true, true, false},
			                 {"Codec", true, true, false},
			                 {"FourCC", true, true, false},
			                 {"Format", true, true, false}});

			for (const auto& st : info.streams)
			{
				std::string_view typeName = "Data";
				switch (st.kind)
				{
				case verbose::StreamKind::video: typeName = "Video"; break;
				case verbose::StreamKind::audio: typeName = "Audio"; break;
				case verbose::StreamKind::subtitle: typeName = "Subtitle"; break;
				case verbose::StreamKind::data: typeName = "Data"; break;
				}
				std::vector<::ui::element_ptr> cells;
				cells.reserve(6);
				cells.push_back(std::make_unique<::ui::text_element>(std::to_string(st.index)));
				cells.push_back(std::make_unique<::ui::text_element>(typeName));
				if (actions.selectStream && st.kind != verbose::StreamKind::data && !st.title.empty())
				{
					cells.push_back(
						std::make_unique<::ui::link_element>(st.title, [sel = actions.selectStream, kind = st.kind,
					                                                    id = st.streamId] { sel(kind, id); }));
				}
				else
				{
					cells.push_back(std::make_unique<::ui::text_element>(st.title));
				}
				cells.push_back(std::make_unique<::ui::text_element>(st.codec));
				cells.push_back(std::make_unique<::ui::text_element>(st.fourcc));
				cells.push_back(std::make_unique<::ui::text_element>(st.format));

				const auto textKey = [](const std::string_view s)
				{
					return s.empty() ? ::ui::table_sort_key{} : ::ui::table_sort_key(s);
				};
				table->add_row(std::move(cells),
				               {::ui::table_sort_key(static_cast<std::int64_t>(st.index)), textKey(typeName),
				                textKey(st.title), textKey(st.codec), textKey(st.fourcc), textKey(st.format)});
			}

			stack.add(make_section_panel(make_section_header("Streams"), std::move(table)));
		}

		void add_verbose_block_section(::ui::elements& stack, const verbose::Block& block, const Actions& actions,
		                               const ::ui::property_tree_state_ptr& treeState)
		{
			if (block.rows.empty() && block.raw.empty() && block.parsed) return;
			const auto title = verbose::format_block_title(block);
			auto tree = std::make_unique<::ui::property_tree_element>(verbose::make_tree_rows(block), treeState,
			                                                          ::ui::flex_item::stretch);
			open_links_with(*tree, actions);
			auto* const rawTree = tree.get();
			std::vector<::ui::element_ptr> buttons;
			if (actions.copyText)
			{
				buttons.push_back(std::make_unique<IconActionElement>(icon_index::copy, "",
				                                                      [copy = actions.copyText, rawTree, title]
				{ copy(rawTree->copy_text(title)); }));
			}
			stack.add(make_section_panel(make_section_header(title, std::move(buttons)), std::move(tree)));
		}

		std::unique_ptr<::ui::panel_element> build_singular_media(const files::FolderItem& item,
		                                                          const files::Metadata* md, const bool compact,
		                                                          const Actions& actions)
		{
			auto panel = std::make_unique<::ui::panel_element>(::ui::flex_item::stretch);
			panel->flex_container.direction = ::ui::flex_direction::column;
			panel->flex_container.wrap = ::ui::flex_wrap::no_wrap;
			panel->flex_container.align_items = ::ui::flex_align::stretch;
			panel->flex_container.gap = {0, 4};

			const auto path = item.path;
			const auto title = utf8(display::title_of(item, md));
			const bool isPlayable = media::is_media(item.kind);
			const bool isPhoto = item.kind == files::ItemKind::image;
			const bool pinned = actions.isPinned && actions.isPinned(path);

			// Row 1: Title + right-aligned viewing controls (Playback, Slideshow, Pin, Fullscreen).
			auto topRow = std::make_unique<::ui::elements>(::ui::flex_item::stretch);
			topRow->padding(0);
			topRow->margin(0);
			topRow->flex_container.direction = ::ui::flex_direction::row;
			topRow->flex_container.wrap = ::ui::flex_wrap::no_wrap;
			topRow->flex_container.align_items = ::ui::flex_align::center;
			topRow->flex_container.gap = {6, 0};
			topRow->add(std::make_unique<ElidedTitleElement>(title, render::font_face::title, flex_title_grow(),
			                                                 actions.openUrl));
			if (isPlayable && actions.showPlaybackMenu)
				topRow->add(
					std::make_unique<IconActionElement>(icon_index::media_options, "", actions.showPlaybackMenu));
			if (actions.toggleSlideshow)
				topRow->add(std::make_unique<IconActionElement>(icon_index::slideshow, "", actions.toggleSlideshow,
				                                                actions.isSlideshow && actions.isSlideshow()));
			if (actions.togglePin)
				topRow->add(std::make_unique<IconActionElement>(icon_index::pin, "",
				                                                [fn = actions.togglePin, path] { fn(path); }, pinned));
			if (actions.toggleFullscreen)
				topRow->add(std::make_unique<IconActionElement>(icon_index::fullscreen, "", actions.toggleFullscreen));
			panel->add(std::move(topRow));

			// Row 2: Read-only grade display (rating stars / label) + Item actions (Rotate, Edit, Open, Tools).
			if (!compact)
			{
				auto actionRow = std::make_unique<::ui::elements>(::ui::flex_item::stretch);
				actionRow->padding(0);
				actionRow->margin(0);
				actionRow->flex_container.direction = ::ui::flex_direction::row;
				actionRow->flex_container.wrap = ::ui::flex_wrap::wrap;
				actionRow->flex_container.align_items = ::ui::flex_align::center;
				actionRow->flex_container.gap = {4, 2};

				if (md && md->rating && *md->rating != 0)
				{
					auto grade = std::make_unique<::ui::text_element>(utf8(display::stars(*md->rating)),
					                                                  render::font_face::dialog,
					                                                  render::text_style::single_line,
					                                                  ::ui::element_style::none);
					grade->foreground_color(::ui::style::tone_text(*md->rating < 0 ? ::ui::style::tone::failed
					                                                               : ::ui::style::tone::caution));
					actionRow->add(std::move(grade));
				}
				if (md && !md->label.empty())
				{
					actionRow->add(std::make_unique<::ui::text_element>(utf8(md->label), render::font_face::dialog,
					                                                    render::text_style::single_line,
					                                                    ::ui::element_style::none));
				}
				if (isPhoto && actions.rotate)
				{
					actionRow->add(std::make_unique<IconActionElement>(icon_index::rotate_anticlockwise, "",
					                                                   [fn = actions.rotate, path]
					{ fn(path, false); }));
					actionRow->add(std::make_unique<IconActionElement>(icon_index::rotate_clockwise, "",
					                                                   [fn = actions.rotate, path]
					{ fn(path, true); }));
				}
				if (actions.openEdit && (isPhoto || (isPlayable && !retro::is_rendered(path))))
					actionRow->add(std::make_unique<IconActionElement>(icon_index::edit, "Edit",
					                                                   [fn = actions.openEdit, path] { fn(path); }));
				if (actions.openItem)
					actionRow->add(std::make_unique<IconActionElement>(icon_index::open_with, "Open",
					                                                   [fn = actions.openItem, path] { fn(path); }));
				if (actions.showToolsMenu)
					actionRow->add(
						std::make_unique<IconActionElement>(icon_index::tools, "Tools", actions.showToolsMenu));
				panel->add(std::move(actionRow));
				panel->add(std::make_unique<::ui::divider_element>());
			}

			// File facts.
			const auto taken = format_taken_fact(md);
			const auto modified = format_modified_fact(item, md);
			if (compact)
			{
				append_bullet(*panel, icon_index::time, !taken.empty() ? taken : modified);
				append_bullet(*panel, icon_index::camera, format_camera_fact(md));
				if (isPlayable)
				{
					append_bullet(*panel, icon_index::disk, format_album_fact(md));
					append_bullet(*panel, icon_index::person, format_artist_fact(md));
				}
				append_bullet(*panel, icon_index::people, format_people_fact(md));
				append_bullet(*panel, icon_index::location, format_location_fact(md));
				return panel;
			}

			{
				std::vector<::ui::element_ptr> fileParts;
				const auto fileName = utf8(path.filename().wstring());
				if (actions.openInBrowser)
				{
					fileParts.push_back(std::make_unique<::ui::link_element>(fileName, [fn = actions.openInBrowser,
					                                                                    path] { fn(path); }));
				}
				else
				{
					fileParts.push_back(std::make_unique<::ui::text_element>(fileName));
				}
				const auto dates = join_parts({taken.empty() ? std::string{} : "Taken " + taken,
				                               modified.empty() ? std::string{} : "Modified " + modified,
				                               format_size_fact(item, md)});
				if (!dates.empty())
					fileParts.push_back(std::make_unique<::ui::text_element>(dates, render::font_face::dialog,
					                                                         render::text_style::multiline,
					                                                         ::ui::element_style::none));
				panel->add(std::make_unique<BulletRow>(icon_index::document, std::move(fileParts)));
			}

			append_bullet(*panel, display::kind_icon(item.kind), format_media_fact(item, md));
			append_bullet(*panel, icon_index::audio, format_audio_fact(md));
			append_bullet(*panel, icon_index::camera, format_camera_fact(md));
			append_bullet(*panel, icon_index::disk, format_album_fact(md));
			append_bullet(*panel, icon_index::person, format_artist_fact(md));
			append_bullet(*panel, icon_index::retro, format_retro_fact(md));
			append_bullet(*panel, icon_index::copyright, format_copyright_fact(md));
			append_bullet(*panel, icon_index::people, format_people_fact(md));
			append_bullet(*panel, icon_index::location, format_location_fact(md));
			append_bullet(*panel, icon_index::tag, format_tags_fact(md));
			if (md && !md->mediaError.empty()) append_bullet(*panel, icon_index::error, utf8(md->mediaError));
			return panel;
		}

		std::unique_ptr<::ui::panel_element> build_singular_file(const files::FolderItem& item,
		                                                         const files::Metadata* md, const Actions& actions)
		{
			auto panel = std::make_unique<::ui::panel_element>(::ui::flex_item::stretch);
			panel->flex_container.direction = ::ui::flex_direction::column;
			panel->flex_container.wrap = ::ui::flex_wrap::no_wrap;
			panel->flex_container.align_items = ::ui::flex_align::stretch;

			auto table = std::make_unique<::ui::table_element>(::ui::flex_item::stretch);
			table->no_shrink_col[0] = true;

			const auto path = item.path;
			const bool pinned = actions.isPinned && actions.isPinned(path);
			auto nameRow = std::make_unique<::ui::elements>(::ui::flex_item::stretch);
			nameRow->padding(0);
			nameRow->margin(0);
			nameRow->flex_container.direction = ::ui::flex_direction::row;
			nameRow->flex_container.wrap = ::ui::flex_wrap::no_wrap;
			nameRow->flex_container.align_items = ::ui::flex_align::center;
			nameRow->flex_container.gap = {6, 0};
			nameRow->add(std::make_unique<ElidedTitleElement>(utf8(path.filename().wstring()), render::font_face::title,
			                                                  flex_title_grow()));
			if (actions.togglePin)
				nameRow->add(std::make_unique<IconActionElement>(icon_index::pin, "",
				                                                 [fn = actions.togglePin, path] { fn(path); }, pinned));
			if (actions.openItem)
				nameRow->add(std::make_unique<IconActionElement>(icon_index::open_with, "Open",
				                                                 [fn = actions.openItem, path] { fn(path); }));
			if (actions.showToolsMenu)
				nameRow->add(std::make_unique<IconActionElement>(icon_index::tools, "Tools", actions.showToolsMenu));

			table->add("Name", std::move(nameRow));
			if (item.kind == files::ItemKind::folder) table->add("Folder", utf8(path.parent_path().wstring()));
			if (md && !md->title.empty()) table->add("Title", utf8(md->title));
			if (md && !md->retroSystem.empty()) table->add("System", utf8(md->retroSystem));
			if (const auto sz = format_size_fact(item, md); !sz.empty()) table->add("Size", sz);
			if (const auto mod = format_modified_fact(item, md); !mod.empty()) table->add("Modified", mod);

			panel->add(std::move(table));
			return panel;
		}

		std::unique_ptr<::ui::panel_element> build_comparison(const Input& input, const Actions& actions)
		{
			auto panel = std::make_unique<::ui::panel_element>(::ui::flex_item::stretch);
			panel->flex_container.direction = ::ui::flex_direction::column;
			panel->flex_container.wrap = ::ui::flex_wrap::no_wrap;
			panel->flex_container.align_items = ::ui::flex_align::stretch;
			panel->flex_container.gap = {0, 6};

			const auto& a = input.items[0];
			const auto& b = input.items[1];
			const auto* mdA = input.metadata.size() > 0 ? input.metadata[0] : nullptr;
			const auto* mdB = input.metadata.size() > 1 ? input.metadata[1] : nullptr;

			if (!input.compact)
			{
				std::vector<::ui::element_ptr> headerButtons;
				if (actions.toggleSplitCompare && a.kind == files::ItemKind::image && b.kind == files::ItemKind::image)
				{
					const bool splitOn = actions.isSplitCompare && actions.isSplitCompare();
					headerButtons.push_back(std::make_unique<IconActionElement>(icon_index::compare, "Split compare",
					                                                            actions.toggleSplitCompare, splitOn));
				}
				panel->add(make_section_header("Comparing files", std::move(headerButtons)));
			}

			// Equality result banner matching Diffractor's comparison header.
			std::string_view eqText;
			switch (input.equality)
			{
			case CompareEquality::identical: eqText = "Items are identical"; break;
			case CompareEquality::pixelsIdentical: eqText = "Pixels are identical, files are not identical"; break;
			case CompareEquality::different: eqText = "Items are not identical"; break;
			case CompareEquality::unknown: break;
			}
			if (!eqText.empty())
			{
				auto banner = std::make_unique<::ui::text_element>(eqText, render::font_face::dialog,
				                                                   render::text_style::multiline_center,
				                                                   ::ui::flex_item::stretch |
				                                                       ::ui::element_style::info);
				banner->padding = {6, 4};
				banner->update_background_color();
				panel->add(std::move(banner));
			}

			auto table = std::make_unique<::ui::table_element>(::ui::flex_item::stretch);
			table->no_shrink_col[0] = true;

			table->add("Name", utf8(display::title_of(a, mdA)), utf8(display::title_of(b, mdB)));

			// Per-item controls directly beneath each name (Pin, Delete, Unselect, read-only rating).
			const auto makeControls = [&](const files::FolderItem& item, const files::Metadata* md)
			{
				auto row = std::make_unique<::ui::elements>(::ui::flex_item::stretch);
				row->padding(0);
				row->margin(0);
				row->flex_container.direction = ::ui::flex_direction::row;
				row->flex_container.wrap = ::ui::flex_wrap::wrap;
				row->flex_container.align_items = ::ui::flex_align::center;
				row->flex_container.gap = {4, 2};
				const auto path = item.path;
				if (md && md->rating && *md->rating != 0)
				{
					auto stars = std::make_unique<::ui::text_element>(utf8(display::stars(*md->rating)));
					stars->foreground_color(::ui::style::tone_text(*md->rating < 0 ? ::ui::style::tone::failed
					                                                               : ::ui::style::tone::caution));
					row->add(std::move(stars));
				}
				const bool pinned = actions.isPinned && actions.isPinned(path);
				if (actions.togglePin)
					row->add(std::make_unique<IconActionElement>(icon_index::pin, "",
					                                             [fn = actions.togglePin, path] { fn(path); }, pinned));
				if (actions.deleteItem)
					row->add(std::make_unique<IconActionElement>(icon_index::del, "", [fn = actions.deleteItem, path]
					{ fn(path); }, false, true));
				if (actions.unselectItem)
					row->add(std::make_unique<IconActionElement>(icon_index::close, "",
					                                             [fn = actions.unselectItem, path] { fn(path); }));
				return row;
			};
			table->add("", makeControls(a, mdA), makeControls(b, mdB));

			// Ranked quantitative rows (always show both values; rank color marks larger / later).
			const std::uintmax_t sizeA = mdA && mdA->hasSize ? mdA->size : a.hasSize ? a.size : 0;
			const std::uintmax_t sizeB = mdB && mdB->hasSize ? mdB->size : b.hasSize ? b.size : 0;
			table->add("Size", std::make_unique<RankTextElement>(format_size_fact(a, mdA), sizeA > sizeB),
			           std::make_unique<RankTextElement>(format_size_fact(b, mdB), sizeB > sizeA));

			const auto takenA = format_taken_fact(mdA);
			const auto takenB = format_taken_fact(mdB);
			if (!takenA.empty() || !takenB.empty())
			{
				const std::int64_t tA = mdA ? mdA->taken : 0;
				const std::int64_t tB = mdB ? mdB->taken : 0;
				table->add("Original", std::make_unique<RankTextElement>(takenA, tA > tB),
				           std::make_unique<RankTextElement>(takenB, tB > tA));
			}

			const auto modA = format_modified_fact(a, mdA);
			const auto modB = format_modified_fact(b, mdB);
			if (!modA.empty() || !modB.empty())
			{
				const bool hasA = (mdA && mdA->hasModified) || a.hasModified;
				const bool hasB = (mdB && mdB->hasModified) || b.hasModified;
				const auto mA = mdA && mdA->hasModified ? mdA->modified : a.modified;
				const auto mB = mdB && mdB->hasModified ? mdB->modified : b.modified;
				table->add("Modified", std::make_unique<RankTextElement>(modA, hasA && hasB && mA > mB),
				           std::make_unique<RankTextElement>(modB, hasA && hasB && mB > mA));
			}

			const std::int64_t durA = mdA && mdA->hasDuration ? mdA->duration : a.hasDuration ? a.duration : 0;
			const std::int64_t durB = mdB && mdB->hasDuration ? mdB->duration : b.hasDuration ? b.duration : 0;
			if (durA > 0 || durB > 0)
			{
				table->add("Duration", durA > 0 ? utf8(media::duration_text(durA)) : std::string{},
				           durB > 0 ? utf8(media::duration_text(durB)) : std::string{});
			}

			const auto pixelsOf = [](const files::FolderItem& item, const files::Metadata* md) -> std::uint64_t
			{
				const int w = md && md->width > 0 ? md->width : md && md->videoWidth > 0 ? md->videoWidth : item.width;
				const int h = md && md->height > 0        ? md->height
				              : md && md->videoHeight > 0 ? md->videoHeight
				                                          : item.height;
				return w > 0 && h > 0 ? static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) : 0;
			};
			const auto pxA = pixelsOf(a, mdA);
			const auto pxB = pixelsOf(b, mdB);
			const auto mediaA = format_media_fact(a, mdA);
			const auto mediaB = format_media_fact(b, mdB);
			if (!mediaA.empty() || !mediaB.empty())
			{
				table->add("Pixels", std::make_unique<RankTextElement>(mediaA, pxA > pxB),
				           std::make_unique<RankTextElement>(mediaB, pxB > pxA));
			}

			// Metadata rows: identical values show '=' in column 2 so differences stand out.
			const auto addCompared =
				[&table](const std::string_view label, const std::string& first, const std::string& second)
			{
				if (first.empty() && second.empty()) return;
				if (!first.empty() && first == second) table->add(label, first, make_same_as_first());
				else table->add(label, first, second);
			};

			addCompared("Audio", format_audio_fact(mdA), format_audio_fact(mdB));
			addCompared("Camera", format_camera_fact(mdA), format_camera_fact(mdB));
			addCompared("Album", format_album_fact(mdA), format_album_fact(mdB));
			addCompared("Artist", format_artist_fact(mdA), format_artist_fact(mdB));
			addCompared("Retro", format_retro_fact(mdA), format_retro_fact(mdB));
			addCompared("Location", format_location_fact(mdA), format_location_fact(mdB));
			addCompared("Copyright", format_copyright_fact(mdA), format_copyright_fact(mdB));
			addCompared("People", format_people_fact(mdA), format_people_fact(mdB));
			addCompared("Tags", format_tags_fact(mdA), format_tags_fact(mdB));
			addCompared("Description", mdA ? utf8(mdA->description) : std::string{},
			            mdB ? utf8(mdB->description) : std::string{});
			addCompared("Comment", mdA ? utf8(mdA->comment) : std::string{}, mdB ? utf8(mdB->comment) : std::string{});
			addCompared("Synopsis", mdA ? utf8(mdA->synopsis) : std::string{},
			            mdB ? utf8(mdB->synopsis) : std::string{});

			panel->add(std::move(table));
			return panel;
		}

		std::unique_ptr<::ui::panel_element> build_summary(const Input& input, const Actions& actions)
		{
			auto panel = std::make_unique<::ui::panel_element>(::ui::flex_item::stretch);
			panel->flex_container.direction = ::ui::flex_direction::column;
			panel->flex_container.wrap = ::ui::flex_wrap::no_wrap;
			panel->flex_container.align_items = ::ui::flex_align::stretch;
			panel->flex_container.gap = {0, 4};

			const auto summary = display::summary(input.items, input.metadata, input.totalSelected);
			panel->add(make_section_header("Selection summary"));
			panel->add(std::make_unique<::ui::text_element>(utf8(summary.title), render::font_face::dialog,
			                                                render::text_style::single_line,
			                                                ::ui::element_style::none));
			for (const auto& row : summary.rows) append_bullet(*panel, row.icon, utf8(row.text));

			if (!input.pinnedPath.empty())
			{
				std::vector<::ui::element_ptr> pinRow;
				pinRow.push_back(
					std::make_unique<::ui::text_element>("Pinned: " + utf8(input.pinnedPath.filename().wstring())));
				if (actions.togglePin)
				{
					auto pinned = input.pinnedPath;
					pinRow.push_back(std::make_unique<::ui::link_element>("Unpin", [fn = actions.togglePin, pinned]
					{ fn(pinned); }));
				}
				panel->add(std::make_unique<BulletRow>(icon_index::pin, std::move(pinRow)));
			}
			return panel;
		}
	}

	::ui::elements_ptr build(const Input& input, const Actions& actions, ::ui::property_tree_state_ptr treeState)
	{
		if (input.items.empty()) return {};
		if (!treeState) treeState = std::make_shared<::ui::property_tree_state>();
		if (!treeState->texts) treeState->texts = std::make_shared<::ui::selectable_texts>();

		auto stack = std::make_unique<::ui::elements>(::ui::flex_item::stretch);
		stack->padding(0);
		stack->margin(0);
		stack->flex_container.direction = ::ui::flex_direction::column;
		stack->flex_container.wrap = ::ui::flex_wrap::no_wrap;
		stack->flex_container.align_items = ::ui::flex_align::stretch;
		stack->flex_container.padding = {::ui::panel_element::content_padding, 0};
		stack->flex_container.gap = {0, ::ui::panel_element::spacing};

		if (input.items.size() == 2 && input.comparing)
		{
			stack->add(build_comparison(input, actions));
			return stack;
		}

		if (input.items.size() > 1)
		{
			stack->add(build_summary(input, actions));
			return stack;
		}

		const auto& item = input.items.front();
		const auto* md = input.metadata.empty() ? nullptr : input.metadata.front();
		const bool isMedia = item.kind == files::ItemKind::image || media::is_media(item.kind);

		if (isMedia) stack->add(build_singular_media(item, md, input.compact, actions));
		else stack->add(build_singular_file(item, md, actions));

		if (!input.compact)
		{
			if (isMedia) add_description_section(*stack, md, actions, treeState);
			if (item.kind == files::ItemKind::audio &&
			    media::is_tracker_extension(paths::lowercase_extension(item.path)))
			{
				if (auto bank = RetroView::make_tracker_bank_panel(item.path)) stack->add(std::move(bank));
			}

			if (input.verbose && input.verbose->has_content())
			{
				if (input.verboseMetadata)
				{
					add_streams_section(*stack, *input.verbose, actions);
					for (const auto& block : input.verbose->blocks)
						add_verbose_block_section(*stack, block, actions, treeState);
				}
				if (actions.toggleVerboseMetadata)
				{
					stack->add(std::make_unique<::ui::link_element>(input.verboseMetadata ? "Hide verbose metadata"
					                                                                      : "Show verbose metadata",
					                                                actions.toggleVerboseMetadata,
					                                                render::font_face::dialog,
					                                                render::text_style::multiline_center,
					                                                ::ui::flex_item::center));
				}
			}
		}

		return stack;
	}

	std::vector<::ui::command_ptr> context_commands(::ui::element& stack, const core::pointi loc,
	                                                const core::pointi offset, const Actions& actions,
	                                                const std::function<void()>& redraw)
	{
		if (!stack.is_visible() || !stack.bounds.offset(offset).contains(loc)) return {};

		if (const auto* const title = dynamic_cast<const ElidedTitleElement*>(&stack))
		{
			std::vector<::ui::command_ptr> result;
			if (const auto link = title->link_at(loc, offset); link >= 0)
			{
				result = link_commands(title->link_url(static_cast<size_t>(link)), actions);
			}
			else if (actions.openUrl)
			{
				// A title cut short draws no links, so each is opened from here.
				for (size_t i = 0; i < title->link_count(); ++i)
					result.push_back(
						menu_command(std::format("Open link {}", ::ui::escape_mnemonic(title->link_url(i))),
					                 icon_index::link,
					                 [open = actions.openUrl, url = title->link_url(i)] { open(url); }));
			}
			if (actions.copyText)
				result.push_back(menu_command("Copy title", icon_index::copy,
				                              [copy = actions.copyText, text = title->text()] { copy(text); }));
			return result;
		}

		if (stack.element_content() == ::ui::content_kind::selectable_text)
		{
			const auto& text = static_cast<const ::ui::selectable_text&>(stack);
			std::vector<::ui::command_ptr> result;
			if (const auto link = text.link_at(loc, offset); link >= 0)
				result = link_commands(text.links()[static_cast<size_t>(link)].url, actions);
			result.push_back(menu_command("Select all", icon_index::select_all,
			                              [texts = text.texts(), name = text.name(), shown = text.text(), redraw]
			{
				texts->select(name, shown, 0, shown.size());
				if (redraw) redraw();
			}));
			return result;
		}

		std::vector<::ui::command_ptr> found;
		const auto children = offset + stack.children_offset();
		stack.visit_children([&](::ui::element& child)
		{
			if (found.empty()) found = context_commands(child, loc, children, actions, redraw);
		});
		return found;
	}
}
