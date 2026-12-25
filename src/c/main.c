// Redline: racing watchface with a live GPS speedometer (Pebble Round 2).
//
// Parked: time, date, battery as a fuel gauge, steps on the odometer.
// Drive:  flick your wrist twice. The needle and center show GPS speed and
//         the odometer shows trip miles. Parks itself after 5 idle minutes.
#include <pebble.h>

// ---- Things to tweak ----
#define MAX_MPH        120   // full scale
#define REDLINE_MPH    100   // start of the red band
#define PARK_AFTER_S   300   // idle seconds before GPS switches off
#define STALE_AFTER_S  10    // seconds without data before "--"
#define FLICK_MIN_MS   300   // second flick must land in this window
#define FLICK_MAX_MS   2500

#define FRAME_MS       50
#define WATCHDOG_MS    5000
#define SWEEP_DEG      270   // gauge runs from -135 to +135 degrees
#define FULL_SCALE     (MAX_MPH * 100)   // needle position is in 1/100 mph

#define PERSIST_DRIVE_AT 1
#define PERSIST_TRIP     2
#define RESUME_WITHIN_S  600

static Window *s_window;
static Layer *s_layer;
static GFont s_font_num, s_font_time, s_font_speed, s_font_mid, s_font_label, s_font_tiny;

static struct tm s_now;
static int s_battery = 100;
static int s_steps;

static bool s_driving;
static int s_speed = -1;            // mph, -1 = no signal
static int s_trip, s_trip_base;     // tenths of a mile
static time_t s_last_rx, s_last_move;

static int s_needle;                // 1/100 mph
static bool s_sweep;                // self-test sweep in progress
static AppTimer *s_anim_timer, *s_watchdog;
static int64_t s_last_flick;

// ---------------------------------------------------------------- helpers

static int32_t gauge_angle(int centi_mph) {
  int32_t mdeg = -SWEEP_DEG * 500 + centi_mph * (SWEEP_DEG * 10) / (FULL_SCALE / 100);
  return mdeg * (TRIG_MAX_ANGLE / 360) / 1000 + mdeg / 1000 * (TRIG_MAX_ANGLE % 360) / 360;
}

static GPoint polar(GPoint c, int32_t angle, int r) {
  return GPoint(c.x + sin_lookup(angle) * r / TRIG_MAX_RATIO,
                c.y - cos_lookup(angle) * r / TRIG_MAX_RATIO);
}

static void text(GContext *ctx, const char *s, GFont f, GColor col, int cx, int y, int w, int h) {
  graphics_context_set_text_color(ctx, col);
  graphics_draw_text(ctx, s, f, GRect(cx - w / 2, y, w, h),
                     GTextOverflowModeFill, GTextAlignmentCenter, NULL);
}

// ---------------------------------------------------------------- drawing

static void draw_dial(GContext *ctx, GPoint c, int R) {
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, GRect(0, 0, c.x * 2, c.y * 2), 0, GCornerNone);
  graphics_context_set_fill_color(ctx, GColorWhite);
  graphics_fill_circle(ctx, c, R - 4);

  // Red band
  GRect band = GRect(c.x - (R - 8), c.y - (R - 8), (R - 8) * 2, (R - 8) * 2);
  graphics_context_set_fill_color(ctx, GColorRed);
  graphics_fill_radial(ctx, band, GOvalScaleModeFitCircle, 14,
                       gauge_angle(REDLINE_MPH * 100), gauge_angle(FULL_SCALE));

  // Ticks every 5 mph
  for (int mph = 0; mph <= MAX_MPH; mph += 5) {
    int32_t a = gauge_angle(mph * 100);
    bool major = mph % 20 == 0, mid = mph % 10 == 0;
    graphics_context_set_stroke_color(ctx, GColorBlack);
    graphics_context_set_stroke_width(ctx, major ? 5 : mid ? 3 : 1);
    graphics_draw_line(ctx, polar(c, a, R - 10), polar(c, a, major ? R - 25 : mid ? R - 22 : R - 18));
  }
}

