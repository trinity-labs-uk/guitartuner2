/*
 * YIN Pitch Detection
 * --------------------
 * Description:
 *
 * Implementation of the YIN pitch detection algorithm for real-time
 * guitar frequency estimation at 48 kHz.
 *
 * The difference function can be computed using either a scalar O(W*tau)
 * loop or an FFT-accelerated path that reduces cost to O(N log N). The
 * CMNDF, lag search, parabolic interpolation, and median smoothing stages
 * are identical for both backends.
 *
 * All large buffers are statically allocated to avoid per-call stack
 * pressure from the audio interrupt context.
 *
 * Created by: Harry Carless
 *
*/

#include "yin.h"
#include "kiss_fftr.h"
#include <math.h>
#include <stdio.h>
#include <float.h>
#include <time.h>

#define DEBUG_YIN           0   // Enable per-frame CMNDF diagnostic prints
#define YIN_USE_FFT_BACKEND 1   // Use FFT-accelerated difference function
#define YIN_COMPARE_BACKENDS 0  // Cross-check FFT output against scalar reference

//Static analysis buffers - avoids large stack allocations on every call
static int32_t    sample_window[YIN_TOTAL_SAMPLES];          // Analysis frame copied from the ring buffer
static float      difference[YIN_TAU_MAX + 1];               // YIN difference-function values d[tau]
static float      cmndf[YIN_TAU_MAX + 1];                    // Cumulative mean normalised difference curve
static float      difference_scalar_ref[YIN_TAU_MAX + 1];    // Scalar reference d[tau] for backend comparison
static YinDiagnostics last_diag;

//FFT backend resources
static kiss_fftr_cfg fft_cfg_fwd = NULL;                     // KISS FFT forward real-transform plan
static kiss_fftr_cfg fft_cfg_inv = NULL;                     // KISS FFT inverse real-transform plan
static float         fft_time[YIN_FFT_SIZE];                 // Zero-padded time-domain buffer (reversed window)
static float         fft_time_rhs[YIN_FFT_SIZE];             // Zero-padded time-domain buffer (lagged frame)
static kiss_fft_cpx  fft_freq[(YIN_FFT_SIZE / 2) + 1];      // Spectrum of the reversed window
static kiss_fft_cpx  fft_freq_rhs[(YIN_FFT_SIZE / 2) + 1];  // Spectrum of the lagged frame
static float         autocorr[YIN_FFT_SIZE];                 // Linear convolution output used to recover r_w[tau]
static float         cum_sq[YIN_TOTAL_SAMPLES + 1];          // Prefix sums of sample energy for d[tau] reconstruction
static int           fft_alloc_warning_printed = 0;          // Prevents the FFT allocation warning from repeating

typedef enum {
    YIN_BACKEND_SCALAR = 0,
    YIN_BACKEND_FFT = 1
} YinDifferenceBackend;

/*
 * Internal Functions
 */

// Monotonic microsecond timer used for per-stage profiling.
static uint32_t monotonicMicros(void) {
    clock_t ticks = clock();
    return (uint32_t)(((uint64_t)ticks * 1000000u) / (uint64_t)CLOCKS_PER_SEC);
}

// Compute the normalised RMS of the first YIN_WINDOW_SIZE samples in the window.
static float computeWindowRMS(const int32_t *window) {
    const float scale = 1.0f / YIN_SAMPLE_NORM;
    float sum_sq = 0.0f;
    for (int j = 0; j < YIN_WINDOW_SIZE; j++) {
        float sample = window[j] * scale;
        sum_sq += sample * sample;
    }
    return sqrtf(sum_sq / (float)YIN_WINDOW_SIZE);
}

// [YIN Difference Function - Scalar]
// - Computes d[tau] for every candidate lag between 0 and tau_max.
// - d[tau] is the sum of squared differences between the signal and a copy of itself
//   shifted forward by tau samples - a low value means the signal looks periodic at that lag.
static void computeDifferenceFunctionScalar(const int32_t * restrict window, float * restrict d, int tau_max) {
    const float normSq = (1.0f / YIN_SAMPLE_NORM) * (1.0f / YIN_SAMPLE_NORM);

    d[0] = 0.0f;  // Zero lag compares the signal against itself; always zero.

    for (int tau = 1; tau <= tau_max; tau++) {
        int64_t sum = 0;
        for (int j = 0; j < YIN_WINDOW_SIZE; j++) {
            int32_t delta = window[j] - window[j + tau];
            sum += (int64_t)delta * (int64_t)delta;
        }
        d[tau] = (float)sum * normSq;
    }
}

