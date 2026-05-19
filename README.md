# ELEC5620M Mini-Project: Real-Time Guitar Tuner

This project implements a real-time guitar tuner on the DE1-SoC platform. The system captures audio through the WM8731 codec, stores recent samples in a circular buffer, estimates pitch with the YIN algorithm, maps the result to a selected guitar string, and displays tuning feedback on the LT24 LCD and red LEDs.

The final integrated implementation is on the `main` branch. Oscilloscope screenshots are included under `scope-screenshots/` so the hardware evidence section renders correctly.

## Contents
1. [Project Aims and Objectives](#project-aims-and-objectives)
2. [Hardware and Software Platform](#hardware-and-software-platform)
3. [System Overview](#system-overview)
4. [User Operation](#user-operation)
5. [Repository Structure](#repository-structure)
6. [Module Responsibilities](#module-responsibilities)
7. [Core Interfaces](#core-interfaces)
8. [Algorithm Background](#algorithm-background)
9. [Function Documentation](#function-documentation)
10. [Key Design Decisions](#key-design-decisions)
11. [Resource Considerations](#resource-considerations)
12. [Build and Run Instructions](#build-and-run-instructions)
13. [Debugging and Testing](#debugging-and-testing)
14. [FFT-Accelerated YIN Hybrid](#fft-accelerated-yin-hybrid)
15. [Hardware Testing Evidence](#hardware-testing-evidence)
16. [Known Limitations and Future Work](#known-limitations-and-future-work)
17. [References](#references)


## Project Aims and Objectives

### Aim

Build an embedded guitar tuner that detects the pitch of a live guitar signal and gives clear, low-latency tuning feedback on the DE1-SoC hardware.

### Objectives

| Objective | Implementation evidence |
| :--- | :--- |
| Capture live audio from the WM8731 codec without stalling the sample path. | `main.c` drains the codec FIFO, decodes 24-bit audio samples, and pushes them into `circ_buf_t`. |
| Maintain enough audio history for low guitar notes. | `AUDIO_BUFFER_SIZE` is 4096 samples and `YIN_TOTAL_SAMPLES` is 2648 samples. |
| Estimate pitch in real time. | `yinProcess()` extracts a window, computes the YIN difference function, computes CMNDF, searches the configured guitar lag range, records the best candidate, and smooths accepted estimates. |
| Map pitch to musical tuning information. | `tuner_target_read()` selects the string from slide switches and `tuner_target_map_frequency()` calculates cents error against the selected string. |
| Display useful tuning feedback. | `peripheral_update()` updates the LT24 framebuffer, red LED tuning bar, note, octave, frequency, confidence, and cents display. |
| Provide repeatable debug modes. | `APP_MODE_DEBUG`, `APP_MODE_BYPASS`, `APP_MODE_MONITOR`, and `APP_MODE_TUNER` separate signal diagnosis, listening, and full tuner behaviour. |

## Hardware and Software Platform

| Item | Detail |
| :--- | :--- |
| Board | Terasic DE1-SoC |
| Processor path | Dual-core ARM Cortex-A9 HPS code controlling FPGA peripherals through memory-mapped interfaces |
| Processor DSP support | ARM NEON SIMD media processing engine and VFPv3 floating-point unit; useful for vectorised audio/DSP code, but not a dedicated FFT accelerator |
| FPGA DSP resources | Cyclone V programmable logic includes DSP blocks that could host a true hardware FFT or autocorrelation accelerator |
| Audio codec | WM8731 |
| Display | LT24 LCD with ILI9341 controller |
| Input controls | KEY3 mode cycling, slide switches for string selection |
| Output indicators | LT24 LCD, red LEDs, optional serial debug output |
| Audio sample rate | 48 kHz |
| Audio sample format | WM8731 24-bit samples transported in 32-bit FIFO words |
| Analysis channel | The current hardware wiring uses the right ADC word for guitar input; both FIFO channels are still drained each loop. |
| Main code branch | `main` |

## System Overview

### Signal Pipeline

```mermaid
flowchart LR
    A[WM8731 line input] --> B[Codec ADC FIFO]
    B --> C[main.c FIFO drain]
    C --> D[24-bit right-channel sample decode]
    D --> E[Harmonic rejection filter]
    E --> F[circ_buf_t circular buffer]
    F --> G[yinWindow snapshot]
    G --> H[YIN pitch detection]
    H --> I[PitchResult]
    I --> J[String target and cents mapping]
    J --> K[LT24 LCD and red LEDs]
```

The harmonic rejection stage is active in `TUNER` and `DEBUG` modes only. In `MONITOR` and `BYPASS` modes, the decoded sample bypasses the filter and is pushed directly into the circular buffer or routed to the DAC without modification. The filter was introduced to address the tendency of YIN to lock onto the 2nd or 3rd harmonic of the played note rather than the fundamental, which became apparent during hardware testing with live guitar signals.

### Runtime Modes

```mermaid
stateDiagram-v2
    [*] --> DEBUG
    DEBUG --> BYPASS: KEY3
    BYPASS --> MONITOR: KEY3
    MONITOR --> TUNER: KEY3
    TUNER --> DEBUG: KEY3
```

| Mode | Purpose | Audio path | Display/debug behaviour |
| :--- | :--- | :--- | :--- |
| `APP_MODE_DEBUG` | Diagnose signal capture and YIN acceptance. | Analogue bypass for clean listening, ADC stream analysed in software. | Prints target, RMS, peak, FIFO fill, candidate frequency, lag, CMNDF, cents, and YIN timing. |
| `APP_MODE_BYPASS` | Confirm the analogue input/output hardware path. | WM8731 analogue bypass. | No YIN or LCD tuning update required. |
| `APP_MODE_MONITOR` | Confirm software ADC-to-DAC loopback. | Decoded ADC sample is scaled and written to DAC FIFO. | Used to compare software loopback against analogue bypass. |
| `APP_MODE_TUNER` | Normal user-facing tuner. | ADC capture, YIN processing, LT24 display update. | Shows selected string, frequency, confidence, cents, and tuning bar. |

## User Operation

1. Connect the guitar or signal generator to the WM8731 line input.
2. Connect headphones, speaker, or oscilloscope probe to the output path required for the test.
3. Use KEY3 to cycle through `DEBUG`, `BYPASS`, `MONITOR`, and `TUNER`.
4. Select one guitar string using slide switches:

| Switch | String | Target note | Target frequency |
| :--- | :--- | :--- | :--- |
| SW9 | 6th string | E2 | 82.41 Hz |
| SW8 | 5th string | A2 | 110.00 Hz |
| SW7 | 4th string | D3 | 146.83 Hz |
| SW6 | 3rd string | G3 | 196.00 Hz |
| SW5 | 2nd string | B3 | 246.94 Hz |
| SW4 | 1st string | E4 | 329.63 Hz |

If multiple switches are enabled, `tuner_target_read()` selects the lowest string first. This gives deterministic behaviour during testing.

## Repository Structure

```text
.
|-- README.md
|-- specification.md
|-- main.c
|-- inc/
|   |-- UI.h
|   |-- buffer.h
|   |-- fonts.h
|   |-- frontend.h
|   |-- notes.h
|   |-- pitch_result.h
|   |-- tuner_runtime.h
|   |-- tuner_signal.h
|   |-- yin.h
|-- src/
|   |-- UI.c
|   |-- buffer.c
|   |-- frontend.c
|   |-- notes.c
|   |-- tuner_runtime.c
|   |-- tuner_signal.c
|   |-- yin.c
|-- third_party/
|   |-- kissfft/
|-- scripts/
|   |-- PNG_RGB565.mlx
|-- datasheets/
|-- references/
|   |-- 2002_JASA_YIN.pdf
|   |-- Circular_Buffer_Animation.gif
|-- scope-screenshots/
|-- tuner_images/
```

## Module Responsibilities

| Area | Owner | Files | Responsibility |
| :--- | :--- | :--- | :--- |
| Audio capture and buffering | Harry Brenton | `main.c`, `inc/buffer.h`, `src/buffer.c` | Codec FIFO servicing, sample conversion, circular buffer, YIN window extraction contract. |
| Pitch detection | Harry Carless | `inc/yin.h`, `src/yin.c`, `inc/pitch_result.h` | YIN algorithm, FFT-accelerated difference function, CMNDF calculation, lag search, parabolic interpolation, smoothing, and per-frame diagnostics. |
| Runtime state and acceptance gating | Harry Carless | `inc/tuner_runtime.h`, `src/tuner_runtime.c` | Mode-change resets, RMS/CMNDF/cents acceptance gates, and serial debug report. |
| Harmonic rejection pre-processing | Harry Carless | `inc/tuner_signal.h`, `src/tuner_signal.c` | Biquad IIR notch filters tuned to the 2nd and 3rd harmonics of the selected string, applied on the analysis path in TUNER and DEBUG modes to reduce harmonic locking. |
| Note mapping and display | Rahul | `inc/notes.h`, `src/notes.c`, `inc/frontend.h`, `src/frontend.c`, `inc/UI.h`, `src/UI.c` | String selection, cents calculation, LT24 framebuffer update, LED tuning bar. |
| Integration | All | `main.c`, `specification.md`, branch merges | Runtime modes, data contracts, hardware testing, final demo flow. |

## Core Interfaces

### `circ_buf_t`

Defined in `inc/buffer.h`. Stores the latest audio samples in a fixed-size ring.

| Field | Purpose |
| :--- | :--- |
| `full` | Distinguishes full and empty states when `head == tail`. |
| `max_size` | Allocated sample capacity. |
| `buffer` | Dynamically allocated sample storage. |
| `head` | Next write position. |
| `tail` | Oldest stored sample position. |

### `PitchResult`

Defined in `inc/pitch_result.h`. This is the boundary between DSP and UI.

| Field | Purpose |
| :--- | :--- |
| `frequency_hz` | Accepted and smoothed detected pitch. |
| `valid` | 1 when the current frame passes YIN and acceptance gates. |
| `confidence` | Confidence derived from `1.0 - best_cmndf`. |
| `candidate_frequency_hz` | Best guitar-range frequency candidate, even if rejected. |
| `best_cmndf` | Lowest CMNDF value found in the configured guitar lag range. |
| `best_lag` | Best integer lag before final acceptance. |
| `window_rms` | Normalised frame RMS used for signal-level gating. |

### `tuner_target_t`

Defined in `inc/notes.h`. Represents the string selected by the slide switches.

| Field | Purpose |
| :--- | :--- |
| `selected` | 1 when a valid string switch is active. |
| `note`, `octave` | Nominal open-string note. |
| `target_frequency_hz` | Reference frequency for cents calculation. |
| `tau_min`, `tau_max` | Target-specific lag bounds derived from the selected string. These are passed through the YIN interface and used by debug diagnostics; final acceptance is applied with the selected string's cents gate. |

### `TunerDisplay`

Defined in `inc/frontend.h`. Caches the last drawn LCD values so the UI only redraws changed regions.

## Algorithm Background

### YIN Pitch Detection

The pitch detector is based on the YIN fundamental-frequency estimator described by de Cheveigne and Kawahara in the reference paper stored at `references/2002_JASA_YIN.pdf`. YIN estimates the signal period by comparing a frame of audio against delayed copies of itself, then choosing the delay where the signal best matches its shifted version.

In this implementation:

| YIN stage | Code location | Purpose |
| :--- | :--- | :--- |
| Window extraction | `yinProcess()` calls `yinWindow()` | Copies the latest `YIN_TOTAL_SAMPLES` without consuming the audio buffer. |
| Difference function | `computeDifferenceFunction()` | Computes `d(tau) = sum((x[j] - x[j + tau])^2)` for candidate delays. |
| CMNDF | `computeCMNDF()` | Normalises the difference curve so the true period is easier to separate from harmonics. |
| Lag selection | `findBestLag()` | Searches the configured guitar lag range and keeps the strongest candidate plus the first threshold-qualified minimum. |
| Frequency conversion | `yinProcess()` | Converts the selected delay into `frequency_hz = YIN_SAMPLE_RATE / best_lag`. |
| Output smoothing | `applyMedianSmoothing()` | Applies a short median filter to reduce display jitter. |

The original YIN method uses the first acceptable CMNDF threshold crossing. The
current integrated version searches the configured guitar lag range
(`YIN_TAU_MIN` to `YIN_TAU_MAX`) and then uses the selected string to gate the
result by cents error in `tunerRuntimeUpdateResult()`. The `tau_min` and
`tau_max` values from `tuner_target_read()` are retained in the public YIN
interface for diagnostics and future narrowing of the search window. The
initial implementation used the direct time-domain difference function
throughout, and this provided the baseline against which the later hardware
timing diagnostics were evaluated.

### Circular Buffer

The audio buffer is a fixed-size ring. `head` marks the next write position, `tail` marks the oldest stored sample, and both wrap back to the start when they reach the end of the allocated array. When the buffer is full, `push()` advances `tail` before writing so the newest audio is retained and the capture loop never stalls.

![Circular buffer head and tail wraparound](references/Circular_Buffer_Animation.gif)

The GIF above illustrates the same head/tail wraparound behaviour used by `circ_buf_t`. The important design point for this tuner is that YIN reads with `yinWindow()`, which copies the latest samples without moving either pointer. This lets pitch detection inspect a stable frame while audio capture continues to overwrite old history as needed.

## Function Documentation

### `main.c`

| Function | Inputs | Outputs/side effects | Design reason |
| :--- | :--- | :--- | :--- |
| `main()` | Hardware state, keys, switches, audio FIFO | Initialises peripherals, runs the capture loop, dispatches YIN and display updates | Keeps FIFO servicing central so every mode shares the same sample acquisition path. |
| `decodeCodecSample()` | Raw 32-bit codec FIFO word | Sign-extended 24-bit sample in `int32_t` range | Converts the left-justified codec transport format into a DSP-friendly representation. |
| `encodeCodecSample()` | Canonical 24-bit sample | Left-justified 32-bit DAC word | Keeps monitor loopback compatible with the codec FIFO format. |
| `selectedInputSample()` | Left and right raw sample words | One decoded sample | Current hardware wiring uses the right ADC channel for the guitar input. |
| `scaledMonitorSample()` | Decoded sample | Clipped DAC sample | Prevents monitor-mode overflow before writing to the DAC. |
| `configureCodecPathForMode()` | WM8731 context, app mode | Writes WM8731 analogue path register | Separates analogue bypass diagnosis from software monitor/tuner paths. Both `APP_MODE_DEBUG` and `APP_MODE_BYPASS` route through the analogue bypass so that signal quality and codec loopback can be assessed independently of software processing. |
| `nextMode()`, `modeLedMask()`, `updateModeLeds()` | Current mode | New mode or LED output | Makes mode selection visible and repeatable during viva/demo. |

### `src/buffer.c`

| Function | Inputs | Outputs/side effects | Design reason |
| :--- | :--- | :--- | :--- |
| `createBuffer()` | Buffer length | Allocated `circ_buf_t *` or `NULL` | Allocates sample history for the audio capture path. |
| `destroyBuffer()` | Buffer pointer | Frees data and structure | Prevents allocation leaks if the program exits or is refactored into tests. |
| `push()` | Buffer, sample | Writes one sample, advances `head`, overwrites oldest if full | Capture must never block; newest audio is more valuable than stale samples. |
| `pop()` | Buffer | Oldest sample or 0 when empty | Supports destructive reads where needed. |
| `getSize()` | Buffer | Current stored sample count | Used by YIN and diagnostics to know when enough audio is available. |
| `isEmpty()`, `isFull()` | Buffer | Boolean state | Keeps ring-buffer state checks explicit. |
| `pushSamples()`, `pullSamples()` | Buffer and array | Bulk push/pull helpers | Useful for offline tests or future batch processing. |
| `yinWindow()` | Buffer, destination array, count | Copies latest `count` samples oldest-first without moving pointers | Provides the DSP frame while preserving continuous capture state. Uses one or two `memcpy()` calls for efficient wrapped windows. |

### `src/yin.c`

| Function | Inputs | Outputs/side effects | Design reason |
| :--- | :--- | :--- | :--- |
| `yinPrepareBackend()` | None | Allocates KISS FFT forward and inverse real-transform plans | Called once at startup, outside the audio hot path, to avoid dynamic allocation costs during pitch detection. If allocation fails, the scalar backend is used as a fallback. |
| `yinProcess()` | Circular buffer, selected string tau range retained for diagnostics/interface compatibility | `PitchResult` and updated diagnostics | Public YIN pipeline entry point, called every `YIN_HOP_SIZE` samples. |
| `computeWindowRMS()` *(internal)* | Sample window | Normalised RMS | Rejects low-energy frames before the difference function is computed, avoiding wasted cycles on silence or noise. |
| `computeDifferenceFunction()` *(internal)* | Sample window | `difference[tau]` array | Dispatcher that selects between `computeDifferenceFunctionScalar()` and `computeDifferenceFunctionFFT()` at compile time via the `YIN_USE_FFT_BACKEND` flag. |
| `computeDifferenceFunctionScalar()` *(internal)* | Sample window | `difference[tau]` array | Naive O(W × τ_max) implementation; retained as a reference and fallback. |
| `computeDifferenceFunctionFFT()` *(internal)* | Sample window | `difference[tau]` array | FFT-accelerated path: computes the autocorrelation term via `r(τ) = IFFT(|FFT(x)|²)`, then reconstructs `d(τ)` using prefix-sum energy tables. Reduces per-frame cost from O(W × τ_max) to O(N log N). |
| `computeCMNDF()` *(internal)* | Difference array | CMNDF array | Normalises the difference function to reduce octave and harmonic errors. |
| `findBestLag()` *(internal)* | CMNDF array | Best lag, best CMNDF | Searches the configured guitar lag range, records the global best candidate, and refines a threshold-qualified lag with parabolic interpolation. |
| `applyMedianSmoothing()` *(internal)* | Valid frequency | Smoothed frequency | Uses a small smoother buffer to reduce display jitter from isolated outliers. |
| `yinGetLastDiagnostics()` | None | Pointer to last `YinDiagnostics` | Exposes per-frame timing, backend selection, and FFT comparison results for the serial debug report. |
| `monotonicMicros()` *(internal)* | None | Approximate microsecond timestamp | Static file-scope helper that measures the relative cost of YIN stages during debug runs; not part of the public interface. |

### `src/notes.c`

| Function | Inputs | Outputs/side effects | Design reason |
| :--- | :--- | :--- | :--- |
| `note_mapping()` | Frequency pointer | Nearest note, octave, cents | General equal-temperament mapping relative to A4 = 440 Hz. |
| `tuner_target_read()` | Slide-switch register state | Selected string target and tau window | Lets the user choose the intended guitar string before YIN acceptance. |
| `tuner_target_map_frequency()` | Selected target, detected frequency | Cents error against selected open string | Tuning feedback should compare against the chosen string, not the nearest chromatic note. |
| `note_name_string()` | `notes_t` enum | Text name | Used by debug prints. |
| `calculate_nearest_note()`, `calculate_cents()`, `calculate_octave()` | Semitone offset and frequency | Mapping helpers | Keeps note maths separated from display code. |

### `src/frontend.c` and `src/UI.c`

| Function | Inputs | Outputs/side effects | Design reason |
| :--- | :--- | :--- | :--- |
| `ui_init()` | LT24 context | Restores base framebuffer regions and copies to LT24 | Provides a known display state on startup and mode change. |
| `peripheral_update()` | LT24 context, display cache, `PitchResult`, note info | Updates LCD and LEDs | Redraws only changed values to reduce display overhead. |
| `update_cents()` | Cents pointer | LED tuning bar and LCD bar colour | Gives immediate flat/sharp/in-tune feedback. |
| `update_number()` | Position, size, digit, colours | Draws bitmap digit into framebuffer | Avoids text rendering dependencies on the embedded target. |
| `update_note()` | Position, size, note enum, colours | Draws note bitmap into framebuffer | Displays the selected or detected note. |
| `update_box()` | Region and colour | Fills framebuffer rectangle | Clears and redraws display regions deterministically. |
| `fb_save_region()`, `fb_restore_region()` | Framebuffer region | Stores/restores rectangular regions | Supports partial refresh and stable UI state. |

### `src/tuner_runtime.c`

This module was extracted from `main.c` during integration to keep the audio capture loop free of acceptance logic and debug output. Placing the acceptance gates in a dedicated module also allows the RMS, CMNDF, and cents thresholds to be tuned or tested without touching the FIFO servicing code.

| Function | Inputs | Outputs/side effects | Design reason |
| :--- | :--- | :--- | :--- |
| `tunerRuntimeResetState()` | Buffer, audio context, result, note, display | Clears audio ring buffer, codec FIFO, pitch result, note state, and display cache | Centralises all mode-transition cleanup so that stale pitch or display values cannot persist across mode changes. |
| `tunerRuntimeResetPitchResult()` | `PitchResult` pointer | Sets all result fields to invalid and zero | Provides a safe initial state whenever the pitch pipeline is restarted, for example after a mode change or when no string is selected. |
| `tunerRuntimeResetNoteState()` | `note_info` pointer | Sets note to `UNDEFINED`, octave to 0, cents to 0 | Prevents note information from a previous session from appearing on the display before a new valid result has been accepted. |
| `tunerRuntimeUpdateResult()` | Target, `PitchResult`, note info, RMS/CMNDF/cents thresholds | Applies three independent acceptance gates; returns 1 if the result was accepted and `current_note` updated | Keeping acceptance logic outside `main.c` separates threshold policy from the audio loop, making each independently testable. |
| `tunerRuntimePrintDebugReport()` | Target, buffer, result, candidate note, FIFO statistics, dropped frame count | Prints a single-line debug row to the serial console | Aggregates signal statistics, YIN candidate data, FFT backend state, and per-stage timing into a compact, machine-parseable format. |

### `src/tuner_signal.c`

The harmonic rejection module was added after hardware testing revealed that YIN would frequently lock onto the 2nd or 3rd harmonic of the played note, particularly for the lower strings whose fundamentals produce weaker CMNDF minima. The approach applies biquad IIR notch filters rather than windowed-sinc FIR filters because IIR notches can achieve deep attenuation at a specific frequency with a very low sample-by-sample cost, which is important given that the filter runs on every captured sample before it reaches the circular buffer.

| Function | Inputs | Outputs/side effects | Design reason |
| :--- | :--- | :--- | :--- |
| `tunerSignalResetHarmonicRejector()` | `HarmonicRejector` pointer | Clears all biquad delay lines and disables both notch filters | Called on mode change and whenever no string is selected, preventing accumulated filter state from colouring the analysis signal after a change in tuning conditions. |
| `tunerSignalConfigureHarmonicRejector()` | `HarmonicRejector` pointer, target frequency | Computes and loads biquad notch coefficients for the 2nd and 3rd harmonics | Recalculated each time the player selects a different string so the rejection band tracks the correct harmonic frequencies. Notch filters whose centre frequency falls outside the plausible range are left disabled to avoid attenuating audio unnecessarily. |
| `tunerSignalFilterAnalysisSample()` | `HarmonicRejector` pointer, raw 24-bit sample | Returns the sample with 2nd and 3rd harmonics attenuated, blended with the dry signal, and clamped to the 24-bit codec range | Applied to every captured sample in TUNER and DEBUG modes before it enters the circular buffer. The wet/dry blend (`HARMONIC_REJECT_MIX = 0.45`) preserves the fundamental whilst attenuating the harmonics, reducing the likelihood of YIN locking onto the wrong partial. |

## Key Design Decisions

### Continuous FIFO Servicing

The audio FIFO must be drained regularly to avoid overruns and distorted output. The main loop therefore reads all available FIFO samples first, pushes them into the circular buffer, and only schedules YIN work every `YIN_HOP_SIZE` samples.

### Overwrite-on-Full Buffer Policy

`push()` advances `tail` when the ring is full. This means the capture loop never waits for DSP, and `yinWindow()` always sees the most recent available audio.

### Non-Destructive YIN Window

YIN needs a frame of `YIN_WINDOW_SIZE + YIN_TAU_MAX` samples. `yinWindow()` snapshots the latest samples without changing `head` or `tail`, so display and debug code can read analysis windows without consuming audio history.

### Target-Aware Acceptance

The YIN stage finds a candidate across the configured guitar range. The selected
string then constrains what is allowed onto the display: `tunerRuntimeUpdateResult()`
maps the candidate against the selected open-string target and rejects it if the
cents error is outside `TARGET_ACCEPT_MAX_CENTS`. This keeps the DSP search
general while still giving deterministic selected-string tuner behaviour.

### Acceptance Gates

The integrated tuner accepts a pitch only when:

| Gate | Current value | Reason |
| :--- | :--- | :--- |
| RMS | `TARGET_ACCEPT_MIN_RMS = 0.0015f` | Rejects silence and weak/noisy input. |
| CMNDF | `TARGET_ACCEPT_MAX_CMNDF = 0.35f` | Requires a clear periodic minimum. |
| Cents | `TARGET_ACCEPT_MAX_CENTS = 150.0f` | Rejects detections too far from the selected string. |

### Debug Mode Separation

The four runtime modes were added because signal quality, FIFO timing, and display update cost need to be debugged separately. This is also useful for the viva because each mode demonstrates a different subsystem.

## Resource Considerations

### Memory Footprint

The table below shows the memory allocation and the total estimated size of the project. When imported into the ELEC5620M DE1-SoC C project, this source should use the course DDR RAM scatter configuration; the memory footprint is comfortably below the 1 GB DDR target used by that template.

#### Audio Capture (`buffer.c` / `main.c`)

| Allocation | Type | Size | Notes |
| :--- | :--- | :--- | :--- |
| `circ_buf_t` struct | Heap (`malloc`) | ~20 bytes | `bool` + `int` × 3 + pointer |
| `circ_buf_t.buffer` sample array | Heap (`malloc`) | `4096 × 4 = 16,384 bytes (16 KB)` | `signed int` |

#### Pitch Detection (`yin.c`)

All working arrays are declared `static` at file scope to avoid large stack allocations on every `yinProcess()` call from the audio loop. The introduction of the FFT-accelerated difference function substantially increases the static footprint, as six additional working buffers must be kept resident between calls to avoid repeated allocation and initialisation overhead.

| Allocation | Defined constant | Size | Notes |
| :--- | :--- | :--- | :--- |
| `sample_window[]` | `YIN_TOTAL_SAMPLES = 2648` | `2648 × 4 = 10,592 bytes (~10.3 KB)` | `YIN_WINDOW_SIZE (2048) + YIN_TAU_MAX (600)` |
| `difference[]` | `YIN_TAU_MAX + 1 = 601` | `601 × 4 = 2,404 bytes (~2.3 KB)` | `float` array |
| `cmndf[]` | `YIN_TAU_MAX + 1 = 601` | `601 × 4 = 2,404 bytes (~2.3 KB)` | `float` array |
| `smooth_buffer[]` | `YIN_SMOOTH_LEN = 5` | `5 × 4 = 20 bytes` | Ring buffer holding the last five valid frequency estimates |
| `fft_time[]` | `YIN_FFT_SIZE = 8192` | `8192 × 4 = 32,768 bytes (32 KB)` | Zero-padded time-domain input for the forward FFT (reversed analysis window) |
| `fft_time_rhs[]` | `YIN_FFT_SIZE = 8192` | `8192 × 4 = 32,768 bytes (32 KB)` | Zero-padded time-domain input for the forward FFT (lagged frame) |
| `fft_freq[]` | `YIN_FFT_SIZE / 2 + 1 = 4097` | `4097 × 8 = 32,776 bytes (~32 KB)` | Complex spectrum of the reversed window (`kiss_fft_cpx` = 2 × `float`) |
| `fft_freq_rhs[]` | `YIN_FFT_SIZE / 2 + 1 = 4097` | `4097 × 8 = 32,776 bytes (~32 KB)` | Complex spectrum of the lagged frame |
| `autocorr[]` | `YIN_FFT_SIZE = 8192` | `8192 × 4 = 32,768 bytes (32 KB)` | Linear convolution output used to recover the autocorrelation term `r(τ)` |
| `cum_sq[]` | `YIN_TOTAL_SAMPLES + 1 = 2649` | `2649 × 4 = 10,596 bytes (~10.3 KB)` | Prefix-sum energy table for O(1) sliding-window energy lookups during `d(τ)` reconstruction |
| `difference_scalar_ref[]` | `YIN_TAU_MAX + 1 = 601` | `601 × 4 = 2,404 bytes (~2.3 KB)` | Scalar reference for optional FFT output cross-checking; allocated regardless of whether `YIN_COMPARE_BACKENDS` is enabled |
| **YIN static total** | | **~187 KB** | Dominated by the six FFT working buffers; two KISS FFT plans are additionally heap-allocated at startup (~64 KB estimated) |

#### Display (`frontend.c` / `UI.c`)

The main framebuffer is the largest single allocation in the system.
Each region save buffer holds a copy of the UI panel so that `fb_restore_region()` can redraw without a full screen redraw.

| Allocation | Dimensions | Size | Purpose |
| :--- | :--- | :--- | :--- |
| `fb[]` (global framebuffer) | `240 × 320 px` | `76,800 × 2 = 153,600 bytes (150 KB)` | Full LT24 framebuffer written to the LCD (base UI state) |
| `oct_buf[]` | `13 × 16 px` | `208 × 2 = 416 bytes` | Saves/restores octave digit region |
| `freq_buf[]` | `63 × 16 px` | `1,008 × 2 = 2,016 bytes` | Saves/restores frequency display region |
| `conf_buf[]` | `40 × 16 px` | `640 × 2 = 1,280 bytes` | Saves/restores confidence display region |
| `no_signal_buf[]` | `55 × 12 px` | `660 × 2 = 1,320 bytes` | Saves/restores no-signal indicator region |
| `cents_buf[]` | `35 × 16 px` | `560 × 2 = 1,120 bytes` | Saves/restores cents value region |
| `circle_buf[]` | `124 × 124 px` | `15,376 × 2 = 30,752 bytes (~30 KB)` | Saves/restores tuning circle graphic region |
| `cents_bar_buf[]` | `14 × 30 px` | `420 × 2 = 840 bytes` | Saves/restores cents bars region |
| **Display static total** | | **~191.3 KB** | |

#### Notes Mapping (`notes.c`)

| Allocation | Type | Size | Notes |
| :--- | :--- | :--- | :--- |
| `notes_arr[12]` | Static `notes_t` array | `12 × 4 = 48 bytes` | Equal-temperament note lookup table |
| `target_defs[6]` | Static `target_def_t` array | `6 × 16 = 96 bytes` | One entry per guitar string: switch mask, note, octave, frequency |

#### Total Estimated RAM

| Subsystem | Approximate size |
| :--- | :--- |
| Audio circular buffer (heap) | 16 KB |
| YIN working arrays — static FFT buffers | ~187 KB |
| KISS FFT plans (heap, two plans) | ~64 KB estimated |
| LT24 framebuffer (static) | 150 KB |
| Display region save buffers (static) | 37.4 KB |
| Notes and misc (static) | < 1 KB |
| **Total** | **~455 KB** |

The estimated total of approximately **455 KB** remains well within the **1 GB** DDR allocation used by the course DE1-SoC project template. The FFT acceleration substantially increases the memory footprint relative to the original scalar baseline, but this trade-off is justified by the real-time latency improvement demonstrated during hardware testing: the difference-function stage was reduced from approximately 230 ms per frame to a level compatible with continuous FIFO servicing at 48 kHz.


## Build and Run Instructions

This repository is a source submission rather than a standalone desktop build:
there is no checked-in Makefile or generated Arm Development Studio project
metadata. Build it inside the ELEC5620M DE1-SoC C project/template used for the
board support libraries.

1. Open the DE1-SoC C project used for ELEC5620M.
2. Add these source files to the project build:
   - `main.c`
   - all files under `src/`
   - `third_party/kissfft/kiss_fft.c`
   - `third_party/kissfft/kiss_fftr.c`
3. Add include paths for `inc/`, `third_party/kissfft/`, and the DE1-SoC support-library headers.
4. Ensure the project links against the DE1-SoC support libraries used by:
   - `DE1SoC_Addresses`
   - `DE1SoC_LT24`
   - `DE1SoC_WM8731`
   - `FPGA_PIO`
   - `HPS_GPIO`
   - `HPS_I2C`
   - `Util/watchdog`
5. Link the maths library because YIN and note mapping use `sqrtf()`, `powf()`, `log2f()`, `roundf()`, `floorf()`, `cosf()`, `sinf()`, and `fabsf()`.
6. Use the course DDR RAM scatter configuration for the HPS executable.
7. Program the DE1-SoC board and run `main.c`.

Expected compiler/linker checks:

| Check | Expected result |
| :--- | :--- |
| All headers resolve | No missing include errors. |
| Maths functions link | No unresolved `sqrtf`, `powf`, `log2f`, `roundf`, or `fabsf` symbols. |
| Peripheral initialisation | Program exits if any `ERR_IS_ERROR()` status is returned. |
| Watchdog | `ResetWDT()` is called in the active loop to avoid unwanted reset. |

### Submission Checklist

The repository contains the source, headers, KISS FFT source and licence file,
MATLAB conversion script, reference PDFs, datasheets, scope screenshots, and
hardware photos used by the README. Generated build folders such as `Debug/`
and `Release/` are intentionally ignored by `.gitignore`.

## Debugging and Testing

### Debug Strategy

| Test layer | Method | Evidence to record |
| :--- | :--- | :--- |
| Buffer logic | Push, overwrite, pop, and `yinWindow()` chronological copy tests | Input array, expected output, actual output, pass/fail. |
| Offline YIN | Known sine-wave frequencies across the guitar range | Frequency estimate, CMNDF, confidence, cents error. |
| Codec path | Compare `BYPASS` and `MONITOR` modes | Scope traces and listening notes. |
| Integrated tuner | Select each string and inject known target frequencies | LT24 note, frequency, cents, LEDs, serial debug row. |
| Edge cases | No signal, weak signal, wrong string selected, multiple switches enabled | Confirm invalid state, deterministic switch priority, no stale display values. |

During hardware integration, the most important diagnostic question was whether
the audio path could continue servicing the WM8731 FIFO while YIN was running on
the same processor. For that reason, `APP_MODE_DEBUG` was extended to report
per-stage timing so that functional correctness and real-time behaviour could be
assessed together.

### Functional Test Matrix

| Test ID | Subsystem | Input/action | Expected behaviour | Actual result | Status |
| :--- | :--- | :--- | :--- | :--- | :--- |
| T1 | Circular buffer | Fill 4096 samples then push one extra | Oldest sample overwritten, size remains 4096 | Oldest sample is overwritten with fresh data, the size does not change | Complete |
| T2 | `yinWindow()` | Request 2648 samples from filled buffer | Latest 2648 samples copied oldest-first, no pointer movement | Confirmed that oldest samples are copied first, pointer was analysed through debug mode | Complete |
| T3 | Mode control | Press KEY3 repeatedly | Modes cycle `DEBUG -> BYPASS -> MONITOR -> TUNER -> DEBUG` | Cycles through all the mode indicator LEDs, system behaviour changes accordingly | Complete |
| T4 | Switch target | Enable SW9 only | Target E2, tau window around 48 kHz / 82.41 Hz | Expected behaviour is met, this switch target has been expanded for the entire note collection | Complete |
| T5 | No signal | Select a string with no input | `valid = 0`, no-signal/blank state, no false LED lock | UI stays in its initial state (blank), LEDs are not asserted | Complete |
| T6 | Correct target tone | Inject the selected string's nominal frequency | Accepted pitch, cents near 0, green centre bar | Expected behaviour is met with in-range target tests; 440 Hz evidence is retained as a codec/scope reference rather than a tuner acceptance case because `YIN_FREQ_MAX` is 350 Hz. | Complete |
| T7 | Off-target tone | Inject tone outside selected string tolerance | Candidate may appear but accepted result remains invalid | The candidate is rejected when it is too far from the selected string's target pitch. | Complete |
| T8 | Display update | Change valid frequency/cents | Only affected framebuffer regions redraw | Expected behaviour is seen, redraws are only triggered if there is a change | Complete |

### Serial Debug Output

`APP_MODE_DEBUG` prints rows in this format:

```text
[DBG] target=E2 n=1024 rms=... peak=... min=... max=... fifo=... ydrop=... cand=...Hz lag=... cmndf=... cents=... accepted=... backend=... fftok=... fallback=... cmp=... cmperr=... cmptau=... ycopy=...us yrms=...us ydiff=...us ycmnd=...us ylag=...us ytotal=...us
```

Use these values to explain the debugging process:

| Field | What it proves |
| :--- | :--- |
| `n` | Number of recent samples used for the debug RMS/peak report (`DEBUG_STATS_WINDOW = 1024`). |
| `rms`, `peak`, `min`, `max` | Input signal is present and scaled sensibly. |
| `fifo` | FIFO servicing is keeping up with audio input. |
| `ydrop` | Number of YIN frames dropped between debug prints; a non-zero count indicates the processor is not returning to the hop accumulator quickly enough to keep pace with the incoming audio. |
| `cand`, `lag`, `cmndf` | YIN found or rejected a pitch candidate for a measurable reason. |
| `cents`, `accepted` | The final tuner gate is behaving as expected. |
| `backend`, `fftok`, `fallback` | Confirms which difference-function backend was used for this frame and whether the FFT plans were available; `fallback=1` indicates the scalar path was used despite the FFT backend being enabled. |
| `cmp`, `cmperr`, `cmptau` | Cross-check results between the FFT and scalar backends; populated only when `YIN_COMPARE_BACKENDS` is enabled at compile time and useful for verifying the correctness of the FFT implementation. |
| `ycopy`, `yrms`, `ydiff`, `ycmnd`, `ylag`, `ytotal` | DSP timing is understood and can be compared against the hop interval. |

The debug output below was the key evidence that the original direct YIN implementation was not sustainable for low-string operation. It was captured before the FFT backend and harmonic rejector were introduced; the current format has since been extended with additional fields (`ydrop`, `backend`, `fftok`, `fallback`, `cmp`, `cmperr`, `cmptau`), and the legacy `settle` field is no longer emitted. The timing fields remain directly comparable.

```text
[DBG] target=A2 n=1024 rms=0.00013 peak=0.00042 min=-3541 max=2840 fifo=128 cand=110.60Hz lag=434 cmndf=0.7254 cents=9.40 accepted=0 settle=0 ycopy=20000us yrms=20000us ydiff=230000us ycmnd=20000us ylag=20000us ytotal=410000us
```

This trace shows that the difference-function stage alone required
approximately 230 ms, while the full YIN pipeline took approximately 410 ms for
one frame. At a 48 kHz sample rate, 410 ms corresponds to roughly 19,680 new
input samples arriving while the processor is occupied. The simultaneous
`fifo=128` reading indicates that the codec FIFO had already reached capacity,
showing that the processor was not returning quickly enough to service the
incoming audio stream. This debugging evidence established that the direct
time-domain YIN implementation was the dominant source of latency during
low-string analysis.

## FFT-Accelerated YIN Hybrid

The timing evidence from `APP_MODE_DEBUG` led to a revision of the original YIN
implementation. The lower strings of a standard six-string guitar are the most
demanding case for YIN because lower frequencies have longer periods, requiring
both a larger lag search and a sufficiently long analysis window. At 48 kHz,
the open low E string at approximately 82.4 Hz has a period of about 582
samples, so the lag search must extend to roughly 600 samples.

For the direct formulation, the YIN difference function is:

```text
d(tau) = sum((x[j] - x[j + tau])^2)
```

Evaluating this expression naively has time complexity `O(W * tau_max)`. With
`YIN_WINDOW_SIZE = 2048` and `tau_max ~= 600`, the low-frequency case requires:

```text
2048 x 600 = 1,228,800
```

sample-difference evaluations per frame. This explains why the direct
implementation became impractical on the target platform when combined with the
requirement for continuous FIFO servicing.

The YIN paper itself discusses FFT-based acceleration for practical frame-based
estimation. The final design response was therefore not to replace YIN with a
plain spectral peak detector, but to retain the YIN pitch-selection stages
whilst accelerating the most expensive internal calculation. Expanding the
difference function gives:

```text
d(tau) = sum(x[j]^2) + sum(x[j + tau]^2) - 2r(tau)
```

where

```text
r(tau) = sum(x[j]x[j + tau])
```

is the autocorrelation term. This term can be recovered efficiently for all
lags using:

```text
r(tau) = IFFT(|FFT(x)|^2)
```

Accordingly, the FFT was adopted only to accelerate the
autocorrelation-related work within the difference-function stage. CMNDF,
thresholding, parabolic interpolation, and smoothing all remained part of the
YIN pipeline. This preserved the method's robustness for monophonic pitch
detection whilst addressing the latency exposed during hardware debugging.

Given the scope and timescale of the project, the FFT stage was implemented
using the lightweight third-party KISS FFT library. This reduced integration
overhead within the existing Arm Development Studio build, whilst allowing
the project work to remain focused on the YIN-specific signal-processing
stages and the real-time embedded behaviour of the tuner. The upstream source
repository is available at https://github.com/mborgerding/kissfft.

## Hardware Testing Evidence

### Test Setup

| Item | Setup |
| :--- | :--- |
| Signal source | Wave generator or guitar into WM8731 line input. |
| Measurement output | Oscilloscope on codec output or software monitor output. |
| Board controls | KEY3 for mode, SW9-SW4 for string selection. |
| Visual output | LT24 LCD and red LEDs. |
| Debug output | Serial console from `APP_MODE_DEBUG`. |

### Scope and Waveform Screenshots

The following debug assets are included at the same paths used on the `main` branch:

| Evidence | Path | Purpose | Observation/action |
| :--- | :--- | :--- | :--- |
| 300 Hz output trace | `scope-screenshots/300Hz.png` | Hardware output check at 300 Hz | Used during debugging of amplitude modulation and FIFO servicing. |
| 440 Hz output trace | `scope-screenshots/440Hz.png` | A4 reference output/capture check | Confirms codec and scope behaviour with a known reference tone. |
| 600 Hz output trace | `scope-screenshots/600Hz.png` | Higher-frequency output check | Checks whether distortion changes with frequency. |
| 880 Hz output trace | `scope-screenshots/880Hz.png` | Upper reference output check | Checks harmonic/reference behaviour. |
| Wavegen 440 Hz input | `scope-screenshots/wavegen_output_440Hz.png` | Signal-generator baseline | Confirms source signal before board processing. |

Rendered evidence images:

![300 Hz oscilloscope output](scope-screenshots/300Hz.png)
![440 Hz oscilloscope output](scope-screenshots/440Hz.png)
![600 Hz oscilloscope output](scope-screenshots/600Hz.png)
![880 Hz oscilloscope output](scope-screenshots/880Hz.png)
![440 Hz wave generator output](scope-screenshots/wavegen_output_440Hz.png)

### Hardware Test Videos and Screenshots

Below is a video of our tuner running in debug mode to show the debug outputs when using `APP_MODE_DEBUG`.

[![Watch the demo](https://img.youtube.com/vi/82ZFSQ5l3ug/0.jpg)](https://www.youtube.com/watch?v=82ZFSQ5l3ug)

Below are images and a video of the hardware setup for testing and the tuner successfully working. As seen in the images a GE-7 EQ guitar pedal was also introduced to ensure our tuner and the guitar was correctly impedance matched, with a little bit of EQ added to improve the signal to noise ratio in the guitar frequencies we were attempting to detect, giving the YIN algorithm the best chance of success.

![Hardware tuner setup 1](tuner_images/IMG_2164.JPEG)
![Hardware tuner setup 2](tuner_images/IMG_2165.JPEG)
![Hardware tuner setup 3](tuner_images/IMG_2166.JPEG)
![Hardware tuner setup 4](tuner_images/IMG_2167.JPEG)

[![Watch the demo](https://img.youtube.com/vi/Uwq7MkjzwqM/0.jpg)](https://www.youtube.com/watch?v=Uwq7MkjzwqM)



### Hardware Results Table

| Test | Expected result | Actual result | Debug conclusion | Code change or decision |
| :--- | :--- | :--- | :--- | :--- |
| Wave generator direct output | Clean reference sine wave | A clean 440 Hz sine wave is observed on the source/output path | Establishes baseline source quality; this is a codec/scope reference rather than an open-string tuner target | Use as comparison for board output. |
| Codec analogue bypass | Clean audible/scope output | Distortion in the waveforms from the CODEC DAC | Separate analogue path from software path | Added `APP_MODE_BYPASS`. |
| Software monitor mode | ADC-to-DAC output follows input | FIFO did not drain quickly enough during early testing | Reveals FIFO/sample handling issues independently of YIN | Added `APP_MODE_MONITOR` and sample scaling. |
| Debug mode with YIN | Serial output shows stable RMS, CMNDF, and candidate lag | Expected result achieved | Confirms DSP has usable data | Added diagnostics and selected-string acceptance gates. |
| FFT-accelerated YIN integration | Difference-function cost reduced without changing the YIN pitch-selection stages | Decrease in latency throughout the system | Confirms that FFT can increase YIN performance | Integrated lightweight third-party KISS FFT backend. |
| Full tuner mode | LCD note and cents respond to selected string | Expected result achieved | Confirms end-to-end integration | Use `peripheral_update()` only in tuner mode. |


## Known Limitations and Future Work

| Limitation | Impact | Future improvement |
| :--- | :--- | :--- |
| Remaining real-time headroom is limited by single-core FIFO servicing and display work | Could still constrain responsiveness under heavier processing loads | Use DMA, further optimise the audio path, or migrate to a more aggressively optimised FFT backend if required |
| Portable KISS FFT backend still runs as generic HPS software | It reduces the YIN difference-function complexity, but does not fully exploit the Cortex-A9 NEON SIMD unit or the FPGA fabric's DSP blocks | Replace the generic FFT calls with a NEON-optimised HPS backend or a hardware FFT/autocorrelation accelerator in the FPGA fabric |
| YIN algorithm struggles with low frequencies | Low-frequency strings need longer periods, larger lag windows, and more processing headroom, which can reduce confidence | Tune low-string windows, CMNDF thresholds, and harmonic rejection; use a hardware-accelerated backend to make larger windows practical if needed |
| Harmonics detected | Strong harmonics can dominate the CMNDF and cause YIN to accept a harmonic rather than the fundamental | Refine the target-aware harmonic filters and validate them across real guitar pickups, not only signal-generator tones |
| DAC causing distortion | Limited the guitar tuner and made adding effects impossible | Use a standalone DAC or characterise and replace the codec output path |

### Hardware-Accelerated FFT Backend

The DE1-SoC HPS processor does include DSP-oriented hardware support. The
Cyclone V Cortex-A9 cores include the ARM NEON SIMD media processing engine and
VFPv3 floating-point support, which can accelerate audio processing loops and
FFT kernels when the code is compiled with the correct Cortex-A9/NEON floating
point options. The FPGA fabric also contains DSP blocks, giving a second path
for a more substantial hardware acceleration stage.

A future version should keep the current YIN pipeline and replace only the
generic FFT implementation used by `computeDifferenceFunctionFFT()`. The rest
of the tuner should continue to receive the same `difference[]`, `cmndf[]`, and
`PitchResult` outputs, so the UI, target-string gating, debug output, and
acceptance logic remain stable while the backend changes.:

| Step | Work required | Validation |
| :--- | :--- | :--- |
| Add an FFT backend interface | Wrap `yinPrepareBackend()`, the forward real FFT, inverse real FFT, and spectrum multiply behind a small backend API. Keep KISS FFT as the portable reference backend. | Existing `YIN_COMPARE_BACKENDS` checks should still compare the selected backend against the scalar difference function. |
| Add a NEON-optimised HPS backend | Build with Cortex-A9 NEON/VFP flags such as `-mcpu=cortex-a9`, `-mfpu=neon-vfpv3`, and the project's hard-float ABI. Replace the KISS FFT calls with a NEON-aware FFT library or hand-vectorised NEON intrinsics for the hot loops. | Compare `d[tau]`, CMNDF minima, detected frequency, and `ydiff` timing against the KISS FFT backend over the six open-string frequencies. |
| Add an FPGA FFT/autocorrelation accelerator | Instantiate an Intel FFT IP core or a custom fixed-point autocorrelation pipeline in the Cyclone V fabric. Move sample windows from HPS DDR to the FPGA using DMA or a streaming HPS-FPGA bridge, then return either the autocorrelation vector or the reconstructed `difference[]` array. | Check fixed-point scaling against the KISS/scalar reference and confirm that FIFO servicing continues while the accelerator runs. |
| Preserve runtime diagnostics | Extend `YinDiagnostics` so `backend` can distinguish `scalar`, `kissfft`, `neon`, and `fpga`, and add accelerator transfer/compute timing fields. | `APP_MODE_DEBUG` should show lower `ydiff` and `ytotal` values without increasing `ydrop` or breaking pitch acceptance. |

This approach avoids replacing the proven YIN decision stages with a plain
spectral peak detector. The hardware work is limited to the expensive
FFT/autocorrelation stage, where the current implementation already has a clear
software boundary and measurable timing evidence.

## References

| Reference | Repository path |
| :--- | :--- |
| YIN paper: de Cheveigne and Kawahara, "YIN, a fundamental frequency estimator for speech and music", JASA, 2002 | `references/2002_JASA_YIN.pdf` |
| KISS FFT source library by Mark Borgerding | `third_party/kissfft/` and https://github.com/mborgerding/kissfft |
| Circular buffer animation used to explain head/tail wraparound | `references/Circular_Buffer_Animation.gif` |
| DE1-SoC computer system manual | `datasheets/DE1-SoC Computer System with ARM Cortex-A9.pdf` |
| Cyclone V HPS technical reference | `datasheets/Cyclone V HPS Technical Reference Manual - cv_5v4-1.3.pdf` |
| WM8731 audio codec datasheet | `datasheets/WM8731 Audio Codec Datasheet.pdf` |
| LT24 user manual | `datasheets/LT24 User Manual.pdf` |
| ILI9341 LCD driver datasheet | `datasheets/ILI9341 LCD Driver Datasheet.pdf` |
| Project specification | `specification.md` |
