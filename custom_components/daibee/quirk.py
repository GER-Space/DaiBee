"""ZHA quirk for DaiBee, the Zigbee bridge for Daikin aircons with an S21 port.

Installed with the DaiBee integration (HACS), which registers this quirk when
Home Assistant starts. Without the integration, it also works as a plain custom
quirk:
  1. configuration.yaml:
         zha:
           custom_quirks_path: /config/custom_zha_quirks/
  2. Copy this file to /config/custom_zha_quirks/daibee.py
  3. Restart Home Assistant. If the new entities do not show up, remove the
     DaiBee device in ZHA and pair it again.
Use one way or the other, not both.

Adds entities for the DaiBee cluster 0xFC00 (firmware: main/zigbee/DaiBeeCluster.h;
attribute ids and values must stay in sync with it). The climate entity from the
standard Thermostat / Fan Control clusters is unchanged.
"""

from __future__ import annotations

import zigpy.types as t
from zigpy.zcl.foundation import ZCLAttributeDef

try:  # zha-quirks with the builder (Home Assistant 2026.x and newer)
    from zha.application import EntityType
    from zha.application.platforms.sensor.device_class import (
        SensorDeviceClass,
        SensorStateClass,
    )
    from zhaquirks.builder import BinarySensorDeviceClass, QuirkBuilder, ReportingConfig
    from zhaquirks.clusters import CustomCluster
except ImportError:  # older Home Assistant: quirks v2 still lives in zigpy
    from zigpy.quirks import CustomCluster
    from zigpy.quirks.v2 import EntityType, QuirkBuilder, ReportingConfig
    from zigpy.quirks.v2.homeassistant.binary_sensor import BinarySensorDeviceClass
    from zigpy.quirks.v2.homeassistant.sensor import SensorDeviceClass, SensorStateClass

try:
    from zigpy.zcl.foundation import BaseAttributeDefs
except ImportError:  # pragma: no cover - very old zigpy
    BaseAttributeDefs = object

DAIBEE_MANUFACTURER = "DaiBee"
DAIBEE_MODEL = "S21"
DAIBEE_MANUFACTURER_CODE = 0x131B
DAIBEE_CLUSTER_ID = 0xFC00

TEMPERATURE_UNKNOWN = -32768  # 0x8000


class FanSpeed(t.enum8):
    """Daikin fan setting."""

    Auto = 0
    Quiet = 1
    Speed_1 = 2
    Speed_2 = 3
    Speed_3 = 4
    Speed_4 = 5
    Speed_5 = 6


class Swing(t.enum8):
    """Louvre swing."""

    Off = 0
    Vertical = 1
    Horizontal = 2
    Both = 3


def _attr(attr_id: int, attr_type: type) -> ZCLAttributeDef:
    """Manufacturer-specific attribute (needed so reports with the code are matched)."""
    try:
        return ZCLAttributeDef(id=attr_id, type=attr_type, manufacturer_code=DAIBEE_MANUFACTURER_CODE)
    except TypeError:  # older zigpy without manufacturer_code
        return ZCLAttributeDef(id=attr_id, type=attr_type, is_manufacturer_specific=True)


class AcMode(t.enum8):
    """Power and operating mode; unlike ZHA's climate entity it includes dry and fan only."""

    Off = 0
    Auto = 1
    Cool = 2
    Heat = 3
    Dry = 4
    Fan_only = 5


class DaiBeeCluster(CustomCluster):
    """DaiBee manufacturer-specific cluster."""

    cluster_id = DAIBEE_CLUSTER_ID
    name = "DaiBee"
    ep_attribute = "daibee"
    manufacturer_id_override = DAIBEE_MANUFACTURER_CODE

    class AttributeDefs(BaseAttributeDefs):
        """Attribute definitions, all with manufacturer code 0x131B."""

        fan_speed = _attr(0x0000, FanSpeed)
        swing = _attr(0x0001, Swing)
        powerful = _attr(0x0002, t.Bool)
        econo = _attr(0x0003, t.Bool)
        ac_mode = _attr(0x0004, AcMode)
        compressor_frequency = _attr(0x0010, t.uint16_t)
        coil_temperature = _attr(0x0011, t.int16s)
        outdoor_temperature = _attr(0x0012, t.int16s)
        aircon_connected = _attr(0x0013, t.Bool)


def _temperature(value: int) -> float | None:
    """0.01 C -> C; the firmware sends 0x8000 while the value is unknown."""
    if value is None or value == TEMPERATURE_UNKNOWN:
        return None
    return value / 100


# Changes are reported at once; the max interval refreshes HA every 5 minutes.
_CONTROL = ReportingConfig(min_interval=0, max_interval=300, reportable_change=1)
_SENSOR = ReportingConfig(min_interval=10, max_interval=300, reportable_change=1)
_TEMPERATURE = ReportingConfig(min_interval=10, max_interval=300, reportable_change=10)

_A = DaiBeeCluster.AttributeDefs

(
    QuirkBuilder(DAIBEE_MANUFACTURER, DAIBEE_MODEL)
    .replaces(DaiBeeCluster)
    .enum(
        _A.ac_mode.name,
        AcMode,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.STANDARD,
        reporting_config=_CONTROL,
        translation_key="daibee_mode",
        fallback_name="Mode",
    )
    .enum(
        _A.fan_speed.name,
        FanSpeed,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.STANDARD,
        reporting_config=_CONTROL,
        translation_key="daibee_fan_speed",
        fallback_name="Fan speed",
    )
    .enum(
        _A.swing.name,
        Swing,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.STANDARD,
        reporting_config=_CONTROL,
        translation_key="daibee_swing",
        fallback_name="Swing",
    )
    .switch(
        _A.powerful.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.STANDARD,
        reporting_config=_CONTROL,
        translation_key="daibee_powerful",
        fallback_name="Powerful",
    )
    .switch(
        _A.econo.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.STANDARD,
        reporting_config=_CONTROL,
        translation_key="daibee_econo",
        fallback_name="Econo",
    )
    .sensor(
        _A.outdoor_temperature.name,
        DAIBEE_CLUSTER_ID,
        device_class=SensorDeviceClass.TEMPERATURE,
        state_class=SensorStateClass.MEASUREMENT,
        unit="°C",
        attribute_converter=_temperature,
        reporting_config=_TEMPERATURE,
        translation_key="daibee_outdoor_temperature",
        fallback_name="Outdoor temperature",
    )
    .sensor(
        _A.coil_temperature.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.DIAGNOSTIC,
        device_class=SensorDeviceClass.TEMPERATURE,
        state_class=SensorStateClass.MEASUREMENT,
        unit="°C",
        attribute_converter=_temperature,
        reporting_config=_TEMPERATURE,
        translation_key="daibee_coil_temperature",
        fallback_name="Coil temperature",
    )
    .sensor(
        _A.compressor_frequency.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.DIAGNOSTIC,
        device_class=SensorDeviceClass.FREQUENCY,
        state_class=SensorStateClass.MEASUREMENT,
        unit="Hz",
        suggested_display_precision=0,
        reporting_config=_SENSOR,
        translation_key="daibee_compressor_frequency",
        fallback_name="Compressor frequency",
    )
    .binary_sensor(
        _A.aircon_connected.name,
        DAIBEE_CLUSTER_ID,
        device_class=BinarySensorDeviceClass.CONNECTIVITY,
        reporting_config=_CONTROL,
        translation_key="daibee_aircon_connected",
        fallback_name="Aircon connected",
    )
    .add_to_registry()
)
