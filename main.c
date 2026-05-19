/*
 * FFT-Accelerated YIN Algorithm Guitar Tuner - 
 * ----------------------------------------
 * Description:
 *
 * Initialises all hardware peripherals (audio codec, display, GPIO) and
 * runs the main application loop. Four modes are supported and cycled
 * through with KEY3: DEBUG, BYPASS, MONITOR, and TUNER.
 *
 * In TUNER and DEBUG modes, incoming audio is run through the harmonic
 * rejector before being pushed into the circular buffer for YIN analysis.
 * Every YIN_HOP_SIZE new samples a YIN pitch detection job is queued;
 * the result is used to update the on-screen tuner display.
 *
 * In MONITOR mode the raw input is passed directly to the DAC for
 * low-latency audio monitoring with no pitch processing.
 * 
 * In BYPASS mode, the analgoue guitar signal is directed from line-in, 
 * to line-out with a touch of gain.
 *
 * Created by: GROUP 23
 *
*/

#include "Util/watchdog.h"
#include "Util/macros.h"
#include "DE1SoC_Addresses/DE1SoC_Addresses.h"
#include "HPS_GPIO/HPS_GPIO.h"
#include "HPS_I2C/HPS_I2C.h"
#include "FPGA_PIO/FPGA_PIO.h"
#include "DE1SoC_LT24/DE1SoC_LT24.h"
#include "DE1SoC_WM8731/DE1SoC_WM8731.h"

#include "buffer.h"
#include "tuner_signal.h"
#include "tuner_runtime.h"
#include "yin.h"
#include "UI.h"
#include "frontend.h"

#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

//Audio ring buffer size and YIN acceptance thresholds
#define AUDIO_BUFFER_SIZE       4096
#define TARGET_ACCEPT_MAX_CMNDF 0.50f   // Maximum CMNDF valley depth accepted as a stable pitch
#define TARGET_ACCEPT_MAX_CENTS 260.0f  // Maximum cents error accepted before rejecting the candidate
#define TARGET_ACCEPT_MIN_RMS   0.0005f // Minimum normalised frame RMS required to process a stable result
#define TARGET_DISPLAY_MAX_CMNDF 0.75f  // Looser CMNDF limit for provisional LCD feedback
#define TARGET_DISPLAY_MIN_RMS   0.0002f // Minimum live input level before showing provisional pitch
#define UI_LEVEL_HOP_SIZE        256     // Samples per live RMS update for the LCD level meter

//Codec register configuration values
#define CODEC_LINE_OUT_VOLUME   0x7B    // +2 dB headphone/line-out monitor level
#define CODEC_LINE_IN_GAIN      0x17    // 0 dB line-in PGA
#define MONITOR_DAC_GAIN        1       // Unity-gain pass-through scalar for monitor mode
#define DEBUG_PRINT_HOP_EVERY   1       // Print a debug line every N YIN hops

//Key and LED bitmasks
#define KEY3_MASK               0x8u
#define MODE_LED_MONITOR        0x200u
#define MODE_LED_TUNER          0x100u
#define MODE_LED_DEBUG          0x080u
#define MODE_LED_BYPASS         0x380u

//Codec analogue path register values
#define WM8731_ANALOG_PATH_DAC      0x12u   // Line-in to ADC; DAC to output
#define WM8731_ANALOG_PATH_BYPASS   0x0Au   // Line-in bypassed directly to output

typedef enum {
    APP_MODE_DEBUG = 0,
    APP_MODE_BYPASS,
    APP_MODE_MONITOR,
    APP_MODE_TUNER,
    APP_MODE_COUNT
} AppMode;

//Abort the application if a peripheral initialisation call fails
static void exitOnFail(HpsErr_t status) {
    if (ERR_IS_ERROR(status)) {
        exit((int)status);
    }
}

//Advance to the next application mode, wrapping cyclically
static AppMode nextMode(AppMode mode) {
    return (AppMode)(((int)mode + 1) % (int)APP_MODE_COUNT);
}

// Configure analogue routing in the codec for the current application mode.
static void configureCodecPathForMode(WM8731Ctx_t *audio, AppMode mode) {
    unsigned int analog_path = (mode == APP_MODE_BYPASS || mode == APP_MODE_DEBUG)
                             ? WM8731_ANALOG_PATH_BYPASS
                             : WM8731_ANALOG_PATH_DAC;
    exitOnFail(WM8731_writeRegister(audio, WM8731_REG_ANLGPATHCNTRL, analog_path));
}

