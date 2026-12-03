#include <pebble.h>

// Must match MAX_TASKS in src/pkjs/index.js and the TASK_n / TASK_n_UID
// message keys in package.json.
#define MAX_TASKS 20
#define MAX_TASK_LEN 128
#define MAX_UID_LEN 40
#define MAX_VOICE_LEN 256
#define TASK_ROW_H 48
#define TASK_VISIBLE_ROWS 4
#define TASK_LIST_TOP PBL_IF_ROUND_ELSE(44, 34)
#define CONFIRM_DISPLAY_MS 2000
#define PERSIST_KEY_CONFIGURED 1

// A selected task too long for its row scrolls into view: it waits, then
// moves left at a steady pace until the end shows, waits, and repeats. The
// position comes from the clock, not from counting timer ticks, so the speed
// is the same however fast or slowly the watch redraws.
#define MARQUEE_FRAME_MS 40
#define MARQUEE_PAUSE_MS 1500
#define MARQUEE_SPEED_PX_PER_S 25

typedef enum {
  STATE_UNCONFIGURED,
  STATE_IDLE,
  STATE_DICTATING,
  STATE_SENDING,
  STATE_SENT_OK,
  STATE_ERROR,
  STATE_LOADING_TASKS,
  STATE_SHOWING_TASKS
} AppState;

static const char *state_name(AppState s) {
  switch (s) {
    case STATE_UNCONFIGURED: return "UNCONFIGURED";
    case STATE_IDLE: return "IDLE";
    case STATE_DICTATING: return "DICTATING";
    case STATE_SENDING: return "SENDING";
    case STATE_SENT_OK: return "SENT_OK";
    case STATE_ERROR: return "ERROR";
    case STATE_LOADING_TASKS: return "LOADING_TASKS";
    case STATE_SHOWING_TASKS: return "SHOWING_TASKS";
  }
  return "?";
}

static Window *s_main_window;
static Layer *s_canvas_layer;


static DictationSession *s_dictation_session;
static char s_transcription[MAX_VOICE_LEN];
static char s_tasks[MAX_TASKS][MAX_TASK_LEN];
static char s_task_uids[MAX_TASKS][MAX_UID_LEN];
static int s_task_count = 0;
static int s_task_total = 0;
static AppState s_state = STATE_UNCONFIGURED;
static char s_error_msg[64];
static int s_selected_task = 0;
static int s_scroll_offset = 0;
static AppTimer *s_confirm_timer;
static bool s_touch_enabled;
static AppTimer *s_marquee_timer;
static int s_marquee_overflow;
static int64_t s_marquee_start_ms;
static Layer *s_marquee_layer;

static void refresh_display(void);
static void confirm_timer_callback(void *data);
static void marquee_stop(void);
static void marquee_restart(void);

static void confirm_timer_cancel(void) {
  if (s_confirm_timer) {
    app_timer_cancel(s_confirm_timer);
    s_confirm_timer = NULL;
  }
}

static void set_state(AppState new_state) {
  if (new_state != STATE_SENT_OK) confirm_timer_cancel();
  APP_LOG(APP_LOG_LEVEL_INFO, "%s -> %s", state_name(s_state), state_name(new_state));
  s_state = new_state;
#if defined(PBL_TOUCH)
  // Only the task list handles touches itself; elsewhere the system bridge
  // turns them into button presses (and provides the back-swipe).
  window_set_touch_bridge_disabled(s_main_window, new_state == STATE_SHOWING_TASKS);
#endif
  if (new_state == STATE_SENT_OK) {
    s_confirm_timer = app_timer_register(CONFIRM_DISPLAY_MS, confirm_timer_callback, NULL);
  } else if (new_state == STATE_SHOWING_TASKS) {
    marquee_restart();
  } else {
    marquee_stop();
    if (s_marquee_layer) layer_set_hidden(s_marquee_layer, true);
  }
  refresh_display();
}

static void set_error(const char *message) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "%s", message);
  snprintf(s_error_msg, sizeof(s_error_msg), "%s", message);
  set_state(STATE_ERROR);
}

static void set_error_code(const char *what, int code) {
  APP_LOG(APP_LOG_LEVEL_ERROR, "%s %d", what, code);
  snprintf(s_error_msg, sizeof(s_error_msg), "%s %d", what, code);
  set_state(STATE_ERROR);
}

// Sends a message to the phone. On failure the watch shows an error instead
// of waiting forever for a reply that will never come.
static bool send_to_phone(void) {
  AppMessageResult result = app_message_outbox_send();
  if (result != APP_MSG_OK) {
    set_error_code("Send fail", (int)result);
    return false;
  }
  return true;
}

