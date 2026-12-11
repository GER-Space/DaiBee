#include "zigbee/ThermostatEp.h"

#include "esp_app_desc.h"
#include "esp_log.h"
#include "ezbee/zha.h"

namespace daibee {

static const char *TAG = "ThermostatEp";

// ZCL value meaning "temperature unknown".
static constexpr int16_t kZclTempInvalid = static_cast<int16_t>(0x8000);

// ZCL character strings are length-prefixed.
static const char kManufacturerName[] = "\x06" "DaiBee";
static const char kModelIdentifier[]  = "\x03" "S21";

// --------------------------------------------------------------------------------------------
// Mapping helpers
// --------------------------------------------------------------------------------------------

static uint8_t toSystemMode(const AcState &s)
{
    if (!s.power) {
        return EZB_ZCL_THERMOSTAT_SYSTEM_MODE_OFF;
    }
    switch (s.mode) {
    case AcMode::Auto: return EZB_ZCL_THERMOSTAT_SYSTEM_MODE_AUTO;
    case AcMode::Cool: return EZB_ZCL_THERMOSTAT_SYSTEM_MODE_COOL;
    case AcMode::Heat: return EZB_ZCL_THERMOSTAT_SYSTEM_MODE_HEAT;
    case AcMode::Fan:  return EZB_ZCL_THERMOSTAT_SYSTEM_MODE_FAN_ONLY;
    case AcMode::Dry:  return EZB_ZCL_THERMOSTAT_SYSTEM_MODE_DRY;
    }
    return EZB_ZCL_THERMOSTAT_SYSTEM_MODE_OFF;
}

// Returns false for system modes the aircon cannot do.
static bool fromSystemMode(uint8_t zcl, AcCommand &cmd)
{
    switch (zcl) {
    case EZB_ZCL_THERMOSTAT_SYSTEM_MODE_OFF:      cmd.power = false; return true;
    case EZB_ZCL_THERMOSTAT_SYSTEM_MODE_AUTO:     cmd.power = true; cmd.mode = AcMode::Auto; return true;
    case EZB_ZCL_THERMOSTAT_SYSTEM_MODE_COOL:     cmd.power = true; cmd.mode = AcMode::Cool; return true;
    case EZB_ZCL_THERMOSTAT_SYSTEM_MODE_HEAT:     cmd.power = true; cmd.mode = AcMode::Heat; return true;
    case EZB_ZCL_THERMOSTAT_SYSTEM_MODE_FAN_ONLY: cmd.power = true; cmd.mode = AcMode::Fan;  return true;
    case EZB_ZCL_THERMOSTAT_SYSTEM_MODE_DRY:      cmd.power = true; cmd.mode = AcMode::Dry;  return true;
    default: return false;
    }
}

// Daikin has 7 fan settings, the Fan Control cluster only low/medium/high/auto.
// The exact speeds will get their own attribute in the DaiBee cluster later.
static uint8_t toFanMode(AcFan f)
{
    switch (f) {
    case AcFan::Auto:   return EZB_ZCL_FAN_CONTROL_FAN_MODE_AUTO;
    case AcFan::Quiet:
    case AcFan::Speed1:
    case AcFan::Speed2: return EZB_ZCL_FAN_CONTROL_FAN_MODE_LOW;
    case AcFan::Speed3: return EZB_ZCL_FAN_CONTROL_FAN_MODE_MEDIUM;
    case AcFan::Speed4:
    case AcFan::Speed5: return EZB_ZCL_FAN_CONTROL_FAN_MODE_HIGH;
    }
    return EZB_ZCL_FAN_CONTROL_FAN_MODE_AUTO;
}

static bool fromFanMode(uint8_t zcl, AcCommand &cmd)
{
    switch (zcl) {
    case EZB_ZCL_FAN_CONTROL_FAN_MODE_OFF:    cmd.power = false; return true;
    case EZB_ZCL_FAN_CONTROL_FAN_MODE_LOW:    cmd.fan = AcFan::Speed1; return true;
    case EZB_ZCL_FAN_CONTROL_FAN_MODE_MEDIUM: cmd.fan = AcFan::Speed3; return true;
    case EZB_ZCL_FAN_CONTROL_FAN_MODE_HIGH:   cmd.fan = AcFan::Speed5; return true;
    case EZB_ZCL_FAN_CONTROL_FAN_MODE_ON:
    case EZB_ZCL_FAN_CONTROL_FAN_MODE_AUTO:
    case EZB_ZCL_FAN_CONTROL_FAN_MODE_SMART:  cmd.fan = AcFan::Auto; return true;
    default: return false;
    }
}

static uint16_t toRunningState(const AcState &s)
{
    if (!s.online || !s.power) {
        return 0;
    }
    uint16_t bits = EZB_ZCL_THERMOSTAT_THERMOSTAT_RUNNING_STATE_FAN_ON;
    if (s.compressorOn) {
        bool heating = s.mode == AcMode::Heat ||
                       (s.mode == AcMode::Auto && s.roomTemp && *s.roomTemp < s.setpoint);
        bits |= heating ? EZB_ZCL_THERMOSTAT_THERMOSTAT_RUNNING_STATE_HEAT_ON
                        : EZB_ZCL_THERMOSTAT_THERMOSTAT_RUNNING_STATE_COOL_ON;
    }
    return bits;
}

// --------------------------------------------------------------------------------------------
// Endpoint creation
// --------------------------------------------------------------------------------------------

// Add an attribute to the thermostat cluster unless the stack already created it.
static void addThermostatAttr(ezb_zcl_cluster_desc_t cluster, uint16_t attr, const void *value)
{
    if (ezb_zcl_cluster_get_attr_desc(cluster, attr, EZB_ZCL_STD_MANUF_CODE) != EZB_INVALID_ZCL_ATTR_DESC) {
        ezb_zcl_attr_desc_set_value(ezb_zcl_cluster_get_attr_desc(cluster, attr, EZB_ZCL_STD_MANUF_CODE), value);
        return;
    }
    ezb_err_t err = ezb_zcl_thermostat_cluster_desc_add_attr(cluster, attr, value);
    if (err != EZB_ERR_NONE) {
        ESP_LOGW(TAG, "thermostat attr 0x%04x not added (err %d)", attr, err);
    }
}

ezb_af_ep_desc_t ThermostatEp::createEndpoint()
{
    ezb_zha_thermostat_config_t cfg = EZB_ZHA_THERMOSTAT_CONFIG();
    cfg.basic_cfg.power_source                   = EZB_ZCL_BASIC_POWER_SOURCE_SINGLE_PHASE_MAINS;
    cfg.thermostat_cfg.local_temperature         = kZclTempInvalid;
    cfg.thermostat_cfg.control_sequence_of_operation =
        EZB_ZCL_THERMOSTAT_CONTROL_SEQUENCE_OF_OPERATION_COOLING_AND_HEATING4_PIPES;
    cfg.thermostat_cfg.system_mode = EZB_ZCL_THERMOSTAT_SYSTEM_MODE_OFF;

    ezb_af_ep_desc_t ep = ezb_zha_create_thermostat(kEndpoint, &cfg);

    // Basic: identity used by ZHA (and later by the DaiBee quirk) to match the device.
    ezb_zcl_cluster_desc_t basic = ezb_af_endpoint_get_cluster_desc(ep, EZB_ZCL_CLUSTER_ID_BASIC, EZB_ZCL_CLUSTER_SERVER);
    static char swBuild[33];
    const esp_app_desc_t *app = esp_app_get_description();
    int len = snprintf(swBuild + 1, sizeof(swBuild) - 1, "%s", app->version);
    swBuild[0] = static_cast<char>(len > 31 ? 31 : len);
    ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, kManufacturerName);
    ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, kModelIdentifier);
    ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_SW_BUILD_ID_ID, swBuild);

    // Thermostat: setpoints, limits and running state for the HA climate entity.
    ezb_zcl_cluster_desc_t thermo =
        ezb_af_endpoint_get_cluster_desc(ep, EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_CLUSTER_SERVER);
    int16_t  sp       = last_.setpoint;
    int16_t  spMin    = kSetpointMin;
    int16_t  spMax    = kSetpointMax;
    int8_t   deadBand = 0;  // Daikin uses one setpoint for heating and cooling
    uint16_t running  = 0;
    uint8_t  acType   = EZB_ZCL_THERMOSTAT_AC_TYPE_HEAT_PUMP_AND_INVERTER;
    int16_t  outdoor  = kZclTempInvalid;

    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID, &sp);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID, &sp);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_ABS_MIN_HEAT_SETPOINT_LIMIT_ID, &spMin);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_ABS_MAX_HEAT_SETPOINT_LIMIT_ID, &spMax);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_ABS_MIN_COOL_SETPOINT_LIMIT_ID, &spMin);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_ABS_MAX_COOL_SETPOINT_LIMIT_ID, &spMax);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_MIN_HEAT_SETPOINT_LIMIT_ID, &spMin);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_MAX_HEAT_SETPOINT_LIMIT_ID, &spMax);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_MIN_COOL_SETPOINT_LIMIT_ID, &spMin);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_MAX_COOL_SETPOINT_LIMIT_ID, &spMax);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_MIN_SETPOINT_DEAD_BAND_ID, &deadBand);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_THERMOSTAT_RUNNING_STATE_ID, &running);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_OUTDOOR_TEMPERATURE_ID, &outdoor);
    addThermostatAttr(thermo, EZB_ZCL_ATTR_THERMOSTAT_AC_TYPE_ID, &acType);

    // Fan Control: low/medium/high/auto.
    ezb_zcl_fan_control_cluster_server_config_t fanCfg = {
        .fan_mode          = EZB_ZCL_FAN_CONTROL_FAN_MODE_AUTO,
        .fan_mode_sequence = EZB_ZCL_FAN_CONTROL_FAN_MODE_SEQUENCE_LOW_MED_HIGH_AUTO,
    };
    ESP_ERROR_CHECK(ezb_af_endpoint_add_cluster_desc(
        ep, ezb_zcl_fan_control_create_cluster_desc(&fanCfg, EZB_ZCL_CLUSTER_SERVER)));

    return ep;
}

