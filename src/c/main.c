#include <pebble.h>

#include "adpcm.h"
#include "delivery.h"
#include "notes.h"
#include "resample.h"
#include "sync.h"

#define FRAME_SAMPLES 320
#define FRAME_MS 20

#if NOTE_SAMPLE_RATE == 8000
#define ENCODED_SAMPLES (FRAME_SAMPLES / 2)
#elif NOTE_SAMPLE_RATE == MIC_CAPTURE_SAMPLE_RATE
#define ENCODED_SAMPLES FRAME_SAMPLES
#else
#error "NOTE_SAMPLE_RATE must be 8000 or 16000"
#endif

#define HORIZONTAL_INSET 20
// How long an automatically opened app waits for the phone to be ready.
#define READY_TIMEOUT_SECONDS 30
// How long the app stays open once its work is done. The phone uses this to
// delete from Soniox what it no longer needs.
#define LINGER_SECONDS 5

static Window *s_window;
static Layer *s_layer;
// The three lines of every screen. An empty one takes no room.
static const char *s_heading = "";
static char s_figure[16];
static char s_detail[96];
// A recording problem stays on screen until a button is pressed or delivery
// needs the user.
static bool s_problem_shown;
// The last recording of this launch, or negative.
static int32_t s_saved_seconds = -1;
static bool s_leaving;
// The app opened by itself to sync and no button has been pressed. It closes
// when it is done.
static bool s_unattended;
static AppTimer *s_tick_timer;
static int s_seconds_open;
static int s_seconds_settled;

static bool s_recording;
// The index could not be read or repaired, so recording could overwrite notes.
static bool s_storage_broken;
static AdpcmState s_adpcm;
static uint32_t s_frames;
static uint32_t s_first_ms;
static uint32_t s_last_ms;
static uint32_t s_longest_write_ms;

// Wall clock in milliseconds. Wraps, so only differences are meaningful.
static uint32_t prv_clock_ms(void) {
  time_t seconds;
  uint16_t milliseconds;
  time_ms(&seconds, &milliseconds);
  return (uint32_t)seconds * 1000 + milliseconds;
}

static void prv_alert(void) {
  if (s_unattended) return;
  static const uint32_t durations[] = {600, 200, 600, 200, 600};
  vibes_enqueue_custom_pattern(
      (VibePattern){.durations = durations, .num_segments = ARRAY_LENGTH(durations)});
}

static void prv_show(const char *heading) {
  s_heading = heading;
  layer_mark_dirty(s_layer);
}

static void prv_set_time_figure(uint32_t seconds) {
  snprintf(s_figure, sizeof(s_figure), "%lu:%02lu", (unsigned long)(seconds / 60),
           (unsigned long)(seconds % 60));
}

static void prv_set_count_detail(const char *first_line) {
  snprintf(s_detail, sizeof(s_detail), "%s%s%d waiting", first_line, first_line[0] ? "\n" : "",
           notes_count());
}

static void prv_show_error(const char *heading, const char *first_line) {
  s_problem_shown = true;
  s_figure[0] = '\0';
  prv_set_count_detail(first_line);
  prv_show(heading);
  prv_alert();
}

static void prv_show_storage_error(status_t status, const char *first_line) {
  if (status == E_OUT_OF_STORAGE) {
    prv_show_error("Storage full", first_line);
    return;
  }
  char line[32];
  snprintf(line, sizeof(line), "%s (%d)", first_line, (int)status);
  prv_show_error("Write failed", line);
}

