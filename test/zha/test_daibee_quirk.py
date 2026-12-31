"""Tests for custom_components/daibee/quirk.py against the installed zigpy / zha / zha-quirks.

The quirk is loaded the way Home Assistant loads custom quirks
(zhaquirks.setup(custom_quirks_path)), applied to a device with DaiBee's
signature, and its entities are built with ZHA's quirks v2 discovery. Frames
are checked byte by byte against what the firmware implements
(main/zigbee/DaiBeeCluster.h).

Run: test/run_quirk_tests.sh
"""

from __future__ import annotations

import os
import shutil
import tempfile
from unittest.mock import MagicMock, patch

import pytest
import zigpy.device
import zigpy.types as t
from zigpy.profiles import zha as zha_profile
from zigpy.zcl import foundation

import zhaquirks

QUIRK_FILE = os.path.join(os.path.dirname(__file__), "..", "..", "custom_components", "daibee", "quirk.py")
MANUF_CODE = 0x131B
CLUSTER_ID = 0xFC00

# ZCL data types
ENUM8, BOOL, UINT8, UINT16, UINT32, INT16 = 0x30, 0x10, 0x20, 0x21, 0x23, 0x29

# DaiBee signature: what the firmware's endpoint 1 announces.
IN_CLUSTERS = (0x0000, 0x0003, 0x0201, 0x0202, CLUSTER_ID)
OUT_CLUSTERS = (0x0019,)


class Quirks:
    """Load the quirk like Home Assistant does, for the new (zhaquirks.builder) and
    the older (zigpy.quirks.v2) quirks layout."""

    def __init__(self, quirk_dir: str):
        zhaquirks.setup(custom_quirks_path=quirk_dir)
        try:
            from zha.quirks import DEVICE_REGISTRY  # new layout

            self.registry = DEVICE_REGISTRY
        except ImportError:
            self.registry = None

    def resolve(self, dev):
        if self.registry is not None:
            return self.registry.resolve(dev)
        from zigpy.quirks import get_device

        return get_device(dev)

    def entities(self, dev):
        """Apply the quirk and build the ZHA entities: {unique id suffix: entity}."""
        qdev = self.resolve(dev)
        if self.registry is not None:
            from zhaquirks.builder.discovery import discover_quirks_v2_entities

            entry = self.registry.match_entry(dev)
            found = discover_quirks_v2_entities(entry.zha_device_factory(qdev, MagicMock()))
        else:
            import zha.application.gateway  # noqa: F401  (import order used by HA)
            from zha.application import discovery
            from zha.zigbee.device import Device

            zha_dev = Device(qdev, MagicMock())
            if hasattr(discovery, "discover_quirks_v2_entities"):
                found = discovery.discover_quirks_v2_entities(zha_dev)
            else:
                found = discovery.DEVICE_PROBE.discover_quirks_v2_entities(zha_dev)
        return qdev, {e.unique_id.rsplit("-", 1)[1]: e for e in found}


@pytest.fixture(scope="module")
def quirks():
    quirk_dir = tempfile.mkdtemp()
    shutil.copy(QUIRK_FILE, os.path.join(quirk_dir, "daibee.py"))
    yield Quirks(quirk_dir)
    shutil.rmtree(quirk_dir)


def make_device(manufacturer="DaiBee", model="S21"):
    dev = zigpy.device.Device(MagicMock(), t.EUI64.convert("00:11:22:33:44:55:66:77"), 0x1234)
    ep = dev.add_endpoint(1)
    ep.profile_id = zha_profile.PROFILE_ID
    ep.device_type = zha_profile.DeviceType.THERMOSTAT
    for cid in IN_CLUSTERS:
        ep.add_input_cluster(cid)
    for cid in OUT_CLUSTERS:
        ep.add_output_cluster(cid)
    dev.manufacturer = manufacturer
    dev.model = model
    return dev


@pytest.fixture
def quirked(quirks):
    """(zigpy device with quirk applied, {unique id suffix: ZHA entity})."""
    return quirks.entities(make_device())


def options(select_entity) -> list[str]:
    return getattr(select_entity, "options", None) or select_entity._attr_options


def daibee_cluster(qdev):
    return qdev.endpoints[1].in_clusters[CLUSTER_ID]


def parse_request(data: bytes):
    hdr, rest = foundation.ZCLHeader.deserialize(data)
    return hdr, rest