static bool outbox_begin(DictionaryIterator **iter) {
  AppMessageResult result = app_message_outbox_begin(iter);
  if (result != APP_MSG_OK) {
    set_error_code("Outbox fail", (int)result);
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Home Assistant communication via AppMessage
// ---------------------------------------------------------------------------

static void send_task_to_ha(const char *text) {
  DictionaryIterator *iter;
  if (!outbox_begin(&iter)) return;
  dict_write_cstring(iter, MESSAGE_KEY_VOICE_TEXT, text);
  dict_write_uint8(iter, MESSAGE_KEY_SEND_TO_HA, 1);
  set_state(STATE_SENDING);
  send_to_phone();
}

static void request_tasks(void) {
  DictionaryIterator *iter;
  if (!outbox_begin(&iter)) return;
  dict_write_uint8(iter, MESSAGE_KEY_REQUEST_TASKS, 1);
  s_task_count = 0;
  set_state(STATE_LOADING_TASKS);
  send_to_phone();
}

// ---------------------------------------------------------------------------
// AppMessage callbacks
// ---------------------------------------------------------------------------

// The TASK_n message keys, in order. Each also has a TASK_n_UID twin.
// MESSAGE_KEY_* are runtime variables, so the arrays are filled in init().
#define TASK_KEY_LIST(X) \
  X(TASK_1) X(TASK_2) X(TASK_3) X(TASK_4) X(TASK_5) \
  X(TASK_6) X(TASK_7) X(TASK_8) X(TASK_9) X(TASK_10) \
  X(TASK_11) X(TASK_12) X(TASK_13) X(TASK_14) X(TASK_15) \
  X(TASK_16) X(TASK_17) X(TASK_18) X(TASK_19) X(TASK_20)

static uint32_t TASK_KEYS[MAX_TASKS];
static uint32_t TASK_UID_KEYS[MAX_TASKS];

#define TASK_KEY_ASSIGN(name) *out++ = MESSAGE_KEY_##name;
#define TASK_UID_KEY_ASSIGN(name) *out++ = MESSAGE_KEY_##name##_UID;

static void init_task_keys(void) {
  uint32_t *out = TASK_KEYS;
  TASK_KEY_LIST(TASK_KEY_ASSIGN)
  out = TASK_UID_KEYS;
  TASK_KEY_LIST(TASK_UID_KEY_ASSIGN)
}

static void inbox_received_callback(DictionaryIterator *iterator, void *context) {
  Tuple *status_tuple = dict_find(iterator, MESSAGE_KEY_HA_STATUS);
  Tuple *error_tuple = dict_find(iterator, MESSAGE_KEY_ERROR_MSG);
  Tuple *count_tuple = dict_find(iterator, MESSAGE_KEY_TASK_COUNT);
  Tuple *configured_tuple = dict_find(iterator, MESSAGE_KEY_HA_CONFIGURED);

  if (configured_tuple) {
    // Remember this so the app opens straight to the idle screen next time
    // instead of showing the setup screen until the phone checks in.
    persist_write_bool(PERSIST_KEY_CONFIGURED, true);
    if (s_state == STATE_UNCONFIGURED) set_state(STATE_IDLE);
    return;
  }

  if (error_tuple) {
    set_error(error_tuple->value->cstring);
    return;
  }

  if (status_tuple) {
    if (status_tuple->value->int32 == 1) {
      vibes_short_pulse();
      set_state(STATE_SENT_OK);
    } else {
      set_error("HA error");
    }
    return;
  }

  if (count_tuple) {
    s_task_count = count_tuple->value->int32;
    if (s_task_count < 0) s_task_count = 0;
    if (s_task_count > MAX_TASKS) s_task_count = MAX_TASKS;

    Tuple *total_tuple = dict_find(iterator, MESSAGE_KEY_TASK_TOTAL);
    s_task_total = total_tuple ? total_tuple->value->int32 : s_task_count;

    for (int i = 0; i < s_task_count; i++) {
      Tuple *task = dict_find(iterator, TASK_KEYS[i]);
      Tuple *uid = dict_find(iterator, TASK_UID_KEYS[i]);
      snprintf(s_tasks[i], MAX_TASK_LEN, "%s", task ? task->value->cstring : "");
      snprintf(s_task_uids[i], MAX_UID_LEN, "%s", uid ? uid->value->cstring : "");
    }
    APP_LOG(APP_LOG_LEVEL_INFO, "Got %d of %d tasks", s_task_count, s_task_total);
    s_selected_task = 0;
    s_scroll_offset = 0;
    set_state(STATE_SHOWING_TASKS);
  }
}

static void inbox_dropped_callback(AppMessageResult reason, void *context) {
  set_error_code("Msg dropped", (int)reason);
}

static void outbox_failed_callback(DictionaryIterator *iterator,
                                    AppMessageResult reason, void *context) {
  set_error_code("Send fail", (int)reason);
}

static void outbox_sent_callback(DictionaryIterator *iterator, void *context) {
  APP_LOG(APP_LOG_LEVEL_INFO, "Phone received message");
}

// ---------------------------------------------------------------------------
// Dictation
// ---------------------------------------------------------------------------

static const char *dictation_error(DictationSessionStatus status) {
  switch (status) {
    case DictationSessionStatusFailureTranscriptionRejected:
      return "Rejected: confirm the text next time";
    case DictationSessionStatusFailureTranscriptionRejectedWithError:
      return "Dictation error";
    case DictationSessionStatusFailureSystemAborted:
      return "Dictation aborted";
    case DictationSessionStatusFailureNoSpeechDetected:
      return "No speech detected";
    case DictationSessionStatusFailureConnectivityError:
      return "No phone connection";
    case DictationSessionStatusFailureDisabled:
      return "Dictation is off";
    case DictationSessionStatusFailureInternalError:
      return "Dictation failed";
    case DictationSessionStatusFailureRecognizerError:
      return "Recognizer error";
    default:
      return "Dictation cancelled";
  }
}

static void dictation_callback(DictationSession *session,
                               DictationSessionStatus status,
                               char *transcription, void *context) {
  if (status == DictationSessionStatusSuccess) {
    snprintf(s_transcription, MAX_VOICE_LEN, "%s", transcription);
    APP_LOG(APP_LOG_LEVEL_INFO, "Heard: %s", s_transcription);
    send_task_to_ha(s_transcription);
  } else {
    APP_LOG(APP_LOG_LEVEL_WARNING, "Dictation failed: %d", (int)status);
    set_error(dictation_error(status));
  }
}

// ---------------------------------------------------------------------------
// Display
// ---------------------------------------------------------------------------

// Horizontal inset that keeps content spanning y0..y1 inside the circle of a
// round display. Zero on rectangular screens, so every screen can share one
// layout and only inset where the corners would otherwise clip.
static int circle_inset(GRect bounds, int y0, int y1) {
#if defined(PBL_ROUND)
  int r = bounds.size.w / 2;
  int cy = bounds.size.h / 2;
  int dy = y1 - cy;
  if (cy - y0 > dy) dy = cy - y0;
  if (dy > r) dy = r;
  int inside = r * r - dy * dy;
  int half = 0;
  while ((half + 1) * (half + 1) <= inside) half++;
  return r - half;
#else
  (void)bounds; (void)y0; (void)y1;
  return 0;
#endif
}

// Keeps the selected task on screen.
static void ensure_selection_visible(void) {
  if (s_selected_task >= s_task_count) s_selected_task = s_task_count - 1;
  if (s_selected_task < 0) s_selected_task = 0;
  if (s_selected_task < s_scroll_offset) {
    s_scroll_offset = s_selected_task;
  } else if (s_selected_task >= s_scroll_offset + TASK_VISIBLE_ROWS) {
    s_scroll_offset = s_selected_task - TASK_VISIBLE_ROWS + 1;
  }
  if (s_scroll_offset < 0) s_scroll_offset = 0;
}

static GFont task_font(void) {
  return fonts_get_system_font(FONT_KEY_GOTHIC_24);
}

// Where the selected row sits and how wide its text box is.
static void selected_row_layout(GRect bounds, GRect *pill, GRect *text) {
  int row = s_selected_task - s_scroll_offset;
  int y = TASK_LIST_TOP + row * TASK_ROW_H;
  int h = TASK_ROW_H - 4;
  int inset = circle_inset(bounds, y, y + h) + 4;
  *pill = GRect(inset, y, bounds.size.w - 2 * inset, h);
  *text = GRect(inset + 12, y + 8, bounds.size.w - 2 * inset - 24, 28);
}

static int64_t now_ms(void) {
  time_t s;
  uint16_t ms = time_ms(&s, NULL);
  return (int64_t)s * 1000 + ms;
}

// Pixels the text is shifted left right now: hold at the start, scroll, hold
// at the end, then wrap around to the start.
static int marquee_offset(void) {
  int scroll_ms = s_marquee_overflow * 1000 / MARQUEE_SPEED_PX_PER_S;
  int cycle_ms = MARQUEE_PAUSE_MS + scroll_ms + MARQUEE_PAUSE_MS;
  int64_t t = (now_ms() - s_marquee_start_ms) % cycle_ms;
  if (t < MARQUEE_PAUSE_MS) return 0;
  if (t > MARQUEE_PAUSE_MS + scroll_ms) return s_marquee_overflow;
  return (t - MARQUEE_PAUSE_MS) * MARQUEE_SPEED_PX_PER_S / 1000;
}

// Paces the redraws while the text is moving.
static void marquee_frame_callback(void *data) {
  s_marquee_timer = NULL;
  if (s_state != STATE_SHOWING_TASKS || s_marquee_overflow <= 0) return;
  // Only the scrolling row is redrawn, not the whole screen: that keeps the
  // frame rate up on the watch, where re-rendering every row would not fit
  // in a 40 ms frame.
  layer_mark_dirty(s_marquee_layer);
  s_marquee_timer = app_timer_register(MARQUEE_FRAME_MS, marquee_frame_callback, NULL);
}

static void marquee_stop(void) {
  if (s_marquee_timer) {
    app_timer_cancel(s_marquee_timer);
    s_marquee_timer = NULL;
  }
}

// The selected task's text, in a layer sized to its row's text area. The
// layer clips the drawing to that area, so the text can be shifted without
// spilling over the pill's padding or the background.
static void marquee_layer_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);
  graphics_context_set_fill_color(ctx, GColorPictonBlue);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);
  graphics_context_set_text_color(ctx, GColorBlack);
  GRect text = GRect(-marquee_offset(), 0, bounds.size.w + s_marquee_overflow, bounds.size.h);
  graphics_draw_text(ctx, s_tasks[s_selected_task], task_font(),
                     text, GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentLeft, NULL);
}

