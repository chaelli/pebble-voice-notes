#pragma once
#include <stddef.h>
#include <stdint.h>
/* Only used to skip non-matching records quickly: any hash of the key works. */
static inline uint8_t pbl_crc8_reversed(uint8_t crc, const void *data, size_t length) {
  const uint8_t *bytes = data;
  for (size_t i = 0; i < length; i++) crc = (uint8_t)(crc * 31 + bytes[i]);
  return crc;
}
