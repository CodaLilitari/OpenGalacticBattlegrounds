/*
 * ogb_gui.h - Shared SDL2 + SDL2_ttf GUI for OpenGalacticBattlegrounds:
 *   1) Built-in first-run / --setup asset & ISO picker inside swgb_host
 *   2) Standalone clean-room Launcher, Asset/ISO Importer & Builder (ogb-launcher)
 */
#ifndef OGB_GUI_H
#define OGB_GUI_H

#include "ogb_config.h"

/* Run the built-in Asset & ISO Setup dialog (used by swgb_host on first run
 * or --setup). Updates and saves `cfg` when the user confirms Launch.
 * Returns 1 if the user chose Launch (ready to boot), 0 if closed/cancelled,
 * or -1 on SDL init failure. If `dump_ppm` is non-NULL, renders one headless
 * frame to `dump_ppm` and returns 0 immediately (for visual verification). */
int ogb_gui_run_setup(ogb_config_t *cfg, int is_cc, const char *dump_ppm);

/* Run the full standalone OpenGalacticBattlegrounds Launcher & Asset Importer.
 * Returns 0 on normal exit, non-zero on error. If `dump_ppm` is non-NULL,
 * renders one headless frame to `dump_ppm` and exits cleanly. */
int ogb_gui_run_launcher(ogb_config_t *cfg, const char *dump_ppm);

#endif /* OGB_GUI_H */