// Call whenever the selection or the list changes: measures the selected
// task against its row and starts scrolling only if it does not fit.
static void marquee_restart(void) {
  marquee_stop();
  s_marquee_overflow = 0;
  if (s_state != STATE_SHOWING_TASKS || !s_canvas_layer || !s_marquee_layer) return;
  ensure_selection_visible();

  GRect pill, text;
  selected_row_layout(layer_get_bounds(s_canvas_layer), &pill, &text);
  layer_set_frame(s_marquee_layer, text);
  layer_set_hidden(s_marquee_layer, false);

  GSize size = graphics_text_layout_get_content_size(
      s_tasks[s_selected_task], task_font(), GRect(0, 0, 2000, 28),
      GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft);
  s_marquee_overflow = size.w - text.size.w;
  if (s_marquee_overflow > 0) {
    APP_LOG(APP_LOG_LEVEL_INFO, "Marquee %d px", s_marquee_overflow);
    s_marquee_start_ms = now_ms();
    s_marquee_timer = app_timer_register(MARQUEE_FRAME_MS, marquee_frame_callback, NULL);
  }
  refresh_display();
}

static void draw_setup_screen(GContext *ctx, GRect bounds) {
  graphics_context_set_fill_color(ctx, GColorPictonBlue);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  int cx = bounds.size.w / 2;
  int cy = bounds.size.h / 2;

  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, GPoint(cx, cy - 40), 26);

  graphics_context_set_fill_color(ctx, GColorPictonBlue);
  graphics_fill_rect(ctx, GRect(cx - 2, cy - 55, 4, 14), 2, GCornersAll);
  graphics_fill_rect(ctx, GRect(cx - 2, cy - 34, 4, 4), 1, GCornersAll);

  int r = 26;
  int teeth = 8;
  for (int i = 0; i < teeth; i++) {
    int angle = (TRIG_MAX_ANGLE / teeth) * i;
    int tx = cx + (r * sin_lookup(angle)) / TRIG_MAX_RATIO;
    int ty = cy - 40 + (r * cos_lookup(angle)) / TRIG_MAX_RATIO;
    graphics_fill_circle(ctx, GPoint(tx, ty), 5);
  }

  GRect label1 = GRect(0, cy + 4, bounds.size.w, 28);
  graphics_draw_text(ctx, "Setup Required",
                     fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                     label1, GTextOverflowModeWordWrap,
                     GTextAlignmentCenter, NULL);

  int inset = circle_inset(bounds, cy + 34, cy + 74);
  GRect label2 = GRect(10 + inset, cy + 34, bounds.size.w - 20 - 2 * inset, 40);
  graphics_draw_text(ctx, "Open Pebble app Settings to configure Home Assistant",
                     fonts_get_system_font(FONT_KEY_GOTHIC_18),
                     label2, GTextOverflowModeWordWrap,
                     GTextAlignmentCenter, NULL);
}

