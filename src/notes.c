/*
 * Note Mapping and Tuner Target
 * -------------------------------
 * Description:
 *
 * Frequency-to-note mapping using equal temperament relative to A4 = 440 Hz.
 * Reads the six guitar string targets from the slide switches (SW9 = low E,
 * SW4 = high E); if multiple switches are on, the lowest string wins.
 *
 * tuner_target_map_frequency measures cents against the selected string's
 * nominal open-note frequency rather than the nearest chromatic pitch, so
 * the tuner stays anchored to the player's chosen string throughout tuning.
 *
 * Created by: Rahul Verma
 *
*/

#include "notes.h"
#include <stdint.h>
#include <math.h>
#include "DE1SoC_Addresses/DE1SoC_Addresses.h"

//Local alias so notes.c does not need to include yin.h
#define YIN_SAMPLE_RATE             48000.0f
#define TARGET_TAU_TOLERANCE_PCT    0.15f   // +/-15 % tau window around the string's nominal lag

// Lookup table: switch mask, open-note name, octave, and nominal frequency for each string.
typedef struct {
    unsigned int switch_mask;
    notes_t note;
    uint8_t octave;
    float frequency_hz;
} target_def_t;

notes_t notes_arr[12] = {A, A_SHARP, B, C, C_SHARP, D, D_SHARP, E, F, F_SHARP, G, G_SHARP};
static volatile unsigned int *switch_ptr = (unsigned int *)LSC_BASE_SLIDE_SWITCH;

// Ordered from lowest string (SW9) to highest (SW4) so the lowest wins on multiple selections.
static const target_def_t target_defs[] = {
    {0x200u, E, 2,  82.41f},
    {0x100u, A, 2, 110.00f},
    {0x080u, D, 3, 146.83f},
    {0x040u, G, 3, 196.00f},
    {0x020u, B, 3, 246.94f},
    {0x010u, E, 4, 329.63f}
};

/*
 * Internal Functions
 */

// Map a signed semitone offset to a chromatic note index in [0, 11].
static uint8_t calculate_nearest_note(int semitones) {
    return (semitones % 12 + 12) % 12;
}

// Compute the cents deviation between freq and the equal-temperament note at semitones above A4.
static float calculate_cents(int semitones, float *freq) {
    float f_target = FREQ_REF * powf(2.0f, semitones / 12.0f);
    return 1200.0f * log2f(*freq / f_target);
}

// Derive the octave number from a signed semitone offset relative to A4.
static uint8_t calculate_octave(int semitones) {
    return 4 + (int)floorf((semitones + 9) / 12.0f);
}

/*
 * Public API
 */

//Map a frequency in Hz to the nearest chromatic note, octave, and cents deviation
// - Uses equal temperament relative to A4 = 440 Hz.
void note_mapping(float *freq, note_info *out) {
    int semitones = (int)roundf(12.0f * log2f(*freq / FREQ_REF));

    out->octave = calculate_octave(semitones);
    out->note   = notes_arr[calculate_nearest_note(semitones)];
    out->cents  = calculate_cents(semitones, freq);
}

//Read the slide switches and populate the selected string target
// - Switches SW9-SW4 correspond to the six open strings (low E to high E).
// - If no switch is active, out->selected is set to zero.
void tuner_target_read(tuner_target_t *out) {
    //Iterate lowest-string-first so the lowest active string wins if several are on
    for (int i = 0; i < (int)(sizeof(target_defs) / sizeof(target_defs[0])); i++) {
        if ((*switch_ptr & target_defs[i].switch_mask) != 0u) {
            float tau_center_f = YIN_SAMPLE_RATE / target_defs[i].frequency_hz;
            int tau_center = (int)(tau_center_f + 0.5f);
            int margin = (int)(tau_center_f * TARGET_TAU_TOLERANCE_PCT + 0.5f);

            out->selected = 1;
            out->note = target_defs[i].note;
            out->octave = target_defs[i].octave;
            out->target_frequency_hz = target_defs[i].frequency_hz;
            out->tau_min = tau_center - margin;
            out->tau_max = tau_center + margin;
            return;
        }
    }

    //No switch active - clear the target
    out->selected = 0;
    out->note = UNDEFINED;
    out->octave = 0;
    out->target_frequency_hz = 0.0f;
    out->tau_min = 0;
    out->tau_max = 0;
}

//Map a detected frequency to cents relative to the selected string's open-note pitch
// - Anchors the measurement to the target string rather than the nearest chromatic note.
void tuner_target_map_frequency(const tuner_target_t *target, float detected_freq_hz, note_info *out) {
    out->note   = target->note;
    out->octave = target->octave;
    out->cents  = 1200.0f * log2f(detected_freq_hz / target->target_frequency_hz);
}

//Return a human-readable string for a notes_t enum value (e.g. "A#", "G")
const char *note_name_string(notes_t note) {
    switch (note) {
    case A:       return "A";
    case A_SHARP: return "A#";
    case B:       return "B";
    case C:       return "C";
    case C_SHARP: return "C#";
    case D:       return "D";
    case D_SHARP: return "D#";
    case E:       return "E";
    case F:       return "F";
    case F_SHARP: return "F#";
    case G:       return "G";
    case G_SHARP: return "G#";
    default:      return "--";
    }
}