// --------------------------------------------------------------------------------------------
// State -> ZCL
// --------------------------------------------------------------------------------------------

void ThermostatEp::setAttr(uint16_t cluster, uint16_t attr, void *value)
{
    ezb_zcl_status_t st =
        ezb_zcl_set_attr_value(kEndpoint, cluster, EZB_ZCL_CLUSTER_SERVER, attr, EZB_ZCL_STD_MANUF_CODE, value, false);
    if (st != EZB_ZCL_STATUS_SUCCESS) {
        ESP_LOGW(TAG, "set 0x%04x/0x%04x failed: 0x%02x", cluster, attr, st);
    }
}

void ThermostatEp::publish(const AcState &s)
{
    publishing_ = true;

    int16_t  local   = s.roomTemp.value_or(kZclTempInvalid);
    int16_t  outdoor = s.outdoorTemp.value_or(kZclTempInvalid);
    int16_t  sp      = s.setpoint;
    uint8_t  sysMode = toSystemMode(s);
    uint16_t running = toRunningState(s);
    uint8_t  fan     = toFanMode(s.fan);

    setAttr(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_LOCAL_TEMPERATURE_ID, &local);
    setAttr(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_OUTDOOR_TEMPERATURE_ID, &outdoor);
    setAttr(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID, &sp);
    setAttr(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID, &sp);
    setAttr(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID, &sysMode);
    setAttr(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_THERMOSTAT_RUNNING_STATE_ID, &running);
    setAttr(EZB_ZCL_CLUSTER_ID_FAN_CONTROL, EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID, &fan);

    last_       = s;
    publishing_ = false;

    ESP_LOGI(TAG, "published: online=%d power=%d mode=%s sp=%d room=%d fan=%s", s.online, s.power, toString(s.mode), sp,
             local, toString(s.fan));
}

