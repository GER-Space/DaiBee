#include "zigbee/ThermostatEp.h"

#include <cstring>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "ezbee/zha.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "bridge/DryOut.h"
#include "zigbee/DaiBeeCluster.h"
#include "zigbee/ThermostatSetpoints.h"
#include "zigbee/ZbDevice.h"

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
// The exact setting (incl. quiet) is the DaiBee cluster's fan_speed attribute.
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

// The ZCL spec marks setpoints, system mode, running state and fan mode as not
// reportable, so the stack refuses ZHA's configure-reporting request for them and
// HA never hears about changes made at the aircon. Allow reporting for them.
static void allowReporting(ezb_zcl_cluster_desc_t cluster, uint16_t attr)
{
    ezb_zcl_attr_desc_t desc = ezb_zcl_cluster_get_attr_desc(cluster, attr, EZB_ZCL_STD_MANUF_CODE);
    if (desc == EZB_INVALID_ZCL_ATTR_DESC) {
        ESP_LOGW(TAG, "attr 0x%04x missing, reporting not enabled", attr);
        return;
    }
    auto access = static_cast<ezb_zcl_attr_access_t>(ezb_zcl_attr_desc_get_access(desc) | EZB_ZCL_ATTR_ACCESS_REPORTING);
    if (ezb_zcl_attr_desc_set_access(desc, access) != EZB_ERR_NONE) {
        ESP_LOGW(TAG, "attr 0x%04x: reporting not enabled", attr);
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

    // The stack checks setpoint writes against the dead band; Daikin needs 0 (see ThermostatSetpoints.h).
    int8_t              db     = -1;
    ezb_zcl_attr_desc_t dbDesc = ezb_zcl_cluster_get_attr_desc(thermo, EZB_ZCL_ATTR_THERMOSTAT_MIN_SETPOINT_DEAD_BAND_ID,
                                                               EZB_ZCL_STD_MANUF_CODE);
    if (dbDesc != EZB_INVALID_ZCL_ATTR_DESC) {
        ezb_zcl_attr_desc_get_value(dbDesc, &db);
    }
    if (db != 0) {
        ESP_LOGW(TAG, "setpoint dead band is %d (0.1 C), setpoint writes may be rejected", db);
    }

    for (uint16_t attr : {EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID,
                          EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID, EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID,
                          EZB_ZCL_ATTR_THERMOSTAT_THERMOSTAT_RUNNING_STATE_ID,
                          EZB_ZCL_ATTR_THERMOSTAT_OUTDOOR_TEMPERATURE_ID}) {
        allowReporting(thermo, attr);
    }

    // Fan Control: low/medium/high/auto.
    ezb_zcl_fan_control_cluster_server_config_t fanCfg = {
        .fan_mode          = EZB_ZCL_FAN_CONTROL_FAN_MODE_AUTO,
        .fan_mode_sequence = EZB_ZCL_FAN_CONTROL_FAN_MODE_SEQUENCE_LOW_MED_HIGH_AUTO,
    };
    ezb_zcl_cluster_desc_t fan = ezb_zcl_fan_control_create_cluster_desc(&fanCfg, EZB_ZCL_CLUSTER_SERVER);
    allowReporting(fan, EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID);
    ESP_ERROR_CHECK(ezb_af_endpoint_add_cluster_desc(ep, fan));

    addDaiBeeCluster(ep);
    return ep;
}

// --------------------------------------------------------------------------------------------
// DaiBee cluster 0xFC00
// --------------------------------------------------------------------------------------------

static ThermostatEp *s_self = nullptr;

static ezb_zcl_status_t daibeeCheckValue(uint16_t attrId, uint8_t ep, void *value)
{
    if (ep != ThermostatEp::kEndpoint) {
        return EZB_ZCL_STATUS_SUCCESS;
    }
    // Runs before the stack stores the value, so rejecting here really rejects the write.
    AcCommand           ignored;
    cluster::DryOutWrite ignoredDryOut;
    bool                 ignoredStart = false;
    const bool invalid = cluster::fromWrite(attrId, value, ignored) == cluster::WriteResult::Invalid ||
                         cluster::dryOutWrite(attrId, value, ignoredDryOut) == cluster::WriteResult::Invalid ||
                         cluster::selfCleanWrite(attrId, value, ignoredStart) == cluster::WriteResult::Invalid;
    return invalid ? ezb_zcl_status_t(EZB_ZCL_STATUS_INVALID_VALUE) : ezb_zcl_status_t(EZB_ZCL_STATUS_SUCCESS);
}

static void daibeeWriteAttr(uint8_t ep, uint16_t attrId, void *newValue, uint16_t /*manufCode*/)
{
    if (s_self && ep == ThermostatEp::kEndpoint) {
        s_self->onDaiBeeWrite(attrId, newValue, "cluster handler");
    }
}

static uint8_t daibeeDiscoverCommands(bool /*isRecv*/, uint8_t **list)
{
    static uint8_t none[1] = {0};
    *list                  = none;
    return 0; // attributes only, no cluster commands
}

// The cluster has no commands: answer any with a default response "unsupported command".
static ezb_zcl_status_t daibeeProcessCommand(const ezb_zcl_cmd_hdr_t *hdr, const uint8_t *, uint16_t)
{
    if (!hdr || EZB_ZCL_CMD_FC_IS_DIS_DEFAULT_RSP(hdr->fc)) {
        return EZB_ZCL_STATUS_SUCCESS;
    }
    ezb_zcl_default_rsp_cmd_t rsp = {};
    rsp.cmd_ctrl.dst_addr          = hdr->src_addr;
    rsp.cmd_ctrl.dst_ep            = hdr->src_ep;
    rsp.cmd_ctrl.src_ep            = hdr->dst_ep;
    rsp.cmd_ctrl.cluster_id        = hdr->cluster_id;
    rsp.cmd_ctrl.manuf_code        = hdr->manuf_code;
    rsp.cmd_ctrl.fc.manuf_specific = EZB_ZCL_CMD_FC_IS_MANUF_SPEC(hdr->fc) ? 1 : 0;
    rsp.cmd_ctrl.fc.direction      = EZB_ZCL_CMD_FC_IS_TO_CLI_DIRECTION(hdr->fc) ? EZB_ZCL_CMD_DIRECTION_TO_SRV
                                                                                : EZB_ZCL_CMD_DIRECTION_TO_CLI;
    rsp.cmd_ctrl.fc.dis_default_rsp = 1;
    rsp.payload.tsn                 = hdr->tsn;
    rsp.payload.rsp_to_cmd          = hdr->cmd_id;
    rsp.payload.status_code         = EZB_ZCL_STATUS_UNSUP_CMD;
    return ezb_zcl_default_rsp_cmd_req(&rsp) == EZB_ERR_NONE ? ezb_zcl_status_t(EZB_ZCL_STATUS_SUCCESS)
                                                               : ezb_zcl_status_t(EZB_ZCL_STATUS_FAIL);
}

static void daibeeClusterInit(uint8_t /*ep*/)
{
    static bool registered = false;
    if (registered) {
        return;
    }
    ezb_zcl_custom_cluster_handlers_t handlers = {};
    handlers.cluster_id                       = cluster::kClusterId;
    handlers.cluster_role                     = EZB_ZCL_CLUSTER_SERVER;
    handlers.check_value_cb                   = daibeeCheckValue;
    handlers.write_attr_cb                    = daibeeWriteAttr;
    handlers.cmd_disc_cb                      = daibeeDiscoverCommands;
    handlers.process_cmd_cb                   = daibeeProcessCommand;
    if (ezb_zcl_custom_cluster_handlers_register(&handlers) == EZB_ERR_NONE) {
        registered = true;
    } else {
        ESP_LOGE(TAG, "DaiBee cluster handlers not registered");
    }
}

void ThermostatEp::addDaiBeeCluster(ezb_af_ep_desc_t ep)
{
    s_self = this;

    ezb_zcl_custom_cluster_config_t cfg = {};
    cfg.cluster_id                      = cluster::kClusterId;
    cfg.init_func                       = daibeeClusterInit;
    cfg.deinit_func                     = nullptr;
    ezb_zcl_cluster_desc_t desc         = ezb_zcl_custom_create_cluster_desc(&cfg, EZB_ZCL_CLUSTER_SERVER);

    const uint8_t rw = EZB_ZCL_ATTR_ACCESS_READ | EZB_ZCL_ATTR_ACCESS_WRITE | EZB_ZCL_ATTR_ACCESS_REPORTING;
    const uint8_t ro = EZB_ZCL_ATTR_ACCESS_READ | EZB_ZCL_ATTR_ACCESS_REPORTING;
    const uint16_t mc = CONFIG_DAIBEE_MANUF_CODE;

    cluster::Values v = cluster::toValues(last_);
    const uint32_t  zero32      = 0;
    const uint8_t   zero8       = 0;
    const uint16_t  dryMinutes  = kDryOutDefaultMinutes;
    const uint8_t   cpuUnknown  = cluster::kCpuLoadUnknown;
    const uint8_t   resetReason = static_cast<uint8_t>(cluster::ResetReason::Unknown);
    struct {
        uint16_t    id;
        uint8_t     type;
        uint8_t     access;
        const void *value;
    } const attrs[] = {
        {cluster::attr::FanSpeed, EZB_ZCL_ATTR_TYPE_ENUM8, rw, &v.fanSpeed},
        {cluster::attr::Swing, EZB_ZCL_ATTR_TYPE_ENUM8, rw, &v.swing},
        {cluster::attr::Powerful, EZB_ZCL_ATTR_TYPE_BOOL, rw, &v.powerful},
        {cluster::attr::Econo, EZB_ZCL_ATTR_TYPE_BOOL, rw, &v.econo},
        {cluster::attr::AcModeAttr, EZB_ZCL_ATTR_TYPE_ENUM8, rw, &v.mode},
        {cluster::attr::CompressorFrequency, EZB_ZCL_ATTR_TYPE_UINT16, ro, &v.compressorFrequency},
        {cluster::attr::CoilTemperature, EZB_ZCL_ATTR_TYPE_INT16, ro, &v.coilTemperature},
        {cluster::attr::OutdoorTemperature, EZB_ZCL_ATTR_TYPE_INT16, ro, &v.outdoorTemperature},
        {cluster::attr::AirconConnected, EZB_ZCL_ATTR_TYPE_BOOL, ro, &v.airconConnected},
        {cluster::attr::FreeHeap, EZB_ZCL_ATTR_TYPE_UINT32, ro, &zero32},
        {cluster::attr::MinFreeHeap, EZB_ZCL_ATTR_TYPE_UINT32, ro, &zero32},
        {cluster::attr::CpuLoad, EZB_ZCL_ATTR_TYPE_UINT8, ro, &cpuUnknown},
        {cluster::attr::Uptime, EZB_ZCL_ATTR_TYPE_UINT32, ro, &zero32},
        {cluster::attr::ResetReasonAttr, EZB_ZCL_ATTR_TYPE_ENUM8, ro, &resetReason},
        {cluster::attr::RunHours, EZB_ZCL_ATTR_TYPE_UINT32, rw, &zero32},
        {cluster::attr::CompressorHours, EZB_ZCL_ATTR_TYPE_UINT32, rw, &zero32},
        {cluster::attr::DryOutEnabled, EZB_ZCL_ATTR_TYPE_BOOL, rw, &zero8},
        {cluster::attr::DryOutMinutes, EZB_ZCL_ATTR_TYPE_UINT16, rw, &dryMinutes},
        {cluster::attr::DryOutActive, EZB_ZCL_ATTR_TYPE_BOOL, ro, &zero8},
        {cluster::attr::SmartDryOut, EZB_ZCL_ATTR_TYPE_BOOL, rw, &zero8},
        {cluster::attr::SelfClean, EZB_ZCL_ATTR_TYPE_BOOL, rw, &zero8},
        {cluster::attr::SelfCleanStatus, EZB_ZCL_ATTR_TYPE_ENUM8, ro, &zero8},
    };
    for (const auto &a : attrs) {
        ESP_ERROR_CHECK(ezb_zcl_custom_cluster_desc_add_manuf_attr(desc, a.id, a.type, a.access, mc, a.value));
    }
    ESP_ERROR_CHECK(ezb_af_endpoint_add_cluster_desc(ep, desc));
}

void ThermostatEp::publishDiagnostics(const cluster::Diagnostics &d)
{
    publishing_        = true;
    const uint16_t mc  = CONFIG_DAIBEE_MANUF_CODE;
    uint32_t freeHeap  = d.freeHeap;
    uint32_t minHeap   = d.minFreeHeap;
    uint8_t  cpu       = d.cpuLoad;
    uint32_t uptime    = d.uptimeS;
    uint8_t  reason    = d.resetReason;
    setAttr(cluster::kClusterId, cluster::attr::FreeHeap, &freeHeap, mc);
    setAttr(cluster::kClusterId, cluster::attr::MinFreeHeap, &minHeap, mc);
    setAttr(cluster::kClusterId, cluster::attr::CpuLoad, &cpu, mc);
    setAttr(cluster::kClusterId, cluster::attr::Uptime, &uptime, mc);
    setAttr(cluster::kClusterId, cluster::attr::ResetReasonAttr, &reason, mc);
    publishing_ = false;
}

void ThermostatEp::publishRunHours(uint32_t unitHours, uint32_t compressorHours)
{
    publishing_       = true;
    const uint16_t mc = CONFIG_DAIBEE_MANUF_CODE;
    setAttr(cluster::kClusterId, cluster::attr::RunHours, &unitHours, mc);
    setAttr(cluster::kClusterId, cluster::attr::CompressorHours, &compressorHours, mc);
    publishing_ = false;
}

void ThermostatEp::publishDryOut(bool enabled, uint16_t minutes, bool active, bool smart)
{
    publishing_       = true;
    const uint16_t mc = CONFIG_DAIBEE_MANUF_CODE;
    uint8_t        en = enabled ? 1 : 0;
    uint8_t        ac = active ? 1 : 0;
    uint8_t        sm = smart ? 1 : 0;
    setAttr(cluster::kClusterId, cluster::attr::DryOutEnabled, &en, mc);
    setAttr(cluster::kClusterId, cluster::attr::DryOutMinutes, &minutes, mc);
    setAttr(cluster::kClusterId, cluster::attr::DryOutActive, &ac, mc);
    setAttr(cluster::kClusterId, cluster::attr::SmartDryOut, &sm, mc);
    publishing_ = false;
}

void ThermostatEp::publishSelfClean(bool active, SelfCleanStatus status)
{
    publishing_       = true;
    const uint16_t mc = CONFIG_DAIBEE_MANUF_CODE;
    uint8_t        ac = active ? 1 : 0;
    uint8_t        st = static_cast<uint8_t>(status);
    setAttr(cluster::kClusterId, cluster::attr::SelfClean, &ac, mc);
    setAttr(cluster::kClusterId, cluster::attr::SelfCleanStatus, &st, mc);
    publishing_ = false;
}

ezb_zcl_status_t ThermostatEp::onDaiBeeWrite(uint16_t attr, const void *value, const char *path)
{
    if (publishing_) {
        return EZB_ZCL_STATUS_SUCCESS; // our own update, not a request
    }
    cluster::DryOutWrite dry;
    switch (cluster::dryOutWrite(attr, value, dry)) {
    case cluster::WriteResult::Invalid: return EZB_ZCL_STATUS_INVALID_VALUE; // already refused by the check
    case cluster::WriteResult::Command:
        // Applying a setting twice (both callbacks) does no harm, so no dedupe here.
        ESP_LOGI(TAG, "DaiBee write 0x%04x (via %s) -> dry-out setting", attr, path);
        if (dryOutSink_) {
            dryOutSink_(dry);
        }
        return EZB_ZCL_STATUS_SUCCESS;
    case cluster::WriteResult::Ignored: break;
    }
    bool start = false;
    switch (cluster::selfCleanWrite(attr, value, start)) {
    case cluster::WriteResult::Invalid: return EZB_ZCL_STATUS_INVALID_VALUE; // already refused by the check
    case cluster::WriteResult::Command:
        // Start while running and stop while idle do nothing, so a duplicate does no harm.
        ESP_LOGI(TAG, "DaiBee write 0x%04x (via %s) -> self clean %s", attr, path, start ? "start" : "stop");
        if (selfCleanSink_) {
            selfCleanSink_(start);
        }
        return EZB_ZCL_STATUS_SUCCESS;
    case cluster::WriteResult::Ignored: break;
    }
    if (auto w = cluster::runHoursWrite(attr, value)) {
        // Setting a counter twice (both callbacks) does no harm, so no dedupe here.
        ESP_LOGI(TAG, "DaiBee write 0x%04x = %lu (via %s) -> run hours", attr,
                 static_cast<unsigned long>(w->hours), path);
        if (runHoursSink_) {
            runHoursSink_(*w);
        }
        return EZB_ZCL_STATUS_SUCCESS;
    }
    AcCommand cmd;
    switch (cluster::fromWrite(attr, value, cmd)) {
    case cluster::WriteResult::Invalid: return EZB_ZCL_STATUS_INVALID_VALUE;
    case cluster::WriteResult::Ignored: return EZB_ZCL_STATUS_SUCCESS;
    case cluster::WriteResult::Command: break;
    }

    const uint8_t    v   = *static_cast<const uint8_t *>(value);
    const TickType_t now = xTaskGetTickCount();
    if (attr == lastWriteAttr_ && v == lastWriteValue_ && now - lastWriteTick_ < pdMS_TO_TICKS(200)) {
        ESP_LOGD(TAG, "DaiBee write 0x%04x = %u again via %s, dropped", attr, v, path);
        return EZB_ZCL_STATUS_SUCCESS;
    }
    lastWriteAttr_  = attr;
    lastWriteValue_ = v;
    lastWriteTick_  = now;

    ESP_LOGI(TAG, "DaiBee write 0x%04x = %u (via %s) -> command", attr, v, path);
    sink_(cmd);
    expectModeChange(cmd);
    return EZB_ZCL_STATUS_SUCCESS;
}

// --------------------------------------------------------------------------------------------
// State -> ZCL
// --------------------------------------------------------------------------------------------

void ThermostatEp::setAttr(uint16_t cluster, uint16_t attr, void *value, uint16_t manufCode)
{
    ezb_zcl_status_t st =
        ezb_zcl_set_attr_value(kEndpoint, cluster, EZB_ZCL_CLUSTER_SERVER, attr, manufCode, value, false);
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
    setSetpoints(toZclSetpoints(s));
    setAttr(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID, &sysMode);
    setAttr(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_THERMOSTAT_RUNNING_STATE_ID, &running);
    setAttr(EZB_ZCL_CLUSTER_ID_FAN_CONTROL, EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID, &fan);

    cluster::Values v  = cluster::toValues(s);
    const uint16_t  mc = CONFIG_DAIBEE_MANUF_CODE;
    setAttr(cluster::kClusterId, cluster::attr::FanSpeed, &v.fanSpeed, mc);
    setAttr(cluster::kClusterId, cluster::attr::Swing, &v.swing, mc);
    setAttr(cluster::kClusterId, cluster::attr::Powerful, &v.powerful, mc);
    setAttr(cluster::kClusterId, cluster::attr::Econo, &v.econo, mc);
    setAttr(cluster::kClusterId, cluster::attr::AcModeAttr, &v.mode, mc);
    setAttr(cluster::kClusterId, cluster::attr::CompressorFrequency, &v.compressorFrequency, mc);
    setAttr(cluster::kClusterId, cluster::attr::CoilTemperature, &v.coilTemperature, mc);
    setAttr(cluster::kClusterId, cluster::attr::OutdoorTemperature, &v.outdoorTemperature, mc);
    setAttr(cluster::kClusterId, cluster::attr::AirconConnected, &v.airconConnected, mc);

    last_       = s;
    publishing_ = false;

    ESP_LOGI(TAG, "published: online=%d power=%d mode=%s sp=%d room=%d fan=%s", s.online, s.power, toString(s.mode), sp,
             local, toString(s.fan));
}

void ThermostatEp::setSetpoints(const ZclSetpoints &sp)
{
    // Our own writes skip the stack's value check, so the order does not matter.
    int16_t heating = sp.heating;
    int16_t cooling = sp.cooling;
    setAttr(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID, &heating);
    setAttr(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID, &cooling);
    seenSetpoints_ = sp;
}

void ThermostatEp::restoreLater(const char *why)
{
    // The stack has already stored the rejected value and answered SUCCESS (it ignores the
    // status DaiBee returns from the set-attr callback). Put the aircon's state back.
    ESP_LOGW(TAG, "%s: attributes restored", why);
    ZbDevice::post([this] { publish(last_); });
}

void ThermostatEp::expectModeChange(const AcCommand &cmd)
{
    if (!cmd.power && !cmd.mode) {
        return;
    }
    // Move the setpoints for the new mode right away: ZHA may write the setpoint of the new
    // mode before the aircon reports the change (climate.set_temperature with hvac_mode).
    // Runs after the current write has been handled; the aircon's report confirms it later.
    AcState next = last_;
    cmd.applyTo(next);
    ZbDevice::post([this, next] {
        publishing_ = true;
        setSetpoints(toZclSetpoints(next));
        publishing_ = false;
    });
}

// --------------------------------------------------------------------------------------------
// ZCL -> commands
// --------------------------------------------------------------------------------------------

ezb_zcl_status_t ThermostatEp::onSetAttr(const ezb_zcl_set_attr_value_message_t &msg)
{
    if (publishing_ || msg.info.dst_ep != kEndpoint || !msg.in.attribute.data.value) {
        return EZB_ZCL_STATUS_SUCCESS;
    }

    const uint16_t clusterId = msg.info.cluster_id;
    const uint16_t attr      = msg.in.attribute.id;
    const void    *value     = msg.in.attribute.data.value;
    AcCommand      cmd;

    if (clusterId == EZB_ZCL_CLUSTER_ID_THERMOSTAT) {
        switch (attr) {
        case EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID:
        case EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID: {
            int16_t written;
            std::memcpy(&written, value, sizeof(written));
            auto sp = setpointFromWrite(seenSetpoints_, attr == EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID,
                                        written);
            if (!sp) {
                ESP_LOGD(TAG, "setpoint 0x%04x = %d unchanged, no command", attr, written);
                return EZB_ZCL_STATUS_SUCCESS;
            }
            cmd.setpoint = *sp;
            break;
        }
        case EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID:
            if (!fromSystemMode(*static_cast<const uint8_t *>(value), cmd)) {
                restoreLater("unsupported system mode");
                return EZB_ZCL_STATUS_INVALID_VALUE;
            }
            break;
        default:
            return EZB_ZCL_STATUS_SUCCESS; // other writable attributes: just store them
        }
    } else if (clusterId == cluster::kClusterId) {
        return onDaiBeeWrite(attr, value, "set-attr callback");
    } else if (clusterId == EZB_ZCL_CLUSTER_ID_FAN_CONTROL && attr == EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID) {
        if (!fromFanMode(*static_cast<const uint8_t *>(value), cmd)) {
            restoreLater("unsupported fan mode");
            return EZB_ZCL_STATUS_INVALID_VALUE;
        }
    } else {
        return EZB_ZCL_STATUS_SUCCESS;
    }

    ESP_LOGI(TAG, "write 0x%04x/0x%04x -> command", clusterId, attr);
    sink_(cmd);
    expectModeChange(cmd);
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
