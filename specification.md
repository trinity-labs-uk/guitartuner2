# ELEC5620M Mini-Project: Guitar Tuner System Specification

## 1. Pipeline Overview

```text
WM8731 ADC
    │
    ▼ (24-bit samples, stereo, 48 kHz)
ADC FIFO drain
    │ (Left channel only; mono conversion)
    ▼
Circular Buffer  [Harry B]
    │ yinWindow() method; non-destructive snapshot of latest N samples
    ▼
YIN Window Extraction  [Harry C]
    │
    ▼
YIN Pitch Detection  [Harry C]
    │ PitchResult struct (frequency_hz, valid, confidence)
    ▼
Note Mapping & Cents Error  [Rahul]
    │
    ▼
LCD Tuner Display  [Rahul]
```

## 2. Work Allocation

### Harry B: Audio Input and Circular Buffer

**Responsibility**: The audio front-end; everything from codec initialisation through to the write-side of the circular buffer.

| Task | Detail |
| :--- | :--- |
| WM8731 initialisation | Configure for line-in capture at a 48 kHz sample rate; confirm hardware is clocking correctly. |
| ADC FIFO drain | Both channels must be drained every loop iteration to prevent hardware overruns. |
| Mono conversion | Discard the right channel; use only the left channel for the signal chain. |
| Circular buffer | Implement `circ_buf_t` in `buffer.h` and `buffer.c`. |
| Buffer sizing | Must be $\ge 4096$ samples to accommodate the maximum YIN window requirements. |
| Non-destructive read API | Implement `yinWindow(buf, dest, count)`; this must copy the latest `count` samples without advancing the read pointer. |
| Overrun policy | Upon a full buffer, overwrite the oldest sample (drop tail); the capture loop must never stall waiting for processing. |

**Deliverable**: A stable, continuously running audio capture module with a circular buffer that maintains the latest 4096 samples and reliably exposes the `yinWindow` interface.

---

### Harry C: YIN Window Extraction and Pitch Detection

**Responsibility**: The DSP pipeline; everything from extracting a processing window through to calculating a validated pitch estimate.

| Task | Detail |
| :--- | :--- |
| Window extraction | Call `yinWindow()` to copy the latest $W + \tau_{max}$ samples into a local processing array. |
| YIN difference function | Implement $d(\tau) = \sum_{j=0}^{W-1} (x[j] - x[j+\tau])^2$. |
| CMNDF calculation | Compute the cumulative mean normalised difference function. |
| Threshold search | Identify the first $\tau$ where CMNDF($\tau$) drops below the threshold; refine this estimate using parabolic interpolation. |
| Frequency conversion | Calculate $f = f_s / \tau_{best}$. |
| Sanity checking | Reject the block if no threshold crossing is found or if the resulting frequency sits outside the standard guitar range. |
| Pitch smoothing | Apply an optional median filter over the last 3 to 5 estimates to mitigate display jitter. |
| Output formulation | Populate and return the `PitchResult` struct. |

**Deliverable**: `yin.h` and `yin.c` implementing the complete YIN pipeline; `pitch_result.h` defining the module output interface.

---

### Rahul: Note Mapping and LCD Tuner Display

**Responsibility**: The front-end display; everything from interpreting a `PitchResult` through to driving the LCD hardware.

| Task | Detail |
| :--- | :--- |
| Note mapping | Map the provided `frequency_hz` to the nearest equal-temperament note, assuming A4 = 440 Hz. |
| Cents error calculation | Compute deviation using $\text{cents} = 1200 \times \log_2(f_{measured} / f_{target})$. |
| LCD initialisation | Bring up the ILI9341 driver. |
| Tuner UI implementation | Render the note name, a tuning needle or bar, an in-tune indicator, and a distinct no-signal state. |
| Display refresh | Rate-limit screen updates; SPI writes are blocking and will starve the audio capture loop if called too frequently. |

**Deliverable**: `inc/frontend.h` and `src/frontend.c` which consume a `PitchResult` and render the user interface.

---

## 3. Audio Parameters

| Parameter | Value | Notes |
| :--- | :--- | :--- |
| Codec | WM8731 | |
| Sample rate | 48,000 Hz | Standard WM8731 USB mode default. |
| Sample depth | 24-bit audio inside a 32-bit signed integer | Only the upper 24 bits contain valid data. |
| Channels | Stereo capture | Left channel is used for processing; right channel is drained to clear the FIFO and then discarded. |
| Buffer type | `circ_buf_t` (signed integer elements) | |
| Buffer size | 4096 samples | Yields approximately 85 ms of audio history. |

---

## 4. Buffer Interface Contract

Harry B is required to expose the following API; Harry C's DSP module depends strictly on this contract.