// --------------------------------------------------------------------------------------------
// ZCL -> commands
// --------------------------------------------------------------------------------------------

ezb_zcl_status_t ThermostatEp::onSetAttr(const ezb_zcl_set_attr_value_message_t &msg)
{
    if (publishing_ || msg.info.dst_ep != kEndpoint || !msg.in.attribute.data.value) {
        return EZB_ZCL_STATUS_SUCCESS;
    }

    const uint16_t cluster = msg.info.cluster_id;
    const uint16_t attr    = msg.in.attribute.id;
    const void    *value   = msg.in.attribute.data.value;
    AcCommand      cmd;

    if (cluster == EZB_ZCL_CLUSTER_ID_THERMOSTAT) {
        switch (attr) {
        case EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID:
        case EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID:
            cmd.setpoint = clampSetpoint(*static_cast<const int16_t *>(value));
            break;
        case EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID:
            if (!fromSystemMode(*static_cast<const uint8_t *>(value), cmd)) {
                return EZB_ZCL_STATUS_INVALID_VALUE;
            }
            break;
        default:
            return EZB_ZCL_STATUS_SUCCESS; // other writable attributes: just store them
        }
    } else if (cluster == EZB_ZCL_CLUSTER_ID_FAN_CONTROL && attr == EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID) {
        if (!fromFanMode(*static_cast<const uint8_t *>(value), cmd)) {
            return EZB_ZCL_STATUS_INVALID_VALUE;
        }
    } else {
        return EZB_ZCL_STATUS_SUCCESS;
    }

    ESP_LOGI(TAG, "write 0x%04x/0x%04x -> command", cluster, attr);
    sink_(cmd);
    return EZB_ZCL_STATUS_SUCCESS;
}

ezb_zcl_status_t ThermostatEp::onSetpointCommand(const ezb_zcl_thermostat_setpoint_message_t &msg)
{
    AcCommand cmd;
    // One Daikin setpoint: take the one that matches the current mode.
    bool heat = msg.in.mode == EZB_ZCL_THERMOSTAT_SETPOINT_MODE_HEAT ||
                (msg.in.mode == EZB_ZCL_THERMOSTAT_SETPOINT_MODE_BOTH && last_.mode == AcMode::Heat);
    cmd.setpoint = clampSetpoint(heat ? msg.in.setpoint_heat : msg.in.setpoint_cool);
    sink_(cmd);
    return EZB_ZCL_STATUS_SUCCESS;
}

} // namespace daibee
