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

#ifndef TUNER_SIGNAL_H_
#define TUNER_SIGNAL_H_

#include <stdint.h>

// Internal state for a single biquad notch filter.
typedef struct {
    float b0, b1, b2; // Feed-forward coefficients
    float a1, a2;     // Feed-back coefficients
    float x1, x2;    // Input delay line
    float y1, y2;    // Output delay line
    int enabled;
} HarmonicNotch;

// Harmonic rejector: applies notch filters at the 2nd and 3rd harmonics.
typedef struct {
    HarmonicNotch second_harmonic;   // Notch at 2x target frequency
    HarmonicNotch third_harmonic;    // Notch at 3x target frequency
    float target_frequency_hz;       // Fundamental frequency the rejector is tuned to
} HarmonicRejector;

//Reset harmonic rejector state
void tunerSignalResetHarmonicRejector(HarmonicRejector *rejector);

//Configure harmonic attenuation
void tunerSignalConfigureHarmonicRejector(HarmonicRejector *rejector, float target_frequency_hz);

//Filter one sample on the analysis path
int32_t tunerSignalFilterAnalysisSample(HarmonicRejector *rejector, int32_t sample);

#endif /* TUNER_SIGNAL_H_ */
