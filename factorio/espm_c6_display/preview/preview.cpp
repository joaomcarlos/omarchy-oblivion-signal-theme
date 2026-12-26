// Host check and renderer for scene.h.
//   g++ -O2 -o /tmp/espm-preview preview/preview.cpp
//   /tmp/espm-preview                          run the self-checks
//   /tmp/espm-preview WxH FRAMES MODE LINE     raw RGB565 frames on stdout, 25 fps
// MODE is live, stale, wait or done (a technology finishes one second in).
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#define private public  // the checks look at the particles
#include "../scene.hpp"
#undef private

static int packs_in_view(const Scene &scene) {
  int n = 0;
  for (const Scene::P &p : scene.particles) n += p.on && p.r < 2;
  return n;
}

// Packs scattered by repeated knocks must fall back in.
static void knock_check() {
  static Scene scene;
  std::vector<uint16_t> buffer(320 * 172);
  scene.px = buffer.data();
  Telemetry t;
  assert(parse_telemetry("1673982|50|worker-robots-speed-7|1,1,1,1,1,1,1,1,1,1,1,1", &t));
  scene.receive(t);
  for (int i = 0; i < 250; i++) scene.draw(0.04f, true, 0, 0);
  int before = packs_in_view(scene);
  for (int i = 0; i < 250; i++) {
    if (i % 25 == 0) scene.kick();
    scene.draw(0.04f, true, 0, 0);
  }
  int knocked = packs_in_view(scene);
  for (int i = 0; i < 75; i++) scene.draw(0.04f, true, 0, 0);
  int after = packs_in_view(scene);
  printf("packs in view: %d, after ten knocks %d, three seconds later %d\n", before, knocked, after);
  assert(before > 0 && after >= before / 2);
}

static void self_check() {
  Telemetry t;
  assert(parse_telemetry("471425.7|76.2|worker-robots-speed-7|1,2,3,4,5,6,7,8,9,10,11,12", &t));
  assert(fabsf(t.rate - 471425.7f) < 1 && fabsf(t.progress - 76.2f) < 0.01f);
  assert(!strcmp(t.tech, "WORKER ROBOTS SPEED 7") && t.pack[0] == 1 && t.pack[11] == 12);
  assert(parse_telemetry("12.0", &t) && t.rate == 12 && !t.tech[0]);
  assert(parse_telemetry("0|0||", &t) && !t.tech[0]);
  assert(!parse_telemetry("", &t) && !parse_telemetry("nan|1", &t) && !parse_telemetry("junk", &t));
  char longest[200] = "1|2|";
  memset(longest + 4, 'a', 150);
  assert(parse_telemetry(longest, &t) && strlen(t.tech) == sizeof(t.tech) - 1);

  char s[24];
  format_grouped(1673982, s, sizeof(s));
  assert(!strcmp(s, "1 673 982"));
  format_grouped(0, s, sizeof(s));
  assert(!strcmp(s, "0"));
  format_grouped(999, s, sizeof(s));
  assert(!strcmp(s, "999"));
}

int main(int argc, char **argv) {
  if (argc < 5) {
    self_check();
    knock_check();
    puts("scene checks ok");
    return 0;
  }
  int w = 0, h = 0, frames = atoi(argv[2]);
  sscanf(argv[1], "%dx%d", &w, &h);
  bool wait = !strcmp(argv[3], "wait"), stale = !strcmp(argv[3], "stale"), done = !strcmp(argv[3], "done");
  static Scene scene;
  std::vector<uint16_t> buffer(w * h);
  scene.px = buffer.data();
  scene.resize(w, h);
  Telemetry t;
  if (!parse_telemetry(argv[4], &t)) return 1;
  if (!wait) scene.receive(t);
  // Four unseen seconds first, so the swarm is up to speed.
  for (int i = -100; i < frames; i++) {
    if (i == 25 && done) scene.celebrate();
    bool live = !wait && !(stale && i >= -60);
    scene.draw(0.04f, live, 0.15f * sinf(i * 0.03f), 0);
    if (i >= 0) fwrite(buffer.data(), 2, buffer.size(), stdout);
  }
}
