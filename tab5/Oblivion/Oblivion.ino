#include <M5Unified.h>
#include <BLEDevice.h>
#include "mijia.h"
#include <lgfx/v1/platforms/esp32p4/Panel_DSI.hpp>

auto &lcd = M5.Display;
#include <mbedtls/base64.h>
M5Canvas column(&lcd), picture(&lcd);
// Preserve the original serial IDs while exposing independent layer switches.
enum Layer { Spectrum = 1, Lyrics = 2, Video = 4 };
constexpr int layers[] = {Spectrum, Spectrum|Video, Video, Spectrum|Lyrics,
                          Video|Lyrics, Spectrum|Lyrics|Video, Lyrics, 0};
int pane;
bool spectrumVideo() { return pane == 1 || pane == 5; }
char encoded[32768];
alignas(64) uint8_t jpeg[24576];
alignas(64) uint8_t decodeJPEG[2][24576];
#include <driver/jpeg_decode.h>
#include <driver/ppa.h>
#include <driver/usb_serial_jtag.h>

// Own the USB peripheral from startup. Serial.end() drives both data pins low.
class VideoLink : public Print {
  bool bulk = false;
 public:
  void begin() {
    usb_serial_jtag_driver_config_t cfg = {1024, 32768};
    bulk = usb_serial_jtag_is_driver_installed() || usb_serial_jtag_driver_install(&cfg) == ESP_OK;
    if (!bulk) {
      Serial.setRxBufferSize(32768);
      Serial.begin(115200);
    }
  }
  int read(uint8_t *p, size_t n) {
    if (bulk) return usb_serial_jtag_read_bytes(p, n, 0);
    return Serial.read(p, min(n, (size_t)Serial.available()));
  }
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *p, size_t n) override {
    if (!bulk) return Serial.write(p, n);
    return max(0, usb_serial_jtag_write_bytes(p, n, pdMS_TO_TICKS(10)));
  }
} videoLink;

jpeg_decoder_handle_t jpegEngine;
ppa_client_handle_t scaler, blender;
constexpr int stripWidth = 128;
constexpr size_t stripBytes = stripWidth * 1280 * 2;
uint16_t *stripVideo, *stripInk;
constexpr size_t layerBytes = 528 * 1280 * 2;
uint16_t *fftInk, *fftVideo;
bool reversePanel, fftReady, newBackground;
int blendOffset, blendWidth;

// Both planes are in panel scan order. Each horizontal FFT band is 18
// adjacent rows, so a single column template can be copied without rotation.
uint16_t *inkRow(int x) {
  return fftInk + 528*(reversePanel ? 1279-x : x);
}
int inkOffset(int y) { return reversePanel ? y-188 : 715-y; }

bool blendSpectrum() {
  ppa_blend_oper_config_t mix = {};
  mix.in_bg.buffer = fftVideo;
  mix.in_bg.pic_w = 528;
  mix.in_bg.block_w = blendWidth;
  mix.in_bg.block_offset_x = blendOffset;
  mix.in_bg.pic_h = mix.in_bg.block_h = 1280;
  mix.in_bg.blend_cm = PPA_BLEND_COLOR_MODE_RGB565;
  mix.in_fg = mix.in_bg;
  mix.in_fg.buffer = fftInk;
  mix.fg_ck_en = true;
  mix.out.buffer = static_cast<lgfx::Panel_DSI*>(lcd.panel())->config_detail().buffer;
  mix.out.buffer_size = 720*1280*2;
  mix.out.pic_w = 720;
  mix.out.pic_h = 1280;
  mix.out.block_offset_x = (reversePanel ? 188 : 4) + blendOffset;
  mix.out.blend_cm = PPA_BLEND_COLOR_MODE_RGB565;
  return ppa_do_blend(blender, &mix) == ESP_OK;
}
constexpr size_t decodedBytes = 640 * 272 * 2;  // 4:2:0 MCU padding
uint16_t *rawFront, *rawBack;
bool nativeFront, nativeBack;
size_t used;
bool receiving, hasVideo, repaint, binaryFrame;
String lyric, statusText, cachedLyric;
constexpr int lyricTop = 188, lyricHeight = stripWidth, lyricY = 247;
M5Canvas lyricMask(&lcd);
int sampleX = -1, sampleY;
M5Canvas peakStrip(&lcd);
// Reuse the lyric canvas for two transparent FFT label rows on the video pane.
constexpr int fftTitleY = 207, fftNumbersY = 680, peakWidth = 15 * 18;
constexpr uint32_t grid = 0x172836u;
int videoCount;
#include <esp_cache.h>
#include <atomic>
M5Canvas back(&lcd);
TaskHandle_t decoder, presenter;
SemaphoreHandle_t presented, rawFree;
bool presenting, blending;

// Only the main loop swaps buffers or changes overlay state. The presenter
// owns the front buffer while USB and the JPEG engine fill the back buffer.
void finishVideo() {
  if (!presenting) return;
  xSemaphoreTake(presented, portMAX_DELAY);
  presenting = blending = false;
}
std::atomic<int> decoded{0};
struct VideoJob {
  uint8_t slot;
  uint32_t epoch;
  size_t bytes;
  bool prepare;
};
QueueHandle_t decodeJobs, freeSlots;
uint32_t epoch, submitted;
uint32_t stagedEpoch;
size_t stagedBytes;
bool busy, staged, stagedBinary, stagedPrepare;
int videoX = 640;
bool spectrumPixel[1280];
constexpr int graphMaxHeight = 455, graphRows = 505;
constexpr int bandPixels = graphRows * 18;
uint16_t *bandsFront, *bandsBack;
M5Canvas *front = &picture, *nextFrame = &back;

