/*
 * Tuner Signal Processing
 * -----------------------
 * Description:
 *
 * Pre-processing pipeline for the guitar tuner's pitch analysis path.
 *
 * A harmonic's have been the main problem. Therefore this filter attenuates
 * the 2nd and 3rd harmonics of the target note frequency before the audio 
 * signal is passed to the YIN pitch detection algorithm. This to try and prevent 
 * YIN from locking onto a harmonic rather than the fundamental frequency.
 *
 * The notch filters are implemented as biquad IIR filters. Rejection is
 * applied as a blend between the raw signal and the fully-filtered signal,
 * controlled by HARMONIC_REJECT_MIX, so that the fundamental is preserved
 * while harmonics are attenuated.
 *
 * Created by: Harry Carless
 *
*/ 

#include "tuner_signal.h"
#include "yin.h"

#include <math.h>

//Filter Parameters
#define TUNER_SIGNAL_PI         3.141592f
#define HARMONIC_REJECT_Q       4.0f    // Notch Q factor - higher = narrower rejection band
#define HARMONIC_REJECT_MIX     0.45f   // Blend ratio: 0 = fully dry, 1 = fully filtered
#define HARMONIC_REJECT_MIN_HZ  120.0f  // Lower bound for notch activation
#define HARMONIC_REJECT_MAX_HZ  900.0f  // Upper bound for notch activation

/*
 * Internal Functions
 */

static void _tunerSignal_resetHarmonicNotch(HarmonicNotch *notch) {
    //Reset to unity pass-through coefficients and clear the delay lines
    notch->b0 = 1.0f;
    notch->b1 = 0.0f;
    notch->b2 = 0.0f;
    notch->a1 = 0.0f;
    notch->a2 = 0.0f;
    notch->x1 = 0.0f;
    notch->x2 = 0.0f;
    notch->y1 = 0.0f;
    notch->y2 = 0.0f;
    notch->enabled = 0;
}

static void _tunerSignal_configureHarmonicNotch(HarmonicNotch *notch, float centre_hz) {
    float omega;
    float alpha;
    float a0;
    float cos_omega;

    _tunerSignal_resetHarmonicNotch(notch);

    //Only activate the notch if the centre frequency falls within the valid range
    if (centre_hz < HARMONIC_REJECT_MIN_HZ || centre_hz > HARMONIC_REJECT_MAX_HZ) {
        return;
    }

    //Compute biquad notch coefficients
    omega     = (2.0f * TUNER_SIGNAL_PI * centre_hz) / YIN_SAMPLE_RATE;
    cos_omega = cosf(omega);
    alpha     = sinf(omega) / (2.0f * HARMONIC_REJECT_Q);
    a0        = 1.0f + alpha;

    notch->b0 =  1.0f / a0;
    notch->b1 = (-2.0f * cos_omega) / a0;
    notch->b2 =  1.0f / a0;
    notch->a1 = (-2.0f * cos_omega) / a0;
    notch->a2 = (1.0f - alpha) / a0;
    notch->enabled = 1;
}

static float _tunerSignal_processHarmonicNotch(HarmonicNotch *notch, float x0) {
    float y0;

    if (!notch->enabled) {
        return x0;
    }

    //Direct Form I biquad evaluation
    y0 = (notch->b0 * x0)       +
         (notch->b1 * notch->x1) +
         (notch->b2 * notch->x2) -
         (notch->a1 * notch->y1) -
         (notch->a2 * notch->y2);

    //Shift delay lines
    notch->x2 = notch->x1;
    notch->x1 = x0;
    notch->y2 = notch->y1;
    notch->y1 = y0;
    return y0;
}

/*
 * Public API
 */

//Reset harmonic rejector state
// - Clears all filter delay lines and disables both notch filters.
// - Must be called before first use, or to clear state after a string change.
void tunerSignalResetHarmonicRejector(HarmonicRejector *rejector) {
    rejector->target_frequency_hz = 0.0f;
    _tunerSignal_resetHarmonicNotch(&rejector->second_harmonic);
    _tunerSignal_resetHarmonicNotch(&rejector->third_harmonic);
}

//Configure harmonic attenuation
// - Sets up notch filters at the 2nd and 3rd harmonics of target_frequency_hz.
// - Notch filters whose centre frequency falls outside the valid range are left disabled.
void tunerSignalConfigureHarmonicRejector(HarmonicRejector *rejector, float target_frequency_hz) {
    rejector->target_frequency_hz = target_frequency_hz;
    _tunerSignal_configureHarmonicNotch(&rejector->second_harmonic, target_frequency_hz * 2.0f);
    _tunerSignal_configureHarmonicNotch(&rejector->third_harmonic,  target_frequency_hz * 3.0f);
}

//Filter one sample on the analysis path
// - Applies harmonic rejection to a raw ADC sample for the YIN analysis path only.
// - Returns the blended sample, clamped to the 24-bit signed range of the codec.
int32_t tunerSignalFilterAnalysisSample(HarmonicRejector *rejector, int32_t sample) {
    float raw = (float)sample;
    float filtered = raw;
    float blended;

    //Apply the two notch filters in series
    filtered = _tunerSignal_processHarmonicNotch(&rejector->second_harmonic, filtered);
    filtered = _tunerSignal_processHarmonicNotch(&rejector->third_harmonic,  filtered);

    //Blend filtered and raw to preserve the fundamental, then clamp to 24-bit range
    blended = raw + (HARMONIC_REJECT_MIX * (filtered - raw));
    if (blended >  8388607.0f) blended =  8388607.0f;
    if (blended < -8388608.0f) blended = -8388608.0f;

    return (int32_t)blended;
}
