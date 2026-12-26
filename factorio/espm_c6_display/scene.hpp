// The display's whole picture, drawn into an RGB565 buffer. No Arduino calls, so
// preview/preview.cpp renders the same pixels on the host.
#pragma once
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fonts.h"

static constexpr int PACKS = 12;
static constexpr int PARTICLES = 110;
static constexpr int STARS = 46;

// Oblivion Signal palette (colors.toml).
static constexpr uint32_t C_BG = 0x05080C;
static constexpr uint32_t C_MUTED = 0x2C4A61;
static constexpr uint32_t C_LABEL = 0x5F7F93;
static constexpr uint32_t C_ACCENT = 0x6FA8CC;
static constexpr uint32_t C_BRIGHT = 0xE2EFF8;
static constexpr uint32_t C_CORAL = 0xC4705C;
static constexpr uint32_t C_RED = 0xC06A7C;

// Same pack order as PACKS in feed.py, colours from rail/ui/ScienceModule.qml.
static const uint32_t PACK_COLOR[PACKS] = {
  0xF47C7C, 0x85F589, 0xC0C2D1, 0x7FE1FF, 0xCF72FC, 0xFFDE85,
  0xFFFDFD, 0xFF9028, 0xFF4BAB, 0xC0D128, 0x6070F0, 0xABB0CC};

struct Telemetry {
  float rate;
  float progress;
  char tech[48];
  float pack[PACKS];
};

// "rate|progress|tech|p0,p1,...". Everything after the rate is optional.
static bool parse_telemetry(const char *line, Telemetry *out) {
  Telemetry t = {};
  char *end = nullptr;
  t.rate = strtof(line, &end);
  if (end == line || !isfinite(t.rate) || t.rate < 0) return false;
  if (*end == '|') {
    t.progress = strtof(end + 1, &end);
    if (!isfinite(t.progress)) return false;
    t.progress = fminf(100.0f, fmaxf(0.0f, t.progress));
  }
  if (*end == '|') {
    end++;
    for (size_t n = 0; *end && *end != '|'; end++) {
      if (n + 1 < sizeof(t.tech)) t.tech[n++] = *end == '-' ? ' ' : toupper((unsigned char)*end);
    }
  }
  for (int i = 0; i < PACKS && (*end == '|' || *end == ','); i++) {
    float v = strtof(end + 1, &end);
    t.pack[i] = isfinite(v) && v > 0 ? v : 0;
  }
  *out = t;
  return true;
}

static void format_grouped(long value, char *out, size_t size) {
  char digits[16];
  int len = snprintf(digits, sizeof(digits), "%ld", value);
  size_t n = 0;
  for (int i = 0; i < len && n + 2 < size; i++) {
    if (i && (len - i) % 3 == 0) out[n++] = ' ';
    out[n++] = digits[i];
  }
  out[n] = '\0';
}

class Scene {
 public:
  uint16_t *px = nullptr;
  int w = 320, h = 172;

  void resize(int width, int height) {
    w = width;
    h = height;
  }

  void receive(const Telemetry &t) {
    // A sample a second can miss 100%, so extrapolate from the last step.
    bool finished = have && data.tech[0] && strcmp(t.tech, data.tech) != 0 && data.progress + 2 * step >= 100;
    step = have && strcmp(t.tech, data.tech) == 0 ? fmaxf(0, t.progress - data.progress) : 0;
    if (!have) shown = t.rate;
    from = shown;
    ease = 0;
    data = t;
    have = true;
    pack_total = pack_max = 0;
    for (float v : data.pack) {
      pack_total += v;
      pack_max = fmaxf(pack_max, v);
    }
    if (finished) celebrate();
  }

  void celebrate() {
    party = PARTY_SECONDS;
    kick();
  }

