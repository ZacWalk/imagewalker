// ImageWalker by Zac Walker
// Declares the main window: Diffractor's chrome round the folder tree, the mode bar and the canvas or a task, the
// window's commands, and the application state they work on.

#pragma once

#include "Breadcrumbs.h"
#include "CollectionState.h"
#include "Commands.h"
#include "FolderTree.h"
#include "ImageCanvas.h"
#include "ModeBar.h"
#include "NavigationHistory.h"
#include "OtherScreen.h"
#include "Paths.h"
#include "TaskView.h"
#include "Theme.h"
#include "Tools.h"

#include <libdesktop/ui/app_bars.h>
#include <libdesktop/ui/dialogs.h>
#include <libdesktop/ui/menu_bar.h>
#include <libdesktop/ui/views/split_element.h>

#include <atomic>
#include <concepts>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace iw
{
	namespace tests
	{
		class MainWindowAccess;
	}
	namespace undo
	{
		class History;
	}
	class Agent;

	// A message box over owner, in the window's own drawing: an error, with OK.
	void show_error(std::wstring_view message, std::wstring_view title, ::ui::frame& owner);

	// The application's window. It hosts the window's own frame: the title bar - the application's name, the history
	// buttons, the breadcrumbs of the folder shown, the main menu and the caption buttons - and the status bar under
	// the body, which holds the mode bar, the folder tree and the canvas, or a task in its place. Each of those draws in
	// a pane, an element of the window's tree with a frame of its own, which the window owns and lays out.
	class MainWindow final : public ::ui::frame_host
	{
	public:
		// An injected history must outlive the window; an absent service disables file Undo.
		explicit MainWindow(undo::History* history = nullptr, bool networkAllowed = true, bool reportsCrashes = true);
		~MainWindow() override;
		MainWindow(const MainWindow&) = delete;
		MainWindow& operator=(const MainWindow&) = delete;

		// Keeps frame, the application's window that draws this, makes the window's bars and controls and readies its
		// panes, and opens the first folder: initialPath, or the one last shown, or Pictures.
		bool attach(::ui::window_frame_ptr frame, const std::filesystem::path& initialPath);
		// The window's frame: no_frame() until attach.
		::ui::window_frame& frame() const { return frame_ ? *frame_ : ::ui::no_frame(); }

		// The application's keys, offered before the pane that has the keyboard: the window's accelerators, and Enter,
		// Space and Escape as Diffractor has them.
		bool key(::platform::key key, ::platform::key_state keys);
		bool escape_active_view();
		// Enter: a folder selected alone opens; with nothing selected the next item is selected; photos, videos and
		// sounds go full screen, or full screen moves on to the next; anything else opens in its own application.
		bool enter();
		bool can_exit();
		// Saves what the window remembers: its settings, and where it is.
		void save_settings() const;
		// The system's colours or its light or dark setting changed, or the user's choice did.
		void appearance_changed();
		void release_graphics();

		// The window's commands, each named by its id: what an agent lists and runs.
		const std::vector<CommandPtr>& commands() const { return commands_; }
		CommandPtr find_command(std::string_view id) const;
		// Brings every command's state up to date, and the bars that show them.
		void refresh_commands();
		// Brings the commands' states up to date alone; true where what a bar shows changed its width.
		bool refresh_states();

		// What the window shows, for an agent and the window's tests.
		const std::filesystem::path& folder() const { return folder_; }
		const ImageCanvas& canvas() const { return canvas_->host(); }
		ImageCanvas& canvas() { return canvas_->host(); }
		// The task open in the canvas's place, or null: the host of its pane, as set_task makes sure.
		TaskView* task() const { return task_ ? &static_cast<TaskView&>(task_->host()) : nullptr; }
		const CollectionState& collection() const { return collection_; }
		const std::wstring& status_text() const { return statusText_; }
		bool scanning() const { return scanning_; }
		bool fullscreen() const { return fullscreen_; }
		bool folder_tree_shown() const { return showTree_; }
		const folders::FolderTree& folder_tree() const { return folderPane_->host(); }
		folders::FolderTree& folder_tree() { return folderPane_->host(); }
		const ModeBar& mode_bar() const { return modeBar_->host(); }
		ModeBar& mode_bar() { return modeBar_->host(); }
		bool open_folder(const std::filesystem::path& path, bool addHistory = true, bool synchronizeTree = true,
		                 const std::filesystem::path& initialItem = {});
		void activate_item(const std::filesystem::path& path);
		// The controls shown on the title and status bars, each with where it is in the window.
		std::vector<::ui::control*> bar_controls() const;
		const ::ui::title_bar_ptr& title_bar() const { return titleBar_; }
		const ::ui::status_bar_ptr& status_bar() const { return statusBar_; }
		const BreadcrumbsPtr& breadcrumbs() const { return breadcrumbs_; }
		// Starts typing a path into the address box, as a click beside the breadcrumbs does.
		void edit_address();

		// frame_host
		void on_window_layout(render::measure_context& mc, core::sizei extent, bool is_minimized) override;
		void on_window_paint(render::draw_context& dc) override;
		bool on_event(const ::ui::frame_event& e) override;
		void on_window_destroy();
		void tick();
		void activate(bool is_active);
		void command_hover(const ::ui::command_ptr& c, core::recti window_bounds);
		std::vector<::ui::command_ptr> menu(core::pointi loc) override;
		bool is_caption_area(core::pointi loc) const override;
		bool takes_keyboard_at(core::pointi loc) const override;
		void dpi_changed();
		void visit_elements(core::function_ref<void(::ui::element&, core::pointi)> visit) override;
		void focus_changed(bool has_focus, ::ui::control* child);
		void pane_focus_changed(bool has_focus, ::ui::frame& pane);

	private:
		friend class tests::MainWindowAccess;
		friend class Agent;

		enum class FocusTarget
		{
			none,
			canvas,
			tree
		};

		// A bit for each files::ItemKind whose group lists its items as details rather than as thumbnails.
		static constexpr std::uint32_t allDetailKinds = (1u << 6) - 1;

		// Activity-bar button ids.
		enum ModeId
		{
			modeBrowse = 1,
			modeFolders,
			modeConvert,
			modeRename,
			modeEdit,
			modeFullscreen,
			shortcutFirst = 100
		};

		// Blocks exit and re-entrant file mutations while a blocking file operation pumps UI tasks.
		class FileOperationGuard
		{
		public:
			explicit FileOperationGuard(MainWindow& window) : window_(window)
			{
				window_.fileOperationActive_ = true;
				window_.update_mode_bar();
				window_.refresh_commands();
			}
			~FileOperationGuard()
			{
				window_.fileOperationActive_ = false;
				window_.update_mode_bar();
				window_.refresh_commands();
			}
			FileOperationGuard(const FileOperationGuard&) = delete;
			FileOperationGuard& operator=(const FileOperationGuard&) = delete;

		private:
			::platform::dispatch_scope dispatching_;
			MainWindow& window_;
		};

		struct CommandContext
		{
			size_t selectionCount{};
			bool clipboardHasFiles{};
			bool clipboardHasImage{};
			bool hasFolder{};
			bool fullscreen{};
			bool taskActive{};
			FocusTarget focus{FocusTarget::canvas};
		};

		// MainWindow.cpp
		// What the folder tree tells the window.
		folders::FolderTree::Events folder_events();
		// The panes the window holds now: the mode bar, the folder tree, the canvas and the task open, if one is.
		std::vector<::ui::pane*> panes();
		// Readies the panes the window holds from the start - the mode bar, the folder tree and the canvas - once its
		// frame and its commands are there: what each tells the window, and the keyboard for the canvas.
		void ready_panes();
		void create_commands();
		void create_bars();
		CommandPtr add_command(CommandSpec spec);
		std::vector<::ui::command_ptr> main_menu();
		// Opens the main menu under its button, or at the window's top right where the bars are hidden.
		void show_main_menu();
		// A drawn control with the keyboard keeps the keys it works with: Space and the arrows, and Enter on a button.
		bool control_takes_key(::platform::key key, ::platform::key_state keys) const;
		void show_in_file_browser();
		std::vector<::ui::command_ptr> rows(std::initializer_list<std::string_view> ids) const;
		// What the bars show for the browser, or for the task open.
		void update_bars();
		// The status bar's text and progress, painted again.
		void show_status();
		void layout_body();
		void sync_tree_splitter();
		// Whether pane shows, and holds screen - a point on the screen - in the window's layout.
		bool pane_holds(const ::ui::pane& pane, core::pointi screen) const;
		void finish_address_edit(bool navigate);
		void relayout();
		int scale_metric(int value) const;
		CommandContext build_command_context() const;
		void update_progress(size_t complete, size_t total);
		void update_information_progress(size_t complete, size_t total);
		void update_status_surface();
		void update_title();
		void open_file_picker();
		void open_folder_picker();
		void open_startup_folder(const std::filesystem::path& initialPath);
		bool open_pictures_folder();
		void report_scan_progress(std::uint64_t generation, size_t entries, size_t images);
		void finish_folder_scan(std::uint64_t generation, const std::filesystem::path& folder,
		                        std::vector<files::FolderItem> items, std::error_code error,
		                        const std::filesystem::path& initialItem = {});
		void open_image(const std::filesystem::path& path);
		void apply_collection_view();
		void set_sort_field(files::SortField field);
		// Image dimensions are deferred by the scan and read in the background once a folder is listed: a row of
		// thumbnails takes each photo's shape, and details show it.
		void probe_dimensions();
		void pump_dimensions(std::uint64_t generation, std::vector<std::filesystem::path> paths, size_t offset);
		void navigate_history(int direction);
		void set_fullscreen(bool fullscreen);
		void update_visibility();
		// Which groups list their items as details; toggle_details turns every group, or the focused item's alone.
		void set_detail_kinds(std::uint32_t kinds);
		void toggle_details(bool focusedGroup);
		// Shows the selection on another screen while the setting asks for it, the window is neither full screen nor
		// minimized, and there is another screen; hides it otherwise.
		void update_other_screen();
		// Turns the toggle's arrow to the side of the window's screen the other screen is on.
		void update_other_screen_side();
		void set_thumbnail_size(int size);
		void set_appearance(theme::Appearance appearance);
		// Diffractor's Playback menu: the volumes, what plays by itself, what repeats, and the audio outputs, the one
		// playing checked.
		std::vector<::ui::command_ptr> playback_menu();
		// Diffractor's Tools menu on the status bar: Edit, Convert, Batch Rename, Rotate, Pin, Compare, Copy/Move.
		std::vector<::ui::command_ptr> tools_menu();
		// Changes the playback options the canvas's player follows, which the window saves.
		void change_playback(const std::function<void(media::PlaybackOptions&)>& change);
		std::vector<std::filesystem::path> selected_paths() const;
		void update_selection_status();
		std::vector<::ui::command_ptr> file_menu();
		void rename_selected();
		void delete_selected();
		void delete_path(const std::filesystem::path& path);
		void rotate_photo(const std::filesystem::path& path, bool clockwise);
		bool can_undo_last_action() const;
		void undo_last_action();
		void copy_selected(bool cut);
		void paste_files();
		void import_dropped_files(const std::vector<std::filesystem::path>& paths);
		void transfer_dropped_files(std::vector<std::filesystem::path> paths, const std::filesystem::path& folder,
		                            bool move);
		void show_options();
		void show_about();
		void show_tool_configuration();
		void show_update_dialog();
		void start_daily_update_check();
		// Sends, drops or keeps what earlier runs that crashed left, as this run's settings say.
		void send_crash_reports_left() const;
		bool new_version_available() const;
		static ::platform::modal_definition about_dialog();
		void load_settings();
		int ask(std::wstring_view title, std::wstring_view heading, std::wstring_view message,
		        const std::vector<std::pair<int, std::wstring>>& buttons, int defaultId, bool warning) const;
		std::optional<std::map<uint32_t, ::platform::modal_value>> show_form(
			::platform::modal_definition definition) const;

		// MainWindowTasks.cpp
		void configure_mode_bar();
		void update_mode_bar();
		void mode_bar_command(const ModeBar::Button& button);
		void remove_shortcut(const ModeBar::Button& button);
		void load_shortcuts();
		void save_shortcuts() const;
		bool is_place_folder(const std::filesystem::path& path) const;
		bool is_favorite_folder(const std::filesystem::path& path) const;
		bool is_pinned_folder(const std::filesystem::path& path) const;
		bool can_add_favorite_folder() const;
		void toggle_favorite_folder();
		// Opens task in the canvas's place once the task open has closed: false, and task let go, where that one will not
		// close.
		template <std::derived_from<TaskView> Task> bool set_task(std::unique_ptr<TaskPane<Task>> task)
		{
			return open_task(std::move(task));
		}
		bool open_task(std::unique_ptr<::ui::pane> pane);
		bool close_task();
		void request_exit();
		bool task_active() const { return task_ != nullptr; }
		void open_convert_task();
		void open_rename_task();
		void open_edit_task();
		bool has_photo_selection() const;
		std::vector<std::filesystem::path> photo_selection() const;
		std::filesystem::path editable_item() const;

		// MainWindowFiles.cpp
		void copy_or_move_to_folder(bool move);
		void record_recent_transfer_folder(const std::filesystem::path& folder);
		void show_open_with_menu(app::pointi screenPoint);
		void open_with_chooser();
		bool has_transfer_report() const;
		void show_transfer_report() const;

		bool closeApplicationAfterTask_{};
		bool fileOperationActive_{};
		bool networkAllowed_{true};
		// Whether this run sends crash reports, and so may decide the ones earlier runs left (Main.cpp says which).
		bool reportsCrashes_{true};
		bool checkForUpdates_{true};
		bool sendCrashReports_{true};
		bool firstRunToday_{true};
		bool firstRunEver_{true};
		bool checkingForUpdates_{};
		int minShowUpdateDay_{};
		int lastUpdateTickDay_{};
		int updateDayTicks_{};
		std::string availableVersion_{IW30_VERSION};
		tools::ToolTable tools_;
		std::vector<std::filesystem::path> shortcuts_;
		// The system's own folders the side bar lists before the user's shortcuts.
		std::vector<paths::Place> places_;
		CollectionState collection_;
		std::vector<std::filesystem::path> files_;
		NavigationHistory history_;
		undo::History* undoHistory_{};

		// The body's panes - the mode bar down the left, the folder tree beside it, and the canvas, or a task in its
		// place - each an element of the window's tree with a frame of its own, which the window's frame places where
		// layout_body puts them, and each owning what draws in it. The window owns them, and reaches what draws in each
		// through it: mode_bar(), folder_tree(), canvas() and task().
		std::unique_ptr<ModeBarPane> modeBar_;
		std::unique_ptr<folders::FolderPane> folderPane_;
		std::unique_ptr<ImageCanvasPane> canvas_;
		std::unique_ptr<::ui::pane> task_;

		// The commands, in the order they are made, and the set the window's keys run them through; the bars and their
		// controls.
		std::vector<CommandPtr> commands_;
		::ui::command_set keyCommands_;
		std::vector<::ui::command_ptr> captionCommands_;
		::ui::title_bar_ptr titleBar_;
		::ui::status_bar_ptr statusBar_;
		::ui::toolbar_ptr navigateBar_;
		::ui::toolbar_ptr backBar_;
		::ui::toolbar_ptr menuBar_;
		// "...", the main menu's button, beside the address tools.
		::ui::toolbar_ptr mainMenuBar_;
		::ui::toolbar_ptr captionBar_;
		::ui::toolbar_ptr taskCloseBar_;
		::ui::toolbar_ptr statusLeadBar_;
		::ui::toolbar_ptr viewBar_;
		::ui::toolbar_ptr taskBar_;
		std::vector<CommandPtr> taskCommands_;
		// The menu the canvas names as it is asked for the one under the pointer.
		std::vector<::ui::command_ptr> contextMenu_;
		::ui::slider_control_ptr sizeSlider_;
		::ui::edit_ptr addressEdit_;
		BreadcrumbsPtr breadcrumbs_;
		std::unique_ptr<::ui::split_scroll_control> treeSplitter_;
		::ui::command_tooltips tooltips_;

		// Where the window's parts are, in its client pixels.
		core::sizei extent_;
		app::recti bodyBounds_;
		app::recti treeSplitterBounds_;
		app::recti centerBounds_;
		bool editingAddress_{};
		bool showBars_{true};

		// The latest folder scan, which the scans read on the folder queue to give up once a newer one has begun: shared
		// with them, as a scan may outlast the window.
		std::shared_ptr<std::atomic_uint64_t> folderScanGeneration_ = std::make_shared<std::atomic_uint64_t>(0);
		std::uint64_t dimensionProbeGeneration_{};
		std::uint64_t rememberedScan_{};
		std::filesystem::path folder_;
		std::filesystem::path lastFolder_;

		std::wstring statusText_;
		unsigned int dpi_{96};
		int progressPercent_{100};
		bool scanning_{};
		bool informationProgressActive_{};
		int folderTreeWidth_{230};
		int savedSplitterPosition_{-1};
		bool showTree_{true};
		// Seeds the canvas at startup only; the canvas owns fit state from then on.
		bool fitImage_{true};
		bool zoomMode_{};
		bool fullscreen_{};
		bool verboseMetadata_{};
		int thumbnailSize_{128};
		bool showModeBar_{true};
		std::wstring lastTransferFolder_;
		std::vector<std::filesystem::path> recentTransferFolders_;
		bool openDestinationAfterTransfer_{};
		files::ImageSaveFormat pasteImageFormat_{files::ImageSaveFormat::png};
		std::uint32_t detailKinds_{};
		// Diffractor's second screen: the selection full screen on another monitor, as the setting asks.
		OtherScreen otherScreen_;
		bool showOtherScreen_{};
		// The other screen lies left of the window's, where the toggle's arrow points.
		bool otherScreenLeft_{};
		int otherScreenTicks_{};
		FocusTarget lastFocus_{FocusTarget::canvas};

		// The application's window, which draws this: declared after the panes and the bars it draws, so it goes before
		// them and never calls into them as they go.
		::ui::window_frame_ptr frame_;
		// What the window's work, its commands and its queued tasks come back through: nothing once the window has
		// gone. Declared last, so it goes first.
		::platform::ui_scope scope_;
	};
}