void decodeVideo(void*) {
  VideoJob job;
  for (;;) {
    if (xQueueReceive(decodeJobs, &job, portMAX_DELAY) != pdTRUE) continue;
    if (job.epoch != epoch) {
      xQueueSend(freeSlots, &job.slot, 0);
      continue;
    }
    xSemaphoreTake(rawFree, portMAX_DELAY);
    auto frame = decodeJPEG[job.slot];
    size_t length = job.bytes;
    submitted = job.epoch;
    nativeBack = false;
    bool ok = true;
    if (jpegEngine && rawBack && rawFront) {
      jpeg_decode_cfg_t cfg = {};
      cfg.output_format = JPEG_DECODE_OUT_FORMAT_RGB565;
      cfg.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_RGB;
      uint32_t written = 0;
      jpeg_decode_picture_info_t info = {};
      nativeBack = jpeg_decoder_get_info(frame, length, &info) == ESP_OK &&
                   info.width == 640 && info.height == 264 &&
                   jpeg_decoder_process(jpegEngine, &cfg, frame, length, (uint8_t*)rawBack,
                                        decodedBytes, &written) == ESP_OK;
    }
    if (!nativeBack) ok = nextFrame->drawJpg(frame, length);
    if (nativeBack && job.prepare && !fftInk) {
      auto dst = (uint16_t*)nextFrame->getBuffer();
      memcpy(dst, rawBack, 640*264*sizeof(uint16_t));
      nativeBack = false;
    }
    // Pack the background in column order once per video frame. The FFT loop
    // can then restore each bar with one contiguous copy from PSRAM.
    if (ok && job.prepare && !nativeBack) {
      auto src = (uint16_t*)nextFrame->getBuffer();
      for (int i = 0; i < 48; ++i) {
        int x = bandX(i) + 3;
        auto out = bandsBack + i*bandPixels;
        for (int y = 0; y < graphRows; y += 2, out += 36) {
          auto row = src + (31 + y/2)*640;
          for (int j = 0; j < 18; ++j) out[j] = row[(x+j)/2];
          memcpy(out+18, out, 36);
        }
      }
    }
    xQueueSend(freeSlots, &job.slot, 0);
    decoded.store(ok ? 1 : -1);
  }
}

