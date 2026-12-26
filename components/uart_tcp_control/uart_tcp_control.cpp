#include "uart_tcp_control.h"

#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>
#include <cstdarg>
#include <cstdlib>
#include <cstring>

namespace esphome::uart_tcp_control {

static const char *const TAG = "uart_tcp_control";

static constexpr uint32_t FLUSH_QUIET_MS = 100;
static constexpr uint32_t FLUSH_TIMEOUT_MS = 10000;

static bool equals_ci(const char *a, const char *b) {
  while (*a != '\0' && *b != '\0') {
    char ca = *a++;
    char cb = *b++;
    if (ca >= 'A' && ca <= 'Z')
      ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z')
      cb = static_cast<char>(cb - 'A' + 'a');
    if (ca != cb)
      return false;
  }
  return *a == '\0' && *b == '\0';
}

static bool parse_uint(const char *text, uint32_t *value) {
  if (text == nullptr || *text == '\0')
    return false;
  char *end = nullptr;
  unsigned long parsed = strtoul(text, &end, 10);
  if (end == text || *end != '\0' || parsed > 0xFFFFFFFFUL)
    return false;
  *value = static_cast<uint32_t>(parsed);
  return true;
}

static bool parse_parity(const char *text, uart::UARTParityOptions *parity) {
  if (equals_ci(text, "N") || equals_ci(text, "NONE")) {
    *parity = uart::UART_CONFIG_PARITY_NONE;
    return true;
  }
  if (equals_ci(text, "E") || equals_ci(text, "EVEN")) {
    *parity = uart::UART_CONFIG_PARITY_EVEN;
    return true;
  }
  if (equals_ci(text, "O") || equals_ci(text, "ODD")) {
    *parity = uart::UART_CONFIG_PARITY_ODD;
    return true;
  }
  return false;
}

static const char *parity_name(uart::UARTParityOptions parity) {
  switch (parity) {
    case uart::UART_CONFIG_PARITY_EVEN:
      return "EVEN";
    case uart::UART_CONFIG_PARITY_ODD:
      return "ODD";
    case uart::UART_CONFIG_PARITY_NONE:
    default:
      return "NONE";
  }
}

static const char *parity_short_name(uart::UARTParityOptions parity) {
  switch (parity) {
    case uart::UART_CONFIG_PARITY_EVEN:
      return "E";
    case uart::UART_CONFIG_PARITY_ODD:
      return "O";
    case uart::UART_CONFIG_PARITY_NONE:
    default:
      return "N";
  }
}

void UartTcpControl::setup() {
  this->data_link_.begin(TAG);
  if (this->data_server_) {
    this->data_listener_.begin(TAG);
  }
  if (this->control_enabled_) {
    this->control_link_.begin(TAG);
    this->control_listener_.begin(TAG);
  }

  if (this->parent_ != nullptr) {
    this->baud_rate_ = this->parent_->get_baud_rate();
    this->data_bits_ = this->parent_->get_data_bits();
    this->stop_bits_ = this->parent_->get_stop_bits();
    this->parity_ = static_cast<uint8_t>(this->parent_->get_parity());
    this->default_baud_rate_ = this->baud_rate_;
    this->default_data_bits_ = this->data_bits_;
    this->default_stop_bits_ = this->stop_bits_;
    this->default_parity_ = this->parity_;
  }
}

void UartTcpControl::dump_config() {
  ESP_LOGCONFIG(TAG, "UART TCP Control:");
  if (this->data_server_) {
    ESP_LOGCONFIG(TAG, "  Data: server port %u", this->data_link_.port());
  } else {
    ESP_LOGCONFIG(TAG, "  Data: client %s:%u", this->data_link_.host(),
                  this->data_link_.port());
  }
  if (this->control_enabled_) {
    ESP_LOGCONFIG(TAG, "  Control port: %u", this->control_link_.port());
  } else {
    ESP_LOGCONFIG(TAG, "  Control port: disabled (fixed YAML UART framing)");
  }
  ESP_LOGCONFIG(TAG, "  Reconnect interval: %" PRIu32 " ms", this->data_link_.reconnect_interval());
  ESP_LOGCONFIG(TAG, "  Idle timeout: %" PRIu32 " ms", this->data_link_.idle_timeout());
  ESP_LOGCONFIG(TAG, "  Event logging: %s", this->log_events_ ? "enabled" : "disabled");
  ESP_LOGCONFIG(TAG, "  UART: %" PRIu32 " %u%s%u", this->baud_rate_, this->data_bits_,
                parity_short_name(static_cast<uart::UARTParityOptions>(this->parity_)),
                this->stop_bits_);
#ifdef USE_SOCKET_TCP_LISTENER
  if (this->data_server_) {
    this->data_listener_.dump_config();
  }
  if (this->control_enabled_) {
    this->control_listener_.dump_config();
  }
#endif
}

void UartTcpControl::on_shutdown() {
#ifdef USE_SOCKET_TCP_LISTENER
  if (this->data_server_) {
    this->data_listener_.close();
  }
  if (this->control_enabled_) {
    this->control_listener_.close();
  }
#endif
  this->data_link_.close();
  if (this->control_enabled_) {
    this->control_link_.close();
  }
}

void UartTcpControl::sync_data_link_() {
  const bool up = this->data_link_.connected();
  this->data_was_up_ = up;
  if (up) {
    this->discard_available();
    if (this->log_events_)
      ESP_LOGI(TAG, "Data client connected");
  } else {
    this->data_disconnects_++;
    if (this->log_events_)
      ESP_LOGI(TAG, "Data client disconnected");
  }
}

void UartTcpControl::sync_control_link_() {
  const bool was_up = this->control_was_up_;
  const bool up = this->control_link_.connected();
  this->control_was_up_ = up;
  this->reset_control_buffer_();
  if (!up) {
    this->flush_pending_ = false;
    if (was_up) {
      this->restore_defaults_();
    }
  }
  if (up) {
    if (this->log_events_)
      ESP_LOGI(TAG, "Control client connected");
  } else {
    this->control_disconnects_++;
    if (this->log_events_)
      ESP_LOGI(TAG, "Control client disconnected");
  }
}

void UartTcpControl::reset_control_buffer_() {
  this->control_buf_len_ = 0;
  this->control_buf_[0] = '\0';
}

void UartTcpControl::restore_defaults_() {
#ifdef USE_UART_LOAD_SETTINGS
  if (this->parent_ == nullptr)
    return;
  this->parent_->set_baud_rate(this->default_baud_rate_);
  this->parent_->set_data_bits(this->default_data_bits_);
  this->parent_->set_parity(static_cast<uart::UARTParityOptions>(this->default_parity_));
  this->parent_->set_stop_bits(this->default_stop_bits_);
  this->parent_->load_settings(false);

  this->baud_rate_ = this->default_baud_rate_;
  this->data_bits_ = this->default_data_bits_;
  this->stop_bits_ = this->default_stop_bits_;
  this->parity_ = this->default_parity_;
  if (this->log_events_)
    ESP_LOGI(TAG, "UART restored to YAML defaults");
#endif
}

void UartTcpControl::service_flush_() {
  if (!this->flush_pending_ || !this->control_enabled_)
    return;

  const uint32_t now = App.get_loop_component_start_time();
  if (now - this->flush_request_ms_ >= FLUSH_TIMEOUT_MS) {
    this->flush_pending_ = false;
    this->send_control_("ERR FLUSH_TIMEOUT\n");
    return;
  }

  const bool data_ready = this->data_link_.connected() && this->data_link_.ready();
  const bool tx_done = static_cast<int32_t>(now - this->tx_done_ms_) >= 0;
  const bool quiet =
      static_cast<int32_t>(now - this->last_data_activity_ms_) >= static_cast<int32_t>(FLUSH_QUIET_MS);
  if (!data_ready && tx_done && quiet) {
    this->flush_pending_ = false;
    this->send_control_("OK FLUSHED\n");
  }
}

void UartTcpControl::read_data_from_socket_() {
  if (this->parent_ == nullptr || !this->data_link_.ready())
    return;

  const size_t room = this->parent_->paced_write_room(this->last_uart_write_ms_);
  if (room == 0) {
    this->data_link_.note_io();
    return;
  }

  uint8_t buf[128];
  const size_t want = std::min(room, sizeof(buf));
  const ssize_t count = this->data_link_.read(buf, want);
  if (count <= 0)
    return;

  const auto now = App.get_loop_component_start_time();
  this->parent_->write_array(buf, static_cast<size_t>(count));
  this->last_uart_write_ms_ = now;
  this->last_uart_tx_ms_ = now;
  this->have_uart_tx_ = true;
  this->tcp_to_uart_bytes_ += static_cast<uint32_t>(count);
  this->last_data_activity_ms_ = now;
  const uint32_t bits_per_char = 1u + this->data_bits_ +
                                 (this->parity_ != 0 ? 1u : 0u) + this->stop_bits_;
  const uint32_t baud = std::max<uint32_t>(this->baud_rate_, 1u);
  const uint64_t total_us =
      (static_cast<uint64_t>(count) * bits_per_char * 1000000ULL) / baud;
  const uint32_t wire_ms = static_cast<uint32_t>((total_us + 999ULL) / 1000ULL);
  if (static_cast<int32_t>(now - this->tx_done_ms_) > 0) {
    this->tx_done_ms_ = now;
  }
  this->tx_done_ms_ += wire_ms;
}

void UartTcpControl::relay_uart_to_data_() {
  if (this->parent_ == nullptr || !this->data_link_.connected())
    return;

  const size_t available = this->parent_->available();
  const size_t room = this->data_link_.tx_free();
  if (available == 0 || room == 0) {
    if (available != 0)
      this->data_link_.note_io();
    return;
  }

  const size_t want = std::min(available, room);
  if (this->parent_->read_array(this->data_link_.tx_tail(), want)) {
    this->data_link_.tx_commit(want);
    const auto now = App.get_loop_component_start_time();
    this->last_uart_rx_ms_ = now;
    this->have_uart_rx_ = true;
    this->uart_to_tcp_bytes_ += static_cast<uint32_t>(want);
  }
}

void UartTcpControl::read_control_from_socket_() {
  if (!this->control_link_.ready())
    return;

  uint8_t buf[64];
  while (this->control_link_.ready()) {
    const ssize_t count = this->control_link_.read(buf, sizeof(buf));
    if (count <= 0)
      break;
    for (ssize_t i = 0; i < count; i++) {
      this->handle_control_byte_(buf[static_cast<size_t>(i)]);
    }
  }
}

void UartTcpControl::handle_control_byte_(uint8_t byte) {
  if (byte == '\r')
    return;

  if (byte == '\n') {
    this->control_buf_[this->control_buf_len_] = '\0';
    this->handle_control_line_(this->control_buf_);
    this->reset_control_buffer_();
    return;
  }

  if (this->control_buf_len_ + 1 >= sizeof(this->control_buf_)) {
    this->reset_control_buffer_();
    this->send_control_("ERR LINE_TOO_LONG\n");
    return;
  }

  this->control_buf_[this->control_buf_len_++] = static_cast<char>(byte);
}

void UartTcpControl::handle_control_line_(char *line) {
  char *argv[8];
  size_t argc = 0;
  char *p = line;

  while (*p != '\0' && argc < 8) {
    while (*p == ' ' || *p == '\t')
      p++;
    if (*p == '\0')
      break;
    argv[argc++] = p;
    while (*p != '\0' && *p != ' ' && *p != '\t')
      p++;
    if (*p != '\0')
      *p++ = '\0';
  }

  if (argc == 0)
    return;

  if (equals_ci(argv[0], "PING")) {
    this->send_control_("OK PONG\n");
    return;
  }

  if (equals_ci(argv[0], "HELP")) {
    this->send_control_("OK COMMANDS=PING,SET,STATUS,GET,DRAIN,FLUSH,RESET,HELP\n");
    return;
  }

  if (equals_ci(argv[0], "STATUS") || equals_ci(argv[0], "GET")) {
    const uint32_t now = App.get_loop_component_start_time();
    const int64_t rx_age = this->have_uart_rx_
                               ? static_cast<int64_t>(now - this->last_uart_rx_ms_)
                               : -1;
    const int64_t tx_age = this->have_uart_tx_
                               ? static_cast<int64_t>(now - this->last_uart_tx_ms_)
                               : -1;
    this->send_control_f_(
        "OK baud=%" PRIu32 " data=%u parity=%s stop=%u data_client=%u "
        "control_client=%u uart_to_tcp=%" PRIu32 " tcp_to_uart=%" PRIu32
        " last_uart_rx_age_ms=%" PRId64 " last_uart_tx_age_ms=%" PRId64
        " data_disconnects=%" PRIu32 " control_disconnects=%" PRIu32 "\n",
        this->baud_rate_, this->data_bits_,
        parity_name(static_cast<uart::UARTParityOptions>(this->parity_)),
        this->stop_bits_, this->data_link_.connected() ? 1u : 0u,
        this->control_link_.connected() ? 1u : 0u, this->uart_to_tcp_bytes_,
        this->tcp_to_uart_bytes_, rx_age, tx_age, this->data_disconnects_,
        this->control_disconnects_);
    return;
  }

  if (equals_ci(argv[0], "DRAIN")) {
    if (this->parent_ == nullptr) {
      this->send_control_("ERR NO_UART\n");
      return;
    }
    const size_t count = this->available();
    this->discard_available();
    this->send_control_f_("OK DRAINED=%u\n", static_cast<unsigned>(count));
    return;
  }

  if (equals_ci(argv[0], "FLUSH")) {
    if (this->flush_pending_) {
      this->send_control_("ERR FLUSH_BUSY\n");
      return;
    }
    const uint32_t now = App.get_loop_component_start_time();
    this->flush_pending_ = true;
    this->flush_request_ms_ = now;
    this->last_data_activity_ms_ = now;
    return;
  }

  if (equals_ci(argv[0], "RESET")) {
    if (this->flush_pending_) {
      this->send_control_("ERR FLUSH_BUSY\n");
      return;
    }
#ifdef USE_UART_LOAD_SETTINGS
    this->restore_defaults_();
    this->send_control_f_("OK RESET baud=%" PRIu32 " data=%u parity=%s stop=%u\n",
                          this->default_baud_rate_, this->default_data_bits_,
                          parity_name(static_cast<uart::UARTParityOptions>(this->default_parity_)),
                          this->default_stop_bits_);
#else
    this->send_control_("ERR UART_RECONFIG_UNSUPPORTED\n");
#endif
    return;
  }

  if (equals_ci(argv[0], "SET")) {
    if (this->flush_pending_) {
      this->send_control_("ERR FLUSH_BUSY\n");
      return;
    }
    if (argc != 5) {
      this->send_control_("ERR USAGE SET <baud> <data_bits> <parity N|E|O> <stop_bits>\n");
      return;
    }
    if (this->parent_ == nullptr) {
      this->send_control_("ERR NO_UART\n");
      return;
    }

    uint32_t baud = 0;
    uint32_t bits = 0;
    uint32_t stop = 0;
    uart::UARTParityOptions parity;
    if (!parse_uint(argv[1], &baud) || !parse_uint(argv[2], &bits) ||
        !parse_uint(argv[4], &stop) || !parse_parity(argv[3], &parity)) {
      this->send_control_("ERR INVALID_ARGUMENT\n");
      return;
    }
    if (baud < 1 || baud > 4000000 || bits < 5 || bits > 8 || stop < 1 || stop > 2) {
      this->send_control_("ERR OUT_OF_RANGE\n");
      return;
    }

#ifdef USE_UART_LOAD_SETTINGS
    this->parent_->set_baud_rate(baud);
    this->parent_->set_data_bits(static_cast<uint8_t>(bits));
    this->parent_->set_parity(parity);
    this->parent_->set_stop_bits(static_cast<uint8_t>(stop));
    this->parent_->load_settings(false);

    this->baud_rate_ = baud;
    this->data_bits_ = static_cast<uint8_t>(bits);
    this->parity_ = static_cast<uint8_t>(parity);
    this->stop_bits_ = static_cast<uint8_t>(stop);
    if (this->log_events_)
      ESP_LOGI(TAG, "UART reconfigured: %" PRIu32 " %u%s%u", baud, bits,
               parity_short_name(parity), stop);
    this->send_control_f_("OK SET baud=%" PRIu32 " data=%u parity=%s stop=%u\n",
                          baud, bits, parity_name(parity), stop);
#else
    this->send_control_("ERR UART_RECONFIG_UNSUPPORTED\n");
#endif
    return;
  }

  this->send_control_("ERR UNKNOWN_COMMAND\n");
}

void UartTcpControl::send_control_(const char *text) {
  if (text == nullptr || !this->control_link_.connected())
    return;
  const size_t len = strlen(text);
  if (len > this->control_link_.tx_free()) {
    ESP_LOGW(TAG, "Control TX buffer full; dropping response");
    return;
  }
  this->control_link_.queue(reinterpret_cast<const uint8_t *>(text), len);
}

void UartTcpControl::send_control_f_(const char *fmt, ...) {
  char buf[256];
  va_list args;
  va_start(args, fmt);
  const int written = vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  if (written < 0)
    return;
  if (static_cast<size_t>(written) >= sizeof(buf)) {
    buf[sizeof(buf) - 1] = '\0';
  }
  this->send_control_(buf);
}

void UartTcpControl::loop() {
#ifdef USE_SOCKET_TCP_LISTENER
  if (this->data_server_) {
    this->data_listener_.poll(this->data_link_, !this->data_was_up_);
  } else {
    this->data_link_.poll();
  }
  if (this->control_enabled_) {
    this->control_listener_.poll(this->control_link_, !this->control_was_up_);
  }
#endif

  if (this->data_link_.connected() != this->data_was_up_) {
    this->sync_data_link_();
  }
  if (this->control_enabled_ &&
      this->control_link_.connected() != this->control_was_up_) {
    this->sync_control_link_();
  }

  if (this->data_was_up_) {
    this->read_data_from_socket_();
    this->relay_uart_to_data_();
    this->data_link_.flush_tx();
    this->data_link_.check_idle();
  }

  if (this->control_enabled_ && this->control_was_up_) {
    this->read_control_from_socket_();
    this->service_flush_();
    this->control_link_.flush_tx();
    this->control_link_.check_idle();
  }
}

}  // namespace esphome::uart_tcp_control