//Return the red LED bitmask that corresponds to the given application mode
static unsigned int modeLedMask(AppMode mode) {
    switch (mode) {
    case APP_MODE_MONITOR: return MODE_LED_MONITOR;
    case APP_MODE_BYPASS:  return MODE_LED_BYPASS;
    case APP_MODE_TUNER:   return MODE_LED_TUNER;
    case APP_MODE_DEBUG:   return MODE_LED_DEBUG;
    default:               return 0u;
    }
}

//Drive the red LEDs to indicate the currently active mode
static void updateModeLeds(AppMode mode) {
    *(volatile unsigned int *)LSC_BASE_RED_LEDS = modeLedMask(mode);
}

//Return non-zero if KEY3 is currently held down (active-low)
static int key3Pressed(unsigned int keys_raw) {
    return (keys_raw & KEY3_MASK) == 0u;
}

// Decode one 24-bit left-justified codec sample into canonical signed 24-bit form.
static inline int32_t decodeCodecSample(unsigned int raw_word) {
    return ((int32_t)raw_word) >> 8;
}

// Re-encode one canonical 24-bit sample for the DAC FIFO.
static inline unsigned int encodeCodecSample(int32_t sample) {
    return (unsigned int)(sample << 8);
}

// Select the input channel used by all application modes.
static int32_t selectedInputSample(unsigned int left_raw_word, unsigned int right_raw_word) {
    (void)left_raw_word;
    return decodeCodecSample(right_raw_word);
}

// Apply monitor-path DAC scaling with 24-bit saturation.
static unsigned int scaledMonitorSample(int32_t sample) {
    int64_t scaled = (int64_t)sample * MONITOR_DAC_GAIN;
    if (scaled > 8388607LL) scaled = 8388607LL;
    if (scaled < -8388608LL) scaled = -8388608LL;
    return encodeCodecSample((int32_t)scaled);
}

