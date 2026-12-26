#include "delivery.h"

// Must match src/pkjs/index.js.
enum {
  CommandHeld = 1,
  CommandNote,
  CommandData,
  CommandEnd,
  CommandReady,
  CommandNeed,
  CommandDelivered,
  CommandEmpty,
  CommandFailed,
  CommandRejected,
};

#define DATA_BYTES (4 * NOTE_CHUNK_SIZE)
#define ID_SIZE 17
// Longer than the phone needs for an upload, a transcription and a post in all
// but pathological cases. A later answer is still accepted.
#define REPLY_TIMEOUT_MS (3 * 60 * 1000)

typedef enum {
  StepNone,
  StepNote,
  StepAwaitNeed,
  StepData,
  StepEnd,
  StepAwaitResult,
} Step;

static void (*s_changed)(void);
static bool s_stopped;
static DeliveryPhase s_phase;
static Step s_step;
static bool s_retry_empty;
static bool s_automatic;
static uint64_t s_queue[NOTES_MAX];
static int s_queue_length;
static int s_position;
static uint32_t s_offset;
// Audio bytes per message: whole chunks, as many as the outbox can hold.
static size_t s_data_bytes = DATA_BYTES;
static char s_failure[40];
// The list of held notes is due. It tells the phone what it can forget.
static bool s_held_due;
static AppTimer *s_reply_timer;
static AppTimer *s_delete_timer;
// Deleting failed, and is not tried again until the next run.
static bool s_delete_failed;
// A note was delivered, and the user has not deleted one by hand since.
static bool s_delivered;

// The one message in the outbox. It outlives a stopped run, whose generation
// its result then no longer matches.
static bool s_in_flight;
static Step s_sent_step;
static bool s_sent_held;
static int s_sent_position;
static size_t s_sent_bytes;
static uint32_t s_generation;
static uint32_t s_sent_generation;

static void prv_pump(void);
static void prv_advance(void);
static void prv_start_deleting(void);

static void prv_format_id(uint64_t id, char text[ID_SIZE]) {
  snprintf(text, ID_SIZE, "%08lx%08lx", (unsigned long)(id >> 32), (unsigned long)id);
}

static const Note *prv_note_named(const char *name) {
  const Note *note;
  for (int i = 0; (note = notes_get(i)); i++) {
    char text[ID_SIZE];
    prv_format_id(note->id, text);
    if (!strcmp(text, name)) return note;
  }
  return NULL;
}

static void prv_cancel(AppTimer **timer) {
  if (*timer) app_timer_cancel(*timer);
  *timer = NULL;
}

static void prv_set_failure(const char *reason) {
  if (!s_failure[0]) snprintf(s_failure, sizeof(s_failure), "%s", reason);
}

// Ends the run because nothing more can be sent.
static void prv_abort(const char *reason) {
  prv_cancel(&s_reply_timer);
  s_step = StepNone;
  s_held_due = false;
  s_phase = DeliveryDone;
  prv_set_failure(reason);
  prv_start_deleting();
  s_changed();
}

static void prv_reply_timed_out(void *context) {
  s_reply_timer = NULL;
  prv_set_failure("No reply from phone");
  prv_advance();
}

static void prv_wait_for_reply(Step step) {
  s_step = step;
  prv_cancel(&s_reply_timer);
  s_reply_timer = app_timer_register(REPLY_TIMEOUT_MS, prv_reply_timed_out, NULL);
}

static void prv_advance(void) {
  prv_cancel(&s_reply_timer);
  s_position++;
  if (s_position < s_queue_length) {
    s_step = StepNote;
    s_phase = DeliverySending;
  } else {
    s_step = StepNone;
    s_phase = DeliveryDone;
    prv_start_deleting();
  }
  s_changed();
  prv_pump();
}

static void prv_delete_step(void *context) {
  s_delete_timer = NULL;
  // A run has started since the last step. Its end resumes the deletion.
  if (s_step != StepNone) return;
  const int result = notes_delete_step();
  if (result > 0) {
    s_delete_timer = app_timer_register(1, prv_delete_step, NULL);
    return;
  }
  if (result < 0) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "deleting a note failed: %d", result);
    s_delete_failed = true;
    char reason[32];
    snprintf(reason, sizeof(reason), "Delete failed (%d)", result);
    prv_abort(reason);
    return;
  }
}

