// Verbindet das Centronic-Protokoll mit ESPHome: senden ueber remote_transmitter + CC1101 (GDO0),
// mithoeren ueber GDO2, Zaehler stromausfallsicher speichern, Rollladen-Zustand mitfuehren.
#pragma once
#include <cinttypes>
#include <deque>
#include <string>
#include <vector>
#include "driver/gpio.h"
#include "soc/gpio_struct.h"
#include "esphome/components/cc1101/cc1101.h"
#include "esphome/components/remote_transmitter/remote_transmitter.h"
#include "esphome/components/template/cover/template_cover.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "centronic_codec.h"

namespace centronic {

using esphome::cover::CoverOperation;

static const char *const TAG = "centronic";
static const int RX_PIN = 27;  // CC1101 GDO2

static const uint32_t RING_SIZE = 4096;
static volatile int16_t ring[RING_SIZE];
static volatile uint32_t ring_head = 0;
static volatile uint32_t last_edge_us = 0;

static void IRAM_ATTR on_edge(void *) {
  const uint32_t now = esphome::micros();
  uint32_t width = now - last_edge_us;
  last_edge_us = now;
  if (width > 32000)
    width = 32000;
  const bool level = (GPIO.in >> RX_PIN) & 1;  // Pegel nach der Flanke, der Puls davor war das Gegenteil
  ring[ring_head % RING_SIZE] = level ? -static_cast<int16_t>(width) : static_cast<int16_t>(width);
  ring_head = ring_head + 1;
}

static const char *command_name(uint8_t cmd) {
  switch (cmd) {
    case CMD_RELEASE: return "losgelassen";
    case CMD_STOP: return "STOPP";
    case CMD_UP: return "AUF";
    case CMD_DOWN: return "AB";
    case CMD_PAIR: return "Einlernen";
    default: return "unbekannt";
  }
}

class Hub {
 public:
  // Von der YAML gesetzte Einstellungen.
  bool tx_enabled{false};
  bool use_remote_copy{false};
  bool invert{false};
  int press_repeats{3};
  int release_repeats{2};
  int preamble_cycles{12};
  float travel_s{30};

  void setup(esphome::cc1101::CC1101Component *radio, esphome::remote_transmitter::RemoteTransmitterComponent *tx,
             esphome::template_::TemplateCover *cover, uint32_t remote_unit) {
    this->radio_ = radio;
    this->tx_ = tx;
    this->cover_ = cover;
    this->remote_unit_ = remote_unit;

    this->pref_ = esphome::global_preferences->make_preference<State>(esphome::fnv1_hash("centronic_state_v1"));
    if (!this->pref_.load(&this->state_)) {
      this->state_.own_unit = this->unit_from_mac_();
      this->state_.own_counter = 1;
      this->save_();
    }

    gpio_set_direction(static_cast<gpio_num_t>(RX_PIN), GPIO_MODE_INPUT);
    gpio_set_intr_type(static_cast<gpio_num_t>(RX_PIN), GPIO_INTR_ANYEDGE);
    gpio_install_isr_service(ESP_INTR_FLAG_IRAM);  // schlaegt harmlos fehl, wenn schon vorhanden
    gpio_isr_handler_add(static_cast<gpio_num_t>(RX_PIN), on_edge, nullptr);
    this->radio_->begin_rx();
    this->ready_ = true;
    ESP_LOGI(TAG, "Eigene Unit-ID %05" PRIX32 ", Zaehler %u; Fernbedienung %05" PRIX32 ", Zaehler %u",
             this->state_.own_unit, this->state_.own_counter, this->remote_unit_, this->state_.remote_counter);
  }

  uint16_t own_counter() const { return this->state_.own_counter; }
  uint16_t remote_counter() const { return this->state_.remote_counter; }
  std::string own_unit() const { return unit_text_(this->state_.own_unit); }
  const std::string &last_tx() const { return this->last_tx_; }
  const std::string &last_rx() const { return this->last_rx_; }
  bool receiving() const { return this->receiving_; }

