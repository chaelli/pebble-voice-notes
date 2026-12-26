// Runs notes.c on top of the firmware's own settings file code, with an
// in-memory file system. It covers what the emulator cannot do repeatably: the
// exact storage limit, a flash that fills up before it, and a restart at every
// point of a note.
#include <assert.h>
#include <errno.h>
#include <stdlib.h>

#include <pbl/settings/settings.h>

#include "../src/c/crc32.h"
#include "../src/c/notes.h"

#define MAX_SIZE (1024 * 1024)

// In-memory NOR flash file system.

typedef struct {
  uint8_t *data;
  int size;
  int position;
  bool replacement;
} Handle;

static struct {
  uint8_t *data;
  int size;
} s_stored;

static bool s_flash_full;

int pbl_fs_open(struct pbl_fs_file *file, const char *name, int flags) {
  if ((flags & PBL_FS_O_REPLACE) && s_flash_full) return -ENOSPC;
  Handle *handle = calloc(1, sizeof(*handle));
  if (flags & PBL_FS_O_REPLACE) {
    handle->replacement = true;
  } else {
    handle->data = s_stored.data;
    handle->size = s_stored.size;
  }
  file->filep = handle;
  return 0;
}

int pbl_fs_close(struct pbl_fs_file *file) {
  Handle *handle = file->filep;
  if (handle->replacement) free(s_stored.data);
  s_stored.data = handle->data;
  s_stored.size = handle->size;
  free(handle);
  return 0;
}

int pbl_fs_discard(struct pbl_fs_file *file) { abort(); }
int pbl_fs_unlink(const char *name) { abort(); }

int pbl_fs_truncate(struct pbl_fs_file *file, int size) {
  Handle *handle = file->filep;
  handle->data = malloc(size);
  memset(handle->data, 0xff, size);
  handle->size = size;
  return 0;
}

int pbl_fs_size(struct pbl_fs_file *file) { return ((Handle *)file->filep)->size; }

int pbl_fs_seek(struct pbl_fs_file *file, int offset, int whence) {
  ((Handle *)file->filep)->position = offset;
  return offset;
}

int pbl_fs_read(struct pbl_fs_file *file, void *data, int length) {
  Handle *handle = file->filep;
  if (handle->position + length > handle->size) return -ERANGE;
  memcpy(data, handle->data + handle->position, length);
  handle->position += length;
  return length;
}

int pbl_fs_write(struct pbl_fs_file *file, const void *data, int length) {
  Handle *handle = file->filep;
  if (handle->position + length > handle->size) return -ERANGE;
  for (int i = 0; i < length; i++) handle->data[handle->position++] &= ((const uint8_t *)data)[i];
  return length;
}

// pfs_sector_optimal_size() of PebbleOS subsys/fs/pfs/pfs.c for the persist
// file name, "ps" and 32 hex characters.
int pbl_fs_pfs_optimal_size(const char *path, int min_size) {
  const int overhead = 16 + 32 + 34;
  const int payload = 4096 - 28;
  const int pages = (min_size + overhead + payload - 1) / payload;
  return pages * payload - overhead;
}

// The persist service of PebbleOS, on one growable settings file.

static struct pbl_settings_file s_file;
// The storage file cannot be opened: the firmware's persist service then fails
// every read with E_INTERNAL.
static bool s_unreadable;
static int s_refused_writes;

static void prv_open(void) {
  const int result = pbl_settings_open_growable(&s_file, "/ps", MAX_SIZE, 4096);
  assert(result == 0);
}

size_t persist_get_max_size(void) { return MAX_SIZE; }

bool persist_exists(const uint32_t key) {
  // As in the firmware, an unreadable file looks like an empty one here.
  if (s_unreadable) return false;
  return pbl_settings_exists(&s_file, &key, sizeof(key));
}

int persist_read_data(const uint32_t key, void *buffer, const size_t size) {
  if (s_unreadable) return E_INTERNAL;
  const size_t length = pbl_settings_get_len(&s_file, &key, sizeof(key));
  if (!length) return E_DOES_NOT_EXIST;
  const size_t wanted = size < length ? size : length;
  assert(pbl_settings_get(&s_file, &key, sizeof(key), buffer, wanted) == 0);
  return wanted;
}

int persist_write_data(const uint32_t key, const void *data, const size_t size) {
  const int result = pbl_settings_set(&s_file, &key, sizeof(key), data, size);
  if (result == -ENOSPC) {
    s_refused_writes++;
    return E_OUT_OF_STORAGE;
  }
  assert(result == 0);
  return size;
}