int main(void) {
    //Allocate the analysis ring buffer
    circ_buf_t *sample_buffer = createBuffer(AUDIO_BUFFER_SIZE);
    if (sample_buffer == NULL) {
        exit(EXIT_FAILURE);
    }

    unsigned int left_sample = 0;
    unsigned int right_sample = 0;
    unsigned int fifo_fill = 0;
    unsigned int keys_raw = LSC_KEYS_MASK;
    unsigned int prev_keys_raw = LSC_KEYS_MASK;
    unsigned int last_switch_state = 0xFFFFFFFFu;
    unsigned int debug_hop_counter = 0;
    unsigned int dropped_yin_jobs = 0;
    unsigned int max_fifo_fill_seen = 0;
    unsigned int samples_since_yin = 0;
    unsigned int yin_pending = 0;
    unsigned int ui_level_samples = 0;
    double ui_level_sum_sq = 0.0;
    float ui_input_level = 0.0f;
    HarmonicRejector harmonic_rejector;

    FPGAPIOCtx_t *leds;
    WM8731Ctx_t  *audio;
    HPSGPIOCtx_t *gpio;
    HPSI2CCtx_t  *hpsi2c;
    FPGAPIOCtx_t *gpio1;
    LT24Ctx_t    *lt24;

    //Initialise hardware peripherals
    exitOnFail(FPGA_PIO_initialise(LSC_BASE_RED_LEDS, LSC_CONFIG_RED_LEDS, &leds));
    exitOnFail(HPS_GPIO_initialise(LSC_BASE_ARM_GPIO, ARM_GPIO_DIR, ARM_GPIO_I2C_GENERAL_MUX, 0, &gpio));
    exitOnFail(HPS_I2C_initialise(LSC_BASE_I2C_GENERAL, I2C_SPEED_STANDARD, &hpsi2c));
    exitOnFail(WM8731_initialise(LSC_BASE_AUDIOCODEC, &hpsi2c->i2c, &audio));
    exitOnFail(FPGA_PIO_initialise(LSC_BASE_GPIO_JP1, LSC_CONFIG_GPIO, &gpio1));
    exitOnFail(LT24_initialise(&gpio1->gpio, LSC_BASE_LT24HWDATA, &lt24));

    //Configure codec levels and analogue routing for the initial mode
    exitOnFail(WM8731_clearFIFO(audio, true, true));
    exitOnFail(WM8731_writeRegister(audio, WM8731_REG_LEFTOUTCNTRL,  CODEC_LINE_OUT_VOLUME));
    exitOnFail(WM8731_writeRegister(audio, WM8731_REG_RIGHTOUTCNTRL, CODEC_LINE_OUT_VOLUME));
    exitOnFail(WM8731_writeRegister(audio, WM8731_REG_LEFTINCNTRL,   CODEC_LINE_IN_GAIN));
    exitOnFail(WM8731_writeRegister(audio, WM8731_REG_RIGHTINCNTRL,  CODEC_LINE_IN_GAIN));
    configureCodecPathForMode(audio, APP_MODE_DEBUG);

    //Prepare the pitch detection backend and reset signal processing state
    yinPrepareBackend();
    tunerSignalResetHarmonicRejector(&harmonic_rejector);
    exitOnFail(WM8731_writeRegister(audio, WM8731_REG_DGTLPATHCNTRL, 0x00));

    //Bring up the display and arm the watchdog before entering the main loop
    ui_init(lt24);
    ResetWDT();

    AppMode mode = APP_MODE_DEBUG;
    updateModeLeds(mode);

    note_info current_note = {.note = UNDEFINED, .octave = 0, .cents = 0.0f};
    note_info display_note = {.note = UNDEFINED, .octave = 0, .cents = 0.0f};
    tuner_target_t current_target = {0};
    TunerDisplay display = {
        .last_freq = 0.0f,
        .last_confidence = 0.0f,
        .last_level_pixels = -1,
        .last_pitch_valid = 0,
        .last_note_info = {.note = UNDEFINED, .octave = 0, .cents = 0.0f}
    };
    PitchResult result = {0.0f, 0, 0.0f, 0.0f, 1.0f, -1.0f, 0.0f};
    PitchResult display_result = {0.0f, 0, 0.0f, 0.0f, 1.0f, -1.0f, 0.0f};

    while (1) {
        //Read keys and cycle mode on the KEY3 rising edge
        keys_raw = *(volatile unsigned int *)LSC_BASE_KEYS & LSC_KEYS_MASK;
        if (!key3Pressed(prev_keys_raw) && key3Pressed(keys_raw)) {
            mode = nextMode(mode);
            updateModeLeds(mode);
            configureCodecPathForMode(audio, mode);
            tunerRuntimeResetState(sample_buffer, audio, &result, &current_note, &display);
            tunerRuntimeResetPitchResult(&display_result);
            tunerRuntimeResetNoteState(&display_note);
            tunerSignalResetHarmonicRejector(&harmonic_rejector);
            debug_hop_counter = 0;
            max_fifo_fill_seen = 0;
            last_switch_state = 0xFFFFFFFFu;
            samples_since_yin = 0;
            yin_pending = 0;
            dropped_yin_jobs = 0;
            ui_level_samples = 0;
            ui_level_sum_sq = 0.0;
            ui_input_level = 0.0f;
            yinResetSmoothing();
            ui_init(lt24);
        }
        prev_keys_raw = keys_raw;

        //Read the target string selection from the slide switches
        tuner_target_read(&current_target);
        {
            unsigned int switch_state = *(volatile unsigned int *)LSC_BASE_SLIDE_SWITCH & 0x3F0u;
            if (switch_state != last_switch_state) {
                last_switch_state = switch_state;
                if (mode == APP_MODE_DEBUG) {
                    printf("[SW] target=%s%d selected=%d tau=%d-%d freq=%.2fHz\n",
                           note_name_string(current_target.note),
                           current_target.octave,
                           current_target.selected,
                           current_target.tau_min,
                           current_target.tau_max,
                           current_target.target_frequency_hz);
                }

                //Reconfigure the harmonic rejector whenever the target string changes
                if (current_target.selected) {
                    yinResetSmoothing();
                    tunerSignalConfigureHarmonicRejector(&harmonic_rejector,
                                                         current_target.target_frequency_hz);
                } else {
                    yinResetSmoothing();
                    tunerSignalResetHarmonicRejector(&harmonic_rejector);
                }
            }
        }

        //Clear pitch and filter state if no string is currently selected
        if (!current_target.selected) {
            tunerRuntimeResetNoteState(&current_note);
            tunerRuntimeResetPitchResult(&result);
            tunerRuntimeResetNoteState(&display_note);
            tunerRuntimeResetPitchResult(&display_result);
            tunerSignalResetHarmonicRejector(&harmonic_rejector);
            yinResetSmoothing();
        }

        //Drain the ADC FIFO into the analysis ring buffer
        exitOnFail(WM8731_getFIFOFill(audio, &fifo_fill));
        if (fifo_fill > max_fifo_fill_seen) {
            max_fifo_fill_seen = fifo_fill;
        }

        while (fifo_fill > 0) {
            int32_t in_sample;

            exitOnFail(WM8731_readSample(audio, &left_sample, &right_sample));
            in_sample = selectedInputSample(left_sample, right_sample);

            ui_level_sum_sq += (double)in_sample * (double)in_sample;
            ui_level_samples++;
            if (ui_level_samples >= UI_LEVEL_HOP_SIZE) {
                ui_input_level = sqrtf((float)(ui_level_sum_sq / (double)ui_level_samples)) / YIN_SAMPLE_NORM;
                ui_level_sum_sq = 0.0;
                ui_level_samples = 0;
            }

            //Apply harmonic rejection in tuner and debug modes; push raw otherwise
            if (mode == APP_MODE_TUNER || mode == APP_MODE_DEBUG) {
                push(sample_buffer,
                     tunerSignalFilterAnalysisSample(&harmonic_rejector, in_sample));
            } else {
                push(sample_buffer, in_sample);
            }

            //Pass audio directly to the DAC in monitor mode
            if (mode == APP_MODE_MONITOR) {
                unsigned int dac_space = 0;
                if (!ERR_IS_ERROR(WM8731_getFIFOSpace(audio, &dac_space)) && dac_space > 0u) {
                    unsigned int dac_sample = scaledMonitorSample(in_sample);
                    WM8731_writeSample(audio, dac_sample, dac_sample);
                }
            }

            //Accumulate the YIN hop counter
            if (mode == APP_MODE_TUNER || mode == APP_MODE_DEBUG) {
                samples_since_yin++;
                if (samples_since_yin >= YIN_HOP_SIZE) {
                    samples_since_yin -= YIN_HOP_SIZE;
                    yin_pending++;
                }
            }

            fifo_fill--;
            ResetWDT();
        }

        //Run the YIN pitch detector if a hop has completed and a target is selected
        if ((mode == APP_MODE_TUNER || mode == APP_MODE_DEBUG) &&
            yin_pending > 0u && current_target.selected) {
            int accepted = 0;
            note_info candidate_note = {
                .note = current_target.note,
                .octave = current_target.octave,
                .cents = 0.0f
            };

            //Cap at one YIN job per cycle; count any excess as dropped frames
            if (yin_pending > 1u) {
                dropped_yin_jobs += (yin_pending - 1u);
                yin_pending = 1u;
            }

            result = yinProcess(sample_buffer, current_target.tau_min, current_target.tau_max);
            accepted = tunerRuntimeUpdateResult(&current_target,
                                                &result,
                                                &current_note,
                                                &candidate_note,
                                                TARGET_ACCEPT_MIN_RMS,
                                                TARGET_ACCEPT_MAX_CMNDF,
                                                TARGET_ACCEPT_MAX_CENTS);

            if (accepted) {
                display_result = result;
                display_note = current_note;
            } else if (result.candidate_frequency_hz > 0.0f &&
                       result.window_rms >= TARGET_DISPLAY_MIN_RMS &&
                       result.best_cmndf <= TARGET_DISPLAY_MAX_CMNDF) {
                display_result = result;
                display_result.frequency_hz = result.candidate_frequency_hz;
                display_result.confidence = 1.0f - result.best_cmndf;
                if (display_result.confidence < 0.0f) display_result.confidence = 0.0f;
                display_result.valid = 1;
                display_note = candidate_note;
            } else {
                tunerRuntimeResetPitchResult(&display_result);
                display_note.note = current_target.note;
                display_note.octave = current_target.octave;
                display_note.cents = 0.0f;
            }

            if (mode == APP_MODE_DEBUG) {
                debug_hop_counter++;
                if ((debug_hop_counter % DEBUG_PRINT_HOP_EVERY) == 0u) {
                    tunerRuntimePrintDebugReport(&current_target,
                                                 sample_buffer,
                                                 &result,
                                                 &candidate_note,
                                                 max_fifo_fill_seen,
                                                 dropped_yin_jobs);
                    dropped_yin_jobs = 0;
                    max_fifo_fill_seen = 0;
                }
            }

            yin_pending--;
        }

        //Hold the target note on screen when there is no valid pitch result
        if (!result.valid && current_target.selected &&
            (mode == APP_MODE_TUNER || mode == APP_MODE_DEBUG)) {
            current_note.note = current_target.note;
            current_note.octave = current_target.octave;
            current_note.cents = 0.0f;
        }

        display_result.window_rms = ui_input_level;
        if (!display_result.valid && current_target.selected &&
            (mode == APP_MODE_TUNER || mode == APP_MODE_DEBUG)) {
            display_note.note = current_target.note;
            display_note.octave = current_target.octave;
            display_note.cents = 0.0f;
        }

        //Update the tuner display in tuner mode
        if (mode == APP_MODE_TUNER) {
            peripheral_update(lt24, &display, &display_result, &display_note);
        }

        ResetWDT();
    }
}