// The Tab5 DSI panel scans portrait RGB565. Transpose in cache-sized tiles.
void paintVideo() {
  auto panel = static_cast<lgfx::Panel_DSI*>(lcd.panel());
  auto fb = (uint16_t*)panel->config_detail().buffer;
  auto cfg = panel->config();
  int rotation = (lcd.getRotation() + cfg.offset_rotation) & 3;
  // Rotate and scale straight into the portrait framebuffer. Leave the lyric
  // strip for the native-resolution glyph compositor below.
  int firstY = 0;
  if (nativeFront && scaler && fb && cfg.panel_width == 720 && cfg.panel_height == 1280 && (rotation & 1)) {
    ppa_srm_oper_config_t op = {};
    op.in.buffer = rawFront;
    op.in.pic_w = op.in.block_w = 640;
    op.in.pic_h = 272;
    const bool withLyrics = pane == 4 && lyric.length();
    op.in.block_offset_y = withLyrics ? stripWidth / 2 : 0;
    op.in.block_h = 264 - op.in.block_offset_y;
    op.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    // JPEG and M5GFX sprites store the high byte first. The framebuffer is little-endian.
    op.byte_swap = true;
    op.out.buffer = fb;
    op.out.buffer_size = 720*1280*2;
    op.out.pic_w = 720;
    op.out.pic_h = 1280;
    op.out.block_offset_x = rotation == 3 ? lyricTop + 2*op.in.block_offset_y : 4;
    op.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    op.rotation_angle = rotation == 3 ? PPA_SRM_ROTATION_ANGLE_90 : PPA_SRM_ROTATION_ANGLE_270;
    op.scale_x = op.scale_y = 2;
    if (spectrumVideo() && fftInk) {
      op.out.buffer = fftVideo;
      op.out.buffer_size = layerBytes;
      op.out.pic_w = 528;
      op.out.block_offset_x = 0;
      fftReady = ppa_do_scale_rotate_mirror(scaler, &op) == ESP_OK;
      return;
    }
    bool scaled = ppa_do_scale_rotate_mirror(scaler, &op) == ESP_OK;
    if (scaled && !withLyrics) firstY = 264;
    if (scaled && withLyrics && blender && stripVideo && stripInk && sampleX >= 0) {
      // Compose the upper strip off-screen so no frame can erase the text.
      op.in.block_offset_y = 0;
      op.in.block_h = stripWidth / 2;
      op.out.buffer = stripVideo;
      op.out.buffer_size = stripBytes;
      op.out.pic_w = stripWidth;
      op.out.block_offset_x = 0;
      if (ppa_do_scale_rotate_mirror(scaler, &op) == ESP_OK) {
        ppa_blend_oper_config_t mix = {};
        mix.in_bg.buffer = stripVideo;
        mix.in_bg.pic_w = mix.in_bg.block_w = stripWidth;
        mix.in_bg.pic_h = mix.in_bg.block_h = 1280;
        mix.in_bg.blend_cm = PPA_BLEND_COLOR_MODE_RGB565;
        mix.in_fg = mix.in_bg;
        mix.in_fg.buffer = stripInk;
        mix.fg_ck_en = true;  // zero is transparent in the cached glyph mask
        mix.out.buffer = fb;
        mix.out.buffer_size = 720*1280*2;
        mix.out.pic_w = 720;
        mix.out.pic_h = 1280;
        mix.out.block_offset_x = rotation == 3 ? lyricTop : 720-lyricTop-stripWidth;
        mix.out.blend_cm = PPA_BLEND_COLOR_MODE_RGB565;
        if (ppa_do_blend(blender, &mix) == ESP_OK) firstY = 264;
      }
    }
  }
  if (nativeFront && firstY < 264) {
    auto dst = (uint16_t*)front->getBuffer();
    memcpy(dst + firstY*640, rawFront + firstY*640, (264-firstY)*640*sizeof(uint16_t));
  }
  if (!fb || cfg.panel_width != 720 || cfg.panel_height != 1280 || !(rotation & 1)) {
    front->pushRotateZoom(640, 452, 0, 2.f, 2.f);
    videoX = 640;
    return;
  }
  auto src = (uint16_t*)front->getBuffer();
  auto mask = pane == 4 && lyric.length() ? (uint16_t*)lyricMask.getBuffer() : nullptr;
  auto labels = spectrumVideo() ? (uint16_t*)lyricMask.getBuffer() : nullptr;
  uint16_t tile[16][32];
  int begin = videoX;
  int end = spectrumVideo() ? min(640, begin + 160) : 640;
  for (int x = begin; x < end; x += 16) {
    for (int y = firstY; y < 264; y += 16) {
      int rows = min(16, 264-y);
      for (int j = 0; j < rows; ++j) {
        auto row = src + (y+j)*640 + x;
        int k = rotation == 3 ? j : rows-1-j;
        for (int i = 0; i < 16; ++i)
          tile[i][2*k] = tile[i][2*k+1] = __builtin_bswap16(row[i]);
      }
      for (int i = 0; i < 16; ++i) {
        int px = rotation == 3 ? 188+2*y : 532-2*(y+rows);
        int py = rotation == 3 ? 1278-2*(x+i) : 2*(x+i);
        auto dst = fb + 720*py + px;
        // Leave active columns intact until the spectrum renderer replaces them.
        int screenX = 2*(x+i) + (rotation == 3);
        for (int half = 0; half < 2; ++half) {
          auto out = dst + half*720;
          int sy = 188 + 2*y - lyricTop;
          int sx = screenX ^ half;
          if (labels && (y == 0 || y == 16 || y == 240 || (pane == 5 && (y == 32 || y == 48)))) {
            int base = y == 240 ? lyricHeight : y*2;
            uint16_t composed[32];
            for (int j = 0; j < 32; ++j) {
              int row = base + (rotation == 3 ? j : 31-j);
              uint16_t ink = labels[row*1280 + sx];
              composed[j] = ink ? __builtin_bswap16(ink) : tile[i][j];
            }
            memcpy(out, composed, sizeof composed);
          } else if (mask && sy >= 0 && sy < lyricHeight) {
            // Never expose bare video beneath a glyph, even for one scanout.
            uint16_t composed[32];
            for (int j = 0; j < 2*rows; ++j) {
              int row = sy + (rotation == 3 ? j : 2*rows-1-j);
              uint16_t ink = mask[row*1280 + (screenX ^ half)];
              composed[j] = ink ? __builtin_bswap16(ink) : tile[i][j];
            }
            memcpy(out, composed, rows*4);
          } else if (!spectrumVideo() || y < 32 || y >= 240 || !spectrumPixel[sx]) {
            memcpy(out, tile[i], rows*4);
          }
          else if (y == 224) {
            int tail = rotation == 3 ? 24 : 0;
            memcpy(out + tail, tile[i] + tail, 16);
          }
        }
      }
    }
  }
  int firstRow = rotation == 3 ? 1280-2*end : 2*begin;
  if (firstY < 264) esp_cache_msync(fb + firstRow*720, (end-begin)*2880, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
  videoX = end;
  if (videoCount == 1 && !spectrumVideo()) {
    int matches = 0;
    for (int i = 0; i < 16; ++i) {
      int x = 170 + 17*i, y = 41 + 11*i;
      matches += lcd.readPixel(x*2, 188+y*2) == (nativeFront ? __builtin_bswap16(rawFront[y*640+x]) : front->readPixel(x, y));
    }
    videoLink.printf("RATE pixels=%d/16 hw=%d rows=%d\n", matches, nativeFront, firstY);
    // Sample the centers of eight vertical color bars after JPEG decode and scaling.
    if (pane == 2) {
      videoLink.print("RATE rgb565=");
      for (int x = 80; x < 1280; x += 160) videoLink.printf("%04x ", lcd.readPixel(x, 452));
      videoLink.println();
    }
    if (mask && sampleX >= 0)
      videoLink.printf("RATE lyric=%04x expected=%04x\n", lcd.readPixel(sampleX, lyricTop+sampleY),
                    lyricMask.readPixel(sampleX, sampleY));
  }
}
// M5GFX treats signed integers as RGB565 and uint32_t as RGB888.
constexpr uint32_t bg = 0x080d14u, ice = 0xb7d9edu,
                   muted = 0x5886a0u, hot = 0xff7549u;
float target[48], level[48], peak[48];
uint32_t hold[48], lastAudio, lastMeta, lastFrame, lastLabel, lastReport;
int frameCount, selected = -1, oldHeight[48], oldCap[48];
String line, metadata;
bool playing, connected;
constexpr int heartBoxWidth = 560, heartBoxHeight = 440;
constexpr uint32_t doubleTapMs = 350, heartDurationMs = 800;
M5Canvas heartBackground(&lcd), heartOverlay(&lcd);
uint32_t lastCenterTap, heartStarted, lastHeartPaint;
bool heartPainted;

void label(int x, int y, String s, int size, uint32_t color, int width) {
  lcd.fillRect(x, y, width, size * 8, bg);
  lcd.setTextSize(size);
  lcd.setTextColor(color, bg);
  while (s.length() && lcd.textWidth(s) > width) {
    int cut = s.length() - 1;
    while (cut > 0 && (s[cut] & 0xc0) == 0x80)
      --cut;
    s.remove(cut);
  }
  lcd.drawString(s, x, y);
}

constexpr int margin = 24;
int contentWidth, controlsX, baseline, graphHeight;

int bandX(int i) { return margin + i * (contentWidth - 24) / 47; }

uint16_t fadeHeartPixel(uint16_t base, float opacity) {
  int r = ((base >> 11) & 31) * (1 - opacity) + 31 * opacity;
  int g = ((base >> 5) & 63) * (1 - opacity) + 28 * opacity;
  int b = (base & 31) * (1 - opacity) + 9 * opacity;
  return (r << 11) | (g << 5) | b;
}

void updateHeart(uint32_t now) {
  if (!heartStarted || !heartBackground.getBuffer() || !heartOverlay.getBuffer()) return;
  int x = (lcd.width() - heartBoxWidth) / 2;
  int y = (lcd.height() - heartBoxHeight) / 2;
  uint32_t elapsed = now - heartStarted;
  if (elapsed >= heartDurationMs) {
    if (heartPainted) heartBackground.pushSprite(x, y);
    heartStarted = 0;
    heartPainted = false;
    return;
  }
  if (heartPainted && now - lastHeartPaint < 33) return;
  auto base = (uint16_t*)heartBackground.getBuffer();
  auto overlay = (uint16_t*)heartOverlay.getBuffer();
  if (!heartPainted) lcd.readRect(x, y, heartBoxWidth, heartBoxHeight, base);
  memcpy(overlay, base, heartBoxWidth * heartBoxHeight * sizeof(uint16_t));
  float opacity = elapsed < 250 ? 1.f : 1.f - (elapsed - 250.f) / (heartDurationMs - 250.f);
  for (int py = 30; py <= 420; ++py) {
    for (int px = 40; px <= 520; ++px) {
      int left = px - 160, right = px - 400, top = py - 150;
      bool inside = left*left + top*top <= 120*120 || right*right + top*top <= 120*120;
      if (py >= 190) inside |= abs(px - 280) * 220 <= (420 - py) * 240;
      if (inside) {
        int index = py * heartBoxWidth + px;
        overlay[index] = fadeHeartPixel(base[index], opacity);
      }
    }
  }
  heartOverlay.pushSprite(x, y);
  lastHeartPaint = now;
  heartPainted = true;
}

void button(int i, bool pressed = false) {
  int x = controlsX + i * 137;
  uint32_t c = pressed ? hot : connected ? ice : muted;
  lcd.fillRect(x, 42, 124, 112, pressed ? 0x37211eu : 0x101b26u);
  lcd.drawRect(x, 42, 124, 112, pressed ? hot : 0x345268u);
  x += 62;
  if (i == 1 && playing) {
    for (int dx : {-14, 6})
      lcd.fillRect(x + dx, 79, 8, 38, c);
  } else {
    int d = i == 0 ? -1 : 1;
    lcd.fillTriangle(x - 13 * d, 79, x - 13 * d, 117, x + 14 * d, 98, c);
    if (i != 1)
      lcd.fillRect(x + 17 * d - 2, 79, 5, 39, c);
  }
}

constexpr int toggleWidth = 136, toggleTop = 20, togglePitch = 50;
int toggleX() { return controlsX - toggleWidth - 13; }

void drawToggles() {
  const char *names[] = {"FFT", "Lyrics", "Video"};
  lcd.setTextSize(2);
  for (int i = 0; i < 3; ++i) {
    int x = toggleX(), y = toggleTop + togglePitch*i;
    bool on = layers[pane] & (1 << i);
    uint32_t fill = on ? 0x19354au : 0x101b26u;
    lcd.fillRect(x, y, toggleWidth, 44, fill);
    lcd.drawRect(x, y, toggleWidth, 44, on ? ice : 0x345268u);
    lcd.fillRect(x+10, y+17, 10, 10, on ? hot : 0x345268u);
    lcd.setTextColor(on ? ice : muted, fill);
    lcd.drawString(names[i], x+31, y+14);
  }
}

void track(String data) {
  if (data == metadata)
    return;
  metadata = data;
  connected = data.length() > 0;
  playing = data.startsWith("1");
  int split = data.indexOf('\t', 2);
  String title = connected ? data.substring(2, split) : "Waiting for Spotify";
  int textWidth = toggleX() - 2*margin;
  label(24, 24,
        playing     ? "SPOTIFY   /   PLAYING"
        : connected ? "SPOTIFY   /   PAUSED"
                    : "SPOTIFY   /   OFFLINE",
        2, muted, textWidth);
  lcd.fillRect(24, 65, textWidth, 48, bg);
  label(24, 65, title,
        title.length() <= 22   ? 5
        : title.length() <= 36 ? 3
                               : 2,
        ice, textWidth);
  label(24, 121, connected ? data.substring(split + 1) : "", 3, muted, textWidth);
  for (int i = 0; i < 3; i++)
    button(i);
}

std::atomic<int> roomTemp{INT_MIN}, roomHumidity{INT_MIN};  // tenths
std::atomic<uint32_t> roomSeen{0};
std::atomic<bool> roomFailed{false};

class RoomListener : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice device) override {
    // shortcut: any MJ_HT_V1 in range is the room, match the MAC if a second one appears.
    int temp = roomTemp, humidity = roomHumidity;
    bool found = false;
    // The library appends repeated packets, so the last entry is the newest.
    for (int i = 0; i < device.getServiceDataCount(); ++i) {
      if (!device.getServiceDataUUID(i).equals(BLEUUID((uint16_t)0xfe95))) continue;
      String data = device.getServiceData(i);
      found |= mijiaDecode((const uint8_t*)data.c_str(), data.length(), temp, humidity);
    }
    if (!found) return;
    roomTemp = temp;
    roomHumidity = humidity;
    roomSeen = millis();
  }
};