// [YIN Difference Function - FFT Accelerated]
// - Computes the same d[tau] values as the scalar path using linear convolution
//   via the overlap method, reducing cost from O(W*tau_max) to O(N log N).
// - Falls back to the scalar path if FFT plans were not allocated.
static void computeDifferenceFunctionFFT(const int32_t * restrict window, float * restrict d, int tau_max, int total_samples) {
    const float norm = 1.0f / YIN_SAMPLE_NORM;
    const int conv_index_base = YIN_WINDOW_SIZE - 1;

    last_diag.fft_alloc_ok = (fft_cfg_fwd != NULL && fft_cfg_inv != NULL) ? 1 : 0;
    if (fft_cfg_fwd == NULL || fft_cfg_inv == NULL) {
        //FFT plans unavailable; fall back to scalar to keep audio running
        last_diag.fft_fallback_used = 1;
        last_diag.difference_backend = YIN_BACKEND_SCALAR;
        computeDifferenceFunctionScalar(window, d, tau_max);
        return;
    }

    last_diag.fft_fallback_used = 0;
    last_diag.difference_backend = YIN_BACKEND_FFT;

    //Build time-domain buffers: reversed window (LHS) and full frame (RHS), zero-padded
    for (int i = 0; i < YIN_WINDOW_SIZE; i++) {
        fft_time[i] = window[YIN_WINDOW_SIZE - 1 - i] * norm;
    }
    for (int i = YIN_WINDOW_SIZE; i < YIN_FFT_SIZE; i++) {
        fft_time[i] = 0.0f;
    }
    for (int i = 0; i < total_samples; i++) {
        fft_time_rhs[i] = window[i] * norm;
    }
    for (int i = total_samples; i < YIN_FFT_SIZE; i++) {
        fft_time_rhs[i] = 0.0f;
    }

    //Forward FFT both buffers, multiply spectra, inverse FFT to recover cross-correlation
    kiss_fftr(fft_cfg_fwd, fft_time, fft_freq);
    kiss_fftr(fft_cfg_fwd, fft_time_rhs, fft_freq_rhs);

    for (int k = 0; k <= (YIN_FFT_SIZE / 2); k++) {
        float ar = fft_freq[k].r;
        float ai = fft_freq[k].i;
        float br = fft_freq_rhs[k].r;
        float bi = fft_freq_rhs[k].i;
        fft_freq[k].r = (ar * br) - (ai * bi);
        fft_freq[k].i = (ar * bi) + (ai * br);
    }

    kiss_fftri(fft_cfg_inv, fft_freq, autocorr);

    for (int i = 0; i < YIN_FFT_SIZE; i++) {
        autocorr[i] /= (float)YIN_FFT_SIZE;
    }

    //Build prefix-sum energy table for O(1) sliding-window energy lookups
    cum_sq[0] = 0.0f;
    for (int i = 0; i < total_samples; i++) {
        float sample = window[i] * norm;
        cum_sq[i + 1] = cum_sq[i] + (sample * sample);
    }

    //Reconstruct d[tau] = sum_x + sum_x_shifted - 2 * cross_correlation
    d[0] = 0.0f;
    for (int tau = 1; tau <= tau_max; tau++) {
        float sum_x  = cum_sq[YIN_WINDOW_SIZE];
        float sum_xt = cum_sq[YIN_WINDOW_SIZE + tau] - cum_sq[tau];
        float corr   = autocorr[conv_index_base + tau];
        d[tau] = sum_x + sum_xt - (2.0f * corr);
        if (d[tau] < 0.0f) {
            d[tau] = 0.0f;
        }
    }
}

// Return the backend selected at compile time.
static YinDifferenceBackend selectDifferenceBackend(void) {
#if YIN_USE_FFT_BACKEND
    return YIN_BACKEND_FFT;
#else
    return YIN_BACKEND_SCALAR;
#endif
}

// Dispatch to the selected difference function backend.
static void computeDifferenceFunction(const int32_t * restrict window, float * restrict d, int tau_max, int total_samples) {
    switch (selectDifferenceBackend()) {
    case YIN_BACKEND_FFT:
        computeDifferenceFunctionFFT(window, d, tau_max, total_samples);
        break;
    case YIN_BACKEND_SCALAR:
    default:
        computeDifferenceFunctionScalar(window, d, tau_max);
        break;
    }
}