  // A knock on the desk or a finished technology: spin up and scatter the packs.
  void kick() {
    spin_boost = 7;
    for (P &p : particles) {
      // Capped, so repeated knocks cannot push the packs away for good.
      p.r = fminf(p.r + 0.5f + rnd() * 0.9f, 2.0f + rnd() * 0.8f);
    }
  }

  // dt in seconds; tilt_x and tilt_y in g along the screen's right and depth axes.
  void draw(float dt, bool live, float tilt_x, float tilt_y) {
    time += dt;
    lean_x += (tilt_x - lean_x) * fminf(1, dt * 6);
    lean_y += (tilt_y - lean_y) * fminf(1, dt * 6);
    spin_boost *= fmaxf(0, 1 - dt * 1.6f);
    party = fmaxf(0, party - dt);
    ease = fminf(1, ease + dt / 0.8f);
    shown = from + (data.rate - from) * ease * (2 - ease);
    power += ((live && data.rate > 0 ? fminf(1, log10f(1 + data.rate) / 6) : 0) - power) * fminf(1, dt * 2);
    spin = fmodf(spin + dt * (0.12f + power * 0.75f + spin_boost), 6.2832f);
    core_flash *= fmaxf(0, 1 - dt * 5);

    bool wide = w > h;
    cx = wide ? 64 : w / 2;
    cy = wide ? 84 : 82;
    size = wide ? 50 : 54;
    edge_x = wide ? 134 : 999;
    edge_y = wide ? 999 : 176;

    for (int i = 0; i < w * h; i++) px[i] = to565(C_BG);
    stars();
    project_tet();
    tet_back(live || !have);
    for (P &p : particles) step_particle(p, dt, live);
    particles_pass(true);
    core(live || !have);
    tet_front(live || !have);
    particles_pass(false);
    edge_x = edge_y = 999;
    if (party > 0) shockwave();
    if (wide) {
      panel(136, 306, 24, dt, live);
    } else {
      panel(12, 160, 178, dt, live);
    }
  }

 private:
  static constexpr float PARTY_SECONDS = 3.5f;
  struct P { float r, a, y, speed; int16_t x0, y0, x1, y1; uint8_t pack; bool behind, on; };
  struct V { float x, y, z; int sx, sy; };

  Telemetry data = {};
  bool have = false;
  float step = 0, pack_total = 0, pack_max = 0;
  float shown = 0, from = 0, ease = 1, power = 0, party = 0;
  float time = 0, spin = 0.5f, spin_boost = 0, core_flash = 0;
  float lean_x = 0, lean_y = 0;
  float bar[PACKS] = {};
  int cx = 0, cy = 0, size = 50;
  int edge_x = 999, edge_y = 999;  // light fades out here, clear of the text
  P particles[PARTICLES] = {};
  V verts[4];
  uint32_t seed = 0x7E7;

  float rnd() {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return (seed & 0xFFFF) / 65536.0f;
  }