void listenRoom(void*) {
  if (!BLEDevice::init("")) {
    roomFailed = true;
    vTaskDelete(nullptr);
  }
  static RoomListener listener;
  auto scan = BLEDevice::getScan();
  scan->setAdvertisedDeviceCallbacks(&listener, true);
  scan->setActiveScan(false);
  scan->setInterval(100);
  scan->setWindow(50);
  for (;;) {
    scan->start(15, false);
    scan->clearResults();  // repeated packets otherwise grow the heap
    delay(15000);
  }
}

// One line under the artist: thermometer, temperature, droplet, humidity.
void drawRoom(uint32_t now) {
  static int shownTemp = INT_MIN, shownHumidity = INT_MIN;
  if (roomFailed.exchange(false)) videoLink.println("RATE room=bluetooth-failed");
  // The heart restores the pixels it saved, which would undo this line.
  if (heartStarted) return;
  int temp = roomTemp, humidity = roomHumidity;
  uint32_t seen = roomSeen;
  // Signed: the radio task may stamp a reading after this tick began.
  if (int32_t(now - seen) > 300000) temp = humidity = INT_MIN;
  if (humidity != INT_MIN) humidity = (humidity + 5) / 10;
  if (temp == shownTemp && humidity == shownHumidity) return;
  finishVideo();
  shownTemp = temp;
  shownHumidity = humidity;
  constexpr int y = 153;
  int x = margin;
  lcd.fillRect(x, y, toggleX() - 2*margin, 26, bg);
  if (temp != INT_MIN) {
    lcd.drawRoundRect(x+4, y, 8, 18, 4, muted);
    lcd.fillCircle(x+7, y+19, 5, hot);
    lcd.fillRect(x+7, y+6, 2, 12, hot);
    String text(temp / 10.f, 1);
    label(x+24, y+1, text, 3, ice, text.length() * 18);
    x += 24 + text.length() * 18;
    lcd.drawCircle(x+3, y+4, 3, ice);  // Font0 has no UTF-8 degree sign
    label(x+11, y+1, "C", 3, muted, 18);
    x += 53;
  }
  if (humidity != INT_MIN) {
    lcd.fillTriangle(x+7, y, x+1, y+14, x+13, y+14, muted);
    lcd.fillCircle(x+7, y+16, 7, muted);
    String text(humidity);
    label(x+24, y+1, text, 3, ice, text.length() * 18);
    label(x+24 + text.length()*18, y+1, "%", 3, muted, 18);
  }
  videoLink.printf("RATE room temp=%d humidity=%d heap=%u\n", temp, humidity,
                   (unsigned)ESP.getFreeHeap());
}