def write_ok_response():
    schema = foundation.GENERAL_COMMANDS[foundation.GeneralCommand.Write_Attributes_rsp].schema
    return schema(status_records=[foundation.WriteAttributesStatusRecord(status=foundation.Status.SUCCESS)])


def report_frame(records: list[tuple[int, int, bytes]], tsn=0x42) -> bytes:
    """Attribute report as the firmware sends it: manufacturer-specific, server -> client."""
    fc = 0x04 | 0x08 | 0x10  # manufacturer specific, to client, disable default response
    body = b"".join(attr.to_bytes(2, "little") + bytes([dtype]) + value for attr, dtype, value in records)
    return bytes([fc]) + MANUF_CODE.to_bytes(2, "little") + bytes([tsn, 0x0A]) + body


# --- matching -----------------------------------------------------------------------


def test_quirk_matches_only_daibee(quirks):
    def cluster_class(dev):
        return type(quirks.resolve(dev).endpoints[1].in_clusters[CLUSTER_ID]).__name__

    assert cluster_class(make_device()) == "DaiBeeCluster"
    assert cluster_class(make_device(model="S22")) != "DaiBeeCluster"
    assert cluster_class(make_device(manufacturer="Daikin")) != "DaiBeeCluster"


def test_cluster_definition(quirked):
    qdev, _ = quirked
    c = daibee_cluster(qdev)
    assert type(c).__name__ == "DaiBeeCluster"
    expected = {
        "fan_speed": (0x0000, ENUM8),
        "swing": (0x0001, ENUM8),
        "powerful": (0x0002, BOOL),
        "econo": (0x0003, BOOL),
        "ac_mode": (0x0004, ENUM8),
        "compressor_frequency": (0x0010, UINT16),
        "coil_temperature": (0x0011, INT16),
        "outdoor_temperature": (0x0012, INT16),
        "aircon_connected": (0x0013, BOOL),
        "free_heap": (0x0020, UINT32),
        "min_free_heap": (0x0021, UINT32),
        "cpu_load": (0x0022, UINT8),
        "uptime": (0x0023, UINT32),
        "reset_reason": (0x0024, ENUM8),
        "run_hours": (0x0030, UINT32),
        "compressor_hours": (0x0031, UINT32),
        "dry_out_enabled": (0x0040, BOOL),
        "dry_out_minutes": (0x0041, UINT16),
        "dry_out_active": (0x0042, BOOL),
        "smart_dry_out": (0x0043, BOOL),
        "self_clean": (0x0044, BOOL),
        "self_clean_status": (0x0045, ENUM8),
    }
    for name, (attr_id, dtype) in expected.items():
        attr = c.find_attribute(name)
        assert attr.id == attr_id, name
        assert attr.zcl_type == dtype, name
    # Other clusters stay standard (climate entity unchanged).
    assert type(qdev.endpoints[1].in_clusters[0x0201]).__name__ == "Thermostat"
    assert type(qdev.endpoints[1].in_clusters[0x0202]).__name__ == "Fan"


# --- entities -----------------------------------------------------------------------


