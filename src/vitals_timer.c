/*
 * Vitals Timer - watchapp for Pebble Time 2 (basalt)
 *
 * Alerts for a vitals check at 15, 30, 45, 75, and 105 minutes from
 * session start, then once per hour (165, 225, 315, ... minutes)
 * until the session is reset.
 *
 * The session is anchored to the wall clock and persisted, so exiting
 * the app does not interrupt the schedule. A wakeup is scheduled for
 * the next due check: the OS relaunches the app at that moment to
 * fire the alert. (Pebble OS has no true background execution; this
 * is the standard mechanism, the same one the built-in alarm clock
 * uses.)
 *
 * Buttons:
 *   SELECT (short)  IDLE -> start, RUNNING -> pause, PAUSED -> resume
 *                   ALERT -> acknowledge, continue to next check
 *   UP    (short)   "Check done early": jump to next scheduled check
 *   DOWN  (long)    Reset entire session
 *   BACK            Exit app (timer keeps running; watch wakes the
 *                   app at the next check)
 *
 * While an alert is unacknowledged the whole screen turns red, the
 * watch re-buzzes every 10 s, and the display shows how overdue the
 * check is.
 *
 * If you want the schedule to be GAPS BETWEEN CHECKS of 15/30/45/75/105
 * min (rather than offsets from start), change FIRST_TARGET_MIN below to
 * the cumulative values { 15, 45, 90, 165, 270 }.
 */

#include <pebble.h>

// ---------------------------------------------------------------------
// Schedule configuration
// ---------------------------------------------------------------------

#define NUM_FIRST_TARGETS 5
// Minutes after session start for the first five vitals checks:
static const int FIRST_TARGET_MIN[NUM_FIRST_TARGETS] = { 15, 30, 45, 75, 105 };
#define HOURLY_GAP_MIN 60

// Seconds between repeated reminder buzzes while an alert is outstanding:
#define ALERT_REMINDER_S 10

// ---------------------------------------------------------------------
// Persistence keys
// ---------------------------------------------------------------------

#define PKEY_STATE        1
#define PKEY_START_EPOCH  2
#define PKEY_PAUSED_ACC   3
#define PKEY_PAUSE_EPOCH  4
#define PKEY_CHECK_IDX    5

// ---------------------------------------------------------------------
// State
// ---------------------------------------------------------------------

typedef enum {
  STATE_IDLE,      // no session running
  STATE_RUNNING,   // counting down to next check
  STATE_PAUSED,    // session clock paused
  STATE_ALERT      // check due, waiting for acknowledgement
} SessionState;

static Window *s_window;
static TextLayer *s_tl_title;
static TextLayer *s_tl_countdown;
static TextLayer *s_tl_info;
static TextLayer *s_tl_status;

static SessionState s_state = STATE_IDLE;
static int    s_check_idx   = 0;      // index of the check we are counting toward
static time_t s_start_epoch = 0;      // when the session began (wall clock)
static int    s_paused_acc = 0;       // total seconds spent paused so far
static time_t s_pause_epoch = 0;     // when the current pause began

static char s_buf_countdown[16];
static char s_buf_info[48];
static char s_buf_status[64];

// ---------------------------------------------------------------------
// Clock helpers - the session is measured against the wall clock, so
// closing the app never interrupts the schedule.
// ---------------------------------------------------------------------

static int elapsed_now(void) {
  if (s_state == STATE_IDLE) return 0;
  time_t now = time(NULL);
  int el = (int)difftime(now, s_start_epoch) - s_paused_acc;
  if (s_state == STATE_PAUSED) {
    el -= (int)difftime(now, s_pause_epoch);
  }
  return (el < 0) ? 0 : el;
}