static void draw_up_arrow(GContext *ctx, int cx, int cy) {
  graphics_context_set_fill_color(ctx, GColorWhite);
  GPoint pts[] = {{0, -8}, {-7, 2}, {-3, 2}, {-3, 9}, {3, 9}, {3, 2}, {7, 2}};
  GPath *arrow = gpath_create(&(GPathInfo){.num_points = 7, .points = pts});
  gpath_move_to(arrow, GPoint(cx, cy));
  gpath_draw_filled(ctx, arrow);
  gpath_destroy(arrow);
}

static void draw_idle_screen(GContext *ctx, GRect bounds) {
  graphics_context_set_fill_color(ctx, GColorPictonBlue);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  // Top right on a rectangle; centered on a round display, where the
  // corner is outside the circle.
  draw_up_arrow(ctx, PBL_IF_ROUND_ELSE(bounds.size.w / 2, bounds.size.w - 20),
                PBL_IF_ROUND_ELSE(22, 14));

  int cx = bounds.size.w / 2;
  int cy = bounds.size.h / 2;

  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, GPoint(cx, cy - 28), 30);
  graphics_context_set_fill_color(ctx, GColorRed);
  graphics_fill_circle(ctx, GPoint(cx, cy - 28), 22);

  GRect label = GRect(0, cy + 14, bounds.size.w, 30);
  graphics_draw_text(ctx, s_touch_enabled ? "Tap to record" : "SELECT to record",
                     fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                     label, GTextOverflowModeWordWrap,
                     GTextAlignmentCenter, NULL);
}

