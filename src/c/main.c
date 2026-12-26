#include <pebble.h>

#define METRICS 7
#define POINTS 48
#define MISSING -32768

static const char *NAMES[METRICS] = {"CO2 ppm", "Temp C", "Humidity %", "VOC", "NOx", "hPa", "PM2.5"};
static const bool TENTHS[METRICS] = {false, true, true, false, false, false, true};

static Window *s_window;
static Layer *s_canvas;
static int16_t s_values[METRICS], s_history[METRICS * POINTS];
static int s_count, s_span, s_page, s_link, s_battery = -1;
static time_t s_heard;

static void format(char *out, size_t size, int metric, int v) {
  if (v == MISSING) snprintf(out, size, "--");
  else if (TENTHS[metric]) snprintf(out, size, "%s%d.%d", v < 0 ? "-" : "", abs(v) / 10, abs(v) % 10);
  else snprintf(out, size, "%d", v);
}

static void text(GContext *ctx, const char *s, const char *font, GRect box, GTextAlignment align) {
  graphics_draw_text(ctx, s, fonts_get_system_font(font), box,
                     GTextOverflowModeTrailingEllipsis, align, NULL);
}

static bool connected(void) {
  return s_link && time(NULL) - s_heard < 20 && connection_service_peek_pebble_app_connection();
}

static void draw_header(GContext *ctx) {
  // Bluetooth symbol
  graphics_context_set_stroke_color(ctx, connected() ? GColorGreen : GColorRed);
  graphics_context_set_stroke_width(ctx, 3);
  graphics_draw_line(ctx, GPoint(8, 8), GPoint(20, 19));
  graphics_draw_line(ctx, GPoint(20, 19), GPoint(14, 24));
  graphics_draw_line(ctx, GPoint(14, 24), GPoint(14, 3));
  graphics_draw_line(ctx, GPoint(14, 3), GPoint(20, 8));
  graphics_draw_line(ctx, GPoint(20, 8), GPoint(8, 19));

  static char battery[8];
  if (s_battery < 0) snprintf(battery, sizeof(battery), "--%%");
  else snprintf(battery, sizeof(battery), "%d%%", s_battery);
  text(ctx, battery, FONT_KEY_GOTHIC_24_BOLD, GRect(110, -2, 84, 28), GTextAlignmentRight);
}

static void draw_readings(GContext *ctx) {
  char value[12];
  text(ctx, NAMES[0], FONT_KEY_GOTHIC_18, GRect(0, 22, 200, 20), GTextAlignmentCenter);
  format(value, sizeof(value), 0, s_values[0]);
  GColor color = s_values[0] >= 1500 ? GColorRed : s_values[0] >= 1000 ? GColorOrange : GColorBlack;
  graphics_context_set_text_color(ctx, color);
  text(ctx, value, FONT_KEY_LECO_42_NUMBERS, GRect(0, 38, 200, 46), GTextAlignmentCenter);
  graphics_context_set_text_color(ctx, GColorBlack);

  // The other six in two columns
  for (int i = 1; i < METRICS; i++) {
    int x = ((i - 1) % 2) * 100, y = 88 + ((i - 1) / 2) * 46;
    format(value, sizeof(value), i, s_values[i]);
    text(ctx, NAMES[i], FONT_KEY_GOTHIC_18, GRect(x, y, 100, 20), GTextAlignmentCenter);
    text(ctx, value, FONT_KEY_GOTHIC_28_BOLD, GRect(x, y + 14, 100, 32), GTextAlignmentCenter);
  }
}

