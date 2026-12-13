// ImageWalker by Zac Walker
// Builds Diffractor's selection panel stack on libdesktop::ui elements: singular media/file panel,
// comparison table (with equality banner, rank highlights, '=' dedup, and per-item controls),
// multi-item summary, description section, tracker bank, verbose streams table, and verbose metadata
// property trees.

#pragma once

#include "Files.h"
#include "VerboseMetadata.h"

#include <libdesktop/ui/elements.h>
#include <libdesktop/ui/property_tree.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace iw::selection_stack
{
	enum class CompareEquality
	{
		unknown,
		identical,
		pixelsIdentical,
		different
	};

	struct Actions
	{
		std::function<void(const std::filesystem::path&)> togglePin;
		std::function<bool(const std::filesystem::path&)> isPinned;
		std::function<void()> toggleFullscreen;
		std::function<void()> toggleSlideshow;
		std::function<bool()> isSlideshow;
		std::function<void()> showPlaybackMenu;
		std::function<void(const std::filesystem::path&, bool clockwise)> rotate;
		std::function<void(const std::filesystem::path&)> openEdit;
		std::function<void(const std::filesystem::path&)> openItem;
		std::function<void()> showToolsMenu;
		std::function<void(const std::filesystem::path&)> deleteItem;
		std::function<void(const std::filesystem::path&)> unselectItem;
		std::function<void()> toggleSplitCompare;
		std::function<bool()> isSplitCompare;
		std::function<void(verbose::StreamKind, int streamId)> selectStream;
		std::function<void()> toggleVerboseMetadata;
		std::function<void(const std::string&)> copyText;
		std::function<void(const std::string&)> openUrl;
		std::function<void(const std::filesystem::path&)> openInBrowser;
	};

	struct Input
	{
		std::vector<files::FolderItem> items;
		std::vector<const files::Metadata*> metadata;
		size_t totalSelected{};
		bool comparing{};
		bool compact{};
		bool verboseMetadata{};
		const verbose::Info* verbose{};
		CompareEquality equality{CompareEquality::unknown};
		std::filesystem::path pinnedPath;
	};

	// Builds the complete libdesktop::ui stack for the current selection. Its texts share treeState's selection.
	::ui::elements_ptr build(const Input& input, const Actions& actions, ::ui::property_tree_state_ptr treeState);

	// What a right-click at loc on the stack offers above the files' menu: on text to read, the link under the pointer
	// opened or its address copied, and the whole text selected; on a title, the links in it opened and the title
	// copied. offset is where the stack's content coordinates sit, and redraw shows the text selected.
	std::vector<::ui::command_ptr> context_commands(::ui::element& stack, core::pointi loc, core::pointi offset,
	                                                const Actions& actions, const std::function<void()>& redraw);
}