// Black numerals go on top of the needle so it never hides them; red ones go underneath.
static void draw_numerals(GContext *ctx, GPoint c, int R, bool red) {
  for (int mph = 0; mph <= MAX_MPH; mph += 20) {
    if ((mph >= REDLINE_MPH) != red) continue;
    char buf[12];
    snprintf(buf, sizeof(buf), "%d", mph);
    GPoint p = polar(c, gauge_angle(mph * 100), R - 39);
    text(ctx, buf, s_font_num, red ? GColorRed : GColorBlack, p.x, p.y - 17, 44, 28);
  }
}

static void draw_needle(GContext *ctx, GPoint c, int R) {
  int32_t a = gauge_angle(s_needle);
  int32_t q = TRIG_MAX_ANGLE / 4;
  GPoint tip = polar(c, a, R - 12);
  GPoint base = polar(c, a, 60);
  GPoint pts[] = { tip, polar(base, a + q, 7), polar(base, a - q, 7) };
  GPathInfo info = { .num_points = 3, .points = pts };
  GPath *path = gpath_create(&info);
  if (!path) return;
  graphics_context_set_stroke_width(ctx, 3);
  graphics_context_set_stroke_color(ctx, GColorWhite);   // halo keeps it clear of the numerals
  gpath_draw_outline(ctx, path);
  graphics_context_set_fill_color(ctx, GColorRed);
  gpath_draw_filled(ctx, path);
  gpath_destroy(path);
}

static void draw_fuel(GContext *ctx, GPoint c) {
  const int segs = 6, w = 8, gap = 2, y = c.y + 31;
  int x = c.x - (segs * (w + gap) - gap) / 2;
  int lit = (s_battery * segs + 99) / 100;
  for (int i = 0; i < segs; i++) {
    graphics_context_set_fill_color(ctx, i >= lit ? GColorDarkGray
                                         : lit <= 2 ? GColorRed : GColorWhite);
    graphics_fill_rect(ctx, GRect(x + i * (w + gap), y, w, 9), 0, GCornerNone);
  }
  text(ctx, "E", s_font_label, GColorRed, x - 9, y - 7, 14, 18);
  text(ctx, "F", s_font_label, GColorWhite, x + segs * (w + gap) + 7, y - 7, 14, 18);
}

static void draw_center(GContext *ctx, GPoint c) {
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_circle(ctx, c, 68);
  graphics_context_set_stroke_color(ctx, GColorRed);
  graphics_context_set_stroke_width(ctx, 3);
  graphics_draw_circle(ctx, c, 64);

  char tbuf[8], buf[16];
  strftime(tbuf, sizeof(tbuf), clock_is_24h_style() ? "%H:%M" : "%I:%M", &s_now);
  const char *t = (!clock_is_24h_style() && tbuf[0] == '0') ? tbuf + 1 : tbuf;

  if (s_driving) {
    text(ctx, t, s_font_mid, GColorWhite, c.x, c.y - 53, 80, 24);
    if (s_speed >= 0) {
      snprintf(buf, sizeof(buf), "%d", s_speed);
    } else {
      snprintf(buf, sizeof(buf), "--");
    }
    text(ctx, buf, s_font_speed, s_speed >= REDLINE_MPH ? GColorRed : GColorWhite,
         c.x, c.y - 36, 124, 64);
    text(ctx, s_speed >= 0 ? "MPH" : "NO GPS", s_font_label,
         s_speed >= 0 ? GColorWhite : GColorRed, c.x, c.y + 30, 70, 22);
  } else {
    strftime(buf, sizeof(buf), "%a %d", &s_now);
    for (char *p = buf; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
    text(ctx, buf, s_font_label, GColorWhite, c.x, c.y - 49, 80, 22);
    text(ctx, t, s_font_time, GColorWhite, c.x, c.y - 28, 124, 48);
    draw_fuel(ctx, c);
  }
}

static void draw_odometer(GContext *ctx, GPoint c) {
  const int n = 5, w = 16, h = 24, y = c.y + 77;
  int v = (s_driving ? s_trip : s_steps) % 100000;
  int x = c.x - n * w / 2;
  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, GRect(x - 2, y - 2, n * w + 4, h + 4), 3, GCornersAll);
  for (int i = n - 1; i >= 0; i--, v /= 10) {
    // In drive mode the last drum is tenths, reversed out like a real trip meter
    bool tenths = s_driving && i == n - 1;
    if (tenths) {
      graphics_context_set_fill_color(ctx, GColorRed);
      graphics_fill_rect(ctx, GRect(x + i * w, y, w, h), 0, GCornerNone);
    }
    char d[2] = { '0' + v % 10, 0 };
    text(ctx, d, s_font_mid, GColorWhite, x + i * w + w / 2 + 1, y - 1, w + 4, 24);  // +1: LECO digits sit 1px left of center
    if (i) {
      graphics_context_set_stroke_color(ctx, GColorDarkGray);
      graphics_context_set_stroke_width(ctx, 1);
      graphics_draw_line(ctx, GPoint(x + i * w, y), GPoint(x + i * w, y + h - 1));
    }
  }
  text(ctx, s_driving ? "TRIP MI" : "STEPS", s_font_tiny, GColorBlack, c.x, y + h, 70, 16);
}

