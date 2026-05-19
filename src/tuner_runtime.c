/*
 * Tuner Runtime State Management
 * --------------------------------
 * Description:
 *
 * Runtime state management for the tuner pipeline. Provides reset helpers
 * for mode changes, the candidate acceptance gate that decides when a YIN
 * result is trustworthy enough to display, and the debug print utility for
 * monitoring the processing chain.
 *
 * Acceptance gating checks three independent criteria before committing a
 * detected frequency to the display: the frame RMS must exceed a minimum
 * signal level, the CMNDF valley must be deep enough to indicate a clean
 * periodic signal, and the detected note must be close enough in cents to
 * the target string.
 *
 * Created by: Harry Carless
 *
*/

#include "tuner_runtime.h"
#include "yin.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>

#define DEBUG_STATS_WINDOW 1024     // Number of recent samples collected for the debug RMS/peak report

typedef struct {
    int samples;
    int32_t min_sample;
    int32_t max_sample;
    float rms_norm;
    float peak_norm;
} DebugSampleStats;

/*
 * Internal Functions
 */

// Reset circular buffer read/write pointers without freeing storage.
static void _tunerRuntime_resetAudioBuffer(circ_buf_t *buffer) {
    buffer->full = false;
    buffer->head = 0;
    buffer->tail = 0;
}

// Reset cached display state so the next valid result triggers a full redraw.
static void _tunerRuntime_resetDisplayState(TunerDisplay *display) {
    display->last_freq = 0.0f;
    display->last_confidence = 0.0f;
    display->last_level_pixels = -1;
    display->last_pitch_valid = 0;
    display->last_note_info.note = UNDEFINED;
    display->last_note_info.octave = 0;
    display->last_note_info.cents = 0.0f;
}

// Collect RMS and peak statistics over the most recent samples in the ring buffer.
static DebugSampleStats _tunerRuntime_collectDebugSampleStats(circ_buf_t *buffer) {
    static signed int stats_window[DEBUG_STATS_WINDOW];
    DebugSampleStats stats = {
        .samples = 0,
        .min_sample = INT32_MAX,
        .max_sample = INT32_MIN,
        .rms_norm = 0.0f,
        .peak_norm = 0.0f
    };

    int samples = yinWindow(buffer, stats_window, DEBUG_STATS_WINDOW);
    if (samples <= 0) {
        return stats;
    }

    double sum_sq = 0.0;
    int32_t peak_abs = 0;
    for (int i = 0; i < samples; i++) {
        int32_t sample = stats_window[i];
        int32_t abs_sample = (sample == INT32_MIN) ? INT32_MAX : (sample < 0 ? -sample : sample);

        if (sample < stats.min_sample) stats.min_sample = sample;
        if (sample > stats.max_sample) stats.max_sample = sample;
        if (abs_sample > peak_abs) peak_abs = abs_sample;
        sum_sq += (double)sample * (double)sample;
    }

    stats.samples = samples;
    stats.rms_norm = (float)(sqrt(sum_sq / (double)samples) / (double)YIN_SAMPLE_NORM);
    stats.peak_norm = (float)((double)peak_abs / (double)YIN_SAMPLE_NORM);
    return stats;
}

// Return non-zero if all three acceptance criteria are satisfied for this frame.
static int _tunerRuntime_candidateAccepted(const PitchResult *result,
                                           const note_info *candidate_note,
                                           float min_rms,
                                           float max_cmndf,
                                           float max_cents) {
    return (result->window_rms >= min_rms) &&
           (result->best_cmndf <= max_cmndf) &&
           (fabsf(candidate_note->cents) <= max_cents);
}

/*
 * Public API
 */

//Reset the pitch result to an invalid/zero state
void tunerRuntimeResetPitchResult(PitchResult *result) {
    result->frequency_hz = 0.0f;
    result->valid = 0;
    result->confidence = 0.0f;
    result->candidate_frequency_hz = 0.0f;
    result->best_cmndf = 1.0f;
    result->best_lag = -1.0f;
    result->window_rms = 0.0f;
}

//Reset the displayed note to undefined
void tunerRuntimeResetNoteState(note_info *note) {
    note->note = UNDEFINED;
    note->octave = 0;
    note->cents = 0.0f;
}

