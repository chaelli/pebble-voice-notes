#include "sync.h"

#include "notes.h"

// The gaps between retries. The last one repeats.
static const int32_t RETRY_SECONDS[] = {10 * 60, 60 * 60, 4 * 60 * 60};
// A wakeup is refused within a minute of another one.
#define WAKEUP_SPACING_SECONDS 60
#define WAKEUP_ATTEMPTS 30

bool sync_launched_automatically(void) {
  return launch_reason() == APP_LAUNCH_WORKER || launch_reason() == APP_LAUNCH_WAKEUP;
}

// The index of the gap before the next retry.
static int32_t prv_next_stage(bool unattended) {
  WakeupId id;
  int32_t stage;
  // Only retries nobody watches make the gaps grow.
  if (!unattended || launch_reason() != APP_LAUNCH_WAKEUP ||
      !wakeup_get_launch_event(&id, &stage)) {
    return 0;
  }
  const int32_t last = ARRAY_LENGTH(RETRY_SECONDS) - 1;
  return stage < last ? stage + 1 : last;
}

// Replaces the scheduled retry, unless that one is due soon enough. The old one
// is cancelled only once the new one exists.
static void prv_schedule_wakeup(int32_t stage) {
  time_t at = time(NULL) + RETRY_SECONDS[stage];
  // 0 when there is none.
  const WakeupId previous = persist_read_int(SYNC_RETRY_KEY);
  // Replacing it with a later one would also push the retry further back each
  // time, because wakeups have to be a minute apart.
  time_t due;
  if (previous > 0 && wakeup_query(previous, &due) && due <= at) return;
  WakeupId id = E_RANGE;
  for (int i = 0; i < WAKEUP_ATTEMPTS && id == E_RANGE; i++, at += WAKEUP_SPACING_SECONDS) {
    id = wakeup_schedule(at, stage, false);
  }
  if (id < 0) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "scheduling a retry failed: %d", (int)id);
    return;
  }
  if (previous > 0) wakeup_cancel(previous);
  const status_t status = persist_write_int(SYNC_RETRY_KEY, id);
  if (status < 0) APP_LOG(APP_LOG_LEVEL_ERROR, "saving failed: %d", (int)status);
}

// Another app's background app may hold the only slot, and then the watch asks
// the user which one to run. So this is never called for an automatic launch,
// and it asks only once while notes wait.
static void prv_start_worker(void) {
  if (app_worker_is_running() || persist_exists(SYNC_ASKED_KEY)) return;
  const AppWorkerResult result = app_worker_launch();
  if (result == APP_WORKER_RESULT_ASKING_CONFIRMATION) {
    const status_t status = persist_write_int(SYNC_ASKED_KEY, 1);
    if (status < 0) APP_LOG(APP_LOG_LEVEL_ERROR, "saving failed: %d", (int)status);
  } else if (result != APP_WORKER_RESULT_SUCCESS) {
    APP_LOG(APP_LOG_LEVEL_ERROR, "starting the worker failed: %d", result);
  }
}

void sync_arm(bool unattended) {
  if (notes_waiting()) prv_schedule_wakeup(prv_next_stage(unattended));
}

void sync_schedule(bool unattended) {
  if (!notes_waiting()) {
    wakeup_cancel_all();
    if (persist_exists(SYNC_RETRY_KEY)) persist_delete(SYNC_RETRY_KEY);
    if (app_worker_is_running()) app_worker_kill();
    if (persist_exists(SYNC_ASKED_KEY)) persist_delete(SYNC_ASKED_KEY);
    return;
  }
  sync_arm(unattended);
  if (!sync_launched_automatically()) prv_start_worker();
}
