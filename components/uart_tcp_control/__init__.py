"""ESPHome component: UART over TCP with optional runtime framing control."""

from __future__ import annotations

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import network, socket, uart
from esphome.components.const import (
    CONF_ALLOWED_IPS,
    CONF_HOST,
    CONF_RECONNECT_INTERVAL,
    CONF_ROLE,
)
from esphome.const import CONF_ID, CONF_PORT, CONF_TIMEOUT, CONF_UART_ID
from esphome.types import ConfigType

CODEOWNERS = ["@skuza"]
DEPENDENCIES = ["network", "uart"]
AUTO_LOAD = ["socket"]
MULTI_CONF = True

DOMAIN = "uart_tcp_control"

CONF_CONTROL_PORT = "control_port"
CONF_LOG_EVENTS = "log_events"

uart_tcp_control_ns = cg.esphome_ns.namespace("uart_tcp_control")
UartTcpControl = uart_tcp_control_ns.class_(
    "UartTcpControl", cg.Component, uart.UARTDevice
)

BASE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(UartTcpControl),
        cv.Required(CONF_UART_ID): cv.use_id(uart.UARTComponent),
        cv.Required(CONF_PORT): cv.port,
        cv.Optional(CONF_CONTROL_PORT): cv.port,
        cv.Optional(CONF_LOG_EVENTS, default=False): cv.boolean,
        cv.Optional(
            CONF_RECONNECT_INTERVAL, default="5s"
        ): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_TIMEOUT, default="0s"): cv.positive_time_period_milliseconds,
    }
).extend(cv.COMPONENT_SCHEMA)


def _validate_config(config: ConfigType) -> ConfigType:
    role = config[CONF_ROLE]
    control_port = config.get(CONF_CONTROL_PORT)

    if control_port is not None and control_port == config[CONF_PORT]:
        raise cv.Invalid(
            f"{CONF_PORT} and {CONF_CONTROL_PORT} must be different ports",
            [CONF_CONTROL_PORT],
        )
    if role == "client" and control_port is not None:
        raise cv.Invalid(
            f"{CONF_CONTROL_PORT} requires role: server",
            [CONF_CONTROL_PORT],
        )

    # Data server uses one listening socket; data client uses one connection.
    # Control is an additional server listener and connection when present.
    listeners = (1 if role == "server" else 0) + (1 if control_port is not None else 0)
    connections = 1 + (1 if control_port is not None else 0)
    network.require_ipv4(DOMAIN)(config)
    socket.consume_sockets(listeners, DOMAIN, socket.SocketType.TCP_LISTEN)(config)
    socket.consume_sockets(connections, DOMAIN)(config)
    return config


CONFIG_SCHEMA = cv.All(
    cv.typed_schema(
        {
            "client": BASE_SCHEMA.extend({cv.Required(CONF_HOST): socket.ipv4_host}),
            "server": BASE_SCHEMA.extend(
                {cv.Optional(CONF_ALLOWED_IPS): socket.IPV4_ALLOW_SCHEMA}
            ),
        },
        key=CONF_ROLE,
        default_type="client",
        lower=True,
    ),
    _validate_config,
)


def _final_validate(config: ConfigType) -> ConfigType:
    # The remote head owns this UART exclusively; another reader would split
    # the byte stream and race our framing changes.
    uart.claim_exclusive(config, DOMAIN)
    return config


FINAL_VALIDATE_SCHEMA = cv.All(socket.final_validate_idle_timeout, _final_validate)


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)

    # Both data and optional control listeners use the same TCP client/link
    # machinery. Calling require_tcp_listener() also compiles the listener
    # member even for a client-only configuration.
    socket.require_tcp_listener()
    cg.add(var.set_port(config[CONF_PORT]))
    control_port = config.get(CONF_CONTROL_PORT)

    if config[CONF_ROLE] == "server":
        cg.add(var.set_server(True))
        if CONF_ALLOWED_IPS in config:
            socket.add_ipv4_allow(
                var.set_allow_data,
                config[CONF_ALLOWED_IPS],
                f"{config[CONF_ID]}_data",
            )
    else:
        cg.add(var.set_server(False))
        cg.add(var.set_host(config[CONF_HOST]))

    if control_port is not None:
        cg.add(var.set_control_port(control_port))
        cg.add(var.set_control_enabled(True))
        if CONF_ALLOWED_IPS in config:
            socket.add_ipv4_allow(
                var.set_allow_control,
                config[CONF_ALLOWED_IPS],
                f"{config[CONF_ID]}_control",
            )
    else:
        cg.add(var.set_control_enabled(False))

    cg.add(var.set_log_events(config[CONF_LOG_EVENTS]))
    cg.add(var.set_reconnect_interval(config[CONF_RECONNECT_INTERVAL]))
    if (timeout := config[CONF_TIMEOUT]).total_milliseconds > 0:
        cg.add(var.set_idle_timeout(timeout.total_milliseconds))