status_t persist_delete(const uint32_t key) {
  if (!persist_exists(key)) return E_DOES_NOT_EXIST;
  assert(pbl_settings_delete(&s_file, &key, sizeof(key)) == 0);
  return 1;
}

// Scenarios.

static void restart(void) {
  pbl_settings_close(&s_file);
  prv_open();
  assert(notes_load() >= 0);
}

static void wipe(void) {
  pbl_settings_close(&s_file);
  free(s_stored.data);
  s_stored.data = NULL;
  s_stored.size = 0;
  prv_open();
  assert(notes_load() == S_SUCCESS);
}

static int read_index(Note *notes) {
  const int size = persist_read_data(0, notes, NOTES_MAX * sizeof(Note));
  return size < 0 ? 0 : size / (int)sizeof(Note);
}

// The stored audio must be the first length bytes of the pattern of its seed.
static void check_audio(const Note *note, uint8_t seed) {
  uint32_t offset = 0;
  uint32_t crc = 0;
  uint8_t chunk[NOTE_CHUNK_SIZE];
  for (int i = 0; offset < note->length; i++) {
    const int size = persist_read_data(NOTE_AUDIO_KEY(note->slot, i), chunk, sizeof(chunk));
    assert(size > 0);
    for (int byte = 0; byte < size; byte++, offset++) {
      assert(chunk[byte] == (uint8_t)(offset * 7 + seed));
    }
    crc = crc32_update(crc, chunk, size);
  }
  assert(offset == note->length && crc == note->crc && note->state == NoteComplete);
}

// Appends the pattern from offset in frames of 80 bytes, as the app does, until
// length or a failure.
static status_t append_from(uint8_t seed, uint32_t offset, uint32_t length) {
  while (offset < length) {
    uint8_t frame[80];
    const size_t size = length - offset < sizeof(frame) ? length - offset : sizeof(frame);
    for (size_t i = 0; i < size; i++) frame[i] = (offset + i) * 7 + seed;
    const status_t status = notes_append(frame, size);
    if (status < 0) return status;
    offset += size;
  }
  return S_SUCCESS;
}

static status_t append(uint8_t seed, uint32_t length) { return append_from(seed, 0, length); }

static void test_restart_during_a_note(void) {
  wipe();
  Note saved;
  assert(notes_begin(1000, 1) >= 0 && append(1, 5000) == S_SUCCESS);
  assert(notes_finish(&saved) == S_SUCCESS && saved.length == 5000);

  const uint32_t lengths[] = {0, 255, 256, 257, 100000};
  for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
    const int before = notes_count();
    assert(notes_begin(2000 + i, 2) >= 0 && append(2 + i, lengths[i]) == S_SUCCESS);
    assert(notes_count() == before);
    restart();
    const uint32_t kept = lengths[i] / NOTE_CHUNK_SIZE * NOTE_CHUNK_SIZE;
    assert(notes_count() == before + (kept > 0));
    Note notes[NOTES_MAX];
    const int count = read_index(notes);
    check_audio(&notes[0], 1);
    if (!kept) continue;
    assert(notes[count - 1].length == kept && notes[count - 1].id == (2000 + i) * 1000ULL + 2);
    check_audio(&notes[count - 1], 2 + i);
  }
}

static void delete_all_steps(void) {
  int result;
  while ((result = notes_delete_step()) > 0) {
  }
  assert(result == 0);
}

// Fills the storage with notes of 100 seconds.
static void test_storage_limit(void) {
  wipe();
  s_refused_writes = 0;
  Note saved;
  int notes_made = 0;
  status_t status = S_SUCCESS;
  while (notes_has_room()) {
    assert(notes_begin(3000 + notes_made, 0) >= 0);
    status = append(notes_made, 400000);
    assert(notes_finish(&saved) == S_SUCCESS);
    notes_made++;
  }
  assert(status == E_OUT_OF_STORAGE && saved.length > 0 && saved.length < 400000);
  // The app's own limit stopped it, so the firmware never refused a write.
  assert(s_refused_writes == 0);
  assert(MAX_SIZE - s_file.used_space < 1024);
  restart();
  assert(!notes_has_room() && notes_count() == notes_made);
  Note notes[NOTES_MAX];
  assert(read_index(notes) == notes_made);
  for (int i = 0; i < notes_made; i++) check_audio(&notes[i], i);
  const uint32_t length_of_last = notes[notes_made - 1].length;
  assert(notes_delete(notes[0].id) >= 0);
  delete_all_steps();
  assert(notes_count() == notes_made - 1 && notes_has_room());
  assert(notes_begin(3900, 0) >= 0 && append(9, 100000) == S_SUCCESS);
  assert(notes_finish(&saved) == S_SUCCESS);
  check_audio(&saved, 9);
  printf("storage limit: %d notes, last one %u bytes\n", notes_made, (unsigned)length_of_last);
}