// Target time (seconds elapsed) of the check we're counting toward.
static int next_target_s(void) {
  int target_min;
  if (s_check_idx < NUM_FIRST_TARGETS) {
    target_min = FIRST_TARGET_MIN[s_check_idx];
  } else {
    target_min = 105 + HOURLY_GAP_MIN * (s_check_idx - NUM_FIRST_TARGETS + 1);
  }
  return target_min * 60;
}

// Mark the current check as done and move to the next one that is still
// in the future (skips any checks whose time already passed while paused
// or while an earlier alert sat unacknowledged).
static void advance_check(void) {
  s_check_idx++;
  while (next_target_s() <= elapsed_now()) {
    s_check_idx++;
  }
}

// ---------------------------------------------------------------------
// Alerts
// ---------------------------------------------------------------------

static void vibrate_alert(void) {
  static const uint32_t segments[] = { 350, 200, 350, 200, 700 };
  VibePattern pattern = {
    .durations = segments,
    .num_segments = 5
  };
  vibes_enqueue_custom_pattern(pattern);
}

// ---------------------------------------------------------------------
// Wakeup scheduling - the OS relaunches the app at the next due check
// even if it (or the watchface) was closed.
// ---------------------------------------------------------------------

static void refresh_wakeup(void) {
  wakeup_cancel_all();
  if (s_state == STATE_IDLE || s_state == STATE_ALERT) return;
  int remaining = next_target_s() - elapsed_now();
  if (remaining <= 0) return;
  wakeup_service_schedule(time(NULL) + remaining, 0, /* notify_if_missed */ true);
}

// Called if the app is already running when a wakeup expires; the tick
// handler will have fired the alert on its own, so nothing to do.
static void wakeup_handler(WakeupId id, int32_t reason) {
  (void)id;
  (void)reason;
}

// ---------------------------------------------------------------------
// Persistence
// ---------------------------------------------------------------------

static void save_session(void) {
  persist_write_int(PKEY_STATE, (int)s_state);
  persist_write_int(PKEY_START_EPOCH, (int)s_start_epoch);
  persist_write_int(PKEY_PAUSED_ACC, s_paused_acc);
  persist_write_int(PKEY_PAUSE_EPOCH, (int)s_pause_epoch);
  persist_write_int(PKEY_CHECK_IDX, s_check_idx);
}

static void load_session(void) {
  if (!persist_exists(PKEY_STATE)) return;
  int st = persist_read_int(PKEY_STATE);
  if (st == (int)STATE_IDLE) return;
  if (!persist_exists(PKEY_START_EPOCH)) return;

  s_state = (SessionState)st;
  s_start_epoch = (time_t)persist_read_int(PKEY_START_EPOCH);
  s_paused_acc = persist_read_int(PKEY_PAUSED_ACC);
  s_pause_epoch = (time_t)persist_read_int(PKEY_PAUSE_EPOCH);
  s_check_idx = persist_read_int(PKEY_CHECK_IDX);

  // If the check came due while the app was closed, land directly in
  // the ALERT state for the first missed check.
  if ((s_state == STATE_RUNNING) && (elapsed_now() >= next_target_s())) {
    s_state = STATE_ALERT;
  }
}

// ---------------------------------------------------------------------
// UI
// ---------------------------------------------------------------------

static void apply_theme(bool alert) {
  window_set_background_color(s_window, alert ? GColorRed : GColorBlack);
}

static void fmt_hms(char *buf, size_t n, int seconds) {
  int h = seconds / 3600;
  int m = (seconds / 60) % 60;
  int s = seconds % 60;
  if (h > 0) {
    snprintf(buf, n, "%d:%02d:%02d", h, m, s);
  } else {
    snprintf(buf, n, "%d:%02d", m, s);
  }
}

