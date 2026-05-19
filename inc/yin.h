/*
 * YIN Pitch Detection - Public Interface
 * ---------------------------------------
 * Description:
 *
 * Defines the parameters, diagnostics structure, and public entry points
 * for the YIN pitch detection algorithm used by the guitar tuner.
 *
 * Algorithm parameters (window size, tau range, threshold, etc.) are
 * centralised here so that main.c and tuner_runtime.c can share the
 * same constants without depending on internal YIN implementation details.
 *
 * The diagnostics structure provides per-frame timing and backend
 * information that is printed by the debug report in tuner_runtime.
 *
 * Created by: Harry Carless
 *
*/

#ifndef YIN_H_
#define YIN_H_

#include "buffer.h"
#include "pitch_result.h"
#include <stdint.h>

//YIN Algorithm Parameters
#define YIN_WINDOW_SIZE     2048        // W: samples integrated by the difference function (~42 ms at 48 kHz)
#define YIN_TAU_MAX         700         // Upper lag limit - covers a flat low E string with margin
#define YIN_TAU_MIN         130         // Lower lag limit - covers the open high E string with margin
#define YIN_TOTAL_SAMPLES   (YIN_WINDOW_SIZE + YIN_TAU_MAX) // Maximum analysis samples needed by any string
#define YIN_FFT_SIZE        8192        // Smallest power-of-two >= (2*W + tau_max - 1) for exact linear convolution
#define YIN_THRESHOLD       0.15f       // CMNDF value below which a lag is accepted as a valid pitch candidate
#define YIN_SAMPLE_RATE     48000.0f    // WM8731 codec sample rate in Hz
#define YIN_HOP_SIZE        512         // Samples between successive YIN calls (~10.7 ms per hop)
#define YIN_FREQ_MIN        68.0f       // Minimum plausible guitar frequency in Hz
#define YIN_FREQ_MAX        380.0f      // Maximum plausible guitar frequency in Hz
#define YIN_SMOOTH_LEN      3           // Ring buffer depth for the output median smoother

//Normalisation divisor: 24-bit audio packed into a 32-bit word; scales samples to [-1, 1]
#define YIN_SAMPLE_NORM     8388608.0f  // 2^23

// Per-frame timing and backend diagnostics populated by yinProcess.
typedef struct {
    int samples_copied;           // Number of samples extracted for the current YIN frame
    int difference_backend;       // 0 = scalar backend, 1 = FFT backend
    int fft_alloc_ok;             // 1 when the FFT plans were created successfully at startup
    int fft_fallback_used;        // 1 when this frame fell back to the scalar difference path
    int compare_ran;              // 1 when the FFT output was compared against the scalar reference
    int compare_tau_at_max_err;   // Tau index of the largest scalar-vs-FFT difference
    float compare_max_abs_err;    // Largest absolute scalar-vs-FFT difference over the lag range
    uint32_t copy_us;             // Time spent copying the analysis frame out of the ring buffer
    uint32_t rms_us;              // Time spent computing the frame RMS gate metric
    uint32_t difference_us;       // Time spent in the difference-function stage
    uint32_t cmndf_us;            // Time spent building the CMNDF surface
    uint32_t lag_search_us;       // Time spent finding and refining the best lag
    uint32_t total_us;            // End-to-end yinProcess time for the frame
} YinDiagnostics;

//Run the YIN pitch detector on the current ring buffer contents
// - Extracts a frame, computes the difference function and CMNDF, finds the best lag,
//   refines it with parabolic interpolation, and applies median smoothing.
// - Call every YIN_HOP_SIZE samples from the main audio loop.
PitchResult yinProcess(circ_buf_t *buf, int target_tau_min, int target_tau_max);

//Prepare the FFT backend outside the audio hot path
// - Allocates KISS FFT plans if YIN_USE_FFT_BACKEND is enabled.
// - Must be called once before the first yinProcess call.
void yinPrepareBackend(void);

//Return timing and capture diagnostics for the most recent YIN frame
const YinDiagnostics *yinGetLastDiagnostics(void);

//Clear the output median smoother after mode or target-string changes
void yinResetSmoothing(void);

#endif /* YIN_H_ */
