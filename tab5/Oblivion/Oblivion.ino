#include <M5Unified.h>

auto &lcd = M5.Display;
#include <mbedtls/base64.h>
M5Canvas column(&lcd), picture(&lcd);
int pane;
char encoded[32768];
uint8_t jpeg[24576];
size_t used;
bool receiving;
// M5GFX treats signed integers as RGB565 and uint32_t as RGB888.
constexpr uint32_t bg = 0x080d14u, grid = 0x172836u, ice = 0xb7d9edu,
                   muted = 0x5886a0u, hot = 0xff7549u;
float target[48], level[48], peak[48];
uint32_t hold[48], lastAudio, lastMeta, lastFrame, lastLabel, lastReport;
int frameCount, selected = -1, oldHeight[48], oldCap[48];
String line, metadata;
bool playing, connected;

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

void track(String data) {
  if (data == metadata)
    return;
  metadata = data;
  connected = data.length() > 0;
  playing = data.startsWith("1");
  int split = data.indexOf('\t', 2);
  String title = connected ? data.substring(2, split) : "Waiting for Spotify";
  label(24, 24,
        playing     ? "SPOTIFY   /   PLAYING"
        : connected ? "SPOTIFY   /   PAUSED"
                    : "SPOTIFY   /   OFFLINE",
        2, muted, 715);
  lcd.fillRect(24, 65, 715, 48, bg);
  label(24, 65, title,
        title.length() <= 23   ? 5
        : title.length() <= 39 ? 3
                               : 2,
        ice, 715);
  label(24, 121, connected ? data.substring(split + 1) : "", 3, muted, 715);
  for (int i = 0; i < 3; i++)
    button(i);
}

