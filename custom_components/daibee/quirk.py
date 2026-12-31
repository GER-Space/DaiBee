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
    from zha.application import EntityPlatform, EntityType
    from zha.application.platforms.sensor.device_class import (
        SensorDeviceClass,
        SensorStateClass,
    )
    from zhaquirks.builder import BinarySensorDeviceClass, QuirkBuilder, ReportingConfig
    from zhaquirks.clusters import CustomCluster
except ImportError:  # older Home Assistant: quirks v2 still lives in zigpy
    from zigpy.quirks import CustomCluster
    from zigpy.quirks.v2 import EntityType, QuirkBuilder, ReportingConfig
    from zigpy.quirks.v2.homeassistant import EntityPlatform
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
CPU_LOAD_UNKNOWN = 0xFF
DRY_OUT_MIN_MINUTES = 10  # firmware: kDryOutMinMinutes / kDryOutMaxMinutes (bridge/DryOut.h)
DRY_OUT_MAX_MINUTES = 180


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


class ResetReason(t.enum8):
    """Why the DaiBee board last started."""

    Unknown = 0
    Power_on = 1
    External = 2  # reset pin / RESET button
    Software = 3  # OTA update, factory reset
    Crash = 4
    Watchdog = 5
    Brownout = 6
    Other = 7


def _attr(attr_id: int, attr_type: type) -> ZCLAttributeDef:
    """Manufacturer-specific attribute (needed so reports with the code are matched)."""
    try:
        return ZCLAttributeDef(id=attr_id, type=attr_type, manufacturer_code=DAIBEE_MANUFACTURER_CODE)
    except TypeError:  # older zigpy without manufacturer_code
        return ZCLAttributeDef(id=attr_id, type=attr_type, is_manufacturer_specific=True)


class SelfCleanStatus(t.enum8):
    """What the self clean program is doing."""

    Idle = 0
    Cooling = 1
    Drying = 2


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
        free_heap = _attr(0x0020, t.uint32_t)
        min_free_heap = _attr(0x0021, t.uint32_t)
        cpu_load = _attr(0x0022, t.uint8_t)
        uptime = _attr(0x0023, t.uint32_t)
        reset_reason = _attr(0x0024, ResetReason)
        run_hours = _attr(0x0030, t.uint32_t)
        compressor_hours = _attr(0x0031, t.uint32_t)
        dry_out_enabled = _attr(0x0040, t.Bool)
        dry_out_minutes = _attr(0x0041, t.uint16_t)
        dry_out_active = _attr(0x0042, t.Bool)
        smart_dry_out = _attr(0x0043, t.Bool)
        self_clean = _attr(0x0044, t.Bool)
        self_clean_status = _attr(0x0045, SelfCleanStatus)


def _temperature(value: int) -> float | None:
    """0.01 C -> C; the firmware sends 0x8000 while the value is unknown."""
    if value is None or value == TEMPERATURE_UNKNOWN:
        return None
    return value / 100


def _cpu_load(value: int) -> int | None:
    """Percent; the firmware sends 0xFF when it cannot measure the load."""
    if value is None or value == CPU_LOAD_UNKNOWN:
        return None
    return value


