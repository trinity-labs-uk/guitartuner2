/*
 * Tuner Runtime State Management - Public Interface
 * --------------------------------------------------
 * Description:
 *
 * Declares the functions used by the main application loop to manage
 * the pitch detection pipeline and tuner display state.
 *
 * Provides resets for mode changes, the candidate acceptance gate that
 * decides when a YIN result is trustworthy enough to display, and the
 * debug print utility for monitoring the processing chain.
 *
 * Created by: Harry Carless
 *
*/

#ifndef TUNER_RUNTIME_H_
#define TUNER_RUNTIME_H_

#include "buffer.h"
#include "frontend.h"
#include "notes.h"
#include "pitch_result.h"
#include "DE1SoC_WM8731/DE1SoC_WM8731.h"

//Reset all tuner pipeline state after a mode change
// - Clears the audio ring buffer, FIFO, pitch result, note state, and display cache.
void tunerRuntimeResetState(circ_buf_t *buffer,
                            WM8731Ctx_t *audio,
                            PitchResult *result,
                            note_info *current_note,
                            TunerDisplay *display);

//Reset the pitch result to an invalid/zero state
void tunerRuntimeResetPitchResult(PitchResult *result);

//Reset the displayed note to undefined
void tunerRuntimeResetNoteState(note_info *note);

//Apply acceptance gating to the latest YIN candidate
// - Maps the detected frequency to the nearest note relative to the target.
// - Accepts the result only when RMS, CMNDF, and cents error all pass their thresholds.
// - Returns 1 if the result was accepted and current_note updated, 0 otherwise.
int tunerRuntimeUpdateResult(const tuner_target_t *target,
                             PitchResult *result,
                             note_info *current_note,
                             note_info *candidate_note_out,
                             float min_rms,
                             float max_cmndf,
                             float max_cents);

//Print a one-line debug report for the most recent YIN frame
// - Includes signal statistics, YIN internals, backend selection, and per-stage timing.
void tunerRuntimePrintDebugReport(const tuner_target_t *target,
                                  circ_buf_t *sample_buffer,
                                  const PitchResult *result,
                                  const note_info *candidate_note,
                                  unsigned int max_fifo_fill_seen,
                                  unsigned int dropped_yin_jobs);

#endif /* TUNER_RUNTIME_H_ */