  void set_own_counter(uint16_t value) {
    this->state_.own_counter = value;
    this->save_();
  }
  void set_remote_counter(uint16_t value) {
    this->state_.remote_counter = value;
    this->save_();
  }
  bool set_own_unit(const std::string &text) {
    char *end = nullptr;
    const unsigned long value = strtoul(text.c_str(), &end, 16);
    if (text.size() != 5 || *end != '\0' || value == 0 || value == this->remote_unit_) {
      ESP_LOGW(TAG, "Unit-ID '%s' ungueltig: genau 5 Hex-Ziffern, nicht 00000 und nicht die Fernbedienung",
               text.c_str());
      return false;
    }
    this->state_.own_unit = value;
    this->save_();
    return true;
  }

  // Normaler Tastendruck. Ein neuer Befehl ersetzt, was noch wartet, damit STOPP sofort wirkt.
  void press(uint8_t cmd) {
    if (!this->allowed_(command_name(cmd)))
      return;
    this->queue_.clear();
    this->queue_.push_back({{{cmd, 0, this->press_repeats}, {CMD_RELEASE, 0, this->release_repeats}}, 0});
  }

  // Anlernen als weiterer Sender: zweimal "Einlerntaste 3 s gehalten". Bewusst nie laenger, denn ein
  // 10-s-Druck wuerde den Mastersender ueberschreiben.
  void pair() {
    if (!this->allowed_("Anlernen"))
      return;
    if (this->use_remote_copy) {
      this->last_tx_ = "Anlernen geht nur als eigener Sender";
      ESP_LOGW(TAG, "%s", this->last_tx_.c_str());
      return;
    }
    this->queue_.clear();
    for (int i = 0; i < 2; i++)
      this->queue_.push_back({{{CMD_PAIR, 1, this->press_repeats}, {CMD_RELEASE, 0, this->release_repeats}}, 2000});
  }

  // Dreimal derselbe Befehl mit fortlaufendem Zaehler: danach uebernimmt der Empfaenger den neuen Zaehlerstand.
  void resync() {
    if (!this->allowed_("Synchronisieren"))
      return;
    this->queue_.clear();
    for (int i = 0; i < 3; i++)
      this->queue_.push_back({{{CMD_STOP, 0, this->press_repeats}}, 300});
    this->queue_.push_back({{{CMD_RELEASE, 0, this->release_repeats}}, 0});
  }

  void loop() {
    if (!this->ready_)
      return;
    const uint32_t now = esphome::millis();
    if (this->sending_) {
      this->ring_tail_ = ring_head;
    } else {
      this->receive_(now);
      if (!this->queue_.empty() && static_cast<int32_t>(now - this->next_tx_ms_) >= 0)
        this->transmit_();
    }
    this->update_cover_(now);
  }

  // Aus on_complete des remote_transmitter.
  void on_tx_complete() {
    this->radio_->begin_rx();
    this->sending_ = false;
    this->ring_tail_ = ring_head;
    this->reader_.reset();
    this->rx_check_ms_ = esphome::millis();
    this->rx_check_head_ = ring_head;
    this->next_tx_ms_ = esphome::millis() + this->pause_ms_;
  }

 protected:
  struct State {
    uint32_t own_unit;
    uint16_t own_counter;
    uint16_t remote_counter;
  };
  struct Code {
    uint8_t cmd;
    uint8_t arg;
    int repeats;
  };
  struct Burst {
    std::vector<Code> codes;
    uint32_t pause_ms;
  };

  static std::string unit_text_(uint32_t unit) {
    char text[6];
    snprintf(text, sizeof(text), "%05" PRIX32, unit & 0xFFFFF);
    return text;
  }

  uint32_t unit_from_mac_() const {
    uint8_t mac[6];
    esphome::get_mac_address_raw(mac);
    uint32_t hash = 2166136261u;
    for (uint8_t b : mac)
      hash = (hash ^ b) * 16777619u;
    uint32_t unit = (hash ^ hash >> 20) & 0xFFFFF;
    while (unit == 0 || unit == 0xFFFFF || unit == this->remote_unit_)
      unit = (unit + 1) & 0xFFFFF;
    return unit;
  }

  // Sofort in den Flash: ein verlorener Zaehlerstand wuerde schon benutzte Codes wiederholen.
  void save_() {
    if (!this->pref_.save(&this->state_) || !this->pref_.sync())
      ESP_LOGE(TAG, "Zaehlerstand konnte nicht gespeichert werden");
  }

