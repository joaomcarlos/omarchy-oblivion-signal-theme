#include <Arduino_GFX_Library.h>
#include "FastIMU.h"
#include <Wire.h>
#include <ctype.h>
#include <math.h>
#include <stdlib.h>

#define GFX_BL 23

static constexpr uint32_t BACKLIGHT_FREQ = 5000;
static constexpr uint8_t BACKLIGHT_RESOLUTION_BITS = 10;
static constexpr uint32_t BACKLIGHT_MAX_DUTY = (1U << BACKLIGHT_RESOLUTION_BITS) - 1U;
static constexpr uint8_t BACKLIGHT_PERCENT = 80;

static constexpr uint8_t PIN_LCD_DC = 15;
static constexpr uint8_t PIN_LCD_CS = 14;
static constexpr uint8_t PIN_LCD_SCK = 1;
static constexpr uint8_t PIN_LCD_MOSI = 2;
static constexpr uint8_t PIN_LCD_RST = 22;
static constexpr uint32_t STALE_AFTER_MS = 4000;

static constexpr uint8_t PIN_IMU_SDA = 18;
static constexpr uint8_t PIN_IMU_SCL = 19;
static constexpr uint8_t IMU_ADDRESS = 0x6B;
static constexpr uint8_t ROTATION_UNKNOWN = 255;
static constexpr uint32_t ORIENTATION_HOLD_MS = 350;
static constexpr uint32_t IMU_SAMPLE_MS = 100;
static constexpr float ORIENTATION_MIN_G = 0.35f;
static constexpr float ORIENTATION_DOMINANCE = 1.20f;

static constexpr uint16_t COLOR_BG = 0x0000;
static constexpr uint16_t COLOR_DIM = 0x4208;
static constexpr uint16_t COLOR_LIVE = 0x07FF;
static constexpr uint16_t COLOR_STALE = 0xFD20;
static constexpr uint16_t COLOR_WAIT = 0xC618;

Arduino_DataBus *bus = new Arduino_HWSPI(
    PIN_LCD_DC, PIN_LCD_CS, PIN_LCD_SCK, PIN_LCD_MOSI);

Arduino_GFX *gfx = new Arduino_ST7789(
    bus, PIN_LCD_RST, 0, false, 172, 320, 34, 0, 34, 0);

static QMI8658 imu;
static calData imu_calibration = {0};
static AccelData accel_data;