//Reset all tuner pipeline state after a mode change
// - Clears the audio ring buffer, FIFO, pitch result, note state, and display cache.
void tunerRuntimeResetState(circ_buf_t *buffer,
                            WM8731Ctx_t *audio,
                            PitchResult *result,
                            note_info *current_note,
                            TunerDisplay *display) {
    _tunerRuntime_resetAudioBuffer(buffer);
    tunerRuntimeResetPitchResult(result);
    tunerRuntimeResetNoteState(current_note);
    _tunerRuntime_resetDisplayState(display);
    WM8731_clearFIFO(audio, true, true);
}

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
                             float max_cents) {
    note_info candidate_note = {
        .note = target->note,
        .octave = target->octave,
        .cents = 0.0f
    };
    float accepted_freq_hz = 0.0f;

    //Reject immediately if YIN found no lag at all
    if (result->best_lag <= 0.0f || result->candidate_frequency_hz <= 0.0f) {
        result->frequency_hz = 0.0f;
        result->confidence = 0.0f;
        result->valid = 0;
        if (candidate_note_out) *candidate_note_out = candidate_note;
        return 0;
    }

    //Prefer the smoothed frequency; fall back to the raw candidate if not yet valid
    accepted_freq_hz = (result->valid && result->frequency_hz > 0.0f)
                     ? result->frequency_hz
                     : result->candidate_frequency_hz;
    tuner_target_map_frequency(target, accepted_freq_hz, &candidate_note);
    if (candidate_note_out) {
        *candidate_note_out = candidate_note;
    }

    //Accept or reject based on all three gating criteria
    if (_tunerRuntime_candidateAccepted(result, &candidate_note, min_rms, max_cmndf, max_cents)) {
        result->frequency_hz = accepted_freq_hz;
        result->confidence = 1.0f - result->best_cmndf;
        if (result->confidence < 0.0f) result->confidence = 0.0f;
        result->valid = 1;
        *current_note = candidate_note;
        return 1;
    }

    result->frequency_hz = 0.0f;
    result->confidence = 0.0f;
    result->valid = 0;
    return 0;
}

//Print a one-line debug report for the most recent YIN frame
// - Includes signal statistics, YIN internals, backend selection, and per-stage timing.
void tunerRuntimePrintDebugReport(const tuner_target_t *target,
                                  circ_buf_t *sample_buffer,
                                  const PitchResult *result,
                                  const note_info *candidate_note,
                                  unsigned int max_fifo_fill_seen,
                                  unsigned int dropped_yin_jobs) {
    DebugSampleStats stats = _tunerRuntime_collectDebugSampleStats(sample_buffer);
    const YinDiagnostics *yin_diag = yinGetLastDiagnostics();
    printf("[DBG] target=%s%d n=%d rms=%.5f peak=%.5f min=%d max=%d fifo=%u ydrop=%u cand=%.2fHz lag=%.0f cmndf=%.4f cents=%.2f accepted=%d backend=%s fftok=%d fallback=%d cmp=%d cmperr=%.6f cmptau=%d ycopy=%uus yrms=%uus ydiff=%uus ycmnd=%uus ylag=%uus ytotal=%uus\n",
           note_name_string(target->note),
           target->octave,
           stats.samples,
           stats.rms_norm,
           stats.peak_norm,
           (int)stats.min_sample,
           (int)stats.max_sample,
           max_fifo_fill_seen,
           dropped_yin_jobs,
           result->candidate_frequency_hz,
           result->best_lag,
           result->best_cmndf,
           candidate_note->cents,
           result->valid,
           (yin_diag->difference_backend == 1) ? "fft" : "scalar",
           yin_diag->fft_alloc_ok,
           yin_diag->fft_fallback_used,
           yin_diag->compare_ran,
           yin_diag->compare_max_abs_err,
           yin_diag->compare_tau_at_max_err,
           yin_diag->copy_us,
           yin_diag->rms_us,
           yin_diag->difference_us,
           yin_diag->cmndf_us,
           yin_diag->lag_search_us,
           yin_diag->total_us);
}