  bool allowed_(const char *what) {
    const char *reason = nullptr;
    if (!this->tx_enabled) {
      reason = "Senden ist gesperrt";
    } else if (!this->ready_ || this->radio_->is_failed()) {
      reason = "Funkmodul nicht bereit";
    } else if (this->use_remote_copy && this->remote_unit_ == 0) {
      reason = "remote_unit ist nicht eingetragen";
    }
    if (reason == nullptr)
      return true;
    this->last_tx_ = std::string(what) + ": nicht gesendet, " + reason;
    ESP_LOGW(TAG, "%s", this->last_tx_.c_str());
    return false;
  }

  void transmit_() {
    const Burst burst = this->queue_.front();
    this->queue_.pop_front();
    this->pause_ms_ = burst.pause_ms;

    const uint32_t unit = this->use_remote_copy ? this->remote_unit_ : this->state_.own_unit;
    uint16_t &counter = this->use_remote_copy ? this->state_.remote_counter : this->state_.own_counter;

    std::vector<int32_t> pulses;
    pulses.reserve(900);
    PulseWriter writer(pulses);
    writer.preamble(this->preamble_cycles);
    std::string text;
    for (const Code &code : burst.codes) {
      if (code.repeats <= 0)
        continue;
      Frame frame;
      frame.counter = counter++;
      frame.unit = unit;
      frame.cmd = code.cmd;
      frame.arg = code.arg;
      const uint64_t payload = encode(frame);
      for (int i = 0; i < code.repeats; i++)
        writer.frame(payload);
      char part[64];
      snprintf(part, sizeof(part), "%s%s (Zaehler %u, x%d)", text.empty() ? "" : ", ", command_name(code.cmd),
               frame.counter, code.repeats);
      text += part;
      if (code.cmd != CMD_RELEASE)
        this->track_(code.cmd);
    }
    if (pulses.empty())
      return;
    this->save_();  // vor dem Senden, damit kein Code zweimal verwendet wird
    if (this->invert) {
      for (int32_t &p : pulses)
        p = -p;
    }
    this->last_tx_ = text;
    ESP_LOGI(TAG, "Sende als %05" PRIX32 ": %s", unit, text.c_str());
    this->sending_ = true;
    auto call = this->tx_->transmit();
    call.get_data()->set_data(pulses);
    call.perform();
  }

  void receive_(uint32_t now) {
    const uint32_t head = ring_head;
    if (head - this->ring_tail_ > RING_SIZE) {
      this->ring_tail_ = head;
      this->reader_.reset();
    }
    while (this->ring_tail_ != head) {
      const int32_t pulse = ring[this->ring_tail_ % RING_SIZE];
      this->ring_tail_++;
      if (this->after_count_ >= 0 && this->after_count_ < AFTER_SIZE)
        this->after_[this->after_count_++] = pulse;
      Frame frame;
      uint64_t payload;
      if (this->reader_.feed(pulse, frame, payload)) {
        this->on_frame_(frame, payload, now);
        this->after_count_ = 0;
      }
    }
    if (this->after_count_ == AFTER_SIZE && now - this->last_frame_ms_ > 200) {
      this->log_pulses_("nach dem letzten Paket", this->after_, AFTER_SIZE);
      this->after_count_ = -1;
    }

    // Ohne Signal liefert der CC1101 staendig Rauschflanken. Bleiben sie aus, haengt der Empfaenger.
    if (now - this->rx_check_ms_ >= 2000) {
      const uint32_t edges = head - this->rx_check_head_;
      this->rx_check_ms_ = now;
      this->rx_check_head_ = head;
      this->receiving_ = edges >= 100;
      ESP_LOGV(TAG, "Empfang: %" PRIu32 " Flanken in 2 s", edges);
      const bool refresh = now - this->last_rx_restart_ms_ > 300000 && now - this->last_frame_ms_ > 5000;
      if (!this->receiving_ || refresh) {
        if (!this->receiving_)
          ESP_LOGW(TAG, "Empfaenger liefert nichts mehr, starte ihn neu");
        this->last_rx_restart_ms_ = now;
        this->radio_->begin_rx();
      }
    }
  }

