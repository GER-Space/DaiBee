#include "zigbee/ZbDevice.h"

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "zigbee/OtaClient.h"
#include "zigbee/ThermostatEp.h"

namespace daibee {

static const char *TAG = "ZbDevice";

static constexpr uint32_t kRetryDelayMs = 10000;

static ThermostatEp         *s_endpoint = nullptr;
static std::function<void()> s_onStackReady;

// --------------------------------------------------------------------------------------------
// Posting work into the Zigbee task
// --------------------------------------------------------------------------------------------

static void runPosted(void *ctx)
{
    auto *fn = static_cast<std::function<void()> *>(ctx);
    (*fn)();
    delete fn;
}

bool ZbDevice::post(std::function<void()> fn)
{
    auto *heapFn = new std::function<void()>(std::move(fn));
    if (esp_zigbee_task_queue_post(runPosted, heapFn) != ESP_OK) {
        delete heapFn;
        ESP_LOGW(TAG, "Zigbee task queue full, work dropped");
        return false;
    }
    return true;
}

void ZbDevice::factoryReset()
{
    ESP_LOGW(TAG, "factory reset requested");
    post([] { esp_zigbee_factory_reset(); });
}

// --------------------------------------------------------------------------------------------
// Commissioning
// --------------------------------------------------------------------------------------------

void ZbDevice::commission(uint8_t mode)
{
    ezb_err_t err = ezb_bdb_start_top_level_commissioning(static_cast<ezb_bdb_comm_mode_mask_t>(mode));
    if (err != EZB_ERR_NONE) {
        ESP_LOGW(TAG, "commissioning 0x%02x not started (err %d)", mode, err);
    }
}

void ZbDevice::commissionLater(uint8_t mode, uint32_t delayMs)
{
    struct Ctx {
        esp_timer_handle_t timer;
        uint8_t            mode;
    };
    auto *ctx = new Ctx{nullptr, mode};

    const esp_timer_create_args_t args = {
        .callback =
            [](void *arg) {
                auto *c = static_cast<Ctx *>(arg);
                uint8_t m = c->mode;
                esp_timer_delete(c->timer);
                delete c;
                post([m] { commission(m); });
            },
        .arg                   = ctx,
        .dispatch_method       = ESP_TIMER_TASK,
        .name                  = "zb_retry",
        .skip_unhandled_events = false,
    };
    if (esp_timer_create(&args, &ctx->timer) != ESP_OK || esp_timer_start_once(ctx->timer, delayMs * 1000ULL) != ESP_OK) {
        delete ctx;
    }
}

void ZbDevice::onNetworkReady()
{
    // The image booted and joined the network: keep it (cancels OTA rollback).
    esp_ota_mark_app_valid_cancel_rollback();
    OtaClient::startPeriodicQuery(ThermostatEp::kEndpoint);
}

bool ZbDevice::onSignal(const ezb_app_signal_t *signal)
{
    const ezb_app_signal_type_t type = ezb_app_signal_get_type(signal);

    switch (type) {
    case EZB_ZDO_SIGNAL_SKIP_STARTUP:
        commission(EZB_BDB_MODE_INITIALIZATION);
        break;

    case EZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case EZB_BDB_SIGNAL_DEVICE_REBOOT: {
        auto status = *static_cast<const ezb_bdb_comm_status_t *>(ezb_app_signal_get_params(signal));
        if (status != EZB_BDB_STATUS_SUCCESS) {
            ESP_LOGW(TAG, "%s failed (0x%02x), retrying", ezb_app_signal_to_string(type), status);
            commissionLater(EZB_BDB_MODE_INITIALIZATION, kRetryDelayMs);
        } else if (ezb_bdb_is_factory_new()) {
            ESP_LOGI(TAG, "factory new, searching for a network to join (enable pairing in ZHA)");
            commission(EZB_BDB_MODE_NETWORK_STEERING);
        } else {
            ESP_LOGI(TAG, "rejoined network 0x%04hx on channel %d", ezb_nwk_get_panid(), ezb_nwk_get_current_channel());
            onNetworkReady();
        }
    } break;

    case EZB_BDB_SIGNAL_STEERING: {
        auto status = *static_cast<const ezb_bdb_comm_status_t *>(ezb_app_signal_get_params(signal));
        if (status == EZB_BDB_STATUS_SUCCESS) {
            ESP_LOGI(TAG, "joined network 0x%04hx on channel %d, short address 0x%04hx", ezb_nwk_get_panid(),
                     ezb_nwk_get_current_channel(), ezb_nwk_get_short_address());
            onNetworkReady();
        } else {
            ESP_LOGI(TAG, "no network to join yet (0x%02x), retrying in %lu s", status, kRetryDelayMs / 1000);
            commissionLater(EZB_BDB_MODE_NETWORK_STEERING, kRetryDelayMs);
        }
    } break;

    case EZB_ZDO_SIGNAL_LEAVE: {
        auto *p = static_cast<const ezb_zdo_signal_leave_params_t *>(ezb_app_signal_get_params(signal));
        ESP_LOGW(TAG, "left the network (type %d)", p->leave_type);
        if (p->leave_type == EZB_ZDO_LEAVE_TYPE_RESET) {
            // Removed in ZHA: look for a network again so it can be re-paired.
            commissionLater(EZB_BDB_MODE_NETWORK_STEERING, 1000);
        }
    } break;

    default:
        ESP_LOGD(TAG, "signal %s (0x%02x)", ezb_app_signal_to_string(type), type);
        break;
    }
    return true;
}

// --------------------------------------------------------------------------------------------
// ZCL callbacks
// --------------------------------------------------------------------------------------------

void ZbDevice::onZclAction(ezb_zcl_core_action_callback_id_t id, void *message)
{
    switch (id) {
    case EZB_ZCL_CORE_SET_ATTR_VALUE_CB_ID: {
        auto *msg       = static_cast<ezb_zcl_set_attr_value_message_t *>(message);
        msg->out.result = s_endpoint ? s_endpoint->onSetAttr(*msg) : ezb_zcl_status_t(EZB_ZCL_STATUS_SUCCESS);
    } break;

    case EZB_ZCL_CORE_THERMOSTAT_SETPOINT_CB_ID: {
        auto *msg       = static_cast<ezb_zcl_thermostat_setpoint_message_t *>(message);
        msg->out.result = s_endpoint ? s_endpoint->onSetpointCommand(*msg) : ezb_zcl_status_t(EZB_ZCL_STATUS_SUCCESS);
    } break;

    case EZB_ZCL_CORE_OTA_UPGRADE_CLIENT_PROGRESS_CB_ID:
        OtaClient::onProgress(*static_cast<ezb_zcl_ota_upgrade_client_progress_message_t *>(message));
        break;

    case EZB_ZCL_CORE_OTA_UPGRADE_QUERY_NEXT_IMAGE_RSP_CB_ID:
        OtaClient::onQueryNextImageRsp(*static_cast<ezb_zcl_ota_upgrade_query_next_image_rsp_message_t *>(message));
        break;

    default:
        ESP_LOGD(TAG, "ZCL action 0x%08lx", static_cast<unsigned long>(id));
        break;
    }
}

// --------------------------------------------------------------------------------------------
// Stack task
// --------------------------------------------------------------------------------------------

void ZbDevice::start(ThermostatEp &endpoint, std::function<void()> onStackReady)
{
    s_endpoint     = &endpoint;
    s_onStackReady = std::move(onStackReady);
    xTaskCreate(&ZbDevice::taskMain, "zigbee", 6144, nullptr, 5, nullptr);
}

void ZbDevice::taskMain(void *)
{
    esp_zigbee_config_t config = {};
    config.device_config.device_type              = EZB_NWK_DEVICE_TYPE_ROUTER;
    config.device_config.install_code_policy      = false;
    config.device_config.zczr_config.max_children = 10;
    config.platform_config.storage_partition_name = "nvs";
    config.platform_config.radio_config.radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE;

    ESP_ERROR_CHECK(esp_zigbee_init(&config));

    // Commissioning setup: join any channel, centralized security (ZHA).
    ezb_aps_secur_enable_distributed_security(false);
    ESP_ERROR_CHECK(ezb_bdb_set_primary_channel_set(CONFIG_DAIBEE_ZB_PRIMARY_CHANNEL_MASK));
    ESP_ERROR_CHECK(ezb_bdb_set_secondary_channel_set(CONFIG_DAIBEE_ZB_SECONDARY_CHANNEL_MASK));
    ESP_ERROR_CHECK(ezb_app_signal_add_handler(&ZbDevice::onSignal));

    // Device description.
    ezb_af_node_desc_set_manuf_code(CONFIG_DAIBEE_MANUF_CODE);
    ezb_af_device_desc_t dev = ezb_af_create_device_desc();
    ezb_af_ep_desc_t     ep  = s_endpoint->createEndpoint();
    OtaClient::addToEndpoint(ep);
    ESP_ERROR_CHECK(ezb_af_device_add_endpoint_desc(dev, ep));
    ESP_ERROR_CHECK(ezb_af_device_desc_register(dev));
    OtaClient::configure(ThermostatEp::kEndpoint);

    ezb_zcl_core_action_handler_register(&ZbDevice::onZclAction);
    ezb_zcl_raw_command_handler_register(&OtaClient::onRawFrame);

    ESP_ERROR_CHECK(esp_zigbee_start(false));
    if (s_onStackReady) {
        s_onStackReady();
    }
    esp_zigbee_launch_mainloop(); // does not return while the stack runs

    esp_zigbee_deinit();
    vTaskDelete(nullptr);
}

} // namespace daibee
