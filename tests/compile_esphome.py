"""Compile the component with a representative ESP8266 configuration."""

from __future__ import annotations

import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPONENTS = (ROOT / "components").as_posix()

CONFIG = f"""\
esphome:
  name: uart-tcp-control-compile

esp8266:
  board: d1_mini

logger:
  baud_rate: 0

wifi:
  ssid: testssid
  password: testpass123

external_components:
  - source:
      type: local
      path: {COMPONENTS}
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
  allowed_ips:
    - 192.168.10.0/24
"""


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="uart-tcp-control-") as root:
        config = Path(root) / "compile.yaml"
        config.write_text(CONFIG, encoding="utf-8")
        subprocess.run(
            [sys.executable, "-m", "esphome", "compile", str(config)],
            cwd=ROOT,
            check=True,
        )


if __name__ == "__main__":
    main()
