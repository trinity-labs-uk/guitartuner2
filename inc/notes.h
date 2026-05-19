/*
 * Note Mapping and Tuner Target
 * -------------------------------
 * Description:
 *
 * Chromatic note enumeration, note information and tuner target structures,
 * and the public API for frequency-to-note conversion, switch-based string
 * selection, and cents measurement.
 *
 * note_mapping converts a detected frequency to the nearest chromatic note
 * in equal temperament relative to A4 = 440 Hz. tuner_target_map_frequency
 * instead measures cents against the selected string's nominal open-note
 * frequency, keeping the tuner anchored to the player's chosen string.
 *
 * Created by: Rahul Verma
 *
*/

#ifndef NOTES_H_
#define NOTES_H_

#include <stdint.h>

#define FREQ_REF 440.0f     // A4 reference frequency in Hz (equal temperament anchor)

// Chromatic note names; UNDEFINED is used when no valid pitch has been detected.
typedef enum {
    A,
    A_SHARP,
    B,
    C,
    C_SHARP,
    D,
    D_SHARP,
    E,
    F,
    F_SHARP,
    G,
    G_SHARP,
    UNDEFINED
} notes_t;

// Detected pitch expressed as a named note, octave, and cents deviation.
typedef struct {
    notes_t note;
    uint8_t octave;
    float cents;        // Positive = sharp, negative = flat
} note_info;

// Configuration for one guitar string target derived from the slide switches.
typedef struct {
    int selected;               // Non-zero when a string is currently selected
    notes_t note;               // Open-string note name
    uint8_t octave;             // Open-string octave number
    float target_frequency_hz;  // Nominal open-string frequency in Hz
    int tau_min;                // Lower YIN lag bound for this string
    int tau_max;                // Upper YIN lag bound for this string
} tuner_target_t;

//Map a frequency in Hz to the nearest chromatic note, octave, and cents deviation
// - Uses equal temperament relative to A4 = 440 Hz.
void note_mapping(float *freq, note_info *out);

//Read the slide switches and populate the selected string target
// - Switches SW9-SW4 correspond to the six open strings (low E to high E).
// - If no switch is active, out->selected is set to zero.
void tuner_target_read(tuner_target_t *out);

//Map a detected frequency to cents relative to the selected string's open-note pitch
// - Anchors the measurement to the target string rather than the nearest chromatic note.
void tuner_target_map_frequency(const tuner_target_t *target, float detected_freq_hz, note_info *out);

//Return a human-readable string for a notes_t enum value (e.g. "A#", "G")
const char *note_name_string(notes_t note);

#endif /* NOTES_H_ */
