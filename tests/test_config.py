"""Config schema tests for the uart_tcp_control ESPHome component."""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPONENTS = (ROOT / "components").as_posix()

BASE = f"""\
esphome:
  name: uart-tcp-control-test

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
"""


def run_config(tmp_path: Path, component: str) -> subprocess.CompletedProcess[str]:
    config = tmp_path / "test.yaml"
    config.write_text(BASE + component, encoding="utf-8")
    return subprocess.run(
        [sys.executable, "-m", "esphome", "config", str(config)],
        cwd=ROOT,
        text=True,
        capture_output=True,
        timeout=120,
        check=False,
    )


def test_server_with_control(tmp_path: Path) -> None:
    result = run_config(
        tmp_path,
        """\
  role: server
  port: 8888
  control_port: 8889
  allowed_ips:
    - 192.168.10.0/24
""",
    )
    assert result.returncode == 0, result.stdout + result.stderr


def test_server_without_control(tmp_path: Path) -> None:
    result = run_config(
        tmp_path,
        """\
  role: server
  port: 8888
""",
    )
    assert result.returncode == 0, result.stdout + result.stderr


def test_client(tmp_path: Path) -> None:
    result = run_config(
        tmp_path,
        """\
  role: client
  host: 192.168.10.5
  port: 8899
""",
    )
    assert result.returncode == 0, result.stdout + result.stderr


def test_client_rejects_control_port(tmp_path: Path) -> None:
    result = run_config(
        tmp_path,
        """\
  role: client
  host: 192.168.10.5
  port: 8899
  control_port: 8889
""",
    )
    assert result.returncode != 0
    assert "control_port requires role: server" in result.stdout + result.stderr


def test_log_events_option(tmp_path: Path) -> None:
    result = run_config(
        tmp_path,
        """\
  role: server
  port: 8888
  control_port: 8889
  log_events: true
""",
    )
    assert result.returncode == 0, result.stdout + result.stderr


def test_duplicate_ports_rejected(tmp_path: Path) -> None:
    result = run_config(
        tmp_path,
        """\
  role: server
  port: 8888
  control_port: 8888
""",
    )
    assert result.returncode != 0
    assert "must be different ports" in result.stdout + result.stderr
