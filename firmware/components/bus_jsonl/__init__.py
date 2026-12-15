import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components import uart
from esphome.const import CONF_ID, CONF_UART_ID
from esphome.core import CORE

CODEOWNERS = ["@nebulous"]
DEPENDENCIES = ["uart", "infinitesp"]

CONF_INFINITESP_ID = "infinitesp_id"

bus_jsonl_ns = cg.esphome_ns.namespace("bus_jsonl")
BusJsonlComponent = bus_jsonl_ns.class_("BusJsonlComponent", cg.Component, uart.UARTDevice)

CONFIG_SCHEMA = cv.Schema({
    cv.GenerateID(): cv.declare_id(BusJsonlComponent),
    cv.Required(CONF_INFINITESP_ID): cv.use_id("infinitesp::InfinitESPComponent"),
}).extend(cv.COMPONENT_SCHEMA).extend(uart.UART_DEVICE_SCHEMA)


def _final_validate(config):
    """R6 (upstream #60): bus_jsonl must not share the RS-485 bus UART.

    A bus_jsonl tap on the bus UART would write JSON lines onto the live
    bus (garbling hub traffic) and its loop() would read and discard bus
    RX bytes the hub needs. Fail at validation time, before any flash.

    This runs as FINAL_VALIDATE_SCHEMA because the check spans domains:
    the bus UART id lives in the infinitesp: block(s), and CORE.config is
    only populated after per-domain validation. The full validated config
    is read through esphome.final_validate.full_config (the same hook
    cdc_acm_uart/bridge uses for its exclusive-UART check). Every
    infinitesp hub is checked, not just this tap's infinitesp_id: sharing
    the UART with any hub's bus is equally fatal.
    """
    blocks = config if isinstance(config, list) else [config]
    full_config = fv.full_config.get()
    hubs = full_config.get("infinitesp") or []
    if not isinstance(hubs, list):
        hubs = [hubs]
    for block in blocks:
        own_uart = str(block.get(CONF_UART_ID, ""))
        if not own_uart:
            continue
        for hub in hubs:
            if not isinstance(hub, dict):
                continue
            hub_uart = hub.get(CONF_UART_ID)
            if hub_uart is not None and str(hub_uart) == own_uart:
                raise cv.Invalid(
                    f"bus_jsonl uart_id '{own_uart}' is the RS-485 bus UART "
                    f"(infinitesp hub '{hub.get(CONF_ID, '?')}'); the JSONL tap "
                    "would transmit JSON lines onto the bus and discard bus RX "
                    "bytes. Point bus_jsonl at a separate UART (e.g. a "
                    "uart_tcp_server stream) instead.",
                    [CONF_UART_ID],
                )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    parent = await cg.get_variable(config[CONF_INFINITESP_ID])
    cg.add(parent.set_bus_jsonl(var))
    # R6 second layer (upstream #60): hand the tap the hub's bus UART
    # pointer so setup() can refuse to run on it if validation was ever
    # bypassed (hand-edited generated code). The config-time
    # FINAL_VALIDATE_SCHEMA above is the primary guard and normally makes
    # this unreachable; the pointer comparison is what makes the tap inert
    # instead of destructive when it is reached.
    cg.add(var.set_bus_uart(parent.get_bus_uart()))
    # Timestamps come from whatever time platform the config declares (there
    # is never a choice to make; first one wins if several are listed).
    # ESPHome has no "global clock" lookup, so read the validated `time:`
    # section for its generated id. The epoch provider stays a lambda in
    # main.cpp, which has the time header whenever a time platform is
    # configured (issue #26 staging rule); with no time platform no lambda
    # is generated and lines fall back to boot-relative ms.
    time_platforms = CORE.config.get("time", [])
    if time_platforms:
        time_id = time_platforms[0][CONF_ID]
        await cg.get_variable(time_id)  # config-time existence check
        cg.add(
            var.set_epoch_provider(
                cg.RawExpression(
                    f"[]() -> time_t {{ auto t = id({time_id.id}).now(); "
                    f"return t.is_valid() ? t.timestamp : (time_t) 0; }}"
                )
            )
        )
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)