// Cross-check the FFT d[tau] values against the scalar reference and record the worst-case error.
static void compareDifferenceBackends(const int32_t *window, const float *fft_d, int tau_max) {
#if YIN_COMPARE_BACKENDS
    computeDifferenceFunctionScalar(window, difference_scalar_ref, tau_max);

    last_diag.compare_ran = 1;
    last_diag.compare_tau_at_max_err = 0;
    last_diag.compare_max_abs_err = 0.0f;

    for (int tau = 1; tau <= tau_max; tau++) {
        float err = fabsf(difference_scalar_ref[tau] - fft_d[tau]);
        if (err > last_diag.compare_max_abs_err) {
            last_diag.compare_max_abs_err = err;
            last_diag.compare_tau_at_max_err = tau;
        }
    }
#else
    (void)window;
    (void)fft_d;
    (void)tau_max;
    last_diag.compare_ran = 0;
    last_diag.compare_tau_at_max_err = 0;
    last_diag.compare_max_abs_err = 0.0f;
#endif
}

// [YIN Cumulative Mean Normalised Difference Function]
// - Normalises d[tau] so that the threshold search finds the true fundamental period
//   rather than being fooled by harmonics. A periodic signal produces a clear dip
//   below the threshold only at the true period, not at every multiple of it.
// - Computed in a single pass by accumulating a running sum of d[1..tau].
static void computeCMNDF(const float *d, float *cmnd, int tau_max) {
    cmnd[0] = 1.0f;  // Defined as 1 by the YIN paper.
    float running_sum = 0.0f;
    for (int tau = 1; tau <= tau_max; tau++) {
        running_sum += d[tau];
        // Silent signal: running_sum stays at zero; hold at 1 to avoid a spurious pitch.
        cmnd[tau] = (running_sum > 0.0f) ? (d[tau] * (float)tau / running_sum) : 1.0f;
    }
}

// Fit a parabola to three neighbouring CMNDF values and return the sub-sample minimum.
static float refineLagParabolic(const float *cmnd, int tau, int tau_min, int tau_max) {
    if (tau <= tau_min || tau >= tau_max) {
        return (float)tau;
    }

    float a = cmnd[tau - 1];
    float b = cmnd[tau];
    float c = cmnd[tau + 1];
    float denom = a - (2.0f * b) + c;
    return (denom != 0.0f) ? tau + (a - c) / (2.0f * denom) : (float)tau;
}

// [YIN Minimum Search + Parabolic Interpolation]
// - Scans the selected string tau range for the first CMNDF value below the threshold,
//   then follows the local descent to the valley floor before parabolic refinement.
// - Also records the global best candidate so the caller can see the strongest pitch
//   regardless of the threshold, useful for diagnosing borderline frames.
static float findBestLag(const float *cmnd, int search_tau_min, int search_tau_max, float *best_cmndf_out, int *best_tau_out) {
    float global_best_cmndf = 1.0f;
    int global_best_tau = -1;

    //Find the global minimum across the selected guitar string range
    for (int tau = search_tau_min; tau <= search_tau_max; tau++) {
        if (cmnd[tau] < global_best_cmndf) {
            global_best_cmndf = cmnd[tau];
            global_best_tau = tau;
        }
    }

    if (best_cmndf_out) *best_cmndf_out = global_best_cmndf;
    if (best_tau_out)   *best_tau_out   = global_best_tau;

    //Return the first threshold crossing, descending to the valley floor first
    for (int tau = search_tau_min; tau <= search_tau_max; tau++) {
        if (cmnd[tau] < YIN_THRESHOLD) {
            while (tau < search_tau_max && cmnd[tau + 1] < cmnd[tau]) {
                tau++;
            }
            return refineLagParabolic(cmnd, tau, search_tau_min, search_tau_max);
        }
    }

    return -1.0f;  // No threshold-qualified candidate found in the selected range.
}

// [YIN Pitch Median Smoothing]
// - Holds the last YIN_SMOOTH_LEN valid frequency estimates in a ring buffer.
// - Returns the median to suppress outliers and jitter.
// - Returns the most recent estimate directly until the ring is full.
static float smooth_buffer[YIN_SMOOTH_LEN];
static int   smooth_index = 0;
static int   smooth_count = 0;
static int   smooth_last_tau_min = 0;
static int   smooth_last_tau_max = 0;

static void resetMedianSmoothing(void) {
    for (int i = 0; i < YIN_SMOOTH_LEN; i++) {
        smooth_buffer[i] = 0.0f;
    }
    smooth_index = 0;
    smooth_count = 0;
}

