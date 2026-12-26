# uart_tcp_control

ESPHome external component: **`uart_tcp` with an optional control port** for serial devices that need runtime baud/parity changes. Built for meter interfaces that wake in **8N1** and exchange data in **8E1**, but useful for any UART that switches framing. It exposes:

- a **raw data TCP port** for the actual UART byte stream, and
- an optional **line-oriented control TCP port** for runtime baud/parity changes, draining, and link/UART status.

The `uart:` block in the YAML defines the default/minimum framing. If you omit
`control_port`, the component is a plain raw UART-over-TCP bridge with fixed
YAML framing. If you configure `control_port`, clients *may* connect and use
the control commands; they are not required to — the YAML framing stays active
until a client sends `SET`.

This is intentionally close to ESPHome's built-in `uart_tcp` component: **the normal data port works the same as `uart_tcp`**, and the **control port is optional** and bolted on top. If `control_port` is omitted, the component behaves as a fixed-framing raw UART-over-TCP bridge; if it is configured, clients may change framing at runtime and wait for an explicit acknowledgement before continuing.

## Install

```yaml
external_components:
  - source: github://skuzait/esphome-uart_tcp_control@main
    components: [uart_tcp_control]
```

## Configuration

```yaml
external_components:
  - source:
      type: local
      path: components
    components: [uart_tcp_control]

uart:
  id: meter_uart
  tx_pin: GPIO1
  rx_pin: GPIO3
  baud_rate: 2400
  data_bits: 8
  parity: EVEN
  stop_bits: 1

uart_tcp_control:
  uart_id: meter_uart
  role: server
  port: 8888
  control_port: 8889
  log_events: true        # optional; true logs connects/disconnects and framing changes
  allowed_ips:
    - 192.168.10.0/24
```

When using the ESP8266 UART0 pins (`GPIO1`/`GPIO3`), disable serial logging so log output does not collide with meter traffic:

```yaml
logger:
  baud_rate: 0
```

Options:

| Option | Required | Default | Description |
|---|---:|---|---|
| `uart_id` | yes | — | UART bus to expose. The component claims exclusive use of it. |
| `role` | no | `client` | `client` or `server`, matching `uart_tcp`. The control port requires `server`. |
| `host` | client only | — | IPv4 address or hostname to connect to in client mode. |
| `port` | yes | — | TCP port to listen on (server) or connect to (client). |
| `control_port` | no | disabled | Optional server-only TCP listener for the line protocol. Must differ from `port`. |
| `allowed_ips` | no | all | Server-only IPv4 allow list applied to the enabled listeners. |
| `log_events` | no | `false` | Log data/control client connects and disconnects and each `SET`/`RESET` framing change at INFO. Warnings and errors are always logged. |
| `reconnect_interval` | no | `5s` | Backoff between listener/client reconnect attempts. |
| `timeout` | no | `0s` | Optional idle timeout for the TCP links (`0s` disables). |

`allowed_ips` should normally be restricted to the controller address.

Minimal raw-only configuration (fixed YAML framing, no control listener):

```yaml
uart_tcp_control:
  uart_id: meter_uart
  role: server
  port: 8888
```

Client mode is also supported, matching `uart_tcp` (no control port):

```yaml
uart_tcp_control:
  uart_id: meter_uart
  role: client
  host: 192.168.10.5
  port: 8899
```

## Data port

The data port is a raw byte stream:

- TCP client → UART: written directly to the UART.
- UART → TCP client: queued and sent unchanged.
- One data client at a time.
- On a new data connection, buffered stale UART bytes are discarded.

No framing is added or removed on this port.

## Control port

Available only when `control_port` is configured. One line per command, terminated by LF or CRLF. Responses are LF-terminated and start with `OK` or `ERR`. If no control client connects, the UART keeps the framing from the `uart:` block.

| Command | Response | Meaning |
|---|---|---|
| `PING` | `OK PONG` | ESP is reachable over the network. |
| `SET <baud> <data_bits> <parity> <stop_bits>` | `OK SET baud=... data=... parity=... stop=...` | Apply UART framing at runtime. `parity` is `N`, `E`, `O`, `NONE`, `EVEN`, or `ODD`. The acknowledgement is sent only after the UART settings have been applied. |
| `STATUS` or `GET` | `OK baud=... data=... parity=... stop=... data_client=... control_client=... uart_to_tcp=... tcp_to_uart=... last_uart_rx_age_ms=... last_uart_tx_age_ms=... data_disconnects=... control_disconnects=...` | Current framing and link/UART counters. Age values are `-1` until the first byte in that direction. |
| `DRAIN` | `OK DRAINED=<count>` | Discard bytes currently waiting in the UART receive buffer. |
| `FLUSH` | `OK FLUSHED` or `ERR FLUSH_TIMEOUT` | Wait until queued data-port bytes and the UART TX line are drained before acknowledging. |
| `RESET` | `OK RESET baud=...` | Restore the UART framing from the YAML `uart:` block. Also restored when the control client disconnects. |
| `HELP` | `OK COMMANDS=...` | Command list. |

Example framing sequence for an optical M-Bus meter:

```text
(PING -> OK PONG)                      # verify the head/network is alive
(SET 2400 8 N 1 -> OK SET ...)         # 8N1 wake phase
(write 0x55 * 512 on data port)        # wake the meter
(FLUSH -> OK FLUSHED)                  # wait for wake burst to leave UART
(SET 2400 8 E 1 -> OK SET ...)         # switch to 8E1 data phase
(write request bytes on data port)
(read response bytes from data port)
(STATUS -> check last_uart_rx_age_ms / counters)
```

Wait for `OK FLUSHED` after the wake burst and for `OK SET ...` before sending bytes in the new framing. See [`docs/control-port.md`](docs/control-port.md) for the complete command reference.

`SET` requires an ESPHome target with runtime UART reconfiguration (`ESP8266`, `ESP32`, or `Zephyr`). On targets without it, the command returns `ERR UART_RECONFIG_UNSUPPORTED`.

If `control_port` is omitted, no control listener or control client socket is opened; sockets are consumed only for the data connection. This is useful for simple fixed-format UART devices and saves RAM/sockets on ESP8266.

## Status and troubleshooting

- `PING` fails or the control connection cannot be established: the ESP/head is unreachable over WiFi/TCP.
- `PING` succeeds, data port connects, but `last_uart_rx_age_ms` remains `-1` or grows after a request: the meter or optical/UART side is not answering.
- `last_uart_tx_age_ms` remains `-1` after sending request bytes: the request bytes never reached the UART; check the data connection/client.
- Data-client disconnect count increases: the TCP client or network dropped the connection.

The component logs data/control connects and disconnects, UART framing changes, and control-buffer overflow through ESPHome's logger. Set `log_events: true` to enable the routine connection and framing-change INFO logs; they are off by default to avoid filling logs when a client reconnects or changes framing frequently. Warnings/errors remain enabled.

## Python client

A separate stdlib-only Python client library is maintained at
[skuzait/uart_tcp_control](https://github.com/skuzait/uart_tcp_control).
It connects to the data and optional control ports, implements the full
control protocol, and is packaged for PyPI as `uart-tcp-control`.

## License

MIT