static void draw_sending_screen(GContext *ctx, GRect bounds) {
  graphics_context_set_fill_color(ctx, GColorOrange);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  int cx = bounds.size.w / 2;
  int cy = bounds.size.h / 2;

  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, GPoint(cx, cy - 18), 20);
  graphics_context_set_fill_color(ctx, GColorOrange);
  graphics_fill_circle(ctx, GPoint(cx, cy - 18), 16);
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, GPoint(cx, cy - 18), 5);

  GRect label = GRect(0, cy + 18, bounds.size.w, 30);
  graphics_draw_text(ctx, "Sending...",
                     fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                     label, GTextOverflowModeWordWrap,
                     GTextAlignmentCenter, NULL);
}

static void draw_check_mark(GContext *ctx, GPoint center, int radius, GColor color) {
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, center, radius);
  graphics_context_set_stroke_color(ctx, color);
  graphics_context_set_stroke_width(ctx, 5);
  graphics_draw_line(ctx, GPoint(center.x - 14, center.y), GPoint(center.x - 4, center.y + 12));
  graphics_draw_line(ctx, GPoint(center.x - 4, center.y + 12), GPoint(center.x + 16, center.y - 14));
}

static void draw_success_screen(GContext *ctx, GRect bounds) {
  graphics_context_set_fill_color(ctx, GColorIslamicGreen);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  int cx = bounds.size.w / 2;
  int cy = bounds.size.h / 2;

  draw_check_mark(ctx, GPoint(cx, cy - 20), 30, GColorIslamicGreen);

  GRect label = GRect(0, cy + 24, bounds.size.w, 34);
  graphics_draw_text(ctx, "Added",
                     fonts_get_system_font(FONT_KEY_BITHAM_30_BLACK),
                     label, GTextOverflowModeWordWrap,
                     GTextAlignmentCenter, NULL);
}

static void draw_error_screen(GContext *ctx, GRect bounds) {
  graphics_context_set_fill_color(ctx, GColorRed);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  GRect title = GRect(0, 70, bounds.size.w, 34);
  graphics_draw_text(ctx, "Oops",
                     fonts_get_system_font(FONT_KEY_BITHAM_30_BLACK),
                     title, GTextOverflowModeWordWrap,
                     GTextAlignmentCenter, NULL);

  int inset = circle_inset(bounds, 115, 195);
  GRect msg = GRect(15 + inset, 115, bounds.size.w - 30 - 2 * inset, 80);
  graphics_draw_text(ctx, s_error_msg,
                     fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
                     msg, GTextOverflowModeWordWrap,
                     GTextAlignmentCenter, NULL);
}

static void draw_loading_screen(GContext *ctx, GRect bounds) {
  graphics_context_set_fill_color(ctx, GColorVividCerulean);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  GRect center = GRect(0, 90, bounds.size.w, 34);
  graphics_draw_text(ctx, "Loading...",
                     fonts_get_system_font(FONT_KEY_BITHAM_30_BLACK),
                     center, GTextOverflowModeWordWrap,
                     GTextAlignmentCenter, NULL);
}

// A dark list in the style of the system menus: one calm background, text
// only, and a single accent for the selected row. The earlier design filled
// every row in a different saturated blue, which striped the whole screen.
static void draw_tasks_header(GContext *ctx, GRect bounds) {
#if defined(PBL_ROUND)
  // Both placed where the circle is wide enough at the top.
  int cx = bounds.size.w / 2;
  GRect title = GRect(cx - 74, 10, 80, 26);
  GRect counter = GRect(cx - 4, 14, 72, 20);
#else
  GRect title = GRect(12, 4, bounds.size.w - 24, 26);
  GRect counter = GRect(12, 8, bounds.size.w - 24, 20);
#endif
  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, "Tasks",
                     fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                     title, GTextOverflowModeWordWrap,
                     GTextAlignmentLeft, NULL);

  // Show how many of the list's items are on the watch when some were cut.
  if (s_task_count > 0) {
    char count[24];
    if (s_task_total > s_task_count) {
      snprintf(count, sizeof(count), "%d/%d", s_task_count, s_task_total);
    } else {
      snprintf(count, sizeof(count), "%d", s_task_total);
    }
    graphics_context_set_text_color(ctx, GColorPictonBlue);
    graphics_draw_text(ctx, count,
                       fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
                       counter, GTextOverflowModeTrailingEllipsis,
                       GTextAlignmentRight, NULL);
  }

  int line_y = TASK_LIST_TOP - 5;
  int inset = circle_inset(bounds, line_y, line_y) + 12;
  graphics_context_set_fill_color(ctx, GColorDukeBlue);
  graphics_fill_rect(ctx, GRect(inset, line_y, bounds.size.w - 2 * inset, 1), 0, GCornerNone);
}