static float applyMedianSmoothing(float freq_hz) {
    smooth_buffer[smooth_index] = freq_hz;
    smooth_index = (smooth_index + 1) % YIN_SMOOTH_LEN;
    if (smooth_count < YIN_SMOOTH_LEN) {
        smooth_count++;
    }

    //Return the latest estimate directly until the ring has filled
    if (smooth_count < YIN_SMOOTH_LEN) {
        return freq_hz;
    }

    //Sort a local copy with conditional swaps and return the middle value
    float a = smooth_buffer[0];
    float b = smooth_buffer[1];
    float c = smooth_buffer[2];
    float tmp;
    if (a > b) { tmp = a; a = b; b = tmp; }
    if (b > c) { tmp = b; b = c; c = tmp; }
    if (a > b) { tmp = a; a = b; b = tmp; }
    return b;
}

/*
 * Public API
 */

//Prepare the FFT backend outside the audio hot path
// - Allocates KISS FFT plans if YIN_USE_FFT_BACKEND is enabled.
// - Must be called once before the first yinProcess call.
void yinPrepareBackend(void) {
#if YIN_USE_FFT_BACKEND
    if (fft_cfg_fwd == NULL) {
        fft_cfg_fwd = kiss_fftr_alloc(YIN_FFT_SIZE, 0, NULL, NULL);
    }
    if (fft_cfg_inv == NULL) {
        fft_cfg_inv = kiss_fftr_alloc(YIN_FFT_SIZE, 1, NULL, NULL);
    }
    if ((fft_cfg_fwd == NULL || fft_cfg_inv == NULL) && !fft_alloc_warning_printed) {
        printf("[YIN] KISS FFT allocation failed, falling back to scalar backend\n");
        fft_alloc_warning_printed = 1;
    }
#endif
}

void yinResetSmoothing(void) {
    resetMedianSmoothing();
    smooth_last_tau_min = 0;
    smooth_last_tau_max = 0;
}

