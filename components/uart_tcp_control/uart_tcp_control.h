#pragma once

#include "esphome/core/defines.h"
#include "esphome/core/component.h"
#include "esphome/components/uart/uart.h"
#include "esphome/components/socket/tcp_client_link.h"

#ifdef USE_SOCKET_TCP_LISTENER
#include "esphome/components/socket/tcp_listener.h"
#endif

#include <cstdint>
#include <cstdio>

namespace esphome::uart_tcp_control {

/// Exposes a hardware UART through two TCP listeners:
///  - one raw byte stream for meter traffic
///  - one line-oriented control channel for runtime UART framing changes
class UartTcpControl : public Component, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void set_port(uint16_t port) { this->data_link_.set_port(port); }
  void set_host(const char *host) { this->data_link_.set_host(host); }
  void set_server(bool server) { this->data_server_ = server; }
  void set_control_port(uint16_t port) { this->control_link_.set_port(port); }
  void set_control_enabled(bool enabled) { this->control_enabled_ = enabled; }
  void set_log_events(bool enabled) { this->log_events_ = enabled; }
  void set_reconnect_interval(uint32_t ms) {
    this->data_link_.set_reconnect_interval(ms);
    this->control_link_.set_reconnect_interval(ms);
  }
  void set_idle_timeout(uint32_t ms) {
    this->data_link_.set_idle_timeout(ms);
    this->control_link_.set_idle_timeout(ms);
  }

#ifdef USE_SOCKET_IPV4_ALLOW
  void set_allow_data(const socket::Ipv4AllowEntry *entries, size_t count) {
    this->data_listener_.set_allow(entries, count);
  }
  void set_allow_control(const socket::Ipv4AllowEntry *entries, size_t count) {
    this->control_listener_.set_allow(entries, count);
  }
#endif

 protected:
  void sync_data_link_();
  void sync_control_link_();
  void read_data_from_socket_();
  void relay_uart_to_data_();
  void read_control_from_socket_();
  void handle_control_byte_(uint8_t byte);
  void handle_control_line_(char *line);
  void send_control_(const char *text);
  void send_control_f_(const char *fmt, ...);
  void reset_control_buffer_();
  void service_flush_();
  void restore_defaults_();

  socket::TcpClientLink data_link_;
  socket::TcpListener data_listener_;
  socket::TcpClientLink control_link_;
  socket::TcpListener control_listener_;

  bool data_server_{false};
  bool data_was_up_{false};
  bool control_was_up_{false};
  bool control_enabled_{false};
  bool log_events_{false};

  char control_buf_[192]{};
  size_t control_buf_len_{0};

  uint32_t baud_rate_{0};
  uint8_t data_bits_{8};
  uint8_t stop_bits_{1};
  uint8_t parity_{0};  // uart::UARTParityOptions
  uint32_t default_baud_rate_{0};
  uint8_t default_data_bits_{8};
  uint8_t default_stop_bits_{1};
  uint8_t default_parity_{0};  // uart::UARTParityOptions

  uint32_t uart_to_tcp_bytes_{0};
  uint32_t tcp_to_uart_bytes_{0};
  uint32_t data_disconnects_{0};
  uint32_t control_disconnects_{0};

  uint32_t last_uart_write_ms_{0};
  uint32_t last_uart_rx_ms_{0};
  uint32_t last_uart_tx_ms_{0};
  uint32_t tx_done_ms_{0};
  uint32_t last_data_activity_ms_{0};
  uint32_t flush_request_ms_{0};
  bool have_uart_rx_{false};
  bool have_uart_tx_{false};
  bool flush_pending_{false};
};

}  // namespace esphome::uart_tcp_control