def test_entities(quirked):
    _, entities = quirked
    expected = {
        "ac_mode": ("ZCLEnumSelectEntity", "Mode"),
        "fan_speed": ("ZCLEnumSelectEntity", "Fan speed"),
        "swing": ("ZCLEnumSelectEntity", "Swing"),
        "powerful": ("ConfigurableAttributeSwitch", "Powerful"),
        "econo": ("ConfigurableAttributeSwitch", "Econo"),
        "outdoor_temperature": ("Sensor", "Outdoor temperature"),
        "coil_temperature": ("Sensor", "Coil temperature"),
        "compressor_frequency": ("Sensor", "Compressor frequency"),
        "aircon_connected": ("BinarySensor", "Aircon connected"),
        "free_heap": ("Sensor", "Free memory"),
        "min_free_heap": ("Sensor", "Lowest free memory"),
        "cpu_load": ("Sensor", "CPU load"),
        "uptime": ("Sensor", "Uptime"),
        "reset_reason": ("EnumSensor", "Last restart reason"),
        "run_hours": ("Sensor", "Running hours"),
        "compressor_hours": ("Sensor", "Compressor hours"),
        "reset_run_hours": ("WriteAttributeButton", "Reset running hours"),
        "reset_compressor_hours": ("WriteAttributeButton", "Reset compressor hours"),
        "dry_out_enabled": ("ConfigurableAttributeSwitch", "Dry-out after cooling"),
        "dry_out_minutes": ("NumberConfigurationEntity", "Dry-out time"),
        "dry_out_active": ("BinarySensor", "Dry-out active"),
        "smart_dry_out": ("ConfigurableAttributeSwitch", "Smart dry-out"),
        "self_clean": ("ConfigurableAttributeSwitch", "Self clean"),
        "self_clean_status": ("EnumSensor", "Self clean status"),
    }
    assert set(entities) == set(expected)
    for suffix, (cls, name) in expected.items():
        assert type(entities[suffix]).__name__ == cls, suffix
        assert entities[suffix]._attr_fallback_name == name, suffix

    # Controls are regular entities, the technical values are diagnostics.
    for suffix in ("ac_mode", "fan_speed", "swing", "powerful", "econo", "outdoor_temperature", "run_hours",
                   "dry_out_active", "self_clean", "self_clean_status"):
        assert entities[suffix]._attr_entity_category is None, suffix
    for suffix in ("coil_temperature", "compressor_frequency", "aircon_connected", "free_heap", "min_free_heap",
                   "cpu_load", "uptime", "reset_reason", "compressor_hours"):
        assert str(entities[suffix]._attr_entity_category).endswith("diagnostic"), suffix
    for suffix in ("reset_run_hours", "reset_compressor_hours", "dry_out_enabled", "dry_out_minutes",
                   "smart_dry_out"):
        assert str(entities[suffix]._attr_entity_category).endswith("config"), suffix

    assert options(entities["fan_speed"]) == ["Auto", "Quiet", "Speed 1", "Speed 2", "Speed 3", "Speed 4", "Speed 5"]
    assert options(entities["swing"]) == ["Off", "Vertical", "Horizontal", "Both"]
    assert options(entities["ac_mode"]) == ["Off", "Auto", "Cool", "Heat", "Dry", "Fan only"]


def test_every_entity_binds_and_configures_reporting(quirked):
    _, entities = quirked
    if not hasattr(next(iter(entities.values())), "_server_cluster_config"):
        pytest.skip("older ZHA configures reporting through cluster handlers")
    for suffix, e in entities.items():
        if suffix.startswith("reset_") and suffix != "reset_reason":
            continue  # buttons only write
        cfg = e._server_cluster_config[CLUSTER_ID]
        assert cfg.bind, suffix
        attr_cfg = cfg.attributes[suffix]
        assert attr_cfg.reporting is not None, suffix
        diagnostic = suffix in ("free_heap", "min_free_heap", "cpu_load", "uptime", "reset_reason", "run_hours",
                                "compressor_hours")
        assert attr_cfg.reporting.max_interval == (3600 if diagnostic else 300), suffix


# --- HA -> device ---------------------------------------------------------------------


async def _capture_write(qdev, action):
    with patch("zigpy.device.Device.request", return_value=write_ok_response()) as request:
        await action()
    assert request.call_count == 1
    kwargs = request.call_args.kwargs
    args = request.call_args.args
    cluster_id = kwargs.get("cluster", args[1] if len(args) > 1 else None)
    data = kwargs.get("data", args[5] if len(args) > 5 else None)
    assert cluster_id == CLUSTER_ID
    hdr, rest = parse_request(data)
    assert hdr.frame_control.is_manufacturer_specific
    assert hdr.manufacturer == MANUF_CODE
    assert hdr.command_id == foundation.GeneralCommand.Write_Attributes
    attr_id = int.from_bytes(rest[0:2], "little")
    return attr_id, rest[2], rest[3:]


@pytest.mark.asyncio
@pytest.mark.parametrize(
    "option,value",
    [("Auto", 0), ("Quiet", 1), ("Speed 1", 2), ("Speed 2", 3), ("Speed 3", 4), ("Speed 4", 5), ("Speed 5", 6)],
)
async def test_fan_speed_write_frame(quirked, option, value):
    qdev, entities = quirked
    attr_id, dtype, payload = await _capture_write(qdev, lambda: entities["fan_speed"].async_select_option(option))
    assert (attr_id, dtype, payload) == (0x0000, ENUM8, bytes([value]))
    assert entities["fan_speed"].current_option == option


