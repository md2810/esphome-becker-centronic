// Becker-Centronic-Funkprotokoll: Pakete bauen und lesen. Ohne ESPHome-Abhaengigkeit, daher am PC testbar.
//
// Ein Paket = Startbit '1' + 16 Nibbles. Klartext-Nibbles:
//   0-3   verwuerfelter Zaehler S = 0xFFFF + 0x708F * Zaehler (mod 2^16)
//   4-5   Gruppe/Kanal (Wandsender: 0/0)
//   6-7   Befehl und Zusatz (Zusatz 1/2/3 = 3/6/9 s gehalten, 4 = Zwischenposition)
//   8     Paritaeten der vier Vierergruppen
//   9     immer 1
//   10-14 Unit-ID des Senders (20 Bit)
//   15    immer 0
// Danach: + feste Offsets, Nibbles 4-15 XOR S, dann S-Box.
// Geprueft an 74 Paketen einer EC411-III und 3 veroeffentlichten Paketen anderer Becker-Sender. Mehr in docs/PROTOCOL.md.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace centronic {

static const uint8_t CMD_RELEASE = 0x0;
static const uint8_t CMD_STOP = 0x1;
static const uint8_t CMD_UP = 0x2;
static const uint8_t CMD_DOWN = 0x4;
static const uint8_t CMD_PAIR = 0x8;

static const uint8_t SBOX[16] = {0x9, 0x4, 0xB, 0xC, 0x5, 0xF, 0x3, 0x6, 0xA, 0x8, 0x1, 0x0, 0xE, 0x2, 0xD, 0x7};
static const uint8_t OFFSET[16] = {1, 2, 3, 4, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0};
static const uint16_t STEP = 0x708F;
static const uint16_t STEP_INVERSE = 0xAE6F;  // STEP * STEP_INVERSE = 1 (mod 2^16)

struct Frame {
  uint16_t counter{0};
  uint32_t unit{0};
  uint8_t group{0};
  uint8_t channel{0};
  uint8_t cmd{0};
  uint8_t arg{0};
};

static inline uint8_t parity4(const uint8_t *n) {
  uint8_t x = n[0] ^ n[1] ^ n[2] ^ n[3];
  x ^= x >> 2;
  x ^= x >> 1;
  return x & 1;
}

static inline uint8_t parity_nibble(const uint8_t *r) {
  const uint8_t fields[4] = {0, r[9], r[10], r[11]};
  return parity4(r) << 3 | parity4(r + 4) << 2 | parity4(fields) << 1 | parity4(r + 12);
}

// Nutzdaten (64 Bit) ohne Startbit.
static inline uint64_t encode(const Frame &f) {
  const uint16_t s = static_cast<uint16_t>(0xFFFFu + static_cast<uint32_t>(STEP) * f.counter);
  uint8_t r[16];
  for (int i = 0; i < 4; i++)
    r[i] = (s >> (12 - 4 * i)) & 15;
  r[4] = f.group & 15;
  r[5] = f.channel & 15;
  r[6] = f.cmd & 15;
  r[7] = f.arg & 15;
  r[9] = 1;
  for (int i = 0; i < 5; i++)
    r[10 + i] = (f.unit >> (16 - 4 * i)) & 15;
  r[15] = 0;
  r[8] = parity_nibble(r);

  uint64_t out = 0;
  for (int i = 0; i < 16; i++) {
    uint8_t n = (r[i] + OFFSET[i]) & 15;
    if (i >= 4)
      n ^= r[i & 3];
    out = out << 4 | SBOX[n];
  }
  return out;
}

static inline bool decode(uint64_t payload, Frame &f) {
  uint8_t inverse[16];
  for (uint8_t i = 0; i < 16; i++)
    inverse[SBOX[i]] = i;
  uint8_t r[16];
  for (int i = 0; i < 16; i++) {
    uint8_t n = inverse[(payload >> (60 - 4 * i)) & 15];
    if (i >= 4)
      n ^= r[i & 3];
    r[i] = (n - OFFSET[i]) & 15;
  }
  if (r[9] != 1 || r[15] != 0 || r[8] != parity_nibble(r))
    return false;
  const uint16_t s = r[0] << 12 | r[1] << 8 | r[2] << 4 | r[3];
  f.counter = static_cast<uint16_t>(static_cast<uint32_t>(static_cast<uint16_t>(s + 1)) * STEP_INVERSE);
  f.group = r[4];
  f.channel = r[5];
  f.cmd = r[6];
  f.arg = r[7];
  f.unit = 0;
  for (int i = 10; i < 15; i++)
    f.unit = f.unit << 4 | r[i];
  return true;
}