void lcd_reg_init(void) {
  static const uint8_t init_operations[] = {
    BEGIN_WRITE,
    WRITE_COMMAND_8, 0x11,
    END_WRITE,
    DELAY, 120,

    BEGIN_WRITE,
    WRITE_C8_D16, 0xDF, 0x98, 0x53,
    WRITE_C8_D8, 0xB2, 0x23,

    WRITE_COMMAND_8, 0xB7,
    WRITE_BYTES, 4,
    0x00, 0x47, 0x00, 0x6F,

    WRITE_COMMAND_8, 0xBB,
    WRITE_BYTES, 6,
    0x1C, 0x1A, 0x55, 0x73, 0x63, 0xF0,

    WRITE_C8_D16, 0xC0, 0x44, 0xA4,
    WRITE_C8_D8, 0xC1, 0x16,

    WRITE_COMMAND_8, 0xC3,
    WRITE_BYTES, 8,
    0x7D, 0x07, 0x14, 0x06, 0xCF, 0x71, 0x72, 0x77,

    WRITE_COMMAND_8, 0xC4,
    WRITE_BYTES, 12,
    0x00, 0x00, 0xA0, 0x79, 0x0B, 0x0A, 0x16, 0x79, 0x0B, 0x0A, 0x16, 0x82,

    WRITE_COMMAND_8, 0xC8,
    WRITE_BYTES, 32,
    0x3F, 0x32, 0x29, 0x29, 0x27, 0x2B, 0x27, 0x28,
    0x28, 0x26, 0x25, 0x17, 0x12, 0x0D, 0x04, 0x00,
    0x3F, 0x32, 0x29, 0x29, 0x27, 0x2B, 0x27, 0x28,
    0x28, 0x26, 0x25, 0x17, 0x12, 0x0D, 0x04, 0x00,

    WRITE_COMMAND_8, 0xD0,
    WRITE_BYTES, 5,
    0x04, 0x06, 0x6B, 0x0F, 0x00,

    WRITE_C8_D16, 0xD7, 0x00, 0x30,
    WRITE_C8_D8, 0xE6, 0x14,
    WRITE_C8_D8, 0xDE, 0x01,

    WRITE_COMMAND_8, 0xB7,
    WRITE_BYTES, 5,
    0x03, 0x13, 0xEF, 0x35, 0x35,

    WRITE_COMMAND_8, 0xC1,
    WRITE_BYTES, 3,
    0x14, 0x15, 0xC0,

    WRITE_C8_D16, 0xC2, 0x06, 0x3A,
    WRITE_C8_D16, 0xC4, 0x72, 0x12,
    WRITE_C8_D8, 0xBE, 0x00,
    WRITE_C8_D8, 0xDE, 0x02,

    WRITE_COMMAND_8, 0xE5,
    WRITE_BYTES, 3,
    0x00, 0x02, 0x00,

    WRITE_COMMAND_8, 0xE5,
    WRITE_BYTES, 3,
    0x01, 0x02, 0x00,

    WRITE_C8_D8, 0xDE, 0x00,
    WRITE_C8_D8, 0x35, 0x00,
    WRITE_C8_D8, 0x3A, 0x05,

    WRITE_COMMAND_8, 0x2A,
    WRITE_BYTES, 4,
    0x00, 0x22, 0x00, 0xCD,

    WRITE_COMMAND_8, 0x2B,
    WRITE_BYTES, 4,
    0x00, 0x00, 0x01, 0x3F,

    WRITE_C8_D8, 0xDE, 0x02,

    WRITE_COMMAND_8, 0xE5,
    WRITE_BYTES, 3,
    0x00, 0x02, 0x00,

    WRITE_C8_D8, 0xDE, 0x00,
    WRITE_C8_D8, 0x36, 0x00,
    WRITE_COMMAND_8, 0x21,
    END_WRITE,

    DELAY, 10,

    BEGIN_WRITE,
    WRITE_COMMAND_8, 0x29,
    END_WRITE
  };
  bus->batchOperation(init_operations, sizeof(init_operations));
}

static float current_value = 0.0f;
static uint32_t last_rx_ms = 0;
static bool have_value = false;

static bool rendered_any = false;
static bool rendered_have = false;
static bool rendered_stale = true;
static long rendered_units = 0;

static bool imu_ok = false;
static uint8_t current_rotation = 3;
static uint8_t pending_rotation = ROTATION_UNKNOWN;
static uint32_t pending_since_ms = 0;
static uint32_t last_imu_ms = 0;

static char rx_line[64];
static size_t rx_len = 0;

static int text_width(const char *text, int scale) {
  int len = strlen(text);
  return len > 0 ? len * 6 * scale - scale : 0;
}

static void draw_centered(const char *text, int y, int scale, uint16_t color) {
  int x = (gfx->width() - text_width(text, scale)) / 2;
  if (x < 0) x = 0;
  gfx->setCursor(x, y);
  gfx->setTextColor(color, COLOR_BG);
  gfx->setTextSize(scale, scale, 0);
  gfx->print(text);
}

static bool parse_value(const char *line, float *out) {
  while (*line && !isdigit((unsigned char)*line) && *line != '-' && *line != '+' && *line != '.') {
    line++;
  }
  char *end = nullptr;
  float value = strtof(line, &end);
  if (end == line || !isfinite(value)) {
    return false;
  }
  *out = value;
  return true;
}

static uint8_t rotation_from_accel(float ax, float ay) {
  float abs_x = fabsf(ax);
  float abs_y = fabsf(ay);
  if (abs_x < ORIENTATION_MIN_G && abs_y < ORIENTATION_MIN_G) {
    return ROTATION_UNKNOWN;
  }

  uint8_t rotation;
  if (abs_x > abs_y * ORIENTATION_DOMINANCE) {
    rotation = ax > 0.0f ? 3 : 1;
  } else if (abs_y > abs_x * ORIENTATION_DOMINANCE) {
    rotation = ay > 0.0f ? 0 : 2;
  } else {
    return ROTATION_UNKNOWN;
  }
  return (rotation + 2) % 4;
}

