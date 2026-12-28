import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor, text_sensor
from esphome.const import (
    CONF_ID,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_BYTES,
)

AUTO_LOAD = ["sensor", "text_sensor"]
DEPENDENCIES = ["esp32"]

CONF_USABLE_FREE = "usable_free"
CONF_USABLE_MINIMUM = "usable_minimum"
CONF_USABLE_LARGEST_BLOCK = "usable_largest_block"
CONF_FAILED_ALLOCATION = "failed_allocation"

heap_watch_ns = cg.esphome_ns.namespace("heap_watch")
HeapWatch = heap_watch_ns.class_("HeapWatch", cg.PollingComponent)

BYTES_SENSOR = sensor.sensor_schema(
    unit_of_measurement=UNIT_BYTES,
    accuracy_decimals=0,
    state_class=STATE_CLASS_MEASUREMENT,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)

CONFIG_SCHEMA = cv.Schema({
    cv.GenerateID(): cv.declare_id(HeapWatch),
    cv.Optional(CONF_USABLE_FREE): BYTES_SENSOR,
    cv.Optional(CONF_USABLE_MINIMUM): BYTES_SENSOR,
    cv.Optional(CONF_USABLE_LARGEST_BLOCK): BYTES_SENSOR,
    cv.Optional(CONF_FAILED_ALLOCATION): text_sensor.text_sensor_schema(
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    ),
}).extend(cv.polling_component_schema("15s"))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    for key, setter in (
        (CONF_USABLE_FREE, var.set_free_sensor),
        (CONF_USABLE_MINIMUM, var.set_minimum_sensor),
        (CONF_USABLE_LARGEST_BLOCK, var.set_largest_block_sensor),
    ):
        if key in config:
            cg.add(setter(await sensor.new_sensor(config[key])))
    if CONF_FAILED_ALLOCATION in config:
        sens = await text_sensor.new_text_sensor(config[CONF_FAILED_ALLOCATION])
        cg.add(var.set_failed_allocation_sensor(sens))