// The screen outside recording and its problems.
static void prv_show_delivery(void) {
  const Note *stuck = delivery_stuck();
  const char *failure = delivery_failure();
  if (s_recording || (s_problem_shown && !stuck && !failure)) return;
  s_problem_shown = false;

  if (stuck) {
    prv_set_time_figure(stuck->length * 2 / stuck->sample_rate);
    snprintf(s_detail, sizeof(s_detail), "Up: retry\nHold Down: delete%s%s", failure ? "\n" : "",
             failure ? failure : "");
    prv_show(stuck->state == NoteRejected ? "Rejected note" : "Empty note");
    return;
  }
  if (failure) {
    s_figure[0] = '\0';
    // While the app is unattended, Up records instead.
    snprintf(s_detail, sizeof(s_detail), "%s\n%d waiting%s", failure, notes_count(),
             s_unattended ? "" : "\nUp: retry");
    prv_show("Not delivered");
    return;
  }

  const DeliveryPhase phase = delivery_phase();
  const char *status = phase == DeliverySending        ? "Sending"
                       : phase == DeliveryTranscribing ? "Transcribing"
                       : phase == DeliveryNoPhone      ? "No phone"
                       : phase == DeliveryDone && !notes_count() ? "All delivered"
                                                                 : "";
  if (s_saved_seconds >= 0) {
    prv_set_time_figure(s_saved_seconds);
    prv_set_count_detail("");
    if (status[0]) {
      const size_t length = strlen(s_detail);
      snprintf(s_detail + length, sizeof(s_detail) - length, "\n%s", status);
    }
    prv_show("Saved");
  } else {
    snprintf(s_figure, sizeof(s_figure), "%d", notes_count());
    snprintf(s_detail, sizeof(s_detail), "waiting\n%s", status[0] ? status : "Select to record");
    prv_show("Surenote");
  }
}

typedef enum { EndButton, EndInterrupted, EndPermissionRevoked, EndWriteFailed } EndReason;

static void prv_finish(EndReason reason, status_t write_status) {
  s_recording = false;
  mic_capture_stop();

  Note note;
  const status_t finish_status = notes_finish(&note);
  const status_t status = write_status < 0 ? write_status : finish_status;

  // Negative if the clock was set back during the recording.
  const int32_t span = s_last_ms - s_first_ms;
  const long expected = s_frames && span > 0 ? (span + FRAME_MS / 2) / FRAME_MS + 1 : (long)s_frames;
  APP_LOG(APP_LOG_LEVEL_INFO, "note %08lx%08lx: %lu B, %lu frames, %ld missing, write max %lu ms",
          (unsigned long)(note.id >> 32), (unsigned long)note.id, (unsigned long)note.length,
          (unsigned long)s_frames, expected - (long)s_frames, (unsigned long)s_longest_write_ms);
  if (status < 0) APP_LOG(APP_LOG_LEVEL_ERROR, "saving failed: %d", (int)status);
  // The app is closing: the window is gone, and main() schedules the retry.
  if (s_leaving) return;
  sync_arm(false);

  const char *saved = note.length ? "Part saved" : "Nothing saved";
  if (status < 0) {
    prv_show_storage_error(status, saved);
  } else if (reason == EndInterrupted) {
    prv_show_error("Interrupted", saved);
  } else if (reason == EndPermissionRevoked) {
    prv_show_error("No microphone access", saved);
  } else if (note.length) {
    s_saved_seconds = note.length * 2 / note.sample_rate;
  } else {
    s_figure[0] = '\0';
    prv_set_count_detail("");
    prv_show("Nothing saved");
    s_problem_shown = true;
  }
  delivery_start(false);
}

static void prv_data_handler(const int16_t *samples, size_t sample_count, void *context) {
  s_last_ms = prv_clock_ms();
  if (!s_frames) {
    s_first_ms = s_last_ms;
    vibes_short_pulse();
    prv_show("Recording");
  }
  s_frames++;

  uint8_t encoded[ENCODED_SAMPLES / 2];
#if NOTE_SAMPLE_RATE == 8000
  int16_t narrow[ENCODED_SAMPLES];
  resample_to_8k(samples, FRAME_SAMPLES, narrow);
  adpcm_encode(&s_adpcm, narrow, ENCODED_SAMPLES, encoded);
#else
  adpcm_encode(&s_adpcm, samples, ENCODED_SAMPLES, encoded);
#endif

  const uint32_t before = prv_clock_ms();
  const status_t status = notes_append(encoded, sizeof(encoded));
  const int32_t took = prv_clock_ms() - before;
  if (took > (int32_t)s_longest_write_ms) s_longest_write_ms = took;
  if (status < 0) {
    prv_finish(EndWriteFailed, status);
    return;
  }

  if (s_frames % (1000 / FRAME_MS) == 0) {
    prv_set_time_figure(s_frames * FRAME_MS / 1000);
    layer_mark_dirty(s_layer);
  }
}

static void prv_stopped_handler(MicCaptureStopReason reason, void *context) {
  prv_finish(reason == MicCaptureStopReasonPermissionRevoked ? EndPermissionRevoked
                                                             : EndInterrupted,
             S_SUCCESS);
}