  // ---- pixels -----------------------------------------------------------
  static uint16_t to565(uint32_t c) {
    return ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x1F);
  }

  static uint32_t scale(uint32_t c, int k) {  // k 0..256
    return ((((c & 0xFF00FF) * k) >> 8) & 0xFF00FF) | ((((c & 0x00FF00) * k) >> 8) & 0x00FF00);
  }

  void add(int x, int y, uint32_t c, int k) {  // light adds up
    if ((unsigned)x >= (unsigned)w || (unsigned)y >= (unsigned)h) return;
    if (k > 256) k = 256;
    int room = edge_x - x < edge_y - y ? edge_x - x : edge_y - y;
    if (room < 16) k = k * room >> 4;
    if (k <= 0) return;
    uint16_t &d = px[y * w + x];
    int r = (d >> 11) + (((c >> 16) & 255) * k >> 11);
    int g = ((d >> 5) & 63) + (((c >> 8) & 255) * k >> 10);
    int b = (d & 31) + ((c & 255) * k >> 11);
    d = (r > 31 ? 31 : r) << 11 | (g > 63 ? 63 : g) << 5 | (b > 31 ? 31 : b);
  }

  void mix(int x, int y, uint32_t c, int k) {  // k 0..256 covers what is below
    if ((unsigned)x >= (unsigned)w || (unsigned)y >= (unsigned)h) return;
    uint16_t &d = px[y * w + x];
    int r = d >> 11, g = (d >> 5) & 63, b = d & 31;
    r += (((int)((c >> 19) & 31) - r) * k) >> 8;
    g += (((int)((c >> 10) & 63) - g) * k) >> 8;
    b += (((int)((c >> 3) & 31) - b) * k) >> 8;
    d = r << 11 | g << 5 | b;
  }

  void box(int x, int y, int bw, int bh, uint32_t c, int k) {
    for (int j = y; j < y + bh; j++)
      for (int i = x; i < x + bw; i++) mix(i, j, c, k);
  }

  void line(int x0, int y0, int x1, int y1, uint32_t c, int k) {
    int dx = x1 - x0, dy = y1 - y0;
    int n = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
    if (n == 0) return add(x0, y0, c, k);
    if (n > 400) return;
    bool steep = abs(dy) > abs(dx);
    int fx = x0 * 256, fy = y0 * 256, ix = dx * 256 / n, iy = dy * 256 / n;
    for (int i = 0; i <= n; i++, fx += ix, fy += iy) {
      int f = (steep ? fx : fy) & 255;
      add(fx >> 8, fy >> 8, c, k * (256 - f) >> 8);
      add((fx >> 8) + steep, (fy >> 8) + !steep, c, k * f >> 8);
    }
  }

  void glow(int x, int y, int r, uint32_t c, int k) {
    int r2 = r * r, inv = r2 ? 65536 / r2 : 0;
    for (int j = -r; j <= r; j++)
      for (int i = -r; i <= r; i++) {
        int d = r2 - i * i - j * j;
        if (d <= 0) continue;
        int t = d * inv >> 8;
        add(x + i, y + j, c, (t * t >> 8) * k >> 8);
      }
  }

  void triangle(const V &a, const V &b, const V &c, uint32_t color, int k) {
    int y0 = min3(a.sy, b.sy, c.sy), y1 = -min3(-a.sy, -b.sy, -c.sy);
    const V *v[4] = {&a, &b, &c, &a};
    for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < h; y++) {
      int lo = 9999, hi = -9999;
      for (int e = 0; e < 3; e++) {
        const V *p = v[e], *q = v[e + 1];
        if (p->sy > q->sy) { const V *s = p; p = q; q = s; }
        if (y < p->sy || y > q->sy || p->sy == q->sy) continue;
        int x = p->sx + (q->sx - p->sx) * (y - p->sy) / (q->sy - p->sy);
        if (x < lo) lo = x;
        if (x > hi) hi = x;
      }
      for (int x = lo; x <= hi; x++) mix(x, y, color, k);
    }
  }

  static int min3(int a, int b, int c) { return a < b ? (a < c ? a : c) : (b < c ? b : c); }

  // ---- text -------------------------------------------------------------
  void glyph(const Font &f, char ch, int x, int y, uint32_t c, int clip0, int clip1) {
    int g = ch - f.first, gw = f.width[g], stride = (gw + 1) / 2;
    const uint8_t *bits = f.bits + f.offset[g];
    for (int j = 0; j < f.height; j++, bits += stride)
      for (int i = 0; i < gw; i++) {
        int a = i & 1 ? bits[i / 2] & 15 : bits[i / 2] >> 4;
        if (a && x + i >= clip0 && x + i < clip1) mix(x + i, y + j, c, a * 17);
      }
  }

  static int text_width(const char *s) {
    int n = 0;
    for (; *s; s++) n += *s >= 32 && *s <= 90 ? FONT_TEXT.width[*s - 32] : 0;
    return n;
  }

  // Text wider than its slot drifts back and forth inside it.
  void text(const char *s, int x0, int x1, int y, uint32_t c, bool right = false) {
    int over = text_width(s) - (x1 - x0);
    int x = right ? x1 - text_width(s) : x0;
    if (over > 0) x = x0 - (int)(over * fminf(1, fmaxf(0, 0.5f - 0.75f * cosf(time * 0.5f))));
    for (; *s; s++) {
      if (*s < 32 || *s > 90) continue;
      glyph(FONT_TEXT, *s, x, y, c, x0, x1);
      x += FONT_TEXT.width[*s - 32];
    }
  }

  static int number_width(const Font &f, const char *s) {
    int n = 0;
    for (; *s; s++) n += *s == ' ' ? f.width[0] * 3 / 8 : f.width[0];
    return n;
  }

  void number(int x0, int x1, int y, int slot, uint32_t c) {
    char s[24], widest[24];
    format_grouped(lroundf(shown), s, sizeof(s));
    format_grouped(lroundf(fmaxf(from, data.rate)), widest, sizeof(widest));
    static const Font *const sizes[] = {&FONT_XL, &FONT_L, &FONT_M, &FONT_S};
    const Font *f = nullptr;
    for (const Font *candidate : sizes) {
      f = candidate;
      if (number_width(*f, widest) <= x1 - x0) break;
    }
    int x = w > h ? x0 : (w - number_width(*f, s)) / 2;
    y += (slot - f->height) / 2;
    for (const char *p = s; *p; p++) {
      if (*p == ' ') {
        x += f->width[0] * 3 / 8;
        continue;
      }
      glyph(*f, *p, x + (f->width[0] - f->width[*p - '0']) / 2, y, c, 0, w);
      x += f->width[0];
    }
  }

  // ---- scene ------------------------------------------------------------
  void stars() {
    uint32_t s = 0x51A7;
    for (int i = 0; i < STARS; i++) {
      s = s * 1664525u + 1013904223u;
      int depth = 1 + (s >> 28) % 3;
      int x = (int)((s >> 8) % 340 + fmodf(time, 10000) * depth * 1.5f + lean_x * depth * 14) % (w + 20) - 10;
      int y = (int)((s >> 17) % 340 + lean_y * depth * 14 + 60) % (h + 20) - 10;
      add(x, y, C_ACCENT, 30 + depth * 34);
    }
  }

  V tilt(float x, float y, float z) {
    float p = -0.30f + lean_y * 0.6f, r = lean_x * 0.45f;
    float y1 = y - z * p, z1 = z + y * p;
    V v = {x - y1 * r, y1 + x * r, z1, 0, 0};
    float k = size * 3.4f / (3.4f + v.z);
    v.sx = cx + (int)(v.x * k);
    v.sy = cy + (int)(v.y * k);
    return v;
  }

  void project_tet() {
    float bob = sinf(time * 1.1f) * 0.05f;
    for (int i = 0; i < 3; i++) {
      float a = spin + i * 2.0944f;
      verts[i] = tilt(cosf(a), -0.62f + bob, sinf(a));
    }
    verts[3] = tilt(0, 1.05f + bob, 0);
  }

  static int facing(const V &a, const V &b, const V &c) {
    return (b.sx - a.sx) * (c.sy - a.sy) - (b.sy - a.sy) * (c.sx - a.sx);
  }

  void edge(const V &a, const V &b, uint32_t c, int k) {
    line(a.sx, a.sy, b.sx, b.sy, c, k);
  }

  void tet_back(bool live) {
    glow(cx, cy, size + 12, live ? 0x24506E : 0x50302C, 90 + (int)(core_flash * 40));
    for (int i = 0; i < 3; i++) {
      edge(verts[i], verts[(i + 1) % 3], live ? C_MUTED : 0x5A3A34, 200);
      edge(verts[i], verts[3], live ? C_MUTED : 0x5A3A34, 200);
    }
  }

  void core(bool live) {
    float beat = 0.75f + 0.25f * sinf(time * 5);
    int k = (int)((live ? 150 + power * 90 : 70) * beat + core_flash * 90);
    int y = cy - size / 6;
    glow(cx, y, 20 + (int)(core_flash * 5), live ? C_RED : C_CORAL, k);
    glow(cx, y, 8, live ? 0xFFD8C8 : C_CORAL, k);
  }

  static V between(const V &a, const V &b, int num, int den) {
    V v = a;
    v.sx += (b.sx - a.sx) * num / den;
    v.sy += (b.sy - a.sy) * num / den;
    return v;
  }

  void tet_front(bool live) {
    uint32_t rim = live ? (party > 0 ? C_BRIGHT : C_ACCENT) : C_CORAL;
    for (int i = 0; i < 3; i++) {
      const V &a = verts[i], &b = verts[(i + 1) % 3], &tip = verts[3];
      if (facing(a, b, tip) >= 0) continue;
      // Faces turned toward the left catch more light.
      float slope = (a.x + b.x) * -0.35f + 0.45f;
      int lit = (int)(256 * fminf(1, fmaxf(0.12f, slope)));
      triangle(a, b, tip, scale(live ? 0x35617F : 0x5A3A34, lit), 150);
      for (int band = 1; band < 5; band++)
        edge(between(a, tip, band, 5), between(b, tip, band, 5), rim, 44);
      // The triangular opening each side of the TET has.
      V m0 = between(between(a, b, 1, 3), tip, 1, 6), m1 = between(between(a, b, 2, 3), tip, 1, 6);
      V m2 = between(between(a, b, 1, 2), tip, 3, 5);
      triangle(m0, m1, m2, C_RED, live ? 60 + (int)(power * 50 + core_flash * 60) : 24);
      edge(m0, m1, rim, 120);
      edge(m1, m2, rim, 120);
      edge(m2, m0, rim, 120);
      edge(a, tip, rim, 256);
      edge(b, tip, rim, 256);
      edge(a, b, rim, 256);
    }
    for (const V &v : verts) glow(v.sx, v.sy, 4, rim, 200);
  }

  void step_particle(P &p, float dt, bool live) {
    if (!p.on) {
      if (!live || data.rate <= 0 || pack_total <= 0 || rnd() > dt * (0.3f + power * 1.6f)) return;
      float pick = rnd() * pack_total;
      p.pack = PACKS - 1;
      for (int i = 0; i < PACKS; i++)
        if ((pick -= data.pack[i]) < 0) { p.pack = i; break; }
      p.r = 1.6f + rnd() * 0.5f;
      p.a = rnd() * 6.2832f;
      p.y = (rnd() - 0.5f) * 1.7f;
      p.speed = 0.7f + rnd() * 0.6f;
      p.on = true;
      p.x1 = INT16_MIN;
    }
    p.r -= dt * p.speed * (0.22f + power * 0.38f);
    p.a += dt * p.speed * (0.5f + power * 1.3f) / (0.25f + p.r * 0.6f);
    if (p.r < 0.12f) {
      p.on = false;
      core_flash = fminf(1, core_flash + 0.3f);
      return;
    }
    V v = tilt(cosf(p.a) * p.r, p.y * fminf(1, p.r) - 0.15f, sinf(p.a) * p.r);
    bool fresh = p.x1 == INT16_MIN;
    p.x0 = fresh ? v.sx : p.x1;
    p.y0 = fresh ? v.sy : p.y1;
    p.x1 = v.sx;
    p.y1 = v.sy;
    p.behind = v.z > 0;
  }

  void particles_pass(bool behind) {
    for (const P &p : particles) {
      if (!p.on || p.behind != behind) continue;
      // Dimmer far out, and near the core where they pile up.
      int k = (int)(256 * fminf(fminf(1, 0.2f + p.r * 0.7f), fmaxf(0.25f, (2.1f - p.r) * 2)) * fminf(1, 0.3f + power));
      if (behind) k = k * 5 / 8;
      // The trail reaches back three frames' worth of travel.
      line(p.x1, p.y1, p.x1 - (p.x1 - p.x0) * 3, p.y1 - (p.y1 - p.y0) * 3, PACK_COLOR[p.pack], k / 3);
      glow(p.x1, p.y1, behind || p.r < 0.6f ? 2 : 3, PACK_COLOR[p.pack], k);
      add(p.x1, p.y1, PACK_COLOR[p.pack], k);
    }
  }

  void shockwave() {
    float age = PARTY_SECONDS - party;
    for (int ring = 0; ring < 3; ring++) {
      float t = age - ring * 0.35f;
      if (t < 0 || t > 1.6f) continue;
      int k = (int)(256 * (1 - t / 1.6f));
      int px0 = 0, py0 = 0;
      for (int i = 0; i <= 40; i++) {
        float a = i * 0.15708f;
        int x = cx + (int)(cosf(a) * t * 190), y = cy + (int)(sinf(a) * t * 60);
        if (i) line(px0, py0, x, y, ring == 1 ? C_CORAL : C_BRIGHT, k);
        px0 = x;
        py0 = y;
      }
    }
    if (age < 0.25f) box(0, 0, w, h, C_BRIGHT, (int)(200 * (1 - age / 0.25f)));
  }

  void panel(int x0, int x1, int y, float dt, bool live) {
    bool blink = fmodf(time, 1) < 0.6f;
    text(party > 0 ? "RESEARCH COMPLETE" : "RESEARCH // ESPM", x0, x1, y, party > 0 ? C_BRIGHT : C_LABEL);
    if (party <= 0 && (live || blink)) box(x1 - 5, y + 4, 5, 5, live || !have ? C_ACCENT : C_CORAL, live && !blink ? 90 : 256);
    y += 18;
    box(x0, y, x1 - x0, 1, C_MUTED, 200);
    y += 4;

    if (have) {
      number(x0, x1, y, 48, !live ? scale(C_CORAL, 190) : data.rate > 0 ? C_BRIGHT : C_LABEL);
    } else {
      text("ACQUIRING SIGNAL", x0, x1, y + 18, blink ? C_ACCENT : C_MUTED);
    }
    y += 53;

    char percent[8] = "";
    if (have && data.tech[0]) snprintf(percent, sizeof(percent), "%d%%", (int)data.progress);
    const char *name = have && !live ? "SIGNAL LOST" : have && !data.tech[0] ? "NO RESEARCH" : data.tech;
    text(percent, x0, x1, y, live ? C_ACCENT : C_MUTED, true);
    text(name, x0, x1 - (percent[0] ? 38 : 0), y, live ? C_LABEL : C_CORAL);
    y += 17;

    int cells = (x1 - x0 + 1) / 4, lit = (int)(cells * data.progress / 100);
    for (int i = 0; i < cells; i++) {
      bool head = live && i == lit && blink;
      box(x0 + i * 4, y, 3, 4, i < lit ? (live ? C_ACCENT : C_CORAL) : head ? C_BRIGHT : C_MUTED, i < lit || head ? 256 : 110);
    }
    y += 10;

    int pitch = (x1 - x0 + 2) / PACKS, rows = 8;
    for (int i = 0; i < PACKS; i++) {
      float want = live && pack_max > 0 ? data.pack[i] / pack_max : 0;
      bar[i] += (want - bar[i]) * fminf(1, dt * 4);
      int full = (int)(bar[i] * rows + 0.5f);
      if (want > 0 && full == 0) full = 1;
      for (int r = 0; r < rows; r++)
        box(x0 + i * pitch, y + (rows - 1 - r) * 3, pitch - 3, 2, r < full ? PACK_COLOR[i] : C_MUTED, r < full ? 215 : 80);
    }
  }
};