```c
// Existing API (buffer.h)
circ_buf_t *createBuffer(int length);
void        destroyBuffer(circ_buf_t *self);
void        push(circ_buf_t *self, signed int value);
signed int  pop(circ_buf_t *self);
int         getSize(circ_buf_t *self);
bool        isEmpty(circ_buf_t *self);
bool        isFull(circ_buf_t *self);

// Required addition: non-destructive window snapshot.
// Copies the `count` most-recent samples into `dest` (oldest first).
// Returns the number of samples actually copied; this may be < count 
// if the buffer has not yet filled.
int yinWindow(circ_buf_t *self, signed int *dest, int count);
```

**Overrun policy change**: When the buffer is full and a new sample arrives, the oldest sample must be overwritten. This design keeps the capture loop running continuously and guarantees that `yinWindow` always returns the most recent acoustic data.

---

## 5. YIN Parameters

| Parameter | Value | Rationale |
| :--- | :--- | :--- |
| Window size ($W$) | 2048 samples | ~42 ms at 48 kHz; provides sufficient data to cover multiple periods of a low E string. |
| Max lag ($\tau_{max}$) | 600 samples | $f_{min}$ = 48000 / 600 = 80 Hz; comfortably below low E (82.4 Hz). |
| Min lag ($\tau_{min}$) | 130 samples | Restricts the search to the practical guitar range used by the selected-string tuner path. |
| Total samples required | $W + \tau_{max} = 2648$ | The 4096-sample buffer provides ample margin. |
| FFT size | 4096 samples | Smallest power of two $\ge W + \tau_{max}$, avoiding circular aliasing in the autocorrelation path. |
| CMNDF threshold | 0.10 | Standard baseline for YIN; this will require experimental tuning. |
| Refinement | Parabolic interpolation | Essential for sub-sample lag accuracy and precise cents calculation. |
| Hop size | 512 samples | ~10.7 ms update interval; provides a ~4$\times$ overlap for smooth tracking. |
| Smoothing | Median of last 3 valid estimates | Optional; highly recommended to reduce display jitter. |

For the FFT-accelerated variant, the FFT is used only to accelerate the
difference-function stage through autocorrelation. CMNDF calculation, threshold
selection, parabolic interpolation, and all later pitch-selection logic remain
part of the YIN pipeline.

To keep the project focused on the YIN detector and its embedded integration,
the FFT stage is intended to use a lightweight third-party FFT implementation
rather than a custom FFT written within the project. This reduces integration
and verification effort whilst preserving control over the YIN-specific
processing stages.

**Reference Guitar Frequencies**:

| String | Note | Frequency |
| :--- | :--- | :--- |
| 6 | E2 | 82.4 Hz |
| 5 | A2 | 110.0 Hz |
| 4 | D3 | 146.8 Hz |
| 3 | G3 | 196.0 Hz |
| 2 | B3 | 246.9 Hz |
| 1 | E4 | 329.6 Hz |

---

## 6. Pitch Result Interface

Defined in `pitch_result.h`; this acts as the explicit boundary between the DSP pipeline and the UI.

```c
typedef struct {
    float frequency_hz;   // Detected fundamental frequency
    int   valid;          // 1 = reliable estimate; 0 = rejected or no signal
    float confidence;     // Calculated as 1.0 - CMNDF(tau_best); higher is better
} PitchResult;
```

Rahul's module consumes `PitchResult`. Note mapping and cents deviation calculations belong exclusively in Rahul's domain to maintain strict separation of concerns.

---

## 7. Integration Milestones

| Milestone | Owner | Description |
| :--- | :--- | :--- |
| **M1** | Harry B | Audio capture stable; line-in drains correctly, buffer holds 4096 samples, and `yinWindow` is verified. |
| **M2** | Harry C | YIN verified offline against known synthetic sine waves. |
| **M3** | Harry C | YIN integrated with the live buffer; `yinWindow` feeds real guitar input into the DSP pipeline. |
| **M4** | Harry C & Rahul | Interface frozen; `PitchResult` struct definition locked in. |
| **M5** | Rahul | Basic LCD output functional; displaying raw frequency and valid/no-signal states. |
| **M6** | All | Full integration; live audio drives the codec, populates the buffer, passes through YIN, and updates the LCD accurately. |

---

## 8. Known Issues and Mitigations

| Risk | Owner | Mitigation |
| :--- | :--- | :--- |
| Buffer too small for low E | Harry B | Enforce a size of 4096; ensure `yinWindow` returns exactly 2648 samples upon request. |
| FIFO overrun during YIN computation | Harry B | The audio loop must drain the FIFO on every iteration, independently of the DSP execution state. |
| YIN window too short | Harry C| $W=2048$ provides adequate margin; this must be explicitly validated using an 82 Hz test tone. |
| Unstable low-signal tracking | Harry C | Implement strict confidence thresholds; if the signal is poor, gracefully fail by outputting `valid=0`. |
| Display refresh starving audio | Rahul | Rate-limit LCD writes heavily; UI updates must never block the primary capture loop. |