void receiveFrame(uint32_t now) {
  if (line.length() == 2 && line[0] == 'V' && line[1] >= '0' && line[1] <= '4') {
    pane = line[1] - '0';
    drawPane();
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
  M5.begin();
  Serial.setRxBufferSize(32768);
  Serial.begin(115200);
  lcd.setRotation(3);
  if (lcd.width() < lcd.height())
    lcd.setRotation(2);
  contentWidth = lcd.width() - 2 * margin;
  controlsX = lcd.width() - margin - (2 * 137 + 124);
  baseline = lcd.height() - margin - 86;
  graphHeight = baseline - 260;
  column.setColorDepth(16);
  column.createSprite(18, graphHeight + 60);
  lcd.fillScreen(bg);
  lcd.setTextWrap(false);
  metadata = "?";
  track("");
  line.reserve(800);
  picture.setColorDepth(16);
  picture.createSprite(320, 132);
  drawPane();
}

void drawPane() {
  lcd.fillRect(0, 184, lcd.width(), lcd.height()-184, bg);
  Serial.printf("V%d\n", pane);
  if (pane) {
    label(440, 425, "Loading...", 3, muted, 400);
    return;
  }
  lcd.drawFastHLine(24, 183, contentWidth, grid);
  label(24, 207, "FFT  /  48 BANDS", 3, ice, 480);
  for (int y = 260; y <= baseline; y += 50)
    lcd.drawFastHLine(24, y, contentWidth, grid);
  for (int i = 0; i < 48; i++) {
    oldCap[i] = -1;
    if (!i || (i + 1) % 12 == 0)
      label(bandX(i), lcd.height() - margin - 16, i ? String(i + 1) : "01", 2,
            muted, 24);
  }
}

void loop() {
  uint32_t now = millis();
  static uint8_t input[2048];
  int count = min<int>(Serial.available(), sizeof input);
  if (count > 0) count = Serial.read(input, count);
  for (int n = 0; n < count; ++n) {
    char ch = input[n];
    if (receiving) {
      if (ch == '\n') {
        receiving = false;
        size_t length = 0;
        if (pane && used > 1 && encoded[0] == '0' + pane &&
            !mbedtls_base64_decode(jpeg, sizeof jpeg, &length,
                                   (unsigned char*)encoded + 1, used - 1) &&
            picture.drawJpg(jpeg, length)) {
          picture.pushRotateZoom(640, 452, 0, 4.f, 4.f);
          Serial.println("K");
        } else Serial.println("Invalid frame");
      } else if (used < sizeof encoded) encoded[used++] = ch;
    } else if (ch == 'J' && !line.length()) {
      receiving = true;
      used = 0;
    } else if (ch == '\n') {
      receiveFrame(now);
      line = "";
    } else if (line.length() < 800)
      line += ch;
  }
  if (now - lastFrame < 16) {
    delay(1);
    return;
  }
  float dt = min<uint32_t>(100, now - lastFrame) / 1000.f;
  lastFrame = now;
  M5.update();
  auto t = M5.Touch.getDetail();
  static int pending = -1;
  static uint32_t tapped;
  if (pending >= 0 && now - tapped > 300) {
    if (connected) Serial.println("PTN"[pending]);
    pending = -1;
  }
  if (t.wasPressed()) {
    if (pending >= 0) {
      pending = -1;
      pane = (pane + 1) % 5;
      drawPane();
    } else {
      tapped = now;
      int x = t.x - controlsX;
      pending = t.y >= 42 && t.y < 154 && x >= 0 && x < 398 && x % 137 < 124
                    ? x / 137 : 1;
    }
  }
  if (now - lastMeta > 3000)
    track("");
  if (pane) {
    if (now - lastReport >= 1000) {
      Serial.printf("V%d\n", pane);
      lastReport = now;
    }
    return;
  }
  float rise = 1 - expf(-dt / .032f), fall = 1 - expf(-dt / .115f);
  int strongest = 0;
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
    column.fillScreen(bg);
    for (int y = 10; y <= graphHeight + 10; y += 50)
      column.drawFastHLine(0, y, 18, grid);
    for (int pos = 0; pos < h; pos += 10)
      column.fillRect(0, graphHeight + 10 - pos - min(6, h - pos), 18,
                      min(6, h - pos), accent ? hot : ice);
    int reflection = roundf(level[i] * 50);
    for (int pos = 0; pos < reflection; pos += 10) {
      int rh = min(4, max(1, int(roundf((reflection - pos) * .4f))));
      column.fillRect(0, graphHeight + 14 + pos, 18, rh,
                      accent ? 0x893e2au : 0x315369u);
    }
    if (cap > 0)
      column.fillRect(0, graphHeight + 10 - cap, 18, 2, accent ? hot : ice);
    // Transfer only rows containing the previous or current signal.
    int extent = max(max(h, cap), max(oldHeight[i], oldCap[i]));
    lcd.setClipRect(x, baseline - extent, 18, extent + 50);
    column.pushSprite(x, 250);
    lcd.clearClipRect();
    oldHeight[i] = h;
    oldCap[i] = cap;
  }
  lcd.endWrite();
  if (now - lastLabel >= 250) {
    lastLabel = now;
    if (selected >= 0)
      oldHeight[selected] = graphHeight;
    selected = peak[strongest] > .005f ? strongest : -1;
    char buf[32];
    snprintf(buf, sizeof(buf), "PEAK  %02d   %3d%%", selected + 1,
             int(roundf(peak[strongest] * 100)));
    int width = strlen(buf) * 18;
    label(lcd.width() - margin - width, 207, buf, 3, hot, width);
  }
  frameCount++;
  if (now - lastReport >= 2000) {
    Serial.printf(
        "FPS %.1f audio=%d spotify=%d peak=%d size=%dx%d bg565=%04x\n",
        1000.f * frameCount / (now - lastReport), now - lastAudio < 350,
        connected, selected + 1, lcd.width(), lcd.height(),
        lcd.readPixel(5, 5));
    lastReport = now;
    frameCount = 0;
  }
}
