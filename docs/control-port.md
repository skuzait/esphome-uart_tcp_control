# Control port protocol

The control port is optional (`control_port` in YAML). It is line-oriented ASCII TCP:

- commands end in `\n` or `\r\n`
- one response per command, ending in `\n`
- responses start with `OK` or `ERR`
- maximum line length: 191 characters

The UART framing from the YAML `uart:` block is the default. It applies until a client sends `SET`. If `control_port` is omitted, no control listener is opened and the YAML framing is fixed.

## Commands

| Command | Response | Description |
|---|---|---|
| `PING` | `OK PONG` | Check that the ESP/control connection is reachable. |
| `SET <baud> <data_bits> <parity> <stop_bits>` | `OK SET baud=... data=... parity=... stop=...` | Apply UART framing. Parity: `N`/`E`/`O` or `NONE`/`EVEN`/`ODD`. Data bits: 5–8. Stop bits: 1–2. |
| `STATUS` or `GET` | `OK baud=... ...` | Current framing, client state, byte counters, last UART RX/TX ages and disconnect counters. |
| `DRAIN` | `OK DRAINED=<count>` | Discard bytes waiting in the UART receive buffer. |
| `FLUSH` | `OK FLUSHED` or `ERR FLUSH_TIMEOUT` | Wait for bytes already sent on the data port to be written to the UART and for the UART TX line to drain. |
| `RESET` | `OK RESET baud=...` | Restore the UART framing from the YAML `uart:` block. |
| `HELP` | `OK COMMANDS=...` | List commands. |

A control client disconnect also restores the YAML default UART framing.

Other errors:

- `ERR USAGE ...` — wrong number of `SET` arguments
- `ERR INVALID_ARGUMENT` / `ERR OUT_OF_RANGE` — bad `SET` value
- `ERR FLUSH_BUSY` — `SET`, `RESET`, or another `FLUSH` while `FLUSH` is waiting
- `ERR UNKNOWN_COMMAND`
- `ERR UART_RECONFIG_UNSUPPORTED` — target has no runtime UART reconfiguration

## Framing switch example

```text
PING                  -> OK PONG
SET 2400 8 N 1        -> OK SET baud=2400 data=8 parity=NONE stop=1
(data port) 512x 0x55
FLUSH                 -> OK FLUSHED
SET 2400 8 E 1        -> OK SET baud=2400 data=8 parity=EVEN stop=1
(data port) request bytes
(data port) response bytes
STATUS                -> OK ...
```

Wait for `OK FLUSHED` before the second `SET`, and wait for `OK SET ...` before sending data in the new framing.

`FLUSH` waits for:

1. bytes already available on the data port to be paced into the UART, and
2. the estimated UART TX line time to finish (plus a short quiet period).

The data and control ports are separate TCP connections. `FLUSH` is a best-effort barrier; the client should wait for its response and not pipeline `SET` behind it. `FLUSH` times out after 10 seconds.

## Status fields

`STATUS` returns one line:

```text
OK baud=2400 data=8 parity=EVEN stop=1 data_client=1 control_client=1
   uart_to_tcp=1248 tcp_to_uart=12 last_uart_rx_age_ms=35
   last_uart_tx_age_ms=1200 data_disconnects=0 control_disconnects=0
```

- `uart_to_tcp`: bytes read from UART and sent to the data client.
- `tcp_to_uart`: bytes received from the data client and written to UART.
- `last_uart_rx_age_ms`: age of the last UART → TCP byte, or `-1`.
- `last_uart_tx_age_ms`: age of the last TCP → UART byte, or `-1`.
- `data_client` / `control_client`: `1` while connected.

## Security

Plain TCP; no authentication or encryption. Use `allowed_ips` and keep both ports on a trusted/isolated network or inside WireGuard.
