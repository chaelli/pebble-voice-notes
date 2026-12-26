#include "resample.h"

#define TAPS 63
#define HISTORY (TAPS - 1)

// Hamming-windowed sinc in Q15, 3.5 kHz cutoff at 16 kHz.
static const int16_t s_taps[TAPS] = {
    -26, -11, 27, 27, -25, -51, 13, 83, 20, -113, -82,
    125, 174, -94, -283, 0, 385, 174, -438, -430, 392, 756,
    -186, -1118, -259, 1475, 1093, -1777, -2833, 1979, 10216, 14342, 10216,
    1979, -2833, -1777, 1093, 1475, -259, -1118, -186, 756, 392, -430,
    -438, 174, 385, 0, -283, -94, 174, 125, -82, -113, 20,
    83, 13, -51, -25, 27, 27, -11, -26};

static int16_t s_window[HISTORY + 320];

void resample_reset(void) { memset(s_window, 0, sizeof(s_window)); }

void resample_to_8k(const int16_t *samples, size_t sample_count, int16_t *out) {
  memcpy(s_window + HISTORY, samples, sample_count * sizeof(int16_t));
  for (size_t i = 0; i < sample_count; i += 2) {
    int32_t sum = 0;
    for (int tap = 0; tap < TAPS; tap++) sum += s_taps[tap] * s_window[i + tap];
    sum >>= 15;
    if (sum > INT16_MAX) sum = INT16_MAX;
    if (sum < INT16_MIN) sum = INT16_MIN;
    out[i / 2] = sum;
  }
  memmove(s_window, s_window + sample_count, HISTORY * sizeof(int16_t));
}