// Frees the storage of deleted notes, but only between runs: it keeps the app too
// busy to send at a useful speed.
static void prv_start_deleting(void) {
  if (s_step == StepNone && !s_delete_timer && !s_delete_failed) {
    s_delete_timer = app_timer_register(1, prv_delete_step, NULL);
  }
}

// Returns false after ending the run, if the note's new state cannot be saved.
static bool prv_set_state(uint64_t id, NoteState state) {
  const status_t status = notes_set_state(id, state);
  if (status < 0) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "saving a note's state failed: %d", (int)status);
    prv_abort("Write failed");
    return false;
  }
  return true;
}

// Marking a note is what deletes it: it is no longer held, whatever happens
// next. Freeing its storage takes long for a long note, so nothing waits for it.
static bool prv_delete(uint64_t id) {
  const status_t status = notes_delete(id);
  if (status < 0) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "deleting a note failed: %d", (int)status);
    prv_abort("Delete failed");
    return false;
  }
  s_held_due = !s_stopped && connection_service_peek_pebble_app_connection();
  prv_start_deleting();
  return true;
}

static DictionaryResult prv_write_held(DictionaryIterator *message) {
  static char ids[NOTES_MAX * ID_SIZE];
  size_t length = 0;
  ids[0] = '\0';
  const Note *note;
  for (int i = 0; (note = notes_get(i)); i++) {
    if (i) ids[length++] = ',';
    prv_format_id(note->id, ids + length);
    length += ID_SIZE - 1;
  }
  DictionaryResult result = dict_write_int32(message, MESSAGE_KEY_CMD, CommandHeld);
  result |= dict_write_cstring(message, MESSAGE_KEY_IDS, ids);
  return result;
}

static uint8_t s_data[DATA_BYTES];

// Fills s_data from s_offset and sets s_sent_bytes.
static bool prv_read_data(const Note *note) {
  size_t length = 0;
  while (length < s_data_bytes && s_offset + length < note->length) {
    const int size = notes_read(note, s_offset + length, s_data + length);
    if (size <= 0) {
      APP_LOG(APP_LOG_LEVEL_ERROR, "reading a note failed: %d", size);
      return false;
    }
    length += size;
  }
  s_sent_bytes = length;
  return true;
}

static DictionaryResult prv_write_step(DictionaryIterator *message, const Note *note) {
  char id[ID_SIZE];
  prv_format_id(note->id, id);
  DictionaryResult result = dict_write_cstring(message, MESSAGE_KEY_ID, id);
  if (s_step == StepNote) {
    result |= dict_write_int32(message, MESSAGE_KEY_CMD, CommandNote);
    result |= dict_write_uint32(message, MESSAGE_KEY_RECORDED, note->recorded_at);
    result |= dict_write_uint32(message, MESSAGE_KEY_SIZE, note->length);
    result |= dict_write_uint32(message, MESSAGE_KEY_CRC, note->crc);
    result |= dict_write_uint32(message, MESSAGE_KEY_RATE, note->sample_rate);
    result |= dict_write_uint8(message, MESSAGE_KEY_RETRY, s_retry_empty);
  } else if (s_step == StepData) {
    result |= dict_write_int32(message, MESSAGE_KEY_CMD, CommandData);
    result |= dict_write_uint32(message, MESSAGE_KEY_OFFSET, s_offset);
    result |= dict_write_data(message, MESSAGE_KEY_DATA, s_data, s_sent_bytes);
  } else {
    result |= dict_write_int32(message, MESSAGE_KEY_CMD, CommandEnd);
  }
  return result;
}

