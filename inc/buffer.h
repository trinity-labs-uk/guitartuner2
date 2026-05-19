/*
 * Circular Audio Sample Buffer
 * -----------------------------
 * Description:
 *
 * Lock-free circular buffer for streaming audio samples from the WM8731
 * codec FIFO to the YIN pitch detection pipeline.
 *
 * Single-sample push and pop are provided for the main audio loop.
 * yinWindow provides a non-destructive snapshot of the most recent N
 * samples so YIN can analyse a frame without consuming buffered data.
 * When the buffer is full, push silently overwrites the oldest sample
 * to ensure continuous capture of fresh audio.
 *
 * Created by: Harry Brenton
 *
*/

#ifndef BUFFER_H_
#define BUFFER_H_

#include <stdbool.h>

// Circular buffer state and storage pointer.
typedef struct circ_buf_t {
    bool full;          // True when head has wrapped round to meet tail
    int max_size;       // Allocated capacity in samples
    signed int *buffer; // Dynamically allocated sample storage
    int head;           // Write index (points to next empty slot)
    int tail;           // Read index (points to oldest unread sample)
} circ_buf_t;

//Dynamically allocate and initialise a new circular buffer
// - Returns NULL if allocation fails.
circ_buf_t *createBuffer(int length);

//Free a buffer previously created by createBuffer
void destroyBuffer(circ_buf_t *self);

//Push one sample, overwriting the oldest entry if the buffer is full
void push(circ_buf_t *self, signed int value);

//Pop and return the oldest sample; returns 0 if the buffer is empty
signed int pop(circ_buf_t *self);

//Return the number of samples currently held in the buffer
int getSize(circ_buf_t *self);

//Return true if the buffer holds no samples
bool isEmpty(circ_buf_t *self);

//Return true if the buffer is at full capacity
bool isFull(circ_buf_t *self);

//Push up to count samples from values; stops early if the buffer fills
void pushSamples(circ_buf_t *self, signed int *values, int count);

//Pop up to max_count samples into buffer; returns the number actually copied
int pullSamples(circ_buf_t *self, signed int *buffer, int max_count);

//Non-destructive snapshot of the most recent count samples (oldest first)
// - Does not advance any pointers; safe to call concurrently with push.
// - Returns the number of samples copied, which may be less than count
//   if the buffer does not yet hold sufficient data.
int yinWindow(circ_buf_t *self, signed int *dest, int count);

#endif /* BUFFER_H_ */
