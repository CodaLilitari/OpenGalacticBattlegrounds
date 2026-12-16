/*
 * ogb_dialog.h - Native OS folder and file picker dialogs (Windows COM /
 * GetOpenFileName, Linux zenity/kdialog, macOS osascript) with clean fallback.
 */
#ifndef OGB_DIALOG_H
#define OGB_DIALOG_H

#include <stddef.h>

typedef enum {
    OGB_PICK_CANCELLED = 0,
    OGB_PICK_OK = 1,
    OGB_PICK_UNAVAILABLE = -1 /* No native dialog tool; GUI should focus path input */
} ogb_pick_result_t;

/* Open native directory picker dialog. Writes UTF-8 path to `out` on OGB_PICK_OK. */
ogb_pick_result_t ogb_pick_folder(const char *title, const char *initial_dir,
                                  char *out, size_t out_sz);

/* Open native file picker for disc images (*.iso, *.cue, *.bin). */
ogb_pick_result_t ogb_pick_disc_image(const char *title, const char *initial_dir,
                                      char *out, size_t out_sz);

/* Open native file picker for a Windows executable (*.exe). */
ogb_pick_result_t ogb_pick_exe(const char *title, const char *initial_dir,
                               char *out, size_t out_sz);

#endif /* OGB_DIALOG_H */