static void update_ui(void) {
  apply_theme(s_state == STATE_ALERT);

  if (s_state == STATE_ALERT) {
    snprintf(s_buf_countdown, sizeof(s_buf_countdown), "NOW!");
    snprintf(s_buf_info, sizeof(s_buf_info), "VITALS CHECK #%d DUE", s_check_idx + 1);
    int ov = elapsed_now() - next_target_s();
    if (ov < 0) ov = 0;
    char ovb[12];
    fmt_hms(ovb, sizeof(ovb), ov);
    snprintf(s_buf_status, sizeof(s_buf_status),
             "OVERDUE %s - SELECT = DONE", ovb);
  } else {
    int remaining = next_target_s() - elapsed_now();
    if (remaining < 0) remaining = 0;
    fmt_hms(s_buf_countdown, sizeof(s_buf_countdown), remaining);

    snprintf(s_buf_info, sizeof(s_buf_info), "Check #%d due at %d min",
             s_check_idx + 1, next_target_s() / 60);

    if (s_state == STATE_IDLE) {
      snprintf(s_buf_status, sizeof(s_buf_status), "PRESS SELECT TO START");
    } else {
      char eb[12];
      fmt_hms(eb, sizeof(eb), elapsed_now());
      snprintf(s_buf_status, sizeof(s_buf_status), "%s - ELAPSED %s",
               (s_state == STATE_RUNNING) ? "RUNNING" : "PAUSED", eb);
    }
  }

  text_layer_set_text(s_tl_countdown, s_buf_countdown);
  text_layer_set_text(s_tl_info, s_buf_info);
  text_layer_set_text(s_tl_status, s_buf_status);
}

// ---------------------------------------------------------------------
// Logic
// ---------------------------------------------------------------------

static void tick_handler(struct tm *tick_time, TimeUnits units_changed) {
  (void)tick_time;
  (void)units_changed;

  if (s_state == STATE_RUNNING) {
    if (elapsed_now() >= next_target_s()) {
      s_state = STATE_ALERT;
      vibrate_alert();
    }
  } else if (s_state == STATE_ALERT) {
    int ov = elapsed_now() - next_target_s();
    if (ov > 0 && (ov % ALERT_REMINDER_S) == 0) {
      vibrate_alert();  // keep nagging until acknowledged
    }
  }
  update_ui();
}

// ---------------------------------------------------------------------
// Click handling
// ---------------------------------------------------------------------

static void select_click_handler(ClickRecognizerRef recognizer, void *context) {
  time_t now = time(NULL);
  switch (s_state) {
    case STATE_IDLE:
      s_start_epoch = now;
      s_paused_acc = 0;
      s_pause_epoch = 0;
      s_check_idx = 0;
      s_state = STATE_RUNNING;
      break;
    case STATE_RUNNING:
      s_pause_epoch = now;
      s_state = STATE_PAUSED;
      break;
    case STATE_PAUSED:
      s_paused_acc += (int)difftime(now, s_pause_epoch);
      s_state = STATE_RUNNING;
      break;
    case STATE_ALERT:
      vibes_cancel();
      advance_check();
      s_state = STATE_RUNNING;
      break;
  }
  save_session();
  refresh_wakeup();
  update_ui();
}

static void up_click_handler(ClickRecognizerRef recognizer, void *context) {
  // "Vitals taken early" - jump ahead to the next scheduled check.
  if (s_state == STATE_IDLE) return;
  if (s_state == STATE_ALERT) {
    vibes_cancel();
  }
  advance_check();
  save_session();
  refresh_wakeup();
  update_ui();
}

static void down_long_click_handler(ClickRecognizerRef recognizer, void *context) {
  // Full reset of the session.
  vibes_short_pulse();
  s_state = STATE_IDLE;
  s_start_epoch = 0;
  s_paused_acc = 0;
  s_pause_epoch = 0;
  s_check_idx = 0;
  wakeup_cancel_all();
  save_session();
  update_ui();
}

static void click_config_provider(void *context) {
  window_single_click_subscribe(BUTTON_ID_SELECT, select_click_handler);
  window_single_click_subscribe(BUTTON_ID_UP, up_click_handler);
  window_long_click_subscribe(BUTTON_ID_DOWN, 0, down_long_click_handler, NULL);
}

