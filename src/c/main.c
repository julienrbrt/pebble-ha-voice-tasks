#include <pebble.h>

#define MAX_TASKS 20
#define MAX_TASK_LEN 128
#define MAX_VOICE_LEN 256
#define TASK_ROW_H 44
#define TASK_VISIBLE_ROWS 4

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

static Window *s_main_window;
static Layer *s_canvas_layer;


static DictationSession *s_dictation_session;
static char s_transcription[MAX_VOICE_LEN];
static char s_tasks[MAX_TASKS][MAX_TASK_LEN];
static int s_task_count = 0;
static AppState s_state = STATE_UNCONFIGURED;
static char s_error_msg[64];
static int s_selected_task = 0;
static int s_scroll_offset = 0;

static void refresh_display(void);

// ---------------------------------------------------------------------------
// Home Assistant communication via AppMessage
// ---------------------------------------------------------------------------

static void send_task_to_ha(const char *text) {
  DictionaryIterator *iter;
  AppMessageResult result = app_message_outbox_begin(&iter);
  if (result != APP_MSG_OK) {
    s_state = STATE_ERROR;
    snprintf(s_error_msg, sizeof(s_error_msg), "Outbox fail %d", (int)result);
    refresh_display();
    return;
  }
  dict_write_cstring(iter, MESSAGE_KEY_VOICE_TEXT, text);
  dict_write_uint8(iter, MESSAGE_KEY_SEND_TO_HA, 1);
  app_message_outbox_send();
  s_state = STATE_SENDING;
  refresh_display();
}

static void request_tasks(void) {
  DictionaryIterator *iter;
  AppMessageResult result = app_message_outbox_begin(&iter);
  if (result != APP_MSG_OK) {
    s_state = STATE_ERROR;
    snprintf(s_error_msg, sizeof(s_error_msg), "Outbox fail %d", (int)result);
    refresh_display();
    return;
  }
  dict_write_uint8(iter, MESSAGE_KEY_REQUEST_TASKS, 1);
  app_message_outbox_send();
  s_state = STATE_LOADING_TASKS;
  s_task_count = 0;
  refresh_display();
}

// ---------------------------------------------------------------------------
// AppMessage callbacks
// ---------------------------------------------------------------------------

static void inbox_received_callback(DictionaryIterator *iterator, void *context) {
  Tuple *status_tuple = dict_find(iterator, MESSAGE_KEY_HA_STATUS);
  Tuple *error_tuple = dict_find(iterator, MESSAGE_KEY_ERROR_MSG);
  Tuple *count_tuple = dict_find(iterator, MESSAGE_KEY_TASK_COUNT);
  Tuple *configured_tuple = dict_find(iterator, MESSAGE_KEY_HA_CONFIGURED);

  if (configured_tuple) {
    s_state = STATE_IDLE;
    refresh_display();
    return;
  }

  if (error_tuple) {
    s_state = STATE_ERROR;
    snprintf(s_error_msg, sizeof(s_error_msg), "%s", error_tuple->value->cstring);
    refresh_display();
    return;
  }

  if (status_tuple) {
    int status = status_tuple->value->int32;
    if (status == 1) {
      s_state = STATE_SENT_OK;
      vibes_short_pulse();
    } else {
      s_state = STATE_ERROR;
      snprintf(s_error_msg, sizeof(s_error_msg), "HA error");
    }
    refresh_display();
    return;
  }

  if (count_tuple) {
    s_task_count = count_tuple->value->int32;
    if (s_task_count > MAX_TASKS) s_task_count = MAX_TASKS;

    Tuple *task_tuples[] = {
      dict_find(iterator, MESSAGE_KEY_TASK_1),
      dict_find(iterator, MESSAGE_KEY_TASK_2),
      dict_find(iterator, MESSAGE_KEY_TASK_3),
      dict_find(iterator, MESSAGE_KEY_TASK_4),
      dict_find(iterator, MESSAGE_KEY_TASK_5)
    };

    for (int i = 0; i < s_task_count; i++) {
      if (task_tuples[i]) {
        snprintf(s_tasks[i], MAX_TASK_LEN, "%s", task_tuples[i]->value->cstring);
      } else {
        s_tasks[i][0] = '\0';
      }
    }
    s_state = STATE_SHOWING_TASKS;
    s_selected_task = 0;
    s_scroll_offset = 0;
    refresh_display();
  }
}

static void inbox_dropped_callback(AppMessageResult reason, void *context) {
  s_state = STATE_ERROR;
  snprintf(s_error_msg, sizeof(s_error_msg), "Msg dropped %d", (int)reason);
  refresh_display();
}

