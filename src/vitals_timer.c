/*
 * Vitals Timer - "IV Infusion Timer" watchapp for Pebble Time 2 (basalt)
 *
 * Alerts for a vitals check at 15, 30, 45, 75, and 105 minutes from
 * session start, then once per hour (165, 225, 315, ... minutes)
 * until the session is reset.
 *
 * Layout is derived from the actual screen bounds (200x228 on the
 * Time 2, 144x168 on aplite) so nothing runs off the edges; the info
 * and status lines wrap onto up to two lines.
 *
 * Buttons:
 *   SELECT (short)  IDLE -> start, RUNNING -> pause, PAUSED -> resume
 *                   ALERT -> acknowledge, continue to next check
 *   UP    (short)   "Check done early": jump to next scheduled check
 *   DOWN  (long)    Reset entire session
 *   BACK            Exit app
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
static int  s_elapsed_s   = 0;   // total seconds the session has run
static int  s_alert_ticks = 0;   // seconds the current alert has been outstanding
static int  s_check_idx   = 0;   // index of the check we are counting toward

static char s_buf_countdown[16];
static char s_buf_info[48];
static char s_buf_status[64];

// ---------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------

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
  while (next_target_s() <= s_elapsed_s) {
    s_check_idx++;
  }
}

static void vibrate_alert(void) {
  static const uint32_t segments[] = { 350, 200, 350, 200, 700 };
  VibePattern pattern = {
    .durations = segments,
    .num_segments = 5
  };
  vibes_enqueue_custom_pattern(pattern);
}

static void fmt_elapsed(char *buf, size_t n) {
  int h = s_elapsed_s / 3600;
  int m = (s_elapsed_s / 60) % 60;
  int s = s_elapsed_s % 60;
  if (h > 0) {
    snprintf(buf, n, "%d:%02d:%02d", h, m, s);
  } else {
    snprintf(buf, n, "%d:%02d", m, s);
  }
}

// Alert tinting is done on the window background so the whole screen
// (including margins between text layers) changes color.
static void apply_theme(bool alert) {
  window_set_background_color(s_window, alert ? GColorRed : GColorBlack);
}

// ---------------------------------------------------------------------
// UI
// ---------------------------------------------------------------------

static void update_ui(void) {
  apply_theme(s_state == STATE_ALERT);

  if (s_state == STATE_ALERT) {
    snprintf(s_buf_countdown, sizeof(s_buf_countdown), "NOW!");
    snprintf(s_buf_info, sizeof(s_buf_info), "VITALS CHECK #%d DUE", s_check_idx + 1);
    int ov_m = s_alert_ticks / 60;
    int ov_s = s_alert_ticks % 60;
    snprintf(s_buf_status, sizeof(s_buf_status),
             "OVERDUE %d:%02d - SELECT = DONE", ov_m, ov_s);
  } else {
    int remaining = next_target_s() - s_elapsed_s;
    if (remaining < 0) remaining = 0;
    int rem_m = remaining / 60;
    int rem_s = remaining % 60;
    if (rem_m >= 60) {
      snprintf(s_buf_countdown, sizeof(s_buf_countdown),
               "%d:%02d:%02d", rem_m / 60, rem_m % 60, rem_s);
    } else {
      snprintf(s_buf_countdown, sizeof(s_buf_countdown),
               "%02d:%02d", rem_m, rem_s);
    }

    snprintf(s_buf_info, sizeof(s_buf_info), "Check #%d due at %d min",
             s_check_idx + 1, next_target_s() / 60);

    if (s_state == STATE_IDLE) {
      snprintf(s_buf_status, sizeof(s_buf_status), "PRESS SELECT TO START");
    } else {
      char eb[12];
      fmt_elapsed(eb, sizeof(eb));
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
  switch (s_state) {
    case STATE_RUNNING:
      s_elapsed_s++;
      if (s_elapsed_s >= next_target_s()) {
        // Check is due.
        s_state = STATE_ALERT;
        s_alert_ticks = 0;
        vibrate_alert();
      }
      update_ui();
      break;

    case STATE_ALERT:
      s_alert_ticks++;
      if (s_alert_ticks % ALERT_REMINDER_S == 0) {
        vibrate_alert();  // keep nagging until acknowledged
      }
      update_ui();
      break;

    default:
      break;  // IDLE / PAUSED: nothing to do per second
  }
}

// ---------------------------------------------------------------------
// Click handling
// ---------------------------------------------------------------------

static void select_click_handler(ClickRecognizerRef recognizer, void *context) {
  switch (s_state) {
    case STATE_IDLE:
      s_state = STATE_RUNNING;
      break;
    case STATE_RUNNING:
      s_state = STATE_PAUSED;
      break;
    case STATE_PAUSED:
      s_state = STATE_RUNNING;
      break;
    case STATE_ALERT:
      vibes_cancel();
      advance_check();
      s_state = STATE_RUNNING;
      break;
  }
  update_ui();
}

static void up_click_handler(ClickRecognizerRef recognizer, void *context) {
  // "Vitals taken early" - jump ahead to the next scheduled check.
  if (s_state == STATE_IDLE) return;
  if (s_state == STATE_ALERT) {
    vibes_cancel();
  }
  advance_check();
  update_ui();
}

static void down_long_click_handler(ClickRecognizerRef recognizer, void *context) {
  // Full reset of the session.
  vibes_short_pulse();
  s_state = STATE_IDLE;
  s_elapsed_s = 0;
  s_alert_ticks = 0;
  s_check_idx = 0;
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
  tick_timer_service_subscribe(SECOND_UNIT, tick_handler);
}

static void deinit(void) {
  tick_timer_service_unsubscribe();
  window_destroy(s_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