@pytest.mark.asyncio
@pytest.mark.parametrize(
    "option,value", [("Off", 0), ("Auto", 1), ("Cool", 2), ("Heat", 3), ("Dry", 4), ("Fan only", 5)]
)
async def test_mode_write_frame(quirked, option, value):
    qdev, entities = quirked
    attr_id, dtype, payload = await _capture_write(qdev, lambda: entities["ac_mode"].async_select_option(option))
    assert (attr_id, dtype, payload) == (0x0004, ENUM8, bytes([value]))
    assert entities["ac_mode"].current_option == option


@pytest.mark.asyncio
@pytest.mark.parametrize("option,value", [("Off", 0), ("Vertical", 1), ("Horizontal", 2), ("Both", 3)])
async def test_swing_write_frame(quirked, option, value):
    qdev, entities = quirked
    attr_id, dtype, payload = await _capture_write(qdev, lambda: entities["swing"].async_select_option(option))
    assert (attr_id, dtype, payload) == (0x0001, ENUM8, bytes([value]))


@pytest.mark.asyncio
@pytest.mark.parametrize(
    "suffix,attr_id",
    [("powerful", 0x0002), ("econo", 0x0003), ("dry_out_enabled", 0x0040), ("smart_dry_out", 0x0043),
     ("self_clean", 0x0044)],
)
async def test_switch_write_frames(quirked, suffix, attr_id):
    qdev, entities = quirked
    sw = entities[suffix]
    assert await _capture_write(qdev, sw.async_turn_on) == (attr_id, BOOL, b"\x01")
    assert sw.is_on
    assert await _capture_write(qdev, sw.async_turn_off) == (attr_id, BOOL, b"\x00")
    assert not sw.is_on


@pytest.mark.asyncio
async def test_dry_out_time_write_frame(quirked):
    qdev, entities = quirked
    n = entities["dry_out_minutes"]
    assert (n.native_min_value, n.native_max_value, n.native_step) == (10, 180, 1)
    assert n.native_unit_of_measurement == "min"
    assert await _capture_write(qdev, lambda: n.async_set_native_value(90)) == (0x0041, UINT16, b"\x5a\x00")


def test_dry_out_reports(quirked):
    qdev, entities = quirked
    deliver(
        qdev,
        report_frame(
            [(0x0040, BOOL, b"\x01"), (0x0041, UINT16, (45).to_bytes(2, "little")), (0x0042, BOOL, b"\x01")]
        ),
    )
    assert entities["dry_out_enabled"].is_on
    assert entities["dry_out_minutes"].native_value == 45
    assert entities["dry_out_active"].is_on
    assert str(entities["dry_out_active"]._attr_device_class).lower().endswith("running")
    deliver(qdev, report_frame([(0x0042, BOOL, b"\x00")]))
    assert not entities["dry_out_active"].is_on


def test_smart_dry_out_and_self_clean_reports(quirked):
    qdev, entities = quirked
    deliver(qdev, report_frame([(0x0043, BOOL, b"\x01"), (0x0044, BOOL, b"\x01"), (0x0045, ENUM8, b"\x01")]))
    assert entities["smart_dry_out"].is_on
    assert entities["self_clean"].is_on
    assert str(entities["self_clean_status"].native_value).lower() == "cooling"
    deliver(qdev, report_frame([(0x0045, ENUM8, b"\x02")]))
    assert str(entities["self_clean_status"].native_value).lower() == "drying"
    # The board refused or ended the program: the switch follows the reported state.
    deliver(qdev, report_frame([(0x0044, BOOL, b"\x00"), (0x0045, ENUM8, b"\x00")]))
    assert not entities["self_clean"].is_on
    assert str(entities["self_clean_status"].native_value).lower() == "idle"


@pytest.mark.asyncio
@pytest.mark.parametrize("suffix,attr_id", [("reset_run_hours", 0x0030), ("reset_compressor_hours", 0x0031)])
async def test_reset_buttons_write_zero(quirked, suffix, attr_id):
    qdev, entities = quirked
    assert await _capture_write(qdev, entities[suffix].async_press) == (attr_id, UINT32, b"\x00\x00\x00\x00")


def test_run_hours_reports(quirked):
    qdev, entities = quirked
    deliver(
        qdev,
        report_frame([(0x0030, UINT32, (251).to_bytes(4, "little")), (0x0031, UINT32, (97).to_bytes(4, "little"))]),
    )
    assert entities["run_hours"].native_value == 251
    assert entities["compressor_hours"].native_value == 97
    assert str(entities["run_hours"]._attr_native_unit_of_measurement) == "h"
    assert str(entities["run_hours"]._attr_state_class).lower().endswith("total_increasing")


