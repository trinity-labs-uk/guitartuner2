/*
 * pitch_result.h
 *
 *  Created on: 24 Apr 2026
 *      Author: Harry Carless
 */

#ifndef PITCH_RESULT_H_
#define PITCH_RESULT_H_

typedef struct {
    float frequency_hz;   // Detected fundamental frequency in Hz
    int   valid;          // 1 = reliable estimate; 0 = rejected or no signal
    float confidence;     // 1.0 - CMNDF(tau_best); higher is better
    float candidate_frequency_hz; // Best frequency candidate inside the selected string window
    float best_cmndf;      // Lowest CMNDF found in the selected string window
    float best_lag;        // Best lag candidate in samples before acceptance checks
    float window_rms;      // RMS level of the analysis window after normalisation to [-1, 1]
} PitchResult;

#endif /* PITCH_RESULT_H_ */