// ---------------------------------------------------------------------
// Window lifecycle
// ---------------------------------------------------------------------

static void window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(root);
  const int16_t w = bounds.size.w;
  const int16_t h = bounds.size.h;

  window_set_background_color(window, GColorBlack);

  // --- Title -----------------------------------------------------------
  s_tl_title = text_layer_create(GRect(0, 2, w, 22));
  text_layer_set_font(s_tl_title, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD));
  text_layer_set_text_alignment(s_tl_title, GTextAlignmentCenter);
  text_layer_set_background_color(s_tl_title, GColorClear);
  text_layer_set_text_color(s_tl_title, GColorWhite);
  text_layer_set_text(s_tl_title, "VITALS TIMER");

  // --- Big countdown ----------------------------------------------------
  s_tl_countdown = text_layer_create(GRect(0, 30, w, 56));
  text_layer_set_font(s_tl_countdown, fonts_get_system_font(FONT_KEY_BITHAM_42_BOLD));
  text_layer_set_text_alignment(s_tl_countdown, GTextAlignmentCenter);
  text_layer_set_background_color(s_tl_countdown, GColorClear);
  text_layer_set_text_color(s_tl_countdown, GColorWhite);
  text_layer_set_overflow_mode(s_tl_countdown, GTextOverflowModeTrailingEllipsis);

  // --- Info line (wraps, up to 2 lines) ----------------------------------
  s_tl_info = text_layer_create(GRect(6, 96, w - 12, 44));
  text_layer_set_font(s_tl_info, fonts_get_system_font(FONT_KEY_GOTHIC_18));
  text_layer_set_text_alignment(s_tl_info, GTextAlignmentCenter);
  text_layer_set_background_color(s_tl_info, GColorClear);
  text_layer_set_text_color(s_tl_info, GColorWhite);
  text_layer_set_overflow_mode(s_tl_info, GTextOverflowModeWordWrap);

  // --- Status line (fills remaining space, wraps) ------------------------
  s_tl_status = text_layer_create(GRect(6, 146, w - 12, h - 149));
  text_layer_set_font(s_tl_status, fonts_get_system_font(FONT_KEY_GOTHIC_14));
  text_layer_set_text_alignment(s_tl_status, GTextAlignmentCenter);
  text_layer_set_background_color(s_tl_status, GColorClear);
  text_layer_set_text_color(s_tl_status, GColorLightGray);
  text_layer_set_overflow_mode(s_tl_status, GTextOverflowModeWordWrap);

  layer_add_child(root, text_layer_get_layer(s_tl_title));
  layer_add_child(root, text_layer_get_layer(s_tl_countdown));
  layer_add_child(root, text_layer_get_layer(s_tl_info));
  layer_add_child(root, text_layer_get_layer(s_tl_status));

  window_set_click_config_provider(window, click_config_provider);

  update_ui();
}

static void window_unload(Window *window) {
  save_session();
  text_layer_destroy(s_tl_title);
  text_layer_destroy(s_tl_countdown);
  text_layer_destroy(s_tl_info);
  text_layer_destroy(s_tl_status);
}

static void init(void) {
  s_window = window_create();
  window_set_window_handlers(s_window, (WindowHandlers) {
    .load = window_load,
    .unload = window_unload,
  });
  window_stack_push(s_window, true);

  wakeup_set_handler(wakeup_handler);

  load_session();

  // Buzz immediately if we were relaunched with a check already due
  // (scheduled wakeup, or notify-if-missed after the watch was off).
  if (s_state == STATE_ALERT) {
    vibrate_alert();
  }

  refresh_wakeup();
  update_ui();

  tick_timer_service_subscribe(SECOND_UNIT, tick_handler);
}

static void deinit(void) {
  tick_timer_service_unsubscribe();
  save_session();
  window_destroy(s_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