// Returns false after showing why there is no recording.
static bool prv_record(void) {
  if (!notes_has_room()) {
    prv_show_error("Storage full", "Not recording");
    return false;
  }
  const MicCaptureStartResult result = mic_capture_start(
      (MicCaptureHandlers){.data = prv_data_handler, .stopped = prv_stopped_handler}, NULL);
  if (result == MicCaptureStartErrPermissionDenied) {
    prv_show_error("No microphone access", "Allow it in the phone app");
    return false;
  }
  if (result != MicCaptureStartOk) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "mic_capture_start failed: %d", result);
    char line[32];
    snprintf(line, sizeof(line), "Microphone error %d", result);
    prv_show_error("Not recording", line);
    return false;
  }

  time_t seconds;
  uint16_t milliseconds;
  time_ms(&seconds, &milliseconds);
  const status_t status = notes_begin(seconds, milliseconds);
  if (status < 0) {
    mic_capture_stop();
    APP_LOG(APP_LOG_LEVEL_ERROR, "starting a note failed: %d", (int)status);
    prv_show_storage_error(status, "Not recording");
    return false;
  }

  s_recording = true;
  s_adpcm = (AdpcmState){0};
  resample_reset();
  s_frames = 0;
  s_first_ms = 0;
  s_last_ms = 0;
  s_longest_write_ms = 0;
  prv_set_time_figure(0);
  prv_set_count_detail("");
  prv_show("Starting");
  return true;
}

static void prv_start(void) {
  if (s_storage_broken) {
    prv_alert();
    return;
  }
  // Before anything else: a recording wins over a delivery.
  delivery_stop();
  s_problem_shown = false;
  // A failed start still delivers, which is what frees a full storage.
  if (!prv_record()) delivery_start(false);
}

// Returns to the watchface, not to the launcher or whatever was open before.
static void prv_close(void) {
  exit_reason_set(APP_EXIT_ACTION_PERFORMED_SUCCESSFULLY);
  window_stack_pop_all(true);
}

// Whether an app that the user is using has nothing left to do for them. One
// that they opened only to look, or to deal with a problem, never gets there.
static bool prv_work_done(void) {
  if (s_recording || s_problem_shown || !delivery_settled()) return false;
  if (delivery_all_delivered()) return true;
  // Without a phone, a saved recording is left to background delivery. Stuck
  // notes alone are not: only the user can do something about those.
  return s_saved_seconds >= 0 && delivery_phase() == DeliveryNoPhone && notes_waiting();
}

static void prv_tick(void *context) {
  s_tick_timer = NULL;
  s_seconds_open++;
  const DeliveryPhase phase = s_storage_broken ? DeliveryDone : delivery_phase();
  // An unattended app is also done when it cannot deliver. Idle means that the
  // phone has not said it is ready yet.
  const bool done = s_unattended ? (phase == DeliveryDone || phase == DeliveryNoPhone) &&
                                       delivery_settled()
                                 : prv_work_done();
  s_seconds_settled = done ? s_seconds_settled + 1 : 0;
  if (s_seconds_settled >= LINGER_SECONDS ||
      (s_unattended && phase == DeliveryIdle && s_seconds_open >= READY_TIMEOUT_SECONDS)) {
    prv_close();
    return;
  }
  s_tick_timer = app_timer_register(1000, prv_tick, NULL);
}

static void prv_delivery_changed(void) {
  // Whatever changed, the user gets the whole time to see it.
  if (!s_unattended) {
    s_seconds_settled = 0;
    app_timer_reschedule(s_tick_timer, 1000);
  }
  prv_show_delivery();
}

// A button pressed while the app syncs by itself records at once: it may well be
// the Quick Launch button, which reaches the app instead of launching it while
// the app is open. Returns whether it did.
static bool prv_take_over(void) {
  if (!s_unattended) return false;
  s_unattended = false;
  delivery_set_automatic(false);
  prv_start();
  return true;
}

static void prv_select_clicked(ClickRecognizerRef recognizer, void *context) {
  if (prv_take_over()) return;
  if (s_recording) {
    prv_finish(EndButton, S_SUCCESS);
  } else {
    prv_start();
  }
}

static void prv_back_clicked(ClickRecognizerRef recognizer, void *context) {
  if (s_recording) {
    prv_finish(EndButton, S_SUCCESS);
  } else if (s_unattended) {
    prv_close();
  } else {
    window_stack_pop(true);
  }
}

