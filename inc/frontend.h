/*
 * Tuner UI Frontend
 * ------------------
 * Description:
 *
 * Display layout constants, the TunerDisplay state cache structure, and the
 * two public entry points for the LT24 touchscreen tuner UI.
 *
 * All UI element positions and sizes are defined here so that frontend.c
 * and any future drawing code share a single source of truth for the screen
 * layout. The TunerDisplay structure tracks the last rendered values for
 * each field to enable dirty-region updates.
 *
 * Created by: Rahul Verma
 *
*/

#ifndef FRONTEND_H_
#define FRONTEND_H_

#include "UI.h"
#include "pitch_result.h"
#include "DE1SoC_Addresses/DE1SoC_Addresses.h"
#include "DE1SoC_LT24/DE1SoC_LT24.h"
#include "notes.h"

//Octave number box - top-left corner of the screen
#define OCT_BOX_X   71
#define OCT_BOX_Y   8
#define OCT_BOX_W   13
#define OCT_BOX_H   16

//Detected frequency readout box
#define FREQ_BOX_X  154
#define FREQ_BOX_Y  8
#define FREQ_BOX_W  63
#define FREQ_BOX_H  16

//Confidence value box
#define CONF_BOX_X  54
#define CONF_BOX_Y  297
#define CONF_BOX_W  40
#define CONF_BOX_H  16

//Cents deviation numeric readout box
#define CENTS_BOX_X 98
#define CENTS_BOX_Y 263
#define CENTS_BOX_W 40
#define CENTS_BOX_H 16

//Needle/circle arc region
#define CIRCLE_BOX_X    58
#define CIRCLE_BOX_Y    56
#define CIRCLE_BOX_W    124
#define CIRCLE_BOX_H    124

//No-signal text region
#define NO_SIGNAL_BOX_X 92
#define NO_SIGNAL_BOX_Y 190
#define NO_SIGNAL_BOX_W 55
#define NO_SIGNAL_BOX_H 12

//Live input level meter
#define LEVEL_BOX_X 33
#define LEVEL_BOX_Y 284
#define LEVEL_BOX_W 174
#define LEVEL_BOX_H 8

//Decimal point and dash glyph dimensions
#define DECIMAL_W   2
#define DECIMAL_H   2
#define DASH_W      5
#define DASH_H      2

// Per-frame display state cache used to skip redrawing unchanged fields.
typedef struct {
    float last_freq;
    float last_confidence;
    int last_level_pixels;
    int last_pitch_valid;
    note_info last_note_info;
} TunerDisplay;

//Redraw only the UI elements that have changed since the last call
// - Compares result and current_note_info against the cached state in disp.
// - Pushes the updated framebuffer to the LT24 display if any field changed.
void peripheral_update(LT24Ctx_t *lt24, TunerDisplay *disp, PitchResult *result, note_info *current_note_info);

//Initialise or reset the tuner UI
// - On first call: saves backing-store copies of all dynamic regions and
//   performs the initial full framebuffer push to the display.
// - On subsequent calls: restores all dynamic regions to their saved state
//   and re-pushes, effectively clearing any stale rendered content.
void ui_init(LT24Ctx_t *lt24);

#endif /* FRONTEND_H_ */