static void prv_pump(void) {
  if (s_in_flight || s_stopped) return;
  const bool sending = s_step == StepNote || s_step == StepData || s_step == StepEnd;
  if (!s_held_due && !sending) return;

  const Note *note = NULL;
  if (!s_held_due) {
    note = notes_find(s_queue[s_position]);
    if (!note) {
      prv_advance();
      return;
    }
    if (s_step == StepData && !prv_read_data(note)) {
      prv_set_failure("Read failed");
      prv_advance();
      return;
    }
  }
  DictionaryIterator *message;
  AppMessageResult result = app_message_outbox_begin(&message);
  if (result != APP_MSG_OK) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "outbox begin failed: %d", result);
    prv_abort("Phone link failed");
    return;
  }
  const DictionaryResult written =
      s_held_due ? prv_write_held(message) : prv_write_step(message, note);
  if (written != DICT_OK) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "writing a message failed: %d", written);
    prv_abort("Phone link failed");
    return;
  }
  result = app_message_outbox_send();
  if (result != APP_MSG_OK) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "outbox send failed: %d", result);
    prv_abort("Phone link failed");
    return;
  }
  s_in_flight = true;
  s_sent_held = s_held_due;
  s_sent_step = s_step;
  s_sent_position = s_position;
  s_sent_generation = s_generation;
}

static void prv_outbox_sent(DictionaryIterator *message, void *context) {
  s_in_flight = false;
  if (s_sent_generation == s_generation) {
    if (s_sent_held) {
      s_held_due = false;
    } else if (s_sent_step != s_step || s_sent_position != s_position) {
      // The phone's answer overtook this.
    } else if (s_step == StepNote) {
      prv_wait_for_reply(StepAwaitNeed);
    } else if (s_step == StepData) {
      s_offset += s_sent_bytes;
      const Note *note = notes_find(s_queue[s_position]);
      if (note && s_offset >= note->length) s_step = StepEnd;
    } else if (s_step == StepEnd) {
      s_phase = DeliveryTranscribing;
      prv_wait_for_reply(StepAwaitResult);
      s_changed();
    }
  }
  prv_pump();
}

static void prv_outbox_failed(DictionaryIterator *message, AppMessageResult reason,
                              void *context) {
  s_in_flight = false;
  if (s_sent_generation == s_generation && !s_stopped) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "the phone did not receive a message: %d", reason);
    prv_abort("No reply from phone");
    return;
  }
  prv_pump();
}

static void prv_inbox_received(DictionaryIterator *message, void *context) {
  const int32_t command = dict_find(message, MESSAGE_KEY_CMD)->value->int32;
  // After delivery_stop() a recording may be running, which starts a new run
  // when it ends.
  if (s_stopped) return;
  if (command == CommandReady) {
    delivery_start(false);
    return;
  }

  const char *id = dict_find(message, MESSAGE_KEY_ID)->value->cstring;
  const Note *note = prv_note_named(id);
  const bool current = note && s_step != StepNone && s_position < s_queue_length &&
                       note->id == s_queue[s_position];
  if (command == CommandDelivered) {
    if (!note) {
      s_held_due = true;
      prv_pump();
      return;
    }
    if (!prv_delete(note->id)) return;
    s_delivered = true;
    // A failure, such as a reply that came too late, has no note left to be about.
    if (!notes_count()) s_failure[0] = '\0';
    if (current) {
      prv_advance();
    } else {
      s_changed();
      prv_pump();
    }
  } else if (!current) {
    return;
  } else if (command == CommandNeed) {
    // The answer can overtake the outbox callback of the offer.
    const bool offering = s_in_flight && !s_sent_held && s_sent_step == StepNote &&
                          s_sent_position == s_position && s_sent_generation == s_generation;
    if (s_step != StepAwaitNeed && !(s_step == StepNote && offering)) return;
    prv_cancel(&s_reply_timer);
    s_offset = 0;
    s_step = StepData;
    s_phase = DeliverySending;
    prv_pump();
  } else if (command == CommandEmpty) {
    if (prv_set_state(note->id, NoteEmpty)) prv_advance();
  } else if (command == CommandRejected) {
    if (prv_set_state(note->id, NoteRejected)) prv_advance();
  } else if (command == CommandFailed) {
    // A retry of an empty note that fails leaves it waiting again.
    if (!prv_set_state(note->id, NoteComplete)) return;
    prv_set_failure(dict_find(message, MESSAGE_KEY_TEXT)->value->cstring);
    prv_advance();
  }
}

static void prv_inbox_dropped(AppMessageResult reason, void *context) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "message from the phone dropped: %d", reason);
}

