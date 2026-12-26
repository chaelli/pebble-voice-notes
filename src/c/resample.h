#pragma once

#include <pebble.h>

// Low-pass filters 16 kHz audio at 3.5 kHz and keeps every second sample.
// sample_count must be even and at most 320. State carries across calls.
void resample_to_8k(const int16_t *samples, size_t sample_count, int16_t *out);
void resample_reset(void);