void caption(lgfx::LGFXBase &surface, const String &text, int y, uint32_t color) {
  if (!text.length()) return;
  surface.setFont(&fonts::FreeSansBold24pt7b);
  surface.setTextSize(1);
  float scale = min(1.f, 1216.f / max(1, (int)surface.textWidth(text)));
  surface.setTextSize(scale);
  int x = (1280 - surface.textWidth(text)) / 2;
  surface.setTextColor(bg);
  for (int dx : {-2, 2}) for (int dy : {-2, 2}) surface.drawString(text, x+dx, y+dy);
  surface.setTextColor(color);
  surface.drawString(text, x, y);
  surface.setFont(&fonts::Font0);
}

void cacheLyric() {
  if (lyric == cachedLyric || !lyricMask.getBuffer()) return;
  cachedLyric = lyric;
  lyricMask.fillScreen(0);
  caption(lyricMask, lyric, lyricY - lyricTop, ice);
  sampleX = -1;
  auto pixels = (uint16_t*)lyricMask.getBuffer();
  if (stripInk) {
    auto cfg = lcd.panel()->config();
    bool reverse = ((lcd.getRotation() + cfg.offset_rotation) & 3) == 3;
    memset(stripInk, 0, stripBytes);
    for (int x = 0; x < 1280; ++x) {
      auto row = stripInk + (reverse ? 1279-x : x)*stripWidth;
      for (int y = 0; y < lyricHeight; ++y)
        row[reverse ? y : stripWidth-1-y] = __builtin_bswap16(pixels[y*1280+x]);
    }
  }
  for (int i = 0; i < 1280*lyricHeight; ++i) {
    if (__builtin_bswap16(pixels[i]) == lgfx::color565(0xb7, 0xd9, 0xed)) {
      sampleX = i % 1280;
      sampleY = i / 1280;
      break;
    }
  }
}

void presentVideo(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (blending) blendSpectrum();
    else paintVideo();
    xSemaphoreGive(presented);
  }
}

void queueStaged() {
  if (!staged || !freeSlots || !decodeJobs) return;
  uint8_t slot;
  if (xQueueReceive(freeSlots, &slot, 0) != pdTRUE) return;
  size_t length = stagedBytes;
  bool ok = stagedBinary && length <= sizeof decodeJPEG[slot];
  if (ok) memcpy(decodeJPEG[slot], jpeg, length);
  if (!stagedBinary)
    ok = !mbedtls_base64_decode(decodeJPEG[slot], sizeof decodeJPEG[slot], &length,
                                (unsigned char*)encoded, stagedBytes);
  VideoJob job = {slot, stagedEpoch, length, stagedPrepare};
  ok = ok && xQueueSend(decodeJobs, &job, 0) == pdTRUE;
  if (!ok) xQueueSend(freeSlots, &slot, 0);
  staged = false;
  busy = false;
  videoLink.println("K");
}

void receiveFrame(uint32_t now) {
  if (line.length() && strchr("LSVM", line[0])) finishVideo();
  if (line[0] == 'B') {
    receiving = !busy && (layers[pane] & Video) && line[1] == '0' + pane &&
                (!spectrumVideo() || (bandsFront && bandsBack));
    if (receiving) binaryFrame = line[2] == 'J';
    used = 0;
  } else if (line[0] == 'J' && receiving && binaryFrame) {
    // Escape only LF and VT so commands can still interleave with JPEG chunks.
    for (size_t i = 1; i < line.length(); ++i) {
      uint8_t c = line[i];
      if (c == 11) {
        if (++i == line.length()) { receiving = false; break; }
        c = line[i] ^ 32;
      }
      if (used == sizeof jpeg) { receiving = false; break; }
      jpeg[used++] = c;
    }
  } else if (line[0] == 'D' && !binaryFrame) {
    if (receiving && used + line.length() - 1 <= sizeof encoded) {
      memcpy(encoded + used, line.c_str()+1, line.length()-1);
      used += line.length()-1;
    } else receiving = false;
  } else if (line[0] == 'E') {
    if (receiving && line[1] == '0' + pane && used && (!binaryFrame || used <= sizeof jpeg)) {
      stagedEpoch = epoch;
      stagedBytes = used;
      stagedBinary = binaryFrame;
      stagedPrepare = spectrumVideo();
      staged = true;
      busy = true;
      queueStaged();
    } else if (!busy) videoLink.println("K");
    receiving = false;
  } else if ((line[0] == 'L' || line[0] == 'S') && line[1] == '0' + pane) {
    if (line[0] == 'L') lyric = line.substring(2);
    else {
      statusText = line.substring(2);
      if (statusText.length()) {
        ++epoch;
        hasVideo = false;
      }
    }
    repaint = true;
  } else
  if (line.length() == 2 && line[0] == 'V' && line[1] >= '0' && line[1] <= '7') {
    pane = line[1] - '0';
    drawPane();
  } else if (line == "H+") {
    heartStarted = now;
  } else if (line.startsWith("M")) {
    lastMeta = now;
    track(line.substring(1));
  } else if (line.length() == 97 && line[0] == 'F') {
    for (int i = 0; i < 48; i++)
      target[i] =
          strtol(line.substring(1 + i * 2, 3 + i * 2).c_str(), nullptr, 16) /
          255.f;
    lastAudio = now;
  }
}