static void prv_reset(void) {
  prv_cancel(&s_reply_timer);
  s_generation++;
  s_step = StepNone;
  s_phase = DeliveryIdle;
  s_held_due = false;
  s_failure[0] = '\0';
  s_queue_length = 0;
  s_position = 0;
}

void delivery_start(bool retry_empty) {
  prv_reset();
  s_delete_failed = false;
  s_stopped = false;
  s_retry_empty = retry_empty;
  const Note *note;
  for (int i = 0; (note = notes_get(i)); i++) {
    if (!s_automatic || note->state == NoteComplete) s_queue[s_queue_length++] = note->id;
  }

  if (!connection_service_peek_pebble_app_connection()) {
    s_phase = DeliveryNoPhone;
  } else {
    s_held_due = true;
    if (s_queue_length) {
      s_step = StepNote;
      s_phase = DeliverySending;
    } else if (s_automatic) {
      // Nothing to send is the end of an automatic sync, not a wait for READY.
      s_phase = DeliveryDone;
    }
  }
  prv_start_deleting();
  s_changed();
  prv_pump();
}

void delivery_stop(void) {
  prv_reset();
  s_stopped = true;
  prv_cancel(&s_delete_timer);
}

static void prv_connection_changed(bool connected) {
  if (s_stopped) return;
  if (!connected) {
    prv_reset();
    s_phase = DeliveryNoPhone;
  } else if (s_phase == DeliveryNoPhone) {
    // The phone's READY starts the run, and may already have.
    s_phase = DeliveryIdle;
  }
  s_changed();
}

void delivery_open(void (*changed)(void)) {
  s_changed = changed;
  app_message_register_outbox_sent(prv_outbox_sent);
  app_message_register_outbox_failed(prv_outbox_failed);
  app_message_register_inbox_received(prv_inbox_received);
  app_message_register_inbox_dropped(prv_inbox_dropped);
  // Without a phone the watch may not know that it can send large messages, and
  // it then opens a much smaller outbox than asked for.
  const uint32_t maximum = app_message_outbox_size_maximum();
  uint32_t size;
  // The tuples of a data message: ID, CMD, OFFSET and DATA.
  while ((size = dict_calc_buffer_size(4, ID_SIZE, sizeof(int32_t), sizeof(uint32_t),
                                       s_data_bytes)) > maximum &&
         s_data_bytes > NOTE_CHUNK_SIZE) {
    s_data_bytes -= NOTE_CHUNK_SIZE;
  }
  const AppMessageResult result = app_message_open(128, size);
  if (result != APP_MSG_OK) APP_LOG(APP_LOG_LEVEL_ERROR, "app_message_open: %d", result);
  connection_service_subscribe(
      (ConnectionHandlers){.pebble_app_connection_handler = prv_connection_changed});
  // The first run starts when the phone says it is ready.
  if (!connection_service_peek_pebble_app_connection()) s_phase = DeliveryNoPhone;
  prv_start_deleting();
}

DeliveryPhase delivery_phase(void) { return s_phase; }

const char *delivery_failure(void) { return s_failure[0] ? s_failure : NULL; }

const Note *delivery_stuck(void) {
  // An automatic sync offers nothing to do: there, the buttons record.
  if (s_automatic || s_phase != DeliveryDone) return NULL;
  const Note *note;
  for (int i = 0; (note = notes_get(i)); i++) {
    if (note->state != NoteComplete) return note;
  }
  return NULL;
}

void delivery_delete_stuck(void) {
  const Note *note = delivery_stuck();
  if (!note) return;
  if (!prv_delete(note->id)) return;
  // The user is at the app, so an emptied queue must not close it.
  s_delivered = false;
  // Without this, deleting the last note would read as having delivered it.
  if (!delivery_stuck()) s_phase = DeliveryIdle;
  s_changed();
  prv_pump();
}

bool delivery_settled(void) { return !s_delete_timer && !s_in_flight && !s_held_due; }

bool delivery_all_delivered(void) { return s_delivered && !notes_count() && !s_failure[0]; }

void delivery_set_automatic(bool automatic) { s_automatic = automatic; }
