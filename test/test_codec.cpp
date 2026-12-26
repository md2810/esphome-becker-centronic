// Bauen und starten: g++ -std=c++17 -Wall -Wextra -I. test/test_codec.cpp -o test_codec && ./test_codec
#include <algorithm>
#include <cstdio>
#include <random>
#include <set>
#include <string>
#include "centronic_codec.h"
using namespace centronic;

static int failures = 0;
static void check(bool ok, const char *what) {
  if (!ok) {
    failures++;
    printf("FEHLER: %s\n", what);
  }
}

// 65 Bit linksbuendig in Hex -> 64 Nutzbits ohne Startbit
static uint64_t payload_from_hex(const std::string &hex) {
  uint64_t v = 0;
  for (int i = 1; i < 65; i++)
    v = v << 1 | ((std::stoi(hex.substr(i / 4, 1), nullptr, 16) >> (3 - i % 4)) & 1);
  return v;
}

// Veroeffentlichte Pakete anderer Sender, Quellen in docs/PROTOCOL.md
static void test_known_packets() {
  Frame f;
  const uint64_t down = payload_from_hex("CA5E62DB2542C1DB8");
  check(decode(down, f), "1737C lesen");
  check(f.counter == 0 && f.unit == 0x1737C && f.group == 1 && f.channel == 1 && f.cmd == CMD_DOWN && f.arg == 0,
        "1737C Inhalt");
  check(encode(f) == down, "1737C bauen");
  const uint64_t up = payload_from_hex("CA5E62AB5D0716BB8");
  check(decode(up, f) && f.counter == 0 && f.unit == 0xFFFFF && f.cmd == CMD_UP, "FFFFF Inhalt");
  check(encode(f) == up, "FFFFF bauen");
}

static void test_all_counters() {
  std::set<uint64_t> codes;
  Frame in, out;
  in.unit = 0x12345;
  in.cmd = CMD_UP;
  for (uint32_t c = 0; c < 65536; c++) {
    in.counter = c;
    const uint64_t payload = encode(in);
    codes.insert(payload);
    check(decode(payload, out) && out.counter == c && out.unit == in.unit && out.cmd == in.cmd && out.arg == 0,
          "Rundlauf");
  }
  check(codes.size() == 65536, "Codes eindeutig");
}

static void test_transmission() {
  Frame press, release;
  press.unit = release.unit = 0xABCDE;
  press.cmd = CMD_DOWN;
  release.counter = 1;
  std::vector<int32_t> out;
  PulseWriter w(out);
  w.preamble(12);
  for (int i = 0; i < 3; i++)
    w.frame(encode(press));
  for (int i = 0; i < 2; i++)
    w.frame(encode(release));
  int32_t total = 0;
  for (size_t i = 0; i < out.size(); i++) {
    total += std::abs(out[i]);
    check(i == 0 || (out[i] > 0) != (out[i - 1] > 0), "Pegel wechselt mit jedem Puls");
  }
  printf("Tastendruck: %.1f ms (Original: 304-305 ms)\n", total / 1000.0);
  check(total > 303500 && total < 305500, "Gesamtdauer wie Original");
}

// Sendepulse mit Jitter zwischen Rauschen: alle Pakete finden, nichts erfinden
static void test_receiver() {
  std::mt19937 rng(1);
  std::uniform_int_distribution<int> noise(5, 900), jitter(-30, 30);
  int found = 0, wrong = 0, ghosts = 0;
  Frame f;
  uint64_t payload;
  for (int n = 0; n < 2000; n++) {
    Frame a;
    a.counter = rng();
    a.unit = 0xABCDE;
    a.cmd = CMD_DOWN;
    const uint64_t code = encode(a);
    std::vector<int32_t> out;
    PulseWriter w(out);
    w.preamble(12);
    for (int i = 0; i < 5; i++)
      w.frame(code);
    PulseReader reader;
    for (int i = 0; i < 300; i++)
      reader.feed(i % 2 ? noise(rng) : -noise(rng), f, payload);
    auto feed = [&](int32_t pulse) {
      if (reader.feed(pulse, f, payload)) {
        found++;
        wrong += payload != code;
      }
    };
    for (int32_t pulse : out)
      feed(pulse + jitter(rng));
    for (int i = 0; i < 300; i++)
      feed(i % 2 ? -noise(rng) : noise(rng));
  }
  PulseReader reader;
  for (int i = 0; i < 20000000; i++)
    ghosts += reader.feed(i % 2 ? noise(rng) * 2 : -noise(rng) * 2, f, payload);
  printf("Empfang: %d von 10000 Paketen, %d falsch, %d Geisterpakete im Rauschen\n", found, wrong, ghosts);
  check(found == 10000 && wrong == 0 && ghosts == 0, "Empfang");
}

int main() {
  test_known_packets();
  test_all_counters();
  test_transmission();
  test_receiver();
  if (failures)
    printf("%d FEHLER\n", failures);
  else
    printf("Alle Tests bestanden\n");
  return failures != 0;
}
