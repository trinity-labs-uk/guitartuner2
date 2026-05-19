/*
 * Tuner UI Frontend
 * ------------------
 * Description:
 *
 * LT24 framebuffer rendering for the guitar tuner UI. 
 *
 * All variable-size UI regions (note, octave, frequency, confidence, cents,
 * needle arc) are double-buffered with a static backing store captured on
 * the first ui_init call, so mode changes can restore the original artwork
 * cleanly by calling ui_init again.
 *
 * The cents deviation bar uses both the on-screen coloured boxes and the
 * red LED row to show an indication of pitch.
 *
 * Created by: Rahul Verma
 *
*/

#include "frontend.h"
#include <stdbool.h>
#include <math.h>
#include "DE1SoC_Addresses/DE1SoC_Addresses.h"
#include <stdint.h>
#include "DE1SoC_LT24/DE1SoC_LT24.h"
#include "UI.h"
#include "fonts.h"
#include <string.h>
#include "notes.h"

//Hardware peripheral pointers
volatile unsigned int *switch_ptr = (unsigned int *)LSC_BASE_SLIDE_SWITCH;
volatile unsigned char *hex_ptr   = (unsigned char *)LSC_BASE_7SEG_0to3;
volatile unsigned int *led_ptr    = (unsigned int *)LSC_BASE_RED_LEDS;

//Static backing-store buffers for each dynamic UI region
static uint16_t oct_buf[OCT_BOX_W * OCT_BOX_H];
static uint16_t freq_buf[FREQ_BOX_W * FREQ_BOX_H];
static uint16_t conf_buf[CONF_BOX_W * CONF_BOX_H];
static uint16_t no_signal_buf[NO_SIGNAL_BOX_W * NO_SIGNAL_BOX_H];
static uint16_t cents_buf[CENTS_BOX_W * CENTS_BOX_H];
static uint16_t circle_buf[CIRCLE_BOX_W * CIRCLE_BOX_H];
static uint16_t level_buf[LEVEL_BOX_W * LEVEL_BOX_H];
static uint16_t cents_bar_buf[14 * 30];    // Backing store for a single cents bar segment

static uint16_t led_mask = 0x3FF;          // Bitmask covering the ten tuner indicator LEDs

#define CENTS_BAR_GROUP_X 33
#define CENTS_BAR_GROUP_Y 228
#define CENTS_BAR_GROUP_W 174
#define CENTS_BAR_GROUP_H 30
#define UI_FLUSH_MAX_PIXELS (CENTS_BAR_GROUP_W * CENTS_BAR_GROUP_H)
#define LEVEL_INNER_W (LEVEL_BOX_W - 2)
#define LEVEL_INNER_H (LEVEL_BOX_H - 2)
#define LEVEL_FULL_SCALE_RMS 0.020f

static uint16_t flush_buf[UI_FLUSH_MAX_PIXELS];

/*
 * Internal Functions
 */

// Stub for seven-segment display update - switch-mode selection not yet implemented.
static void update_seven_seg(float *cents) {
	uint8_t sw1 = (*switch_ptr & 0x200) >> 9;
	uint8_t sw2 = (*switch_ptr & 0x100) >> 8;
	uint8_t sw3 = (*switch_ptr & 0x080) >> 7;

	uint8_t mode = (sw1 << 2) | (sw2 << 1) | sw3;

	/*
	switch(mode) {
	    case 0: display_note_and_cents(); break;
	    case 1: display_frequency(); break;
	    case 2: display_confidence(); break;
	    default: display_note_and_cents(); break;
	}
	*/
}

// Write a single decimal digit glyph into the framebuffer at (x, y).
static void update_number(uint8_t x, uint16_t y, uint8_t width, uint8_t height, uint8_t digit, uint16_t fg, uint16_t bg) {
	for (uint8_t i = 0; i < width; i++) {
		for (uint8_t j = 0; j < height; j++) {
			fb[((y + j) * 240) + (x + i)] = digit_bitmaps[digit][j][i] ? fg : bg;
		}
	}
}

