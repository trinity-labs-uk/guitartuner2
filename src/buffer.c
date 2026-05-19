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
 * Created by: Harry Brenton and Harry Carless
 *
*/

#include "buffer.h"

#include <stdlib.h>
#include <string.h>

//Dynamically allocate and initialise a new circular buffer
// - Returns NULL if either allocation fails; cleans up the struct if the
//   data buffer allocation fails.
circ_buf_t *createBuffer(int length) {
	circ_buf_t *circ_buf = malloc(sizeof(circ_buf_t));
	if (circ_buf == NULL) {
		return NULL;
	}

	//Allocate the data storage array
	circ_buf->buffer = malloc(length * sizeof(signed int));
	if (circ_buf->buffer == NULL) {
		free(circ_buf);
		return NULL;
	}

	//Initialise to empty state
	circ_buf->full = false;
	circ_buf->head = 0;
	circ_buf->tail = 0;
	circ_buf->max_size = length;
	return circ_buf;
}

//Free a buffer previously created by createBuffer
void destroyBuffer(circ_buf_t *self) {
	if (self) {
		if (self->buffer) {
			free(self->buffer);
		}
		free(self);
	}
}

//Push one sample, overwriting the oldest entry if the buffer is full
void push(circ_buf_t *self, signed int value) {
	//If full, discard the oldest sample by advancing the tail so new audio
	//always overwrites stale data rather than being dropped.
	if (isFull(self)) {
		self->tail = (self->tail + 1) % self->max_size;
	}

	//Write the sample and advance the head
	self->buffer[self->head] = value;
	self->head = (self->head + 1) % self->max_size;

	//The buffer is full whenever head has wrapped round to meet tail
	self->full = (self->head == self->tail);
}

//Pop and return the oldest sample; returns 0 if the buffer is empty
signed int pop(circ_buf_t *self) {
	if (isEmpty(self)) {
		return 0;
	}

	//Read from the tail and advance
	signed int value = self->buffer[self->tail];
	self->tail = (self->tail + 1) % self->max_size;
	self->full = false;
	return value;
}

//Return the number of samples currently held in the buffer
int getSize(circ_buf_t *self) {
	if (self->full) {
		return self->max_size;
	}
	return (self->head - self->tail + self->max_size) % self->max_size;
}

//Return true if the buffer holds no samples
bool isEmpty(circ_buf_t *self) {
	return (self->head == self->tail) && !self->full;
}

//Return true if the buffer is at full capacity
bool isFull(circ_buf_t *self) {
	return self->full;
}

//Push up to count samples from values; stops early if the buffer fills
void pushSamples(circ_buf_t *self, signed int *values, int count) {
	for (int i = 0; i < count; i++) {
		if (self->full) {
			break;
		}
		push(self, values[i]);
	}
}

//Pop up to max_count samples into buffer; returns the number actually copied
int pullSamples(circ_buf_t *self, signed int *buffer, int max_count) {
	int pulled = 0;
	for (int i = 0; i < max_count; i++) {
		if (isEmpty(self)) {
			break;
		}
		buffer[i] = pop(self);
		pulled++;
	}
	return pulled;
}

//Non-destructive snapshot of the most recent count samples (oldest first)
// - Does not advance any pointers; safe to call concurrently with push.
// - Returns the number of samples copied, which may be less than count
//   if the buffer does not yet hold sufficient data.
int yinWindow(circ_buf_t *self, signed int *dest, int count) {
	//Clamp the request to however many samples the buffer currently holds
	int available = getSize(self);
	if (count > available) {
		count = available;
	}

	//Locate the oldest sample of the requested window.
	//head points one past the most recent write, so stepping back by
	//count positions (with wrap-around) gives the window start index.
	int start = (self->head - count + self->max_size) % self->max_size;

	//Copy the window in chronological order using at most two memcpy calls.
	//If the window is contiguous this is a single copy; if it wraps the ring
	//boundary the tail segment is copied first, then the head segment.
	int first_chunk = self->max_size - start;
	if (first_chunk > count) {
		first_chunk = count;
	}
	memcpy(dest, &self->buffer[start], first_chunk * sizeof(signed int));

	int remaining = count - first_chunk;
	if (remaining > 0) {
		memcpy(dest + first_chunk, self->buffer, remaining * sizeof(signed int));
	}

	return count;
}
