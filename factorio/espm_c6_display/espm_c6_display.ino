#include <Arduino_GFX_Library.h>
#include "FastIMU.h"
#include <Wire.h>
#include <math.h>
#include "scene.hpp"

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
static constexpr uint32_t ORIENTATION_SAMPLE_MS = 100;
static constexpr float ORIENTATION_MIN_G = 0.35f;
static constexpr float ORIENTATION_DOMINANCE = 1.20f;
static constexpr float KNOCK_G = 0.10f;
static constexpr uint32_t MOTION_SAMPLE_MS = 4;

Arduino_DataBus *bus = new Arduino_HWSPI(
    PIN_LCD_DC, PIN_LCD_CS, PIN_LCD_SCK, PIN_LCD_MOSI);

Arduino_GFX *gfx = new Arduino_ST7789(
    bus, PIN_LCD_RST, 0, false, 172, 320, 34, 0, 34, 0);

static QMI8658 imu;
static calData imu_calibration = {0};

// Written by motion_task, read by the main loop.
static volatile float accel_x = 0.0f, accel_y = 0.0f, accel_z = 0.0f;
static volatile float knock_peak = 0.0f;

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

static uint16_t *framebuffer = nullptr;
static Scene scene;
static uint32_t last_rx_ms = 0;
static bool have_value = false;
static uint32_t last_frame_ms = 0;
static uint32_t frame_ms = 0;

static bool imu_ok = false;
static uint8_t current_rotation = 3;
static uint8_t pending_rotation = ROTATION_UNKNOWN;
static uint32_t pending_since_ms = 0;
static uint32_t last_orientation_ms = 0;
static uint32_t last_knock_ms = 0;
static float tilt_right = 0.0f;
static float tilt_depth = 0.0f;
static float shot_peak = 0.0f;

static char rx_line[256];
static size_t rx_len = 0;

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

static void apply_rotation(void) {
  gfx->setRotation(current_rotation);
  scene.resize(gfx->width(), gfx->height());
}

static bool read_accel(float out[3]) {
  Wire.beginTransmission(IMU_ADDRESS);
  Wire.write(QMI8658_AX_L);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(IMU_ADDRESS, (uint8_t)6) != 6) {
    return false;
  }
  for (int i = 0; i < 3; i++) {
    uint8_t low = Wire.read();
    out[i] = (int16_t)(Wire.read() << 8 | low) / 2048.0f;  // +-16 g range
  }
  return true;
}

// A knock is over in about 10 ms, far less than a frame, so it needs its own sampling.
static void motion_task(void *) {
  float a[3], rest[3];
  while (!read_accel(rest)) {
    vTaskDelay(pdMS_TO_TICKS(MOTION_SAMPLE_MS));
  }
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(MOTION_SAMPLE_MS));
    if (!read_accel(a)) {
      continue;
    }
    // The rest position follows slow turns, so only a jolt stands out, from any side.
    float jolt = 0.0f;
    for (int i = 0; i < 3; i++) {
      float d = a[i] - rest[i];
      jolt += d * d;
      rest[i] += d * 0.2f;
    }
    jolt = sqrtf(jolt);
    if (jolt > knock_peak) {
      knock_peak = jolt;
    }
    accel_x = a[0];
    accel_y = a[1];
    accel_z = a[2];
  }
}

static void start_motion(void) {
  imu_ok = imu.init(imu_calibration, IMU_ADDRESS) == 0;
  Serial.println(imu_ok ? "imu ok" : "imu missing");
  if (!imu_ok) {
    return;
  }
  // The driver's 27 Hz low-pass flattens knocks. Use the widest one, about 70 Hz.
  writeByteI2C(Wire, IMU_ADDRESS, QMI8658_CTRL7, 0x00);
  writeByteI2C(Wire, IMU_ADDRESS, QMI8658_CTRL5, 0x57);
  writeByteI2C(Wire, IMU_ADDRESS, QMI8658_CTRL7, 0x03);
  delay(100);
  xTaskCreate(motion_task, "motion", 3072, nullptr, 2, nullptr);
}

static void update_motion(void) {
  if (!imu_ok) {
    return;
  }
  float ax = accel_x, ay = accel_y, az = accel_z;
  float jolt = knock_peak;
  knock_peak = 0.0f;
  shot_peak = fmaxf(shot_peak, jolt);

  const float right[4] = {ax, ay, -ax, -ay};
  tilt_right = constrain(right[current_rotation], -1.0f, 1.0f);
  tilt_depth = constrain(az, -1.0f, 1.0f);

  if (jolt > KNOCK_G && millis() - last_knock_ms > 1000) {
    last_knock_ms = millis();
    scene.kick();
    Serial.printf("knock %.3f\n", jolt);
  }

  if (millis() - last_orientation_ms < ORIENTATION_SAMPLE_MS) {
    return;
  }
  last_orientation_ms = millis();
  uint8_t rotation = rotation_from_accel(ax, ay);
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
  apply_rotation();
  Serial.printf("rotation %u ax %.2f ay %.2f\n", current_rotation, ax, ay);
}

// Sends the frame on screen as raw RGB565, so the panel can be checked without a camera.
static void send_shot(void) {
  size_t left = scene.w * scene.h * 2;
  const uint8_t *data = (const uint8_t *)framebuffer;
  Serial.printf("shot %d %d frame_ms %lu heap %lu jolt %.3f\n", scene.w, scene.h, (unsigned long)frame_ms,
                (unsigned long)ESP.getFreeHeap(), shot_peak);
  shot_peak = 0.0f;  // strongest jolt since the last shot
  while (left > 0) {
    size_t sent = Serial.write(data, left < 1024 ? left : 1024);
    if (sent == 0) {
      return;
    }
    data += sent;
    left -= sent;
  }
}

static void handle_line(void) {
  if (strcmp(rx_line, "!shot") == 0) {
    send_shot();
    return;
  }
  Telemetry telemetry;
  if (!parse_telemetry(rx_line, &telemetry)) {
    return;
  }
  scene.receive(telemetry);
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

static void render(void) {
  uint32_t now = millis();
  frame_ms = now - last_frame_ms;
  last_frame_ms = now;
  bool live = have_value && now - last_rx_ms <= STALE_AFTER_MS;
  scene.draw(fminf(frame_ms / 1000.0f, 0.1f), live, tilt_right, tilt_depth);
  gfx->draw16bitRGBBitmap(0, 0, framebuffer, scene.w, scene.h);
}

void setup(void) {
  Serial.setRxBufferSize(1024);
  Serial.begin(115200);
  Wire.begin(PIN_IMU_SDA, PIN_IMU_SCL);
  Wire.setClock(400000);
  start_motion();

  gfx->begin();
  lcd_reg_init();
  gfx->fillScreen(0x0000);

  ledcAttach(GFX_BL, BACKLIGHT_FREQ, BACKLIGHT_RESOLUTION_BITS);
  ledcWrite(GFX_BL, (BACKLIGHT_MAX_DUTY * BACKLIGHT_PERCENT) / 100U);

  framebuffer = (uint16_t *)malloc(172 * 320 * 2);
  while (framebuffer == nullptr) {
    Serial.println("no memory for the framebuffer");
    delay(1000);
  }
  scene.px = framebuffer;
  apply_rotation();
}

void loop(void) {
  pump_serial();
  update_motion();
  render();
  delay(1);
}