@pytest.mark.asyncio
async def test_configure_reporting_frame(quirked):
    """ZHA's configure reporting request must carry the manufacturer code and enum8 type."""
    qdev, _ = quirked
    c = daibee_cluster(qdev)
    rsp = foundation.GENERAL_COMMANDS[foundation.GeneralCommand.Configure_Reporting_rsp].schema(
        status_records=[foundation.ConfigureReportingResponseRecord(status=foundation.Status.SUCCESS)]
    )
    with patch("zigpy.device.Device.request", return_value=rsp) as request:
        await c.configure_reporting("fan_speed", 0, 300, 1)
    data = request.call_args.kwargs.get("data", request.call_args.args[5] if len(request.call_args.args) > 5 else None)
    hdr, rest = parse_request(data)
    assert hdr.manufacturer == MANUF_CODE
    assert hdr.command_id == foundation.GeneralCommand.Configure_Reporting
    # direction 0, attr 0x0000, type enum8, min 0, max 300 (no reportable change for discrete types)
    assert rest == bytes([0x00, 0x00, 0x00, ENUM8, 0x00, 0x00]) + (300).to_bytes(2, "little")


# --- device -> HA ---------------------------------------------------------------------


def deliver(qdev, frame: bytes):
    c = daibee_cluster(qdev)
    hdr, args = c.deserialize(frame)
    c.handle_message(hdr, args)


def test_reports_update_entities(quirked):
    qdev, entities = quirked
    deliver(
        qdev,
        report_frame(
            [
                (0x0000, ENUM8, b"\x01"),                        # fan quiet
                (0x0001, ENUM8, b"\x03"),                        # swing both
                (0x0002, BOOL, b"\x01"),                         # powerful
                (0x0003, BOOL, b"\x00"),                         # econo off
                (0x0004, ENUM8, b"\x04"),                        # dry
                (0x0010, UINT16, (54).to_bytes(2, "little")),    # 54 Hz
                (0x0011, INT16, (1200).to_bytes(2, "little")),   # coil 12.0 C
                (0x0012, INT16, (-550).to_bytes(2, "little", signed=True)),  # outdoor -5.5 C
                (0x0013, BOOL, b"\x01"),                         # connected
            ]
        ),
    )
    assert entities["fan_speed"].current_option == "Quiet"
    assert entities["swing"].current_option == "Both"
    assert entities["powerful"].is_on
    assert not entities["econo"].is_on
    assert entities["ac_mode"].current_option == "Dry"
    assert entities["compressor_frequency"].native_value == 54
    assert entities["coil_temperature"].native_value == 12.0
    assert entities["outdoor_temperature"].native_value == -5.5
    assert entities["aircon_connected"].is_on


def test_diagnostics_reports(quirked):
    qdev, entities = quirked
    deliver(
        qdev,
        report_frame(
            [
                (0x0020, UINT32, (123456).to_bytes(4, "little")),
                (0x0021, UINT32, (98765).to_bytes(4, "little")),
                (0x0022, UINT8, b"\x07"),
                (0x0023, UINT32, (86400).to_bytes(4, "little")),
                (0x0024, ENUM8, b"\x03"),
            ]
        ),
    )
    assert entities["free_heap"].native_value == 123456
    assert entities["min_free_heap"].native_value == 98765
    assert entities["cpu_load"].native_value == 7
    assert entities["uptime"].native_value == 86400
    reason = entities["reset_reason"]
    assert str(reason.native_value).lower().endswith("software")

    deliver(qdev, report_frame([(0x0022, UINT8, b"\xff"), (0x0024, ENUM8, b"\x05")]))
    assert entities["cpu_load"].native_value is None  # firmware could not measure
    assert str(entities["reset_reason"].native_value).lower().endswith("watchdog")


def test_unknown_temperature_is_none(quirked):
    qdev, entities = quirked
    deliver(qdev, report_frame([(0x0011, INT16, b"\x00\x80"), (0x0012, INT16, b"\x00\x80")]))
    assert entities["coil_temperature"].native_value is None
    assert entities["outdoor_temperature"].native_value is None
    deliver(qdev, report_frame([(0x0013, BOOL, b"\x00")]))
    assert not entities["aircon_connected"].is_on