static void update_proc(Layer *layer, GContext *ctx) {
  GRect b = layer_get_bounds(layer);
  GPoint c = GPoint(b.size.w / 2, b.size.h / 2);
  int R = b.size.w / 2;
  graphics_context_set_antialiased(ctx, true);
  draw_dial(ctx, c, R);
  draw_odometer(ctx, c);
  draw_numerals(ctx, c, R, true);
  draw_needle(ctx, c, R);
  draw_numerals(ctx, c, R, false);
  draw_center(ctx, c);
}

// ---------------------------------------------------------------- animation

static int needle_target(void) {
  if (s_sweep) return FULL_SCALE;
  if (!s_driving || s_speed < 0) return 0;
  int t = s_speed * 100;
  return t > FULL_SCALE ? FULL_SCALE : t;
}

// The timer only runs while the needle is moving.
static void anim_tick(void *data) {
  s_anim_timer = NULL;
  int diff = needle_target() - s_needle;
  if (abs(diff) < 40) {
    s_needle += diff;
    layer_mark_dirty(s_layer);
    if (!s_sweep) return;
    s_sweep = false;            // hit the peg, now fall back
  } else {
    s_needle += diff / 5;
    layer_mark_dirty(s_layer);
  }
  s_anim_timer = app_timer_register(FRAME_MS, anim_tick, NULL);
}

static void animate(void) {
  layer_mark_dirty(s_layer);
  if (!s_anim_timer) s_anim_timer = app_timer_register(FRAME_MS, anim_tick, NULL);
}

// ---------------------------------------------------------------- drive mode

static void send_drive(bool on) {
  DictionaryIterator *it;
  if (app_message_outbox_begin(&it) != APP_MSG_OK) return;   // watchdog retries
  dict_write_uint8(it, MESSAGE_KEY_DRIVE, on ? 1 : 0);
  app_message_outbox_send();
}

static void park(void) {
  s_driving = false;
  s_speed = -1;
  if (s_watchdog) { app_timer_cancel(s_watchdog); s_watchdog = NULL; }
  send_drive(false);
  animate();
}

static void watchdog(void *data) {
  s_watchdog = NULL;
  time_t now = time(NULL);
  if (now - s_last_move >= PARK_AFTER_S) { park(); return; }
  if (now - s_last_rx >= STALE_AFTER_S) {
    if (s_speed >= 0) { s_speed = -1; animate(); }
    send_drive(true);         // the phone may have missed the start message
  }
  s_watchdog = app_timer_register(WATCHDOG_MS, watchdog, NULL);
}

static void drive(int trip) {
  s_driving = true;
  s_speed = -1;
  s_trip = s_trip_base = trip;
  s_last_rx = s_last_move = time(NULL);
  s_sweep = true;
  send_drive(true);
  if (!s_watchdog) s_watchdog = app_timer_register(WATCHDOG_MS, watchdog, NULL);
  animate();
}