void setup() {
  videoLink.begin();
  auto config = M5.config();
  config.serial_baudrate = 0;
  M5.begin(config);
  jpeg_decode_engine_cfg_t engine = {};
  engine.timeout_ms = 80;
  jpeg_new_decoder_engine(&engine, &jpegEngine);
  ppa_client_config_t client = {};
  client.oper_type = PPA_OPERATION_SRM;
  ppa_register_client(&client, &scaler);
  client.oper_type = PPA_OPERATION_BLEND;
  ppa_register_client(&client, &blender);
  stripVideo = (uint16_t*)heap_caps_aligned_alloc(128, stripBytes, MALLOC_CAP_SPIRAM);
  stripInk = (uint16_t*)heap_caps_aligned_alloc(128, stripBytes, MALLOC_CAP_SPIRAM);
  jpeg_decode_memory_alloc_cfg_t output = {};
  output.buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER;
  size_t allocated;
  rawFront = (uint16_t*)jpeg_alloc_decoder_mem(decodedBytes, &output, &allocated);
  rawBack = (uint16_t*)jpeg_alloc_decoder_mem(decodedBytes, &output, &allocated);
  lcd.setRotation(3);
  if (lcd.width() < lcd.height())
    lcd.setRotation(2);
  reversePanel = ((lcd.getRotation() + lcd.panel()->config().offset_rotation) & 3) == 3;
  if (scaler && blender && rawFront && rawBack) {
    fftVideo = (uint16_t*)heap_caps_aligned_alloc(128, layerBytes, MALLOC_CAP_SPIRAM);
    if (fftVideo) fftInk = (uint16_t*)heap_caps_aligned_alloc(128, layerBytes, MALLOC_CAP_SPIRAM);
  }
  contentWidth = lcd.width() - 2 * margin;
  controlsX = lcd.width() - margin - (2 * 137 + 124);
  baseline = lcd.height() - margin - 86;
  graphHeight = graphMaxHeight;
  for (int i = 0; i < 48; ++i)
    memset(spectrumPixel + bandX(i) + 3, 1, 18);
  column.setColorDepth(16);
  column.createSprite(18, graphRows);
  lcd.fillScreen(bg);
  lcd.setTextWrap(false);
  metadata = "?";
  track("");
  line.reserve(1600);
  bandsFront = (uint16_t*)ps_malloc(48*bandPixels*sizeof(uint16_t));
  bandsBack = (uint16_t*)ps_malloc(48*bandPixels*sizeof(uint16_t));
  peakStrip.setColorDepth(16);
  peakStrip.createSprite(peakWidth, 24);
  lyricMask.setColorDepth(16);
  lyricMask.createSprite(1280, lyricHeight + 32);
  lyricMask.setTextWrap(false);
  heartBackground.setColorDepth(16);
  heartBackground.createSprite(heartBoxWidth, heartBoxHeight);
  heartOverlay.setColorDepth(16);
  heartOverlay.createSprite(heartBoxWidth, heartBoxHeight);
  back.setColorDepth(16);
  back.createSprite(640, 264);
  rawFree = xSemaphoreCreateBinary();
  if (rawFree) xSemaphoreGive(rawFree);
  decodeJobs = xQueueCreate(2, sizeof(VideoJob));
  freeSlots = xQueueCreate(2, sizeof(uint8_t));
  for (uint8_t slot = 0; slot < 2; ++slot) xQueueSend(freeSlots, &slot, 0);
  xTaskCreatePinnedToCore(decodeVideo, "video", 16384, nullptr, 1, &decoder, 0);
  picture.setColorDepth(16);
  picture.createSprite(640, 264);
  presented = xSemaphoreCreateBinary();
  if (presented) xTaskCreatePinnedToCore(presentVideo, "present", 8192, nullptr, 1, &presenter, 0);
  xTaskCreatePinnedToCore(listenRoom, "room", 8192, nullptr, 1, nullptr, 0);
  drawPane();
}

void drawPane() {
  ++epoch;
  hasVideo = receiving = repaint = false;
  staged = busy = false;
  lyric = statusText = "";
  frameCount = videoCount = 0;
  lastReport = millis();
  drawToggles();
  baseline = lcd.height() - (spectrumVideo() ? 5 : margin + 86);
  graphHeight = baseline - ((layers[pane] & Lyrics) ? 310 : 260);
  for (int &height : oldHeight) height = 0;
  fftReady = newBackground = false;
  lcd.fillRect(0, 184, lcd.width(), lcd.height()-184, bg);
  videoLink.printf("V%d\n", pane);
  if (pane == 6 || pane == 7) return;
  if (pane == 2 || pane == 4) {
    label(440, 425, "Loading...", 3, muted, 400);
    return;
  }
  if (spectrumVideo()) {
    cachedLyric = "";
    lyricMask.fillScreen(0);
    if (fftInk) memset(fftInk, 0, layerBytes);
  }
  drawFFTLabels();
}

void fftLabel(int x, int y, const String &text, int size, uint32_t color, int width) {
  if (!hasVideo) label(x, y, text, size, color, width);
  if (!spectrumVideo()) return;
  int row = y < 252 ? y-188 : y-668+lyricHeight;
  lyricMask.fillRect(x, row, width, size*8, 0);
  lyricMask.setTextSize(size);
  lyricMask.setTextColor(color);
  lyricMask.drawString(text, x, row);
  if (fftInk) {
    auto mask = (uint16_t*)lyricMask.getBuffer();
    for (int i = x; i < x+width; ++i)
      for (int j = 0; j < size*8; ++j)
        inkRow(i)[inkOffset(y+j)] = __builtin_bswap16(mask[(row+j)*1280+i]);
  }
}

void drawFFTLabels() {
  lcd.drawFastHLine(24, 183, contentWidth, grid);
  fftLabel(24, fftTitleY, "FFT  /  48 BANDS", 3, ice, 480);
  if (!spectrumVideo())
    for (int y = baseline - graphHeight; y <= baseline; y += 50)
      lcd.drawFastHLine(24, y, contentWidth, grid);
  for (int i = 0; i < 48; i++) {
    oldCap[i] = -1;
    if (!spectrumVideo() && (!i || (i + 1) % 12 == 0))
      fftLabel(bandX(i), fftNumbersY, i ? String(i + 1) : "01", 2,
            muted, 24);
  }
}