  void on_frame_(const Frame &frame, uint64_t payload, uint32_t now) {
    const bool new_burst = now - this->last_frame_ms_ > 1000;
    const bool repeat = !new_burst && payload == this->last_payload_;
    this->last_frame_ms_ = now;
    this->last_payload_ = payload;
    if (repeat)
      return;
    if (new_burst)
      this->log_pulses_("vor dem ersten Paket", this->reader_.before_frame(), PulseReader::HISTORY);

    char text[96];
    snprintf(text, sizeof(text), "%05" PRIX32 ": %s%s (Zaehler %u)", frame.unit, command_name(frame.cmd),
             frame.arg == 4 ? " doppelt" : frame.arg ? " lang" : "", frame.counter);
    ESP_LOGI(TAG, "Empfangen %s, Kanal %u/%u, Zusatz %u", text, frame.group, frame.channel, frame.arg);
    if (frame.cmd != CMD_RELEASE)
      this->last_rx_ = text;
    if (frame.unit != this->remote_unit_)
      return;
    this->state_.remote_counter = frame.counter + 1;
    if (frame.cmd == CMD_RELEASE) {
      this->save_();
    } else {
      this->track_(frame.cmd);
    }
  }

  void log_pulses_(const char *what, const int32_t *pulses, int count) {
    std::string text;
    char part[12];
    for (int i = 0; i < count; i++) {
      snprintf(part, sizeof(part), "%" PRId32 " ", pulses[i]);
      text += part;
    }
    ESP_LOGV(TAG, "Pulse %s: %s", what, text.c_str());
  }

  // Der Rollladen meldet nichts zurueck: Position aus Befehl und Fahrzeit schaetzen.
  void track_(uint8_t cmd) {
    if (cmd != CMD_UP && cmd != CMD_DOWN && cmd != CMD_STOP)
      return;
    this->advance_(esphome::millis());
    this->cover_->current_operation = cmd == CMD_UP     ? esphome::cover::COVER_OPERATION_OPENING
                                      : cmd == CMD_DOWN ? esphome::cover::COVER_OPERATION_CLOSING
                                                        : esphome::cover::COVER_OPERATION_IDLE;
    this->cover_->publish_state();
  }

  void advance_(uint32_t now) {
    const float delta = (now - this->moved_ms_) / 1000.0f / (this->travel_s > 1 ? this->travel_s : 1);
    this->moved_ms_ = now;
    if (this->cover_->current_operation == esphome::cover::COVER_OPERATION_OPENING)
      this->cover_->position = esphome::clamp(this->cover_->position + delta, 0.0f, 1.0f);
    if (this->cover_->current_operation == esphome::cover::COVER_OPERATION_CLOSING)
      this->cover_->position = esphome::clamp(this->cover_->position - delta, 0.0f, 1.0f);
  }

  void update_cover_(uint32_t now) {
    this->advance_(now);
    const auto op = this->cover_->current_operation;
    if ((op == esphome::cover::COVER_OPERATION_OPENING && this->cover_->position >= 1.0f) ||
        (op == esphome::cover::COVER_OPERATION_CLOSING && this->cover_->position <= 0.0f)) {
      this->cover_->current_operation = esphome::cover::COVER_OPERATION_IDLE;
      this->cover_->publish_state();
    }
  }

  static const int AFTER_SIZE = 16;

  esphome::cc1101::CC1101Component *radio_{nullptr};
  esphome::remote_transmitter::RemoteTransmitterComponent *tx_{nullptr};
  esphome::template_::TemplateCover *cover_{nullptr};
  esphome::ESPPreferenceObject pref_;
  State state_{};
  uint32_t remote_unit_{0};
  bool ready_{false};

  std::deque<Burst> queue_;
  bool sending_{false};
  uint32_t pause_ms_{0};
  uint32_t next_tx_ms_{0};
  std::string last_tx_;

  PulseReader reader_;
  uint32_t ring_tail_{0};
  uint32_t last_frame_ms_{0};
  uint64_t last_payload_{0};
  std::string last_rx_;
  int32_t after_[AFTER_SIZE]{};
  int after_count_{-1};
  bool receiving_{false};
  uint32_t rx_check_ms_{0};
  uint32_t rx_check_head_{0};
  uint32_t last_rx_restart_ms_{0};

  uint32_t moved_ms_{0};
};

static Hub hub;

}  // namespace centronic