static void prv_up_clicked(ClickRecognizerRef recognizer, void *context) {
  if (prv_take_over() || s_recording || s_storage_broken) return;
  s_problem_shown = false;
  delivery_start(true);
}

static void prv_down_clicked(ClickRecognizerRef recognizer, void *context) { prv_take_over(); }

static void prv_down_held(ClickRecognizerRef recognizer, void *context) {
  if (prv_take_over() || s_recording || s_storage_broken) return;
  delivery_delete_stuck();
}

static void prv_click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_UP, prv_up_clicked);
  window_single_click_subscribe(BUTTON_ID_DOWN, prv_down_clicked);
  window_long_click_subscribe(BUTTON_ID_DOWN, 1000, prv_down_held, NULL);
  window_single_click_subscribe(BUTTON_ID_SELECT, prv_select_clicked);
  window_single_click_subscribe(BUTTON_ID_BACK, prv_back_clicked);
}

static void prv_draw(Layer *layer, GContext *ctx) {
  // The microphone indicator covers the bottom of the screen while recording.
  const GRect bounds = layer_get_unobstructed_bounds(layer);
  const char *const texts[] = {s_heading, s_figure, s_detail};
  const GFont fonts[] = {fonts_get_system_font(FONT_KEY_GOTHIC_28_BOLD),
                         fonts_get_system_font(FONT_KEY_BITHAM_42_BOLD),
                         fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD)};
  const GRect column = GRect(HORIZONTAL_INSET, 0, bounds.size.w - 2 * HORIZONTAL_INSET,
                             bounds.size.h);
  int16_t heights[ARRAY_LENGTH(texts)];
  int16_t total = 0;
  for (size_t i = 0; i < ARRAY_LENGTH(texts); i++) {
    heights[i] = texts[i][0] ? graphics_text_layout_get_content_size(
                                   texts[i], fonts[i], column, GTextOverflowModeWordWrap,
                                   GTextAlignmentCenter)
                                   .h
                             : 0;
    total += heights[i];
  }

  graphics_context_set_text_color(ctx, GColorBlack);
  int16_t y = bounds.origin.y + (bounds.size.h - total) / 2;
  for (size_t i = 0; i < ARRAY_LENGTH(texts); i++) {
    if (!heights[i]) continue;
    // The extra height keeps descenders from being cut off.
    graphics_draw_text(ctx, texts[i], fonts[i],
                       GRect(column.origin.x, y, column.size.w, heights[i] + 6),
                       GTextOverflowModeWordWrap, GTextAlignmentCenter, NULL);
    y += heights[i];
  }
}

static void prv_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_layer = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_layer, prv_draw);
  layer_add_child(root, s_layer);
}

static void prv_window_unload(Window *window) {
  // Once the last window is popped, PebbleOS still runs callbacks that are
  // already queued, and none of them may touch the destroyed layer.
  delivery_stop();
  if (s_tick_timer) app_timer_cancel(s_tick_timer);
  layer_destroy(s_layer);
}

int main(void) {
  s_window = window_create();
  window_set_click_config_provider(s_window, prv_click_config);
  window_set_window_handlers(
      s_window, (WindowHandlers){.load = prv_window_load, .unload = prv_window_unload});
  window_stack_push(s_window, true);
  s_unattended = sync_launched_automatically();
  s_tick_timer = app_timer_register(1000, prv_tick, NULL);

  const status_t status = notes_load();
  if (status < 0) {
    // No delivery either: telling the phone that no note is held would make it
    // forget its transcripts.
    s_storage_broken = true;
    APP_LOG(APP_LOG_LEVEL_ERROR, "loading the notes failed: %d", (int)status);
    prv_show_storage_error(status, "Not recording");
  } else {
    delivery_set_automatic(s_unattended);
    delivery_open(prv_delivery_changed);
    if (launch_reason() == APP_LAUNCH_QUICK_LAUNCH) {
      prv_start();
    } else {
      prv_show_delivery();
    }
    // After the start of a Quick Launch recording, which it must not delay.
    sync_arm(s_unattended);
  }

  app_event_loop();

  // Leaving the app while recording saves the note.
  s_leaving = true;
  if (s_recording) prv_finish(EndButton, S_SUCCESS);
  if (!s_storage_broken) {
    delivery_stop();
    sync_schedule(s_unattended);
  }
  window_destroy(s_window);
}