static void outbox_failed_callback(DictionaryIterator *iterator,
                                    AppMessageResult reason, void *context) {
  s_state = STATE_ERROR;
  snprintf(s_error_msg, sizeof(s_error_msg), "Send fail %d", (int)reason);
  refresh_display();
}

static void outbox_sent_callback(DictionaryIterator *iterator, void *context) {
  if (s_state == STATE_SENDING) {
    // Waiting for HA response in inbox
  } else if (s_state == STATE_LOADING_TASKS) {
    // Waiting for task list in inbox
  }
}

// ---------------------------------------------------------------------------
// Dictation
// ---------------------------------------------------------------------------

static void dictation_callback(DictationSession *session,
                               DictationSessionStatus status,
                               char *transcription, void *context) {
  if (status == DictationSessionStatusSuccess) {
    snprintf(s_transcription, MAX_VOICE_LEN, "%s", transcription);
    send_task_to_ha(s_transcription);
  } else {
    s_state = STATE_ERROR;
    snprintf(s_error_msg, sizeof(s_error_msg), "Dictation cancelled");
    refresh_display();
  }
}

// ---------------------------------------------------------------------------
// Display
// ---------------------------------------------------------------------------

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

  GRect label2 = GRect(10, cy + 34, bounds.size.w - 20, 40);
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

  draw_up_arrow(ctx, bounds.size.w - 20, 14);

  int cx = bounds.size.w / 2;
  int cy = bounds.size.h / 2;

  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, GPoint(cx, cy - 28), 30);
  graphics_context_set_fill_color(ctx, GColorRed);
  graphics_fill_circle(ctx, GPoint(cx, cy - 28), 22);

  GRect label = GRect(0, cy + 14, bounds.size.w, 30);
  graphics_draw_text(ctx, "SELECT to record",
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

static void draw_success_screen(GContext *ctx, GRect bounds) {
  graphics_context_set_fill_color(ctx, GColorIslamicGreen);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  int cx = bounds.size.w / 2;
  int cy = bounds.size.h / 2;

  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, GPoint(cx, cy - 20), 30);
  graphics_context_set_stroke_color(ctx, GColorIslamicGreen);
  graphics_context_set_stroke_width(ctx, 5);
  graphics_draw_line(ctx, GPoint(cx - 14, cy - 20), GPoint(cx - 4, cy - 8));
  graphics_draw_line(ctx, GPoint(cx - 4, cy - 8), GPoint(cx + 16, cy - 34));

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

  GRect msg = GRect(15, 115, bounds.size.w - 30, 80);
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

static void draw_tasks_screen(GContext *ctx, GRect bounds) {
  graphics_context_set_fill_color(ctx, GColorBlueMoon);
  graphics_fill_rect(ctx, bounds, 0, GCornerNone);

  GRect header_bg = GRect(0, 0, bounds.size.w, 30);
  graphics_context_set_fill_color(ctx, GColorDukeBlue);
  graphics_fill_rect(ctx, header_bg, 0, GCornerNone);

  GRect title = GRect(10, 2, bounds.size.w - 20, 26);
  graphics_draw_text(ctx, "Tasks",
                     fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                     title, GTextOverflowModeWordWrap,
                     GTextAlignmentLeft, NULL);

  if (s_task_count == 0) {
    GRect empty = GRect(0, 85, bounds.size.w, 30);
    graphics_draw_text(ctx, "All clear!",
                       fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                       empty, GTextOverflowModeWordWrap,
                       GTextAlignmentCenter, NULL);
    return;
  }

  if (s_selected_task >= s_task_count) s_selected_task = s_task_count - 1;
  if (s_selected_task < 0) s_selected_task = 0;

  if (s_selected_task < s_scroll_offset) {
    s_scroll_offset = s_selected_task;
  } else if (s_selected_task >= s_scroll_offset + TASK_VISIBLE_ROWS) {
    s_scroll_offset = s_selected_task - TASK_VISIBLE_ROWS + 1;
  }
  if (s_scroll_offset < 0) s_scroll_offset = 0;

  int list_top = 34;
  int list_h = bounds.size.h - list_top;

  for (int row = 0; row < TASK_VISIBLE_ROWS; row++) {
    int i = s_scroll_offset + row;
    if (i >= s_task_count) break;
    if (s_tasks[i][0] == '\0') continue;

    int y = list_top + row * TASK_ROW_H;

    bool selected = (i == s_selected_task);

    graphics_context_set_fill_color(ctx, selected ? GColorPictonBlue : GColorCobaltBlue);
    graphics_fill_rect(ctx, GRect(0, y, bounds.size.w, TASK_ROW_H - 4), 4, GCornersAll);

    if (selected) {
      graphics_context_set_fill_color(ctx, GColorWhite);
      GPoint tri[] = {{0, 0}, {-6, -4}, {-6, 4}};
      GPath *sel = gpath_create(&(GPathInfo){.num_points = 3, .points = tri});
      gpath_move_to(sel, GPoint(8, y + TASK_ROW_H / 2));
      gpath_draw_filled(ctx, sel);
      gpath_destroy(sel);
    }

    GRect task_r = GRect(16, y + 4, bounds.size.w - 24, TASK_ROW_H - 8);
    graphics_context_set_text_color(ctx, GColorWhite);
    graphics_draw_text(ctx, s_tasks[i],
                       fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
                       task_r, GTextOverflowModeTrailingEllipsis,
                       GTextAlignmentLeft, NULL);
  }

  int total_h = s_task_count * TASK_ROW_H;
  if (total_h > list_h) {
    int bar_h = list_h - 4;
    int thumb_h = (bar_h * list_h) / total_h;
    if (thumb_h < 6) thumb_h = 6;
    int thumb_y = list_top + 2 + (bar_h - thumb_h) * s_scroll_offset / (s_task_count - TASK_VISIBLE_ROWS + 1);

    graphics_context_set_fill_color(ctx, GColorCadetBlue);
    graphics_fill_rect(ctx, GRect(bounds.size.w - 4, list_top + 2, 3, bar_h), 1, GCornersAll);
    graphics_context_set_fill_color(ctx, GColorWhite);
    graphics_fill_rect(ctx, GRect(bounds.size.w - 4, thumb_y, 3, thumb_h), 1, GCornersAll);
  }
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
  AppMessageResult result = app_message_outbox_begin(&iter);
  if (result != APP_MSG_OK) return;
  dict_write_cstring(iter, MESSAGE_KEY_VOICE_TEXT, s_tasks[s_selected_task]);
  dict_write_uint8(iter, MESSAGE_KEY_COMPLETE_TASK, 1);
  app_message_outbox_send();
}

static void select_click_handler(ClickRecognizerRef recognizer, void *context) {
  if (s_state == STATE_UNCONFIGURED) return;
  if (s_state == STATE_SHOWING_TASKS) {
    complete_selected_task();
    return;
  }
  s_state = STATE_DICTATING;
  refresh_display();
  dictation_session_start(s_dictation_session);
}

static void up_click_handler(ClickRecognizerRef recognizer, void *context) {
  if (s_state == STATE_UNCONFIGURED) return;
  if (s_state == STATE_SHOWING_TASKS) {
    s_selected_task--;
    if (s_selected_task < 0) s_selected_task = s_task_count - 1;
    refresh_display();
    return;
  }
  request_tasks();
}

static void down_click_handler(ClickRecognizerRef recognizer, void *context) {
  if (s_state == STATE_SHOWING_TASKS) {
    s_selected_task++;
    if (s_selected_task >= s_task_count) s_selected_task = 0;
    refresh_display();
    return;
  }
}

static void back_click_handler(ClickRecognizerRef recognizer, void *context) {
  if (s_state == STATE_IDLE || s_state == STATE_UNCONFIGURED) {
    window_stack_pop(true);
  } else {
    s_state = STATE_IDLE;
    refresh_display();
  }
}

static void click_config_provider(void *context) {
  window_single_click_subscribe(BUTTON_ID_SELECT, select_click_handler);
  window_single_click_subscribe(BUTTON_ID_UP, up_click_handler);
  window_single_click_subscribe(BUTTON_ID_DOWN, down_click_handler);
  window_single_click_subscribe(BUTTON_ID_BACK, back_click_handler);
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
}

static void main_window_unload(Window *window) {
  layer_destroy(s_canvas_layer);
}

// ---------------------------------------------------------------------------
// App lifecycle
// ---------------------------------------------------------------------------

static void init(void) {
  s_main_window = window_create();
  window_set_background_color(s_main_window, GColorPictonBlue);
  window_set_window_handlers(s_main_window, (WindowHandlers) {
    .load = main_window_load,
    .unload = main_window_unload
  });
  window_set_click_config_provider(s_main_window, click_config_provider);
  window_stack_push(s_main_window, true);

  s_dictation_session = dictation_session_create(MAX_VOICE_LEN,
                                                  dictation_callback, NULL);
  dictation_session_enable_confirmation(s_dictation_session, true);

  app_message_register_inbox_received(inbox_received_callback);
  app_message_register_inbox_dropped(inbox_dropped_callback);
  app_message_register_outbox_failed(outbox_failed_callback);
  app_message_register_outbox_sent(outbox_sent_callback);
  app_message_open(512, 512);
}

static void deinit(void) {
  dictation_session_destroy(s_dictation_session);
  window_destroy(s_main_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
  return 0;
}