static void draw_tasks_screen(GContext *ctx, GRect bounds) {
  graphics_context_set_fill_color(ctx, GColorOxfordBlue);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  draw_tasks_header(ctx, bounds);

  if (s_task_count == 0) {
    int cx = bounds.size.w / 2;
    int cy = bounds.size.h / 2;
    draw_check_mark(ctx, GPoint(cx, cy - 24), 30, GColorIslamicGreen);
    graphics_context_set_text_color(ctx, GColorWhite);
    graphics_draw_text(ctx, "All clear!",
                       fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                       GRect(0, cy + 22, bounds.size.w, 30), GTextOverflowModeWordWrap,
                       GTextAlignmentCenter, NULL);
    return;
  }

  ensure_selection_visible();

  int list_top = TASK_LIST_TOP;

  for (int row = 0; row < TASK_VISIBLE_ROWS; row++) {
    int i = s_scroll_offset + row;
    if (i >= s_task_count) break;

    int y = list_top + row * TASK_ROW_H;
    int h = TASK_ROW_H - 4;
    // On a round display each row is narrowed to where the circle is wide
    // enough for it, so text at the top and bottom rows is never clipped.
    int inset = circle_inset(bounds, y, y + h) + 4;
    int width = bounds.size.w - 2 * inset;

    bool selected = (i == s_selected_task);
    if (selected) {
      graphics_context_set_fill_color(ctx, GColorPictonBlue);
      graphics_fill_rect(ctx, GRect(inset, y, width, h), 6, GCornersAll);
      // The text of the selected row is drawn by s_marquee_layer on top.
      continue;
    }

    GRect text = GRect(inset + 12, y + 8, width - 24, 28);
    graphics_context_set_text_color(ctx, GColorWhite);
    graphics_draw_text(ctx, s_tasks[i], task_font(),
                       text, GTextOverflowModeTrailingEllipsis,
                       GTextAlignmentLeft, NULL);
  }

#if !defined(PBL_ROUND)
  // The header count stands in for a scrollbar on a round display, where a
  // bar along the edge would be clipped by the circle.
  int list_h = bounds.size.h - list_top;
  int total_h = s_task_count * TASK_ROW_H;
  if (total_h > list_h) {
    int bar_h = list_h - 4;
    int thumb_h = (bar_h * list_h) / total_h;
    if (thumb_h < 6) thumb_h = 6;
    int thumb_y = list_top + 2 + (bar_h - thumb_h) * s_scroll_offset / (s_task_count - TASK_VISIBLE_ROWS);

    graphics_context_set_fill_color(ctx, GColorDukeBlue);
    graphics_fill_rect(ctx, GRect(bounds.size.w - 4, list_top + 2, 3, bar_h), 1, GCornersAll);
    graphics_context_set_fill_color(ctx, GColorPictonBlue);
    graphics_fill_rect(ctx, GRect(bounds.size.w - 4, thumb_y, 3, thumb_h), 1, GCornersAll);
  }
#endif
}

static void canvas_update_proc(Layer *layer, GContext *ctx) {
  GRect bounds = layer_get_bounds(layer);

  switch (s_state) {
    case STATE_UNCONFIGURED:
      draw_setup_screen(ctx, bounds);
      break;
    case STATE_IDLE:
      draw_idle_screen(ctx, bounds);
      break;
    case STATE_DICTATING:
      graphics_context_set_fill_color(ctx, GColorPictonBlue);
      graphics_fill_rect(ctx, bounds, 0, GCornerNone);
      break;
    case STATE_SENDING:
      draw_sending_screen(ctx, bounds);
      break;
    case STATE_SENT_OK:
      draw_success_screen(ctx, bounds);
      break;
    case STATE_ERROR:
      draw_error_screen(ctx, bounds);
      break;
    case STATE_LOADING_TASKS:
      draw_loading_screen(ctx, bounds);
      break;
    case STATE_SHOWING_TASKS:
      draw_tasks_screen(ctx, bounds);
      break;
  }
}

static void refresh_display(void) {
  if (s_canvas_layer) layer_mark_dirty(s_canvas_layer);
}

// ---------------------------------------------------------------------------
// Button handlers
// ---------------------------------------------------------------------------

static void complete_selected_task(void) {
  if (s_selected_task < 0 || s_selected_task >= s_task_count) return;

  DictionaryIterator *iter;
  if (!outbox_begin(&iter)) return;
  // Prefer the stable uid; HA also accepts the summary when no uid was sent.
  const char *uid = s_task_uids[s_selected_task];
  if (uid[0]) {
    dict_write_cstring(iter, MESSAGE_KEY_TASK_UID, uid);
  } else {
    dict_write_cstring(iter, MESSAGE_KEY_VOICE_TEXT, s_tasks[s_selected_task]);
  }
  dict_write_uint8(iter, MESSAGE_KEY_COMPLETE_TASK, 1);
  APP_LOG(APP_LOG_LEVEL_INFO, "Completing task %d", s_selected_task);
  set_state(STATE_LOADING_TASKS);
  send_to_phone();
}