static void update_orientation(void) {
  if (!imu_ok || millis() - last_imu_ms < IMU_SAMPLE_MS) {
    return;
  }
  last_imu_ms = millis();

  imu.update();
  imu.getAccel(&accel_data);
  uint8_t rotation = rotation_from_accel(accel_data.accelX, accel_data.accelY);
  if (rotation == ROTATION_UNKNOWN || rotation == current_rotation) {
    pending_rotation = ROTATION_UNKNOWN;
    return;
  }
  if (pending_rotation != rotation) {
    pending_rotation = rotation;
    pending_since_ms = millis();
    return;
  }
  if (millis() - pending_since_ms < ORIENTATION_HOLD_MS) {
    return;
  }

  current_rotation = rotation;
  pending_rotation = ROTATION_UNKNOWN;
  gfx->setRotation(current_rotation);
  rendered_any = false;
  Serial.print("rotation ");
  Serial.print(current_rotation);
  Serial.print(" ax ");
  Serial.print(accel_data.accelX, 2);
  Serial.print(" ay ");
  Serial.println(accel_data.accelY, 2);
}

static void handle_line(void) {
  float value = 0.0f;
  if (!parse_value(rx_line, &value)) {
    return;
  }
  current_value = value;
  last_rx_ms = millis();
  have_value = true;
}

static void pump_serial(void) {
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\r') {
      continue;
    }
    if (c == '\n') {
      rx_line[rx_len] = '\0';
      handle_line();
      rx_len = 0;
      continue;
    }
    if (rx_len + 1 < sizeof(rx_line)) {
      rx_line[rx_len++] = c;
    } else {
      rx_len = 0;
    }
  }
}

static void format_grouped(long value, char *out, size_t out_size) {
  char digits[16];
  snprintf(digits, sizeof(digits), "%ld", value);
  size_t len = strlen(digits);
  size_t sign = digits[0] == '-' ? 1 : 0;
  size_t count = len - sign;
  size_t spaces = count > 0 ? (count - 1) / 3 : 0;
  if (len + spaces + 1 > out_size) {
    snprintf(out, out_size, "%ld", value);
    return;
  }

  char *write = out;
  for (size_t i = 0; i < len; i++) {
    *write++ = digits[i];
    if (i >= sign) {
      size_t pos = i - sign + 1;
      if (pos < count && (count - pos) % 3 == 0) {
        *write++ = ' ';
      }
    }
  }
  *write = '\0';
}

static void render(void) {
  bool stale = !have_value || (millis() - last_rx_ms) > STALE_AFTER_MS;
  long units = have_value ? lroundf(current_value) : 0;
  bool dirty = !rendered_any || stale != rendered_stale || have_value != rendered_have ||
               (have_value && units != rendered_units);
  if (!dirty) {
    return;
  }

  gfx->fillScreen(COLOR_BG);
  draw_centered("RESEARCH ESPM", 12, 1, COLOR_DIM);

  if (!have_value) {
    draw_centered("WAITING", 76, 4, COLOR_WAIT);
  } else {
    char number[24];
    format_grouped(units, number, sizeof(number));
    int len = strlen(number);
    int scale = (gfx->width() - 18) / (len * 6);
    if (scale > 7) scale = 7;
    if (scale < 2) scale = 2;
    int y = (gfx->height() - 8 * scale) / 2 + 10;
    draw_centered(number, y, scale, stale ? COLOR_STALE : COLOR_LIVE);
  }

  draw_centered(stale ? "STALE" : "LIVE", gfx->height() - 24, 1, stale ? COLOR_STALE : COLOR_DIM);

  rendered_any = true;
  rendered_have = have_value;
  rendered_stale = stale;
  rendered_units = units;
}

void setup(void) {
  Serial.begin(115200);
  Wire.begin(PIN_IMU_SDA, PIN_IMU_SCL);
  Wire.setClock(400000);
  imu_ok = imu.init(imu_calibration, IMU_ADDRESS) == 0;
  Serial.println(imu_ok ? "imu ok" : "imu missing");

  gfx->begin();
  lcd_reg_init();
  gfx->setRotation(current_rotation);
  gfx->fillScreen(COLOR_BG);

  ledcAttach(GFX_BL, BACKLIGHT_FREQ, BACKLIGHT_RESOLUTION_BITS);
  ledcWrite(GFX_BL, (BACKLIGHT_MAX_DUTY * BACKLIGHT_PERCENT) / 100U);

  render();
}

void loop(void) {
  pump_serial();
  update_orientation();
  render();
  delay(20);
}