// Haengt Pulse an (+ = HIGH, - = LOW, in us). Halbbit = 416,67 us; der Rundungsfehler summiert sich nicht auf.
class PulseWriter {
 public:
  explicit PulseWriter(std::vector<int32_t> &out) : out_(out) {}

  void half_bits(bool level, int count) {
    this->ticks_ += count;
    const int32_t end = (this->ticks_ * 1250 + 1) / 3;
    this->add_(level, end - this->time_);
    this->time_ = end;
  }
  // Vorspann vor dem ersten Paket, von der echten Fernbedienung abgelesen: Taktsignal, dann HIGH/LOW/HIGH/LOW zu
  // je vier Halbbits. Mit 12 Takten 16,7 ms.
  void preamble(int cycles) {
    for (int i = 0; i < cycles; i++) {
      this->half_bits(true, 1);
      this->half_bits(false, 1);
    }
    for (int i = 0; i < 2; i++) {
      this->half_bits(true, 4);
      this->half_bits(false, 4);
    }
  }
  void frame(uint64_t payload) {
    this->half_bits(true, 4);
    this->bit_(true);
    for (int i = 63; i >= 0; i--)
      this->bit_((payload >> i) & 1);
    this->half_bits(false, 4);
  }

 protected:
  void bit_(bool one) {
    this->half_bits(!one, 1);
    this->half_bits(one, 1);
  }
  void add_(bool level, int32_t us) {
    if (!this->out_.empty() && (this->out_.back() > 0) == level) {
      this->out_.back() += level ? us : -us;
    } else {
      this->out_.push_back(level ? us : -us);
    }
  }
  std::vector<int32_t> &out_;
  int32_t ticks_{0};
  int32_t time_{0};
};

// Findet Pakete in einem laufenden Pulsstrom, der zwischen den Paketen nur Rauschen enthaelt.
class PulseReader {
 public:
  static const int HISTORY = 24;

  // true, sobald ein gueltiges Paket vollstaendig ist.
  bool feed(int32_t pulse, Frame &frame, uint64_t &payload) {
    const int32_t width = std::abs(pulse);
    if (this->merge_next_) {
      this->merge_next_ = false;
      this->pending_ += this->pending_ > 0 ? width : -width;
      return false;
    }
    if (width < 120 && this->pending_ != 0) {  // kurzer Stoerimpuls: mit den Nachbarn verschmelzen
      this->pending_ += this->pending_ > 0 ? width : -width;
      this->merge_next_ = true;
      return false;
    }
    const int32_t ready = this->pending_;
    this->pending_ = pulse;
    return ready != 0 && this->process_(ready, frame, payload);
  }

  void reset() {
    this->pending_ = 0;
    this->merge_next_ = false;
    this->active_ = false;
  }

  // Pulse vor dem Kopf des laufenden Pakets, aeltester zuerst.
  const int32_t *before_frame() const { return this->before_; }

 protected:
  bool process_(int32_t pulse, Frame &frame, uint64_t &payload) {
    const bool level = pulse > 0;
    const int32_t width = std::abs(pulse);
    bool found = false;
    if (this->active_) {
      if (width >= 220 && width <= 1150 && this->chips_ < 131) {
        this->push_(level);
        if (width > 620)
          this->push_(level);
      } else {
        this->active_ = false;
        if (this->chips_ == 129 && !level)  // letztes Bit '0' geht in die Pause ueber
          this->push_(false);
        found = this->chips_ == 130 && this->valid_ && decode(this->payload_, frame);
        payload = this->payload_;
      }
    }
    if (!this->active_ && level && width >= 1400 && width <= 1950) {
      for (int i = 0; i < HISTORY; i++)
        this->before_[i] = this->history_[(this->history_pos_ + i) % HISTORY];
      this->active_ = true;
      this->valid_ = true;
      this->chips_ = 0;
      this->payload_ = 0;
    }
    this->history_[this->history_pos_] = pulse;
    this->history_pos_ = (this->history_pos_ + 1) % HISTORY;
    return found;
  }

  void push_(bool level) {
    if (this->chips_ % 2 == 1) {
      if (level == this->last_chip_)
        this->valid_ = false;
      if (this->chips_ == 1) {
        this->valid_ = this->valid_ && level;  // Startbit
      } else {
        this->payload_ = this->payload_ << 1 | (level ? 1 : 0);
      }
    }
    this->last_chip_ = level;
    this->chips_++;
  }

  int32_t pending_{0};
  bool merge_next_{false};
  bool active_{false};
  bool valid_{false};
  bool last_chip_{false};
  int chips_{0};
  uint64_t payload_{0};
  int32_t history_[HISTORY]{};
  int32_t before_[HISTORY]{};
  int history_pos_{0};
};

}  // namespace centronic