static void start_dictation(void) {
  set_state(STATE_DICTATING);
  DictationSessionStatus status = dictation_session_start(s_dictation_session);
  if (status != DictationSessionStatusSuccess) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "dictation_session_start: %d", (int)status);
    set_error(dictation_error(status));
  }
}

static void select_click_handler(ClickRecognizerRef recognizer, void *context) {
  if (s_state == STATE_UNCONFIGURED) return;
  if (s_state == STATE_SHOWING_TASKS) {
    complete_selected_task();
    return;
  }
  start_dictation();
}

static void up_click_handler(ClickRecognizerRef recognizer, void *context) {
  if (s_state == STATE_UNCONFIGURED) return;
  if (s_state == STATE_SHOWING_TASKS) {
    s_selected_task--;
    if (s_selected_task < 0) s_selected_task = s_task_count - 1;
    marquee_restart();
    return;
  }
  request_tasks();
}

static void down_click_handler(ClickRecognizerRef recognizer, void *context) {
  if (s_state == STATE_SHOWING_TASKS) {
    s_selected_task++;
    if (s_selected_task >= s_task_count) s_selected_task = 0;
    marquee_restart();
    return;
  }
}

static void back_click_handler(ClickRecognizerRef recognizer, void *context) {
  if (s_state == STATE_IDLE || s_state == STATE_UNCONFIGURED) {
    window_stack_pop(true);
  } else {
    set_state(STATE_IDLE);
  }
}

static void click_config_provider(void *context) {
  window_single_click_subscribe(BUTTON_ID_SELECT, select_click_handler);
  window_single_click_subscribe(BUTTON_ID_UP, up_click_handler);
  window_single_click_subscribe(BUTTON_ID_DOWN, down_click_handler);
  window_single_click_subscribe(BUTTON_ID_BACK, back_click_handler);
}

// ---------------------------------------------------------------------------
// Touch
// ---------------------------------------------------------------------------
// The system touch bridge turns taps and swipes into the button presses above
// on every screen. On the task list the app takes the touches itself, so a
// tap completes the row under the finger and a drag scrolls by rows.

static int s_pan_start_selection;
static Recognizer *s_tap_recognizer;
static Recognizer *s_pan_recognizer;
static Recognizer *s_swipe_recognizer;

static int task_row_at(int y) {
  int row = (y - TASK_LIST_TOP) / TASK_ROW_H;
  if (y < TASK_LIST_TOP || row >= TASK_VISIBLE_ROWS) return -1;
  int index = s_scroll_offset + row;
  return index < s_task_count ? index : -1;
}

static void tap_handler(const Recognizer *recognizer, RecognizerEvent event) {
  if (event != RecognizerEvent_Completed || s_state != STATE_SHOWING_TASKS) return;
  GPoint p = tap_recognizer_get_tap_point(recognizer);
  int index = task_row_at(p.y);
  APP_LOG(APP_LOG_LEVEL_INFO, "Tap %d,%d -> task %d", p.x, p.y, index);
  if (index < 0) return;
  s_selected_task = index;
  complete_selected_task();
}

static void pan_handler(const Recognizer *recognizer, RecognizerEvent event) {
  if (s_state != STATE_SHOWING_TASKS) return;
  switch (event) {
    case RecognizerEvent_Started:
      s_pan_start_selection = s_selected_task;
      break;
    case RecognizerEvent_Updated: {
      // Dragging up (negative y) moves the selection down the list, one row per
      // TASK_ROW_H of movement, so the finger tracks the rows.
      int rows = -pan_recognizer_get_delta_since_start(recognizer).y / TASK_ROW_H;
      int selection = s_pan_start_selection + rows;
      if (selection < 0) selection = 0;
      if (selection >= s_task_count) selection = s_task_count - 1;
      if (selection != s_selected_task) {
        s_selected_task = selection;
        marquee_restart();
      }
      break;
    }
    default:
      break;
  }
}

static void swipe_handler(const Recognizer *recognizer, RecognizerEvent event) {
  if (event != RecognizerEvent_Completed || s_state != STATE_SHOWING_TASKS) return;
  SwipeDirection direction = swipe_recognizer_get_direction(recognizer);
  APP_LOG(APP_LOG_LEVEL_INFO, "Swipe %d", (int)direction);
  if (direction & SwipeDirection_Right) set_state(STATE_IDLE);
}

// ---------------------------------------------------------------------------
// Window lifecycle
// ---------------------------------------------------------------------------

