// The index of the stored notes, shared by the app and the background worker,
// which include different SDK headers. notes.h describes the whole format.
#pragma once

#include <stdint.h>

#define NOTES_INDEX_KEY 0
// As many as fit in one persist value.
#define NOTES_MAX 10

typedef enum {
  NoteRecording,
  // Waiting for delivery.
  NoteComplete,
  // Delivered or given up by the user. Its audio is being deleted from the end,
  // and length is what is left.
  NoteDeleting,
  // The transcript had no words, or the service cannot read the audio. Only
  // the user can do something about these, so nothing syncs for their sake.
  NoteEmpty,
  NoteRejected,
} NoteState;

typedef struct {
  // Milliseconds since 1970 at the start of the recording. Not a counter,
  // because uninstalling the app deletes its storage.
  uint64_t id;
  uint32_t recorded_at;
  // Audio bytes. length and crc are valid only once the recording has ended.
  uint32_t length;
  // CRC-32 (IEEE) of the audio bytes.
  uint32_t crc;
  uint16_t sample_rate;
  uint8_t slot;
  uint8_t state;
} Note;