// Write a note-name glyph into the framebuffer at (x, y).
static void update_note(uint8_t x, uint16_t y, uint8_t width, uint8_t height, uint8_t note, uint16_t fg, uint16_t bg) {
	for (uint8_t i = 0; i < width; i++) {
		for (uint8_t j = 0; j < height; j++) {
			fb[((y + j) * 240) + (x + i)] = note_bitmaps[note][j][i] ? fg : bg;
		}
	}
}

// Fill a rectangular region in the framebuffer with a flat colour.
static void update_box(uint8_t x, uint16_t y, uint8_t width, uint8_t height, uint16_t colour) {
	for (uint8_t i = 0; i < width; i++) {
		for (uint8_t j = 0; j < height; j++) {
			fb[((y + j) * 240) + (x + i)] = colour;
		}
	}
}

// Copy a rectangular region from the framebuffer to a backing-store buffer.
static void fb_save_region(uint16_t *dest, uint8_t x, uint16_t y, uint8_t width, uint8_t height) {
	for (uint16_t row = 0; row < height; row++) {
		memcpy(dest + (row * width), fb + ((y + row) * SCREEN_WIDTH + x), width * sizeof(uint16_t));
	}
}

// Restore a rectangular region from a backing-store buffer into the framebuffer.
static void fb_restore_region(uint16_t *src, uint8_t x, uint16_t y, uint8_t width, uint8_t height) {
	for (uint16_t row = 0; row < height; row++) {
		memcpy(fb + ((y + row) * SCREEN_WIDTH + x), src + (row * width), width * sizeof(uint16_t));
	}
}