# Changes are reported at once; the max interval refreshes HA every 5 minutes.
_CONTROL = ReportingConfig(min_interval=0, max_interval=300, reportable_change=1)
_SENSOR = ReportingConfig(min_interval=10, max_interval=300, reportable_change=1)
_TEMPERATURE = ReportingConfig(min_interval=10, max_interval=300, reportable_change=10)
# Board health: sampled once a minute on the device, reported at most once a minute.
_HEAP = ReportingConfig(min_interval=60, max_interval=3600, reportable_change=1024)
_CPU = ReportingConfig(min_interval=60, max_interval=3600, reportable_change=2)
_UPTIME = ReportingConfig(min_interval=60, max_interval=3600, reportable_change=3600)
_HOURS = ReportingConfig(min_interval=60, max_interval=3600, reportable_change=1)
_RESET = ReportingConfig(min_interval=0, max_interval=3600, reportable_change=1)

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
    # Dry-out after cooling: after cool/dry (or auto while cooling) the board runs the fan
    # at low speed for the set time, then switches off and restores the settings.
    .switch(
        _A.dry_out_enabled.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.CONFIG,
        reporting_config=_CONTROL,
        translation_key="daibee_dry_out",
        fallback_name="Dry-out after cooling",
    )
    .number(
        _A.dry_out_minutes.name,
        DAIBEE_CLUSTER_ID,
        min_value=DRY_OUT_MIN_MINUTES,
        max_value=DRY_OUT_MAX_MINUTES,
        step=1,
        unit="min",
        mode="box",
        entity_type=EntityType.CONFIG,
        reporting_config=_CONTROL,
        translation_key="daibee_dry_out_time",
        fallback_name="Dry-out time",
    )
    .binary_sensor(
        _A.dry_out_active.name,
        DAIBEE_CLUSTER_ID,
        device_class=BinarySensorDeviceClass.RUNNING,
        entity_type=EntityType.STANDARD,
        reporting_config=_CONTROL,
        translation_key="daibee_dry_out_active",
        fallback_name="Dry-out active",
    )
    # Smart dry-out: end when the coil has stayed within 1 C of the room for 10 min (at least
    # 15 min of drying); "Dry-out time" is then the maximum. Also used by the self clean.
    .switch(
        _A.smart_dry_out.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.CONFIG,
        reporting_config=_CONTROL,
        translation_key="daibee_smart_dry_out",
        fallback_name="Smart dry-out",
    )
    # Self clean: cool at 18 C with low fan for 60 min, dry with the fan, switch off and
    # restore the settings. On = start, off = stop; any other change cancels it.
    .switch(
        _A.self_clean.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.STANDARD,
        reporting_config=_CONTROL,
        translation_key="daibee_self_clean",
        fallback_name="Self clean",
    )
    .enum(
        _A.self_clean_status.name,
        SelfCleanStatus,
        DAIBEE_CLUSTER_ID,
        entity_platform=EntityPlatform.SENSOR,
        entity_type=EntityType.STANDARD,
        reporting_config=_CONTROL,
        translation_key="daibee_self_clean_status",
        fallback_name="Self clean status",
    )
    # Running hours, kept on the board across restarts. For a filter cleaning reminder:
    # automate on "Running hours" and press "Reset running hours" after cleaning.
    .sensor(
        _A.run_hours.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.STANDARD,
        device_class=SensorDeviceClass.DURATION,
        state_class=SensorStateClass.TOTAL_INCREASING,
        unit="h",
        reporting_config=_HOURS,
        translation_key="daibee_run_hours",
        fallback_name="Running hours",
    )
    .sensor(
        _A.compressor_hours.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.DIAGNOSTIC,
        device_class=SensorDeviceClass.DURATION,
        state_class=SensorStateClass.TOTAL_INCREASING,
        unit="h",
        reporting_config=_HOURS,
        translation_key="daibee_compressor_hours",
        fallback_name="Compressor hours",
    )
    .write_attr_button(
        _A.run_hours.name,
        0,
        DAIBEE_CLUSTER_ID,
        unique_id_suffix="reset_run_hours",
        translation_key="daibee_reset_run_hours",
        fallback_name="Reset running hours",
    )
    .write_attr_button(
        _A.compressor_hours.name,
        0,
        DAIBEE_CLUSTER_ID,
        unique_id_suffix="reset_compressor_hours",
        translation_key="daibee_reset_compressor_hours",
        fallback_name="Reset compressor hours",
    )
    .sensor(
        _A.free_heap.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.DIAGNOSTIC,
        device_class=SensorDeviceClass.DATA_SIZE,
        state_class=SensorStateClass.MEASUREMENT,
        unit="B",
        reporting_config=_HEAP,
        translation_key="daibee_free_heap",
        fallback_name="Free memory",
    )
    .sensor(
        _A.min_free_heap.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.DIAGNOSTIC,
        device_class=SensorDeviceClass.DATA_SIZE,
        state_class=SensorStateClass.MEASUREMENT,
        unit="B",
        reporting_config=_HEAP,
        translation_key="daibee_min_free_heap",
        fallback_name="Lowest free memory",
    )
    .sensor(
        _A.cpu_load.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.DIAGNOSTIC,
        state_class=SensorStateClass.MEASUREMENT,
        unit="%",
        attribute_converter=_cpu_load,
        reporting_config=_CPU,
        translation_key="daibee_cpu_load",
        fallback_name="CPU load",
    )
    .sensor(
        _A.uptime.name,
        DAIBEE_CLUSTER_ID,
        entity_type=EntityType.DIAGNOSTIC,
        device_class=SensorDeviceClass.DURATION,
        state_class=SensorStateClass.TOTAL_INCREASING,
        unit="s",
        reporting_config=_UPTIME,
        translation_key="daibee_uptime",
        fallback_name="Uptime",
    )
    .enum(
        _A.reset_reason.name,
        ResetReason,
        DAIBEE_CLUSTER_ID,
        entity_platform=EntityPlatform.SENSOR,
        entity_type=EntityType.DIAGNOSTIC,
        reporting_config=_RESET,
        translation_key="daibee_reset_reason",
        fallback_name="Last restart reason",
    )
    .add_to_registry()
)
