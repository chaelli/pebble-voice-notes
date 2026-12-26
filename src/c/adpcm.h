#pragma once

#include <pebble.h>

typedef struct {
  int16_t predictor;
  int8_t index;
} AdpcmState;

// IMA ADPCM, two samples per byte, first sample in the low nibble. sample_count
// must be even.
void adpcm_encode(AdpcmState *state, const int16_t *samples, size_t sample_count, uint8_t *out);