//Run the YIN pitch detector on the current ring buffer contents
// - Extracts a frame, computes the difference function and CMNDF, finds the best lag,
//   refines it with parabolic interpolation, and applies median smoothing.
// - Call every YIN_HOP_SIZE samples from the main audio loop.
PitchResult yinProcess(circ_buf_t *buf, int target_tau_min, int target_tau_max) {
    PitchResult result = {0.0f, 0, 0.0f, 0.0f, 1.0f, -1.0f, 0.0f};
    uint32_t total_start = monotonicMicros();
    uint32_t stage_start = total_start;
    int search_tau_min = target_tau_min;
    int search_tau_max = target_tau_max;
    int required_samples = 0;

    if (search_tau_min < YIN_TAU_MIN || search_tau_min <= 0) {
        search_tau_min = YIN_TAU_MIN;
    }
    if (search_tau_max > YIN_TAU_MAX || search_tau_max <= 0) {
        search_tau_max = YIN_TAU_MAX;
    }
    if (search_tau_min > search_tau_max) {
        search_tau_min = YIN_TAU_MIN;
        search_tau_max = YIN_TAU_MAX;
    }
    if (search_tau_min != smooth_last_tau_min || search_tau_max != smooth_last_tau_max) {
        resetMedianSmoothing();
        smooth_last_tau_min = search_tau_min;
        smooth_last_tau_max = search_tau_max;
    }
    required_samples = YIN_WINDOW_SIZE + search_tau_max;

    //Initialise diagnostics for this frame
    last_diag.samples_copied = 0;
    last_diag.difference_backend = YIN_BACKEND_SCALAR;
    last_diag.fft_alloc_ok = 0;
    last_diag.fft_fallback_used = 0;
    last_diag.compare_ran = 0;
    last_diag.compare_tau_at_max_err = 0;
    last_diag.compare_max_abs_err = 0.0f;
    last_diag.copy_us = 0;
    last_diag.rms_us = 0;
    last_diag.difference_us = 0;
    last_diag.cmndf_us = 0;
    last_diag.lag_search_us = 0;
    last_diag.total_us = 0;

    //YIN needs W + tau_max samples; return invalid while the buffer is still filling
    int samples_copied = yinWindow(buf, sample_window, required_samples);
    last_diag.samples_copied = samples_copied;
    last_diag.copy_us = monotonicMicros() - stage_start;
    if (samples_copied < required_samples) {
        last_diag.total_us = monotonicMicros() - total_start;
        return result;
    }

    //Compute the frame RMS as a simple signal-present gate before committing to full analysis
    stage_start = monotonicMicros();
    result.window_rms = computeWindowRMS(sample_window);
    last_diag.rms_us = monotonicMicros() - stage_start;

    //[YIN STEP 1 - Compute difference function]
    stage_start = monotonicMicros();
    computeDifferenceFunction(sample_window, difference, search_tau_max, required_samples);
    if (last_diag.difference_backend == YIN_BACKEND_FFT && !last_diag.fft_fallback_used) {
        compareDifferenceBackends(sample_window, difference, search_tau_max);
    }
    last_diag.difference_us = monotonicMicros() - stage_start;

    //[YIN STEP 2 - Compute CMNDF]
    stage_start = monotonicMicros();
    computeCMNDF(difference, cmndf, search_tau_max);
    last_diag.cmndf_us = monotonicMicros() - stage_start;

#if DEBUG_YIN
    // [YIN DIAG] Walk the computed tau range to characterise the CMNDF surface.
    // Reports the true minimum, mean across the search range, and value at the target tau.
    {
        static int dbg_yin_counter = 0;
        dbg_yin_counter++;
        if ((dbg_yin_counter & 0x3F) == 0) {  // every ~64 frames (~5.5 s)
            int wmin_t = search_tau_min;
            int wmax_t = search_tau_max;
            int target_tau = (wmin_t + wmax_t) / 2;

            float gmin = FLT_MAX, wmin = FLT_MAX;
            int   gtau = -1,      wtau = -1;
            float gsum = 0.0f;
            int   gn = 0;
            for (int t = YIN_TAU_MIN; t <= search_tau_max; t++) {
                float v = cmndf[t];
                gsum += v;
                gn++;
                if (v < gmin) { gmin = v; gtau = t; }
                if (t >= wmin_t && t <= wmax_t && v < wmin) { wmin = v; wtau = t; }
            }
            float gmean = (gn > 0) ? (gsum / (float)gn) : 0.0f;
            float gfreq = (gtau > 0) ? (YIN_SAMPLE_RATE / (float)gtau) : 0.0f;
            float wfreq = (wtau > 0) ? (YIN_SAMPLE_RATE / (float)wtau) : 0.0f;
            float at_target = cmndf[target_tau];
            printf("[CMNDF] rms=%.4f win[%d-%d] wmin@%d=%.3f f=%.1fHz | gmin@%d=%.3f f=%.1fHz mean=%.3f | cmndf[%d]=%.3f\n",
                   (double)result.window_rms, wmin_t, wmax_t,
                   wtau, (double)wmin, (double)wfreq,
                   gtau, (double)gmin, (double)gfreq, (double)gmean,
                   target_tau, (double)at_target);
        }
    }
#endif

    //[YIN STEP 3 - Find the best lag globally across the guitar range]
    float best_cmndf = 1.0f;
    int best_tau = -1;
    stage_start = monotonicMicros();
    float best_lag = findBestLag(cmndf, search_tau_min, search_tau_max, &best_cmndf, &best_tau);
    last_diag.lag_search_us = monotonicMicros() - stage_start;
    result.best_cmndf = best_cmndf;
    result.best_lag = (best_tau >= 0) ? (float)best_tau : -1.0f;
    if (best_tau > 0) {
        //Retain the best candidate frequency even when the frame is rejected
        result.candidate_frequency_hz = YIN_SAMPLE_RATE / (float)best_tau;
    }
    if (best_lag < 0.0f) {
        last_diag.total_us = monotonicMicros() - total_start;
        return result;  // No threshold-qualified pitch found.
    }

    //[YIN Frequency Conversion]
    //Convert lag in samples to frequency in Hz
    float freq_hz = YIN_SAMPLE_RATE / best_lag;

    //[Guitar Frequency Sanity Check]
    //Reject estimates outside the standard guitar range - guards against false crossings on noisy signals
    if (freq_hz < YIN_FREQ_MIN || freq_hz > YIN_FREQ_MAX) {
        last_diag.total_us = monotonicMicros() - total_start;
        return result;
    }

    //[YIN Confidence]
    //Distance below threshold: higher means a cleaner, more reliable detection
    float confidence = 1.0f - best_cmndf;
    if (confidence < 0.0f) confidence = 0.0f;

    //[YIN STEP 4 - Apply median smoothing]
    freq_hz = applyMedianSmoothing(freq_hz);

    result.frequency_hz = freq_hz;
    result.valid        = 1;
    result.confidence   = confidence;
    last_diag.total_us  = monotonicMicros() - total_start;
    return result;
}

//Return timing and capture diagnostics for the most recent YIN frame
const YinDiagnostics *yinGetLastDiagnostics(void) {
    return &last_diag;
}