static void main_window_load(Window *window) {
  Layer *window_layer = window_get_root_layer(window);
  GRect bounds = layer_get_bounds(window_layer);

  s_canvas_layer = layer_create(bounds);
  layer_set_update_proc(s_canvas_layer, canvas_update_proc);
  layer_add_child(window_layer, s_canvas_layer);

  s_marquee_layer = layer_create(GRectZero);
  layer_set_clips(s_marquee_layer, true);
  layer_set_update_proc(s_marquee_layer, marquee_layer_update_proc);
  layer_set_hidden(s_marquee_layer, true);
  layer_add_child(s_canvas_layer, s_marquee_layer);

#if defined(PBL_TOUCH)
  // These only see touches while the system bridge is off, which set_state()
  // does on the task list. main_window_unload frees them.
  s_tap_recognizer = tap_recognizer_create(tap_handler, NULL);
  s_pan_recognizer = pan_recognizer_create(pan_handler, NULL, PanAxis_Vertical);
  s_swipe_recognizer = swipe_recognizer_create(swipe_handler, NULL, SwipeDirection_Right);
  // A quick flick is a swipe, not a tap: wait for the swipe to give up.
  recognizer_set_fail_after(s_tap_recognizer, s_swipe_recognizer);
  window_attach_recognizer(window, s_tap_recognizer);
  window_attach_recognizer(window, s_pan_recognizer);
  window_attach_recognizer(window, s_swipe_recognizer);
#endif
}

static void main_window_appear(Window *window) {
  // False on watches without a touchscreen and when the user turned touch off
  // in Settings > Display, so the hints must not promise it.
  s_touch_enabled = touch_service_is_enabled();
  APP_LOG(APP_LOG_LEVEL_INFO, "Touch %s", s_touch_enabled ? "enabled" : "disabled");
  refresh_display();
}

static void main_window_unload(Window *window) {
#if defined(PBL_TOUCH)
  // Detaching hands ownership back so recognizer_destroy frees them. Leaving
  // it to the window left all three on the heap at exit.
  Recognizer *recognizers[] = {s_tap_recognizer, s_pan_recognizer, s_swipe_recognizer};
  for (unsigned i = 0; i < ARRAY_LENGTH(recognizers); i++) {
    if (!recognizers[i]) continue;
    window_detach_recognizer(window, recognizers[i]);
    recognizer_destroy(recognizers[i]);
  }
  s_tap_recognizer = NULL;
  s_pan_recognizer = NULL;
  s_swipe_recognizer = NULL;
#endif
  // Destroying a layer does not free its children on this firmware (the
  // exit heap report showed the marquee layer left behind), so destroy it
  // explicitly first.
  if (s_marquee_layer) {
    layer_remove_from_parent(s_marquee_layer);
    layer_destroy(s_marquee_layer);
    s_marquee_layer = NULL;
  }
  layer_destroy(s_canvas_layer);
  s_canvas_layer = NULL;
}

// ---------------------------------------------------------------------------
// App lifecycle
// ---------------------------------------------------------------------------

// The "Added" confirmation returns to the idle screen on its own so the next
// note can be recorded without an extra BACK press.
static void confirm_timer_callback(void *data) {
  s_confirm_timer = NULL;
  if (s_state == STATE_SENT_OK) set_state(STATE_IDLE);
}

static void init(void) {
  s_main_window = window_create();
  window_set_background_color(s_main_window, GColorPictonBlue);
  window_set_window_handlers(s_main_window, (WindowHandlers) {
    .load = main_window_load,
    .appear = main_window_appear,
    .unload = main_window_unload
  });
  window_set_click_config_provider(s_main_window, click_config_provider);
#if defined(PBL_TOUCH)
  // Let the system turn taps and swipes into the button presses the handlers
  // above already implement, and provide its back-swipe. Apps are opted out
  // of this by default.
  app_touch_navigation_enable(true);
#endif
  init_task_keys();
  // Skip the setup screen if the phone has already configured the app.
  if (persist_exists(PERSIST_KEY_CONFIGURED) &&
      persist_read_bool(PERSIST_KEY_CONFIGURED)) {
    s_state = STATE_IDLE;
  }
  window_stack_push(s_main_window, true);

  s_dictation_session = dictation_session_create(MAX_VOICE_LEN,
                                                  dictation_callback, NULL);
  dictation_session_enable_confirmation(s_dictation_session, true);

  app_message_register_inbox_received(inbox_received_callback);
  app_message_register_inbox_dropped(inbox_dropped_callback);
  app_message_register_outbox_failed(outbox_failed_callback);
  app_message_register_outbox_sent(outbox_sent_callback);
  // Inbox: 20 tasks x (60-char summary + 40-char uid + tuple headers) plus
  // counts is ~2.4 KB; 2560 leaves headroom without the heap cost of the max.
  app_message_open(2560, 640);
  APP_LOG(APP_LOG_LEVEL_INFO, "Ready (%s)",
         s_state == STATE_IDLE ? "configured" : "needs setup");
}

static void deinit(void) {
  marquee_stop();
  confirm_timer_cancel();
  dictation_session_destroy(s_dictation_session);
  window_destroy(s_main_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
  return 0;
}