void loop() {
  uint32_t now = millis();
  // Drain a queued frame before the next spectrum pass. The USB ring may
  // wrap, so a single read can return only the first part of the frame.
  static uint8_t input[2048];
  int count = 0;
  for (int total = 0; total < 32768; total += count) {
    count = videoLink.read(input, sizeof input);
    if (count <= 0) break;
    for (int n = 0; n < count;) {
      auto eol = (uint8_t*)memchr(input+n, '\n', count-n);
      int end = eol ? eol-input : count;
      if (end > n && line.length()+end-n <= 1600)
        line.concat((char*)input+n, end-n);
      if (eol) {
        receiveFrame(now);
        line = "";
      }
      n = end+1;
    }
  }
  queueStaged();
  // Bound video work to one strip per spectrum tick, even under sustained load.
  static uint32_t stripTick;
  if (spectrumVideo() && hasVideo && videoX < 640 && stripTick != lastFrame) {
    stripTick = lastFrame;
    int left = videoX * 2;
    paintVideo();
    for (int i = 0; i < 48; ++i)
      if (bandX(i)+21 > left && bandX(i)+3 < 2*videoX) oldHeight[i] = graphHeight + 8;
    now = millis();
  }
  int result = (spectrumVideo() && hasVideo && videoX < 640) ? 0 : decoded.exchange(0);
  if (result) {
    if (result > 0 && submitted == epoch) {
      finishVideo();
      if (spectrumVideo() && (!hasVideo || nativeFront != nativeBack))
        for (int &cap : oldCap) cap = -1;
      std::swap(front, nextFrame);
      std::swap(rawFront, rawBack);
      nativeFront = nativeBack;
      if (spectrumVideo()) std::swap(bandsFront, bandsBack);
      videoX = spectrumVideo() && nativeFront ? 640 : 0;
      newBackground = spectrumVideo() && nativeFront;
      if (newBackground) {
        if (presenter) {
          presenting = true;
          xTaskNotifyGive(presenter);
        } else paintVideo();
      }
      hasVideo = true;
      if (!spectrumVideo()) repaint = true;
      if (!newBackground) ++videoCount;
    }
    xSemaphoreGive(rawFree);
  }
  if (repaint && hasVideo && !spectrumVideo()) {
    finishVideo();
    if (pane == 4) cacheLyric();
    videoX = 0;
    if (presenter && nativeFront && videoCount != 1) {
      presenting = true;
      xTaskNotifyGive(presenter);
    } else paintVideo();
    repaint = false;
    now = millis();
  }
  if (now - lastFrame < 16) {
    if (count <= 0) delay(1);
    return;
  }
  float dt = min<uint32_t>(100, now - lastFrame) / 1000.f;
  lastFrame = now;
  M5.update();
  auto t = M5.Touch.getDetail();
  if (t.wasPressed()) {
    finishVideo();
    int x = t.x - controlsX;
    if (t.y >= 42 && t.y < 154 && x >= 0 && x < 398 && x % 137 < 124) {
      if (connected) videoLink.println("PTN"[x / 137]);
    } else if (t.x >= toggleX() && t.x < toggleX() + toggleWidth &&
               t.y >= toggleTop && t.y < toggleTop + 3*togglePitch) {
      int mask = layers[pane] ^ (1 << ((t.y - toggleTop) / togglePitch));
      for (int i = 0; i < 8; ++i) if (layers[i] == mask) pane = i;
      drawPane();
    } else if ((layers[pane] & Video) && (t.x < 128 || t.x >= lcd.width() - 128)) {
      videoLink.println(t.x < 128 ? "SRC-" : "SRC+");
    } else if (connected && t.x >= 128 && t.x < lcd.width() - 128) {
      if (lastCenterTap && now - lastCenterTap <= doubleTapMs) {
        videoLink.println("HEART");
        lastCenterTap = 0;
      } else lastCenterTap = now;
    }
  }
  if (now - lastMeta > 3000) {
    finishVideo();
    track("");
  }
  drawRoom(now);
  if (pane) {
    if (repaint && pane == 5) {
      finishVideo();
      // Cache the caption between the FFT header and the first spectrum row.
      lyricMask.fillRect(0, 48, 1280, 72, 0);
      caption(lyricMask, lyric, lyricY - lyricTop, ice);
      if (fftInk) {
        auto pixels = (uint16_t*)lyricMask.getBuffer();
        for (int x = 0; x < 1280; ++x)
          for (int y = 48; y < 120; ++y)
            inkRow(x)[inkOffset(lyricTop+y)] = __builtin_bswap16(pixels[y*1280+x]);
      }
      if (hasVideo) {
        repaint = false;
        if (!nativeFront) videoX = 0;
        lastLabel = now - 250;
      }
    }
    if (repaint && (pane == 3 || pane == 6)) {
      repaint = false;
      const int top = fftTitleY + 32;
      const int height = baseline - graphHeight - top;
      lcd.setClipRect(0, top, lcd.width(), height);
      lcd.fillRect(0, top, lcd.width(), height, bg);
      caption(lcd, lyric.length() ? lyric : statusText, lyricY, lyric.length() ? ice : muted);
      lcd.clearClipRect();
    } else if (repaint) {
      repaint = false;
      if (hasVideo) {
        if (pane == 4) cacheLyric();
        videoX = 0;
        paintVideo();
      }
      else {
        lcd.fillRect(0, 184, 1280, 536, bg);
        if (spectrumVideo()) drawFFTLabels();
      }
      if (spectrumVideo() && statusText.length()) {
        lcd.setTextSize(1);
        float scale = min(2.f, 620.f / max(1, (int)lcd.textWidth(statusText)));
        lcd.setTextSize(scale);
        lcd.setTextColor(muted);
        lcd.drawCenterString(statusText, 655, 211);
      } else caption(lcd, statusText, 410, muted);
      if (!hasVideo || pane != 4 || !lyricMask.getBuffer())
        caption(lcd, lyric, lyricY, ice);
      for (int i = 0; i < 48; ++i) oldCap[i] = -1;
    }
    if (now - lastReport >= 2000) {
      finishVideo();
      now = millis();
      float rate = 1000.f / (now - lastReport);
      if (pane == 3 || (spectrumVideo() && hasVideo)) {
        int hits = 0;
        for (int y = baseline - graphHeight; y <= baseline; y += 50)
          hits += lcd.readPixel(24, y) == lgfx::color565(23, 40, 54);
        videoLink.printf("RATE grid=%d/%d\n", hits, graphHeight / 50 + 1);
      }
      videoLink.printf("V%d\nRATE pane=%d fft=%.1f video=%.1f audio=%d\n", pane, pane+1,
                    frameCount * rate, videoCount * rate, now - lastAudio < 350);
      frameCount = videoCount = 0;
      lastReport = now;
    }
    if (!(layers[pane] & Spectrum)) {
      updateHeart(now);
      return;
    }
  }
  float rise = 1 - expf(-dt / .032f), fall = 1 - expf(-dt / .115f);
  int strongest = 0, dirtyHeight = 0;
  if (blending) finishVideo();
  lcd.startWrite();
  for (int i = 0; i < 48; i++) {
    float a = now - lastAudio < 350 ? target[i] : 0;
    level[i] += (a - level[i]) * (a > level[i] ? rise : fall);
    if (a >= peak[i]) {
      peak[i] = a;
      hold[i] = now;
    } else if (now - hold[i] > 300)
      peak[i] = max(level[i], peak[i] - dt);
    if (peak[i] > peak[strongest])
      strongest = i;
    int h = roundf(level[i] * graphHeight), cap = roundf(peak[i] * graphHeight);
    if (h == oldHeight[i] && cap == oldCap[i] && selected != i)
      continue;
    int x = bandX(i) + 3;
    bool accent = i == selected;
    if (spectrumVideo() && hasVideo && nativeFront) {
      uint16_t band[graphRows] = {};
      int blockOffset = inkOffset(reversePanel ? baseline - graphMaxHeight
                                               : baseline);
      auto put = [&](int y, uint16_t c) {
        int offset = inkOffset(y) - blockOffset;
        if (offset >= 0 && offset < graphRows) band[offset] = c;
      };
      uint16_t color = accent ? lgfx::color565(255,117,73) : lgfx::color565(183,217,237);
      for (int pos = 0; pos < h; pos += 10)
        for (int j = 1; j <= min(6, h-pos); ++j) put(baseline-pos-j, color);
      if (cap > 0) {
        put(baseline-cap, color);
        put(baseline-cap+1, color);
      }
      int extent = oldCap[i] < 0 ? graphHeight : max(max(h, cap), max(oldHeight[i], oldCap[i]));
      dirtyHeight = max(dirtyHeight, extent);
      int start = inkOffset(reversePanel ? baseline - extent : baseline);
      for (int j = x; j < x+18; ++j)
        memcpy(inkRow(j)+start, band+(start-blockOffset), (extent+1)*2);
      oldHeight[i] = h;
      oldCap[i] = cap;
      continue;
    }
    if (spectrumVideo() && hasVideo) {
      auto dst = (uint16_t*)column.getBuffer();
      int top = graphHeight + 10 - max(max(h, cap), max(oldHeight[i], oldCap[i]));
      int offset = top * 18;
      int sourceOffset = offset + (graphMaxHeight-graphHeight)*18;
      memcpy(dst + offset, bandsFront + i*bandPixels + sourceOffset,
             (bandPixels-sourceOffset)*sizeof(uint16_t));
    } else {
      column.fillScreen(bg);
    }
    if (!spectrumVideo())
      for (int y = 10; y <= graphHeight + 10; y += 50)
        column.drawFastHLine(0, y, 18, grid);
    for (int pos = 0; pos < h; pos += 10)
      column.fillRect(0, graphHeight + 10 - pos - min(6, h - pos), 18,
                      min(6, h - pos), accent ? hot : ice);
    if (!spectrumVideo() || !hasVideo) {
      int reflection = roundf(level[i] * 50);
      for (int pos = 0; pos < reflection; pos += 10) {
        int rh = min(4, max(1, int(roundf((reflection - pos) * .4f))));
        column.fillRect(0, graphHeight + 14 + pos, 18, rh,
                        accent ? 0x893e2au : 0x315369u);
      }
    }
    if (cap > 0)
      column.fillRect(0, graphHeight + 10 - cap, 18, 2, accent ? hot : ice);
    // Transfer only rows containing the previous or current signal.
    int extent = max(max(h, cap), max(oldHeight[i], oldCap[i]));
    lcd.setClipRect(x, baseline - extent, 18,
                    extent + (spectrumVideo() && hasVideo ? 1 : 50));
    column.pushSprite(x, baseline - graphHeight - 10);
    lcd.clearClipRect();
    oldHeight[i] = h;
    oldCap[i] = cap;
  }
  lcd.endWrite();
  bool refreshPeak = now - lastLabel >= 250;
  if (refreshPeak) {
    lastLabel = now;
    if (selected >= 0)
      oldHeight[selected] = graphHeight;
    selected = peak[strongest] > .005f ? strongest : -1;
    char buf[32];
    snprintf(buf, sizeof(buf), "PEAK  %02d   %3d%%", selected + 1,
             int(roundf(peak[strongest] * 100)));
    int width = strlen(buf) * 18;
    {
      int x = lcd.width() - margin - width;
      fftLabel(x, fftTitleY, buf, 3, hot, width);
      if (hasVideo && !nativeFront && peakStrip.getBuffer()) {
        auto src = (uint16_t*)front->getBuffer();
        auto dst = (uint16_t*)peakStrip.getBuffer();
        for (int y = 0; y < 24; ++y)
          for (int j = 0; j < peakWidth; ++j)
            dst[y*peakWidth+j] = src[((fftTitleY+y-188)/2)*640+(x+j)/2];
        peakStrip.setTextSize(3);
        peakStrip.setTextColor(hot);
        peakStrip.drawString(buf, 0, 0);
        peakStrip.pushSprite(x, fftTitleY);
      }
    }
  }
  if (spectrumVideo() && hasVideo && nativeFront) {
    finishVideo();
    // A held background only needs the rows touched by the current spectrum.
    bool full = newBackground || refreshPeak;
    blendWidth = full ? 528 : (dirtyHeight + 16) & ~15;
    blendOffset = full ? 0 : (reversePanel ? 528-blendWidth : 0);
    if (newBackground && fftReady) ++videoCount;
    newBackground = false;
    if (fftReady && presenter) {
      blending = presenting = true;
      xTaskNotifyGive(presenter);
    } else if (fftReady) blendSpectrum();
  }
  frameCount++;
  if (!pane && now - lastReport >= 2000) {
    videoLink.printf(
        "FPS %.1f audio=%d spotify=%d peak=%d size=%dx%d bg565=%04x\n",
        1000.f * frameCount / (now - lastReport), now - lastAudio < 350,
        connected, selected + 1, lcd.width(), lcd.height(),
        lcd.readPixel(5, 5));
    lastReport = now;
    frameCount = 0;
  }
  updateHeart(now);
}