// A deletion that the app closes in the middle of goes on at the next launch.
static void test_delete(void) {
  wipe();
  Note saved;
  const uint32_t lengths[] = {1000, 40000, 2000};
  uint64_t ids[3];
  for (int i = 0; i < 3; i++) {
    assert(notes_begin(6000 + i, 0) >= 0 && append(i, lengths[i]) == S_SUCCESS);
    assert(notes_finish(&saved) == S_SUCCESS);
    ids[i] = saved.id;
  }
  assert(notes_delete(ids[1]) >= 0);
  assert(notes_count() == 2 && !notes_find(ids[1]) && notes_get(1)->id == ids[2]);
  assert(notes_delete_step() == 1);
  restart();
  assert(notes_count() == 2);
  // The app closed after deleting a chunk and before saving the length.
  Note notes[NOTES_MAX];
  assert(read_index(notes) == 3 && notes[1].state == NoteDeleting);
  persist_delete(NOTE_AUDIO_KEY(1, (notes[1].length - 1) / NOTE_CHUNK_SIZE));
  delete_all_steps();
  assert(read_index(notes) == 2);
  check_audio(&notes[0], 0);
  check_audio(&notes[1], 2);
  for (int i = 0; i < 40000 / NOTE_CHUNK_SIZE + 1; i++) {
    assert(!persist_exists(NOTE_AUDIO_KEY(1, i)));
  }
  assert(notes_begin(6100, 0) >= 0 && append(7, 500) == S_SUCCESS);
  assert(notes_finish(&saved) == S_SUCCESS && saved.slot == 1);
}

// A note that only the user can resolve is still held, but no sync waits for it.
static void test_states(void) {
  wipe();
  Note saved;
  assert(notes_begin(7000, 0) >= 0 && append(1, 1000) == S_SUCCESS);
  assert(notes_finish(&saved) == S_SUCCESS);
  assert(notes_count() == 1 && notes_waiting() == 1);
  assert(notes_set_state(saved.id, NoteRejected) >= 0);
  restart();
  assert(notes_count() == 1 && notes_waiting() == 0);
  assert(notes_find(saved.id)->state == NoteRejected);
  assert(notes_delete(saved.id) >= 0);
  delete_all_steps();
  assert(notes_count() == 0);
}

// Storage that cannot be read is not storage without notes.
static void test_unreadable(void) {
  wipe();
  Note saved;
  assert(notes_begin(8000, 0) >= 0 && append(1, 1000) == S_SUCCESS);
  assert(notes_finish(&saved) == S_SUCCESS);
  s_unreadable = true;
  assert(notes_load() < 0);
  s_unreadable = false;
  assert(notes_load() == S_SUCCESS && notes_count() == 1);
}

static void test_index_limit(void) {
  wipe();
  Note saved;
  for (int i = 0; i < NOTES_MAX; i++) {
    assert(notes_has_room() && notes_begin(4000 + i, 0) >= 0 && append(i, 600) == S_SUCCESS);
    assert(notes_finish(&saved) == S_SUCCESS && saved.slot == i);
  }
  assert(!notes_has_room());
}

// The watch's flash can be full before the app's storage limit.
static void test_flash_full(void) {
  wipe();
  Note saved;
  assert(notes_begin(5000, 0) >= 0 && append(1, 3000) == S_SUCCESS);
  s_flash_full = true;
  assert(append_from(1, 3000, 100000) < 0);
  notes_finish(&saved);
  s_flash_full = false;
  restart();
  Note notes[NOTES_MAX];
  assert(notes_count() == 1 && read_index(notes) == 1);
  assert(notes[0].length >= 2816);
  check_audio(&notes[0], 1);
  printf("flash full: kept %u bytes\n", (unsigned)notes[0].length);
}

int main(void) {
  prv_open();
  test_restart_during_a_note();
  test_storage_limit();
  test_delete();
  test_states();
  test_unreadable();
  test_index_limit();
  test_flash_full();
  puts("OK");
  return 0;
}