static void draw_graph(GContext *ctx, int m) {
  char value[12], low_text[12], high_text[12], line[40];
  text(ctx, NAMES[m], FONT_KEY_GOTHIC_24_BOLD, GRect(0, 24, 200, 28), GTextAlignmentCenter);
  format(value, sizeof(value), m, s_values[m]);
  text(ctx, value, FONT_KEY_GOTHIC_28_BOLD, GRect(0, 48, 200, 32), GTextAlignmentCenter);

  const int16_t *data = &s_history[m * s_count];
  int low = 32767, high = MISSING;
  for (int i = 0; i < s_count; i++) {
    if (data[i] == MISSING) continue;
    if (data[i] < low) low = data[i];
    if (data[i] > high) high = data[i];
  }
  if (high == MISSING || s_count < 2) {
    text(ctx, "Collecting data...", FONT_KEY_GOTHIC_18, GRect(0, 120, 200, 24), GTextAlignmentCenter);
    return;
  }

  graphics_context_set_stroke_color(ctx, GColorBlue);
  graphics_context_set_stroke_width(ctx, 3);
  int range = high > low ? high - low : 1;
  GPoint previous = GPointZero;
  bool started = false;
  for (int i = 0; i < s_count; i++) {
    if (data[i] == MISSING) { started = false; continue; }
    GPoint point = GPoint(6 + i * 188 / (s_count - 1), 176 - (data[i] - low) * 86 / range);
    if (started) graphics_draw_line(ctx, previous, point);
    previous = point;
    started = true;
  }

  format(low_text, sizeof(low_text), m, low);
  format(high_text, sizeof(high_text), m, high);
  snprintf(line, sizeof(line), "Low %s   High %s", low_text, high_text);
  text(ctx, line, FONT_KEY_GOTHIC_18, GRect(0, 182, 200, 22), GTextAlignmentCenter);
  snprintf(line, sizeof(line), "Last %d min", s_span);
  text(ctx, line, FONT_KEY_GOTHIC_18, GRect(0, 202, 200, 22), GTextAlignmentCenter);
}

static void draw(Layer *layer, GContext *ctx) {
  graphics_context_set_text_color(ctx, GColorBlack);
  draw_header(ctx);
  if (s_page == 0) draw_readings(ctx);
  else draw_graph(ctx, s_page - 1);
}

static void received(DictionaryIterator *it, void *context) {
  Tuple *t = dict_find(it, MESSAGE_KEY_LINK);
  if (!t) return;
  s_link = t->value->int32;
  s_heard = time(NULL);
  if ((t = dict_find(it, MESSAGE_KEY_BATTERY))) s_battery = t->value->int32;
  if ((t = dict_find(it, MESSAGE_KEY_SPAN))) s_span = t->value->int32;
  if ((t = dict_find(it, MESSAGE_KEY_VALUES)) && t->length == sizeof(s_values))
    memcpy(s_values, t->value->data, t->length);
  if ((t = dict_find(it, MESSAGE_KEY_HISTORY)) && t->length <= sizeof(s_history)) {
    memcpy(s_history, t->value->data, t->length);
    s_count = t->length / (METRICS * sizeof(int16_t));
  }
  layer_mark_dirty(s_canvas);
}

static void change_page(int step) {
  s_page = (s_page + step + METRICS + 1) % (METRICS + 1);
  layer_mark_dirty(s_canvas);
}
static void up(ClickRecognizerRef r, void *c) { change_page(-1); }
static void down(ClickRecognizerRef r, void *c) { change_page(1); }
static void clicks(void *context) {
  window_single_click_subscribe(BUTTON_ID_UP, up);
  window_single_click_subscribe(BUTTON_ID_DOWN, down);
}

// Redraw so the icon turns red if the phone goes quiet.
static void tick(struct tm *now, TimeUnits changed) {
  if (now->tm_sec % 5 == 0) layer_mark_dirty(s_canvas);
}

int main(void) {
  for (int i = 0; i < METRICS; i++) s_values[i] = MISSING;

  s_window = window_create();
  window_set_click_config_provider(s_window, clicks);
  s_canvas = layer_create(layer_get_bounds(window_get_root_layer(s_window)));
  layer_set_update_proc(s_canvas, draw);
  layer_add_child(window_get_root_layer(s_window), s_canvas);
  window_stack_push(s_window, true);

  app_message_register_inbox_received(received);
  app_message_open(1024, 64);
  tick_timer_service_subscribe(SECOND_UNIT, tick);

  app_event_loop();

  layer_destroy(s_canvas);
  window_destroy(s_window);
}