// Copy only a dirty framebuffer rectangle to the LCD.
static void flush_region(LT24Ctx_t *lt24, uint8_t x, uint16_t y, uint8_t width, uint8_t height) {
	unsigned int pixels = (unsigned int)width * (unsigned int)height;

	if (pixels > UI_FLUSH_MAX_PIXELS) {
		LT24_copyFrameBuffer(lt24, fb, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
		return;
	}

	for (uint16_t row = 0; row < height; row++) {
		memcpy(flush_buf + (row * width),
		       fb + ((y + row) * SCREEN_WIDTH + x),
		       width * sizeof(uint16_t));
	}
	LT24_copyFrameBuffer(lt24, flush_buf, x, y, width, height);
}

static void restore_cents_bars(void) {
	fb_restore_region(cents_bar_buf, 33,  228, 14, 30);
	fb_restore_region(cents_bar_buf, 50,  228, 14, 30);
	fb_restore_region(cents_bar_buf, 67,  228, 14, 30);
	fb_restore_region(cents_bar_buf, 84,  228, 14, 30);
	fb_restore_region(cents_bar_buf, 101, 228, 14, 30);
	fb_restore_region(cents_bar_buf, 125, 228, 14, 30);
	fb_restore_region(cents_bar_buf, 142, 228, 14, 30);
	fb_restore_region(cents_bar_buf, 159, 228, 14, 30);
	fb_restore_region(cents_bar_buf, 176, 228, 14, 30);
	fb_restore_region(cents_bar_buf, 193, 228, 14, 30);
}

static int level_pixels_from_rms(float rms) {
	if (rms <= 0.0f) {
		return 0;
	}

	float scaled = rms / LEVEL_FULL_SCALE_RMS;
	if (scaled > 1.0f) scaled = 1.0f;
	if (scaled < 0.0f) scaled = 0.0f;

	int pixels = (int)(sqrtf(scaled) * (float)LEVEL_INNER_W + 0.5f);
	if (pixels < 0) pixels = 0;
	if (pixels > LEVEL_INNER_W) pixels = LEVEL_INNER_W;
	return pixels;
}

static void update_level_meter(int fill_pixels) {
	int green_limit = (LEVEL_INNER_W * 7) / 10;
	int yellow_limit = (LEVEL_INNER_W * 9) / 10;
	int green_pixels = fill_pixels;
	int yellow_pixels = 0;
	int red_pixels = 0;

	if (green_pixels > green_limit) {
		yellow_pixels = green_pixels - green_limit;
		green_pixels = green_limit;
	}
	if (yellow_pixels > (yellow_limit - green_limit)) {
		red_pixels = yellow_pixels - (yellow_limit - green_limit);
		yellow_pixels = yellow_limit - green_limit;
	}

	update_box(LEVEL_BOX_X, LEVEL_BOX_Y, LEVEL_BOX_W, LEVEL_BOX_H, LT24_BG);
	update_box(LEVEL_BOX_X, LEVEL_BOX_Y, LEVEL_BOX_W, 1, LT24_WHITE);
	update_box(LEVEL_BOX_X, LEVEL_BOX_Y + LEVEL_BOX_H - 1, LEVEL_BOX_W, 1, LT24_WHITE);
	update_box(LEVEL_BOX_X, LEVEL_BOX_Y, 1, LEVEL_BOX_H, LT24_WHITE);
	update_box(LEVEL_BOX_X + LEVEL_BOX_W - 1, LEVEL_BOX_Y, 1, LEVEL_BOX_H, LT24_WHITE);

	if (green_pixels > 0) {
		update_box(LEVEL_BOX_X + 1, LEVEL_BOX_Y + 1, (uint8_t)green_pixels, LEVEL_INNER_H, LT24_GREEN);
	}
	if (yellow_pixels > 0) {
		update_box(LEVEL_BOX_X + 1 + green_limit, LEVEL_BOX_Y + 1, (uint8_t)yellow_pixels, LEVEL_INNER_H, LT24_YELLOW);
	}
	if (red_pixels > 0) {
		update_box(LEVEL_BOX_X + 1 + yellow_limit, LEVEL_BOX_Y + 1, (uint8_t)red_pixels, LEVEL_INNER_H, LT24_RED);
	}
}

// Update the cents deviation bar and LED row to reflect the current pitch error.
// - Centre bars are green when in tune (±0.5 cents); left/right bars turn red when flat/sharp.
static void update_cents(float *cents) {
	if ((*cents <= 0.5f) && (*cents >= -0.5f)) {
		//In tune - all bars green, LEDs off
		*led_ptr = (*led_ptr & ~led_mask) | (0 & led_mask);
		update_box(101, 228, 14, 30, LT24_GREEN);
		update_box(84,  228, 14, 30, LT24_GREEN);
		update_box(67,  228, 14, 30, LT24_GREEN);
		update_box(50,  228, 14, 30, LT24_GREEN);
		update_box(33,  228, 14, 30, LT24_GREEN);
		update_box(125, 228, 14, 30, LT24_GREEN);
		update_box(142, 228, 14, 30, LT24_GREEN);
		update_box(159, 228, 14, 30, LT24_GREEN);
		update_box(176, 228, 14, 30, LT24_GREEN);
		update_box(193, 228, 14, 30, LT24_GREEN);
		return;
	}

	if (*cents < 0.5f) {
		//Flat - illuminate bars to the left, one per 10 cents of error
		*led_ptr = (*led_ptr & ~0x3ff) | (0x020 & 0x3ff);
		update_box(101, 228, 14, 30, LT24_RED);
		if (*cents <= -10.0f) {
			*led_ptr = *led_ptr | (0x040 & 0x3ff);
			update_box(84, 228, 14, 30, LT24_RED);
		}
		if (*cents <= -20.0f) {
			*led_ptr = *led_ptr | (0x080 & 0x3ff);
			update_box(67, 228, 14, 30, LT24_RED);
		}
		if (*cents <= -30.0f) {
			*led_ptr = *led_ptr | (0x100 & 0x3ff);
			update_box(50, 228, 14, 30, LT24_RED);
		}
		if (*cents <= -40.0f) {
			*led_ptr = *led_ptr | (0x200 & 0x3ff);
			update_box(33, 228, 14, 30, LT24_RED);
		}
		return;
	}

	if (*cents > 0.5f) {
		//Sharp - illuminate bars to the right, one per 10 cents of error
		*led_ptr = (*led_ptr & ~0x3ff) | (0x010 & 0x3ff);
		update_box(125, 228, 14, 30, LT24_RED);
		if (*cents >= 10.0f) {
			*led_ptr = *led_ptr | (0x008 & 0x3ff);
			update_box(142, 228, 14, 30, LT24_RED);
		}
		if (*cents >= 20.0f) {
			*led_ptr = *led_ptr | (0x004 & 0x3ff);
			update_box(159, 228, 14, 30, LT24_RED);
		}
		if (*cents >= 30.0f) {
			*led_ptr = *led_ptr | (0x002 & 0x3ff);
			update_box(176, 228, 14, 30, LT24_RED);
		}
		if (*cents >= 40.0f) {
			*led_ptr = *led_ptr | (0x001 & 0x3ff);
			update_box(193, 228, 14, 30, LT24_RED);
		}
		return;
	}
}

/*
 * Public API
 */

//Initialise or reset the tuner UI
// - On first call: saves backing-store copies of all dynamic regions and
//   performs the initial full framebuffer push to the display.
// - On subsequent calls: restores all dynamic regions to their saved state
//   and re-pushes, effectively clearing any stale rendered content.
void ui_init(LT24Ctx_t *lt24) {
	static bool initialised = false;

	if (!initialised) {
		//Save the pristine artwork for each dynamic region
		fb_save_region(oct_buf,       OCT_BOX_X,       OCT_BOX_Y,       OCT_BOX_W,       OCT_BOX_H);
		fb_save_region(freq_buf,      FREQ_BOX_X,      FREQ_BOX_Y,      FREQ_BOX_W,      FREQ_BOX_H);
		fb_save_region(conf_buf,      CONF_BOX_X,      CONF_BOX_Y,      CONF_BOX_W,      CONF_BOX_H);
		fb_save_region(no_signal_buf, NO_SIGNAL_BOX_X, NO_SIGNAL_BOX_Y, NO_SIGNAL_BOX_W, NO_SIGNAL_BOX_H);
		fb_save_region(cents_buf,     CENTS_BOX_X,     CENTS_BOX_Y,     CENTS_BOX_W,     CENTS_BOX_H);
		fb_save_region(circle_buf,    CIRCLE_BOX_X,    CIRCLE_BOX_Y,    CIRCLE_BOX_W,    CIRCLE_BOX_H);
		fb_save_region(level_buf,     LEVEL_BOX_X,     LEVEL_BOX_Y,     LEVEL_BOX_W,     LEVEL_BOX_H);
		fb_save_region(cents_bar_buf, 33, 228, 14, 30);
		LT24_copyFrameBuffer(lt24, fb, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
		initialised = true;
		return;
	}

	//Restore all dynamic regions from the backing store to clear stale content
	fb_restore_region(oct_buf,       OCT_BOX_X,       OCT_BOX_Y,       OCT_BOX_W,       OCT_BOX_H);
	fb_restore_region(freq_buf,      FREQ_BOX_X,      FREQ_BOX_Y,      FREQ_BOX_W,      FREQ_BOX_H);
	fb_restore_region(conf_buf,      CONF_BOX_X,      CONF_BOX_Y,      CONF_BOX_W,      CONF_BOX_H);
	fb_restore_region(no_signal_buf, NO_SIGNAL_BOX_X, NO_SIGNAL_BOX_Y, NO_SIGNAL_BOX_W, NO_SIGNAL_BOX_H);
	fb_restore_region(cents_buf,     CENTS_BOX_X,     CENTS_BOX_Y,     CENTS_BOX_W,     CENTS_BOX_H);
	fb_restore_region(circle_buf,    CIRCLE_BOX_X,    CIRCLE_BOX_Y,    CIRCLE_BOX_W,    CIRCLE_BOX_H);
	fb_restore_region(level_buf,     LEVEL_BOX_X,     LEVEL_BOX_Y,     LEVEL_BOX_W,     LEVEL_BOX_H);
	restore_cents_bars();
	LT24_copyFrameBuffer(lt24, fb, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
}

//Redraw only the UI elements that have changed since the last call
// - Compares result and current_note_info against the cached state in disp.
// - Pushes the updated framebuffer to the LT24 display if any field changed.
void peripheral_update(LT24Ctx_t *lt24, TunerDisplay *disp, PitchResult *result, note_info *current_note_info) {
	bool was_pitch_valid = disp->last_pitch_valid != 0;
	int level_pixels = level_pixels_from_rms(result->window_rms);

	if (level_pixels != disp->last_level_pixels) {
		update_level_meter(level_pixels);
		flush_region(lt24, LEVEL_BOX_X, LEVEL_BOX_Y, LEVEL_BOX_W, LEVEL_BOX_H);
		disp->last_level_pixels = level_pixels;
	}

	if (!result->valid) {
		if (was_pitch_valid || disp->last_freq != 0.0f || disp->last_confidence != 0.0f || disp->last_note_info.cents != 0.0f) {
			update_box(FREQ_BOX_X, FREQ_BOX_Y, FREQ_BOX_W, FREQ_BOX_H, LT24_BG);
			update_box(CONF_BOX_X, CONF_BOX_Y, CONF_BOX_W, CONF_BOX_H, LT24_BG);
			update_box(CENTS_BOX_X, CENTS_BOX_Y, CENTS_BOX_W, CENTS_BOX_H, LT24_BG);
			fb_restore_region(no_signal_buf, NO_SIGNAL_BOX_X, NO_SIGNAL_BOX_Y, NO_SIGNAL_BOX_W, NO_SIGNAL_BOX_H);
			restore_cents_bars();
			*led_ptr = (*led_ptr & ~led_mask) | (0 & led_mask);

			flush_region(lt24, FREQ_BOX_X, FREQ_BOX_Y, FREQ_BOX_W, FREQ_BOX_H);
			flush_region(lt24, CONF_BOX_X, CONF_BOX_Y, CONF_BOX_W, CONF_BOX_H);
			flush_region(lt24, CENTS_BOX_X, CENTS_BOX_Y, CENTS_BOX_W, CENTS_BOX_H);
			flush_region(lt24, NO_SIGNAL_BOX_X, NO_SIGNAL_BOX_Y, NO_SIGNAL_BOX_W, NO_SIGNAL_BOX_H);
			flush_region(lt24, CENTS_BAR_GROUP_X, CENTS_BAR_GROUP_Y, CENTS_BAR_GROUP_W, CENTS_BAR_GROUP_H);
		}

		if (current_note_info->note == UNDEFINED) {
			if (disp->last_note_info.note != UNDEFINED) {
				update_box(89, 82, 61, 63, LT24_BG);
				flush_region(lt24, 89, 82, 61, 63);
			}
			if (disp->last_note_info.octave != 0) {
				update_box(OCT_BOX_X, OCT_BOX_Y, OCT_BOX_W, OCT_BOX_H, LT24_BG);
				flush_region(lt24, OCT_BOX_X, OCT_BOX_Y, OCT_BOX_W, OCT_BOX_H);
			}
			disp->last_note_info.note = UNDEFINED;
			disp->last_note_info.octave = 0;
		} else {
			if (disp->last_note_info.note != current_note_info->note) {
				update_box(89, 82, 61, 63, LT24_BG);
				update_note(89 + (61 - NOTE_W) / 2, 82 + (63 - NOTE_H) / 2, NOTE_W, NOTE_H, current_note_info->note, LT24_WHITE, LT24_BG);
				flush_region(lt24, 89, 82, 61, 63);
				disp->last_note_info.note = current_note_info->note;
			}

			if ((disp->last_note_info.octave != current_note_info->octave) || (disp->last_note_info.octave == 0)) {
				update_box(OCT_BOX_X, OCT_BOX_Y, OCT_BOX_W, OCT_BOX_H, LT24_BG);
				update_number(OCT_BOX_X, OCT_BOX_Y + 3, FONT_W, FONT_H, current_note_info->octave, LT24_WHITE, LT24_BG);
				flush_region(lt24, OCT_BOX_X, OCT_BOX_Y, OCT_BOX_W, OCT_BOX_H);
				disp->last_note_info.octave = current_note_info->octave;
			}
		}

		disp->last_freq = 0.0f;
		disp->last_confidence = 0.0f;
		disp->last_note_info.cents = 0.0f;
		disp->last_pitch_valid = 0;
		return;
	}

	if (!was_pitch_valid) {
		update_box(NO_SIGNAL_BOX_X, NO_SIGNAL_BOX_Y, NO_SIGNAL_BOX_W, NO_SIGNAL_BOX_H, LT24_BG);
		flush_region(lt24, NO_SIGNAL_BOX_X, NO_SIGNAL_BOX_Y, NO_SIGNAL_BOX_W, NO_SIGNAL_BOX_H);
	}

	if (!was_pitch_valid || result->frequency_hz != disp->last_freq) {
		//Render the frequency as a fixed-point decimal (e.g. 329.63 Hz)
		update_box(FREQ_BOX_X, FREQ_BOX_Y, FREQ_BOX_W, FREQ_BOX_H, LT24_BG);

		int freq_fixed = (int)(result->frequency_hz * 100.0f + 0.5f);
		uint8_t d5 = (freq_fixed / 100000) % 10;
		uint8_t d4 = (freq_fixed / 10000)  % 10;
		uint8_t d3 = (freq_fixed / 1000)   % 10;
		uint8_t d2 = (freq_fixed / 100)    % 10;
		uint8_t d1 = (freq_fixed / 10)     % 10;
		uint8_t d0 = (freq_fixed / 1)      % 10;

		bool show_d5 = (freq_fixed >= 100000);
		bool show_d4 = (freq_fixed >= 10000);
		bool show_d3 = (freq_fixed >= 1000);

		uint8_t x = FREQ_BOX_X;

		if (show_d5) { update_number(x, FREQ_BOX_Y + 3, FONT_W, FONT_H, d5, LT24_WHITE, LT24_BG); }
		x += FONT_W;
		if (show_d4) { update_number(x, FREQ_BOX_Y + 3, FONT_W, FONT_H, d4, LT24_WHITE, LT24_BG); }
		x += FONT_W;
		if (show_d3) { update_number(x, FREQ_BOX_Y + 3, FONT_W, FONT_H, d3, LT24_WHITE, LT24_BG); }
		x += FONT_W;
		update_number(x, FREQ_BOX_Y + 3, FONT_W, FONT_H, d2, LT24_WHITE, LT24_BG);
		x += FONT_W;
		update_box(x, FREQ_BOX_Y + FONT_H, DECIMAL_W, DECIMAL_H, LT24_WHITE);
		x += DECIMAL_W;
		update_number(x, FREQ_BOX_Y + 3, FONT_W, FONT_H, d1, LT24_WHITE, LT24_BG);
		x += FONT_W;
		update_number(x, FREQ_BOX_Y + 3, FONT_W, FONT_H, d0, LT24_WHITE, LT24_BG);

		disp->last_freq = result->frequency_hz;
		flush_region(lt24, FREQ_BOX_X, FREQ_BOX_Y, FREQ_BOX_W, FREQ_BOX_H);
	}

	if (!was_pitch_valid || result->confidence != disp->last_confidence) {
		//Render confidence as a four-digit fixed-point value (e.g. 0.9312)
		update_box(CONF_BOX_X, CONF_BOX_Y, CONF_BOX_W, CONF_BOX_H, LT24_BG);

		int conf_fixed = (int)(result->confidence * 10000.0f + 0.5f);
		if (conf_fixed > 9999) conf_fixed = 9999;
		uint8_t d3 = (conf_fixed / 1000) % 10;
		uint8_t d2 = (conf_fixed / 100)  % 10;
		uint8_t d1 = (conf_fixed / 10)   % 10;
		uint8_t d0 = (conf_fixed / 1)    % 10;

		bool show_d3 = (conf_fixed >= 1000);

		uint8_t x = CONF_BOX_X;

		if (show_d3) {
			update_number(x, CONF_BOX_Y + 3, FONT_W, FONT_H, d3, LT24_WHITE, LT24_BG);
			x += FONT_W;
		}
		update_number(x, CONF_BOX_Y + 3, FONT_W, FONT_H, d2, LT24_WHITE, LT24_BG);
		x += FONT_W;
		update_box(x, CONF_BOX_Y + FONT_H, DECIMAL_W, DECIMAL_H, LT24_WHITE);
		x += DECIMAL_W;
		update_number(x, CONF_BOX_Y + 3, FONT_W, FONT_H, d1, LT24_WHITE, LT24_BG);
		x += FONT_W;
		update_number(x, CONF_BOX_Y + 3, FONT_W, FONT_H, d0, LT24_WHITE, LT24_BG);

		disp->last_confidence = result->confidence;
		flush_region(lt24, CONF_BOX_X, CONF_BOX_Y, CONF_BOX_W, CONF_BOX_H);
	}

	if (current_note_info->note != UNDEFINED && (!was_pitch_valid || disp->last_note_info.note != current_note_info->note)) {
		update_box(89, 82, 61, 63, LT24_BG);
		update_note(89 + (61 - NOTE_W) / 2, 82 + (63 - NOTE_H) / 2, NOTE_W, NOTE_H, current_note_info->note, LT24_WHITE, LT24_BG);
		disp->last_note_info.note = current_note_info->note;
		flush_region(lt24, 89, 82, 61, 63);
	}

	if (!was_pitch_valid || (disp->last_note_info.octave != current_note_info->octave) || (disp->last_note_info.octave == 0)) {
		update_box(OCT_BOX_X, OCT_BOX_Y, OCT_BOX_W, OCT_BOX_H, LT24_BG);
		update_number(OCT_BOX_X, OCT_BOX_Y + 3, FONT_W, FONT_H, current_note_info->octave, LT24_WHITE, LT24_BG);
		disp->last_note_info.octave = current_note_info->octave;
		flush_region(lt24, OCT_BOX_X, OCT_BOX_Y, OCT_BOX_W, OCT_BOX_H);
	}

	if (!was_pitch_valid || disp->last_note_info.cents != current_note_info->cents) {
		update_box(CENTS_BOX_X, CENTS_BOX_Y, CENTS_BOX_W, CENTS_BOX_H, LT24_BG);
		restore_cents_bars();
		*led_ptr = (*led_ptr & ~led_mask) | (0 & led_mask);

		float cents_for_digits = current_note_info->cents;
		if (cents_for_digits > 99.9f) cents_for_digits = 99.9f;
		if (cents_for_digits < -99.9f) cents_for_digits = -99.9f;

		bool negative = cents_for_digits < 0.0f;
		int cents_fixed = (int)(fabsf(cents_for_digits) * 10.0f + 0.5f);
		uint8_t d1  = (cents_fixed / 100) % 10;
		uint8_t d0  = (cents_fixed / 10)  % 10;
		uint8_t dp1 = (cents_fixed / 1)   % 10;
		bool show_d1 = (cents_fixed >= 100);

		uint8_t x = CENTS_BOX_X;

		if (negative) {
			update_box(x, CENTS_BOX_Y + 6, 4, 2, LT24_WHITE);
			x += 4;
		}
		if (show_d1) {
			update_number(x, CENTS_BOX_Y + 3, FONT_W, FONT_H, d1, LT24_WHITE, LT24_BG);
			x += FONT_W;
		}
		update_number(x, CENTS_BOX_Y + 3, FONT_W, FONT_H, d0, LT24_WHITE, LT24_BG);
		x += FONT_W;
		update_box(x, CENTS_BOX_Y + FONT_H, DECIMAL_W, DECIMAL_H, LT24_WHITE);
		x += DECIMAL_W;
		update_number(x, CENTS_BOX_Y + 3, FONT_W, FONT_H, dp1, LT24_WHITE, LT24_BG);

		update_cents(&current_note_info->cents);
		disp->last_note_info.cents = current_note_info->cents;
		flush_region(lt24, CENTS_BOX_X, CENTS_BOX_Y, CENTS_BOX_W, CENTS_BOX_H);
		flush_region(lt24, CENTS_BAR_GROUP_X, CENTS_BAR_GROUP_Y, CENTS_BAR_GROUP_W, CENTS_BAR_GROUP_H);
	}

	disp->last_pitch_valid = 1;
}
