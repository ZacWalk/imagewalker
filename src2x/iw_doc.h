/* ImageWalker 2.0, 2.2 and 2.3 in C: the shown document, its undo history and the save rules.

   The legacy ImageState is ported with its rules (ViewModelImage.h and FileStreams.h). A save over the file needs the stamp
   taken when the file was read, and the file must still match it (docs/design.md, "Saving without loss"). Save As never
   replaces a file. An in-place save keeps the original under "<stem>-original<ext>" (iw_file_temp does that at
   commit). Undo keeps at most IW_UNDO_LIMIT snapshots of the previous picture, each deflated at zlib's best level into
   one block.

   The document's image lives in its own arena, and its path and undo actions in the document's arena. Closing the
   document frees all of it. The state is one struct in app (iw_app.h); nothing here allocates the state itself. */

#ifndef IW_DOC_H
#define IW_DOC_H

#include "iw_base.h"
#include "iw_codec.h"
#include "iw_file.h"
#include "iw_image.h"
#include "iw_sys.h"
#include "iw_text.h"
#include "iw_work.h"

#include <stdbool.h>
#include <stdint.h>

#include <windows.h>

#ifdef __cplusplus
extern "C"
{
#endif

/* The undo list holds at most this many snapshots: the legacy trims it to ten before it adds one, so eleven at most. */
#define IW_UNDO_LIMIT 11

/* One undo snapshot: the picture before an edit, as one packed block. The deflated picture follows the header in the same
   allocation, and the action's text (what the Undo prompt names) with it. */
typedef struct iw_undo_block
{
	iw_block block;    /* the packed block's header: first, as iw_pack requires */
	iw_ref action;     /* the action's text, in the block */
	iw_ref data;       /* the picture, serialised and deflated at zlib's best level */
	uint32_t dirty;    /* the dirty flag the picture had when it was replaced */
	uint32_t raw_size; /* the serialised picture's size, which inflate reproduces */
} iw_undo_block;

typedef struct iw_doc_state
{
	iw_arena arena;  /* the document's arena: its path and the save rule's text. Freed whole when the document closes */
	iw_image image;  /* the shown picture, with its own arena. An empty image shows nothing */
	iw_wstring path; /* the file the picture was read from, or saved to; empty for a new picture */
	iw_file_stamp
		loaded_stamp;         /* taken when the file was read, or after a save; an in-place save compares against it */
	iw_wstring saved_key;     /* the loader key the picture was last saved as; empty until a save */
	bool dirty;               /* the picture has edits, or a change the user has not saved */
	bool placeholder;         /* the picture is for display only, not the full decoded file */
	bool saving;              /* a save is writing: OnNewImage must not replay the stack over the file it just wrote */
	const iw_undo_block* undo[IW_UNDO_LIMIT]; /* the snapshots, oldest first */
	uint32_t undo_count;
} iw_doc_state;

/* Makes the picture the document: the image is moved into doc (the caller's image is left empty), path is copied, and
   stamp, taken when the file was read, is what an in-place save will check. The previous document is closed first, so
   its undo history is gone. Clears dirty and the saved key. */
iw_status iw_doc_open(iw_doc_state* doc, iw_wstring path, const iw_file_stamp* stamp, iw_image* image, iw_error* error);

/* Whether the current picture may be replaced. A clean or empty document may. A dirty one asks the Save changes prompt
   (iw_dlg_save_changes_doc, through iw_ui.h): Yes saves it with settings, and replaces the picture only if the save succeeds;
   No discards it; Cancel refuses. A failed save shows its own message through the prompt's caller. */
bool iw_doc_can_replace(iw_doc_state* doc, HWND owner, const iw_codec_settings* settings, iw_progress progress);

/* Saves the picture over its own file, as ImageState::Save: the picture must be dirty (a clean one gives IW_CANCELLED with no
   text, and nothing is written), a loaded stamp must be held, and the file must still match it. Failure texts are the
   legacy's: "The original cannot be verified. Use Save As to keep it unchanged." (no stamp), "That file changed after it
   was opened or approved. Save a new copy instead." (the stamp), and the publish failure's own text, with the original
   restored. The original is kept as <stem>-original<ext>. */
iw_status iw_doc_save(iw_doc_state* doc, const iw_codec_settings* settings, iw_progress progress, iw_error* error);
/* Saves a copy under destination as loader (the Save As dialog's choice; null takes the destination's extension). The
   destination must not exist: "Save As does not replace existing files. Choose a new filename." (IW_EXISTS). On success
   the picture's file becomes destination and its stamp is the new file's. */
iw_status iw_doc_save_as(iw_doc_state* doc, iw_wstring destination, const iw_loader* loader,
                         const iw_codec_settings* settings, iw_progress progress, iw_error* error);
/* Replaces the shown picture, as ImageState::SetImageWithHistory: the picture moves into doc (replacement is left empty),
   and the previous picture, with the action's text and the dirty flag it had, becomes the newest undo snapshot. At most
   IW_UNDO_LIMIT are kept. The picture is dirty afterwards. A replacement that cannot be kept (an empty previous picture
   is not recorded) still replaces the picture. */
iw_status iw_doc_set_with_history(iw_doc_state* doc, iw_image* replacement, iw_wstring action, iw_error* error);
/* Takes back the newest edit without asking (ImageState::UndoWithoutPrompt): the snapshot's picture and dirty flag come
   back, and the snapshot is removed. IW_FAILED with no text when there is nothing to undo. */
iw_status iw_doc_undo(iw_doc_state* doc, iw_error* error);
/* The action the next undo would take back, or empty when there is none (what the Undo prompt names). */
iw_wstring iw_doc_undo_action(const iw_doc_state* doc);
bool iw_doc_can_undo(const iw_doc_state* doc);
/* Frees the image, the undo snapshots and the arena. The state is reusable afterwards. */
void iw_doc_close(iw_doc_state* doc);

#ifdef __cplusplus
}
#endif

#endif