static void tap_handler(AccelAxisType axis, int32_t direction) {
  if (s_driving) return;      // bumps in the road must not switch it off
  time_t s; uint16_t ms;
  time_ms(&s, &ms);
  int64_t now = (int64_t)s * 1000 + ms;
  int64_t gap = now - s_last_flick;
  if (gap < FLICK_MIN_MS) return;
  if (gap <= FLICK_MAX_MS) {
    s_last_flick = 0;
    vibes_short_pulse();
    drive(0);
  } else {
    s_last_flick = now;
  }
}

static void inbox(DictionaryIterator *it, void *context) {
  if (dict_find(it, MESSAGE_KEY_READY)) {
    // Phone JS (re)started, so its trip counter is back at zero
    s_trip_base = s_trip;
    if (s_driving) send_drive(true);
    return;
  }
  Tuple *sp = dict_find(it, MESSAGE_KEY_SPEED);
  if (!sp) return;
  if (!s_driving) { send_drive(false); return; }   // phone missed the stop message
  s_speed = sp->value->int32;
  s_last_rx = time(NULL);
  if (s_speed >= 3) s_last_move = s_last_rx;
  Tuple *tr = dict_find(it, MESSAGE_KEY_TRIP);
  if (tr) s_trip = s_trip_base + tr->value->int32;
  animate();
}

// ---------------------------------------------------------------- services

static void update_steps(void) {
#if defined(PBL_HEALTH)
  time_t start = time_start_of_today(), end = time(NULL);
  if (health_service_metric_accessible(HealthMetricStepCount, start, end)
      & HealthServiceAccessibilityMaskAvailable) {
    s_steps = (int)health_service_sum_today(HealthMetricStepCount);
  }
#endif
}

static void tick_handler(struct tm *t, TimeUnits units) {
  s_now = *t;
  update_steps();
  layer_mark_dirty(s_layer);
}

static void battery_handler(BatteryChargeState st) {
  s_battery = st.charge_percent;
  layer_mark_dirty(s_layer);
}

static void window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_layer = layer_create(layer_get_bounds(root));
  layer_set_update_proc(s_layer, update_proc);
  layer_add_child(root, s_layer);

  s_font_num = fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD);
  s_font_time = fonts_get_system_font(FONT_KEY_LECO_42_NUMBERS);
#ifdef FONT_KEY_LECO_60_NUMBERS_AM_PM
  s_font_speed = fonts_get_system_font(FONT_KEY_LECO_60_NUMBERS_AM_PM);
#else
  s_font_speed = fonts_get_system_font(FONT_KEY_ROBOTO_BOLD_SUBSET_49);
#endif
  s_font_mid = fonts_get_system_font(FONT_KEY_LECO_20_BOLD_NUMBERS);
  s_font_label = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
  s_font_tiny = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
}

static void window_unload(Window *window) {
  layer_destroy(s_layer);
}

static void init(void) {
  time_t now = time(NULL);
  s_now = *localtime(&now);
  s_battery = battery_state_service_peek().charge_percent;
  update_steps();

  s_window = window_create();
  window_set_window_handlers(s_window, (WindowHandlers) {
    .load = window_load, .unload = window_unload
  });
  window_stack_push(s_window, true);

  tick_timer_service_subscribe(MINUTE_UNIT, tick_handler);
  battery_state_service_subscribe(battery_handler);
  accel_tap_service_subscribe(tap_handler);
  app_message_register_inbox_received(inbox);
  app_message_open(128, 64);

  // Left mid-drive to check something else? Pick the drive back up.
  if (persist_exists(PERSIST_DRIVE_AT) &&
      now - (time_t)persist_read_int(PERSIST_DRIVE_AT) < RESUME_WITHIN_S) {
    drive(persist_read_int(PERSIST_TRIP));
  } else {
    s_sweep = true;
    animate();
  }
  persist_delete(PERSIST_DRIVE_AT);
}

static void deinit(void) {
  if (s_driving) {
    persist_write_int(PERSIST_DRIVE_AT, (int32_t)time(NULL));
    persist_write_int(PERSIST_TRIP, s_trip);
  }
  accel_tap_service_unsubscribe();
  battery_state_service_unsubscribe();
  tick_timer_service_unsubscribe();
  if (s_anim_timer) app_timer_cancel(s_anim_timer);
  if (s_watchdog) app_timer_cancel(s_watchdog);
  window_destroy(s_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
