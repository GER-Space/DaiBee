#include "zigbee/OtaClient.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "zigbee/OtaFileParser.h"

namespace daibee {

static const char *TAG = "OtaClient";

static constexpr uint8_t  kBlockSize         = 223;
static constexpr uint64_t kFirstQueryDelayUs = 5ULL * 60 * 1000 * 1000;   // 5 min after start
static constexpr uint64_t kQueryPeriodUs     = 24ULL * 3600 * 1000 * 1000; // daily

static const esp_partition_t    *s_partition = nullptr;
static esp_zb_ota_file_parser_t *s_parser    = nullptr;
static esp_ota_handle_t          s_handle    = 0;
static uint8_t                   s_ep        = 0;
static esp_timer_handle_t        s_timer     = nullptr;

void OtaClient::addToEndpoint(ezb_af_ep_desc_t ep)
{
    ezb_zcl_ota_upgrade_cluster_client_config_t cfg = {
        .upgrade_server_id    = EZB_ZCL_OTA_UPGRADE_UPGRADE_SERVER_ID_DEFAULT_VALUE,
        .file_offset          = 0,
        .image_upgrade_status = EZB_ZCL_OTA_UPGRADE_IMAGE_UPGRADE_STATUS_DEFAULT_VALUE,
        .manufacturer_id      = CONFIG_DAIBEE_MANUF_CODE,
        .image_type_id        = CONFIG_DAIBEE_OTA_IMAGE_TYPE,
    };
    ezb_zcl_cluster_desc_t ota = ezb_zcl_ota_upgrade_create_cluster_desc(&cfg, EZB_ZCL_CLUSTER_CLIENT);
    uint32_t version = CONFIG_DAIBEE_OTA_FILE_VERSION;
    ESP_ERROR_CHECK(ezb_zcl_ota_upgrade_cluster_desc_add_attr(ota, EZB_ZCL_ATTR_OTA_UPGRADE_CURRENT_FILE_VERSION_ID, &version));
    ESP_ERROR_CHECK(ezb_af_endpoint_add_cluster_desc(ep, ota));
}

void OtaClient::configure(uint8_t ep)
{
    s_ep = ep;
    ezb_zcl_ota_upgrade_set_download_block_size(ep, kBlockSize);
}

// esp_timer callback: runs outside the Zigbee task, so hand over to it.
static void queryInZigbeeTask(void *)
{
    ezb_zcl_ota_upgrade_query_next_image_req_cmd_t req = {};
    req.cmd_ctrl.dst_addr.addr_mode    = EZB_ADDR_MODE_SHORT;
    req.cmd_ctrl.dst_addr.u.short_addr = 0x0000; // coordinator
    req.cmd_ctrl.dst_ep                = 1;
    req.cmd_ctrl.src_ep                = s_ep;
    req.payload.fc                     = 0;
    req.payload.manuf_code             = CONFIG_DAIBEE_MANUF_CODE;
    req.payload.image_type             = CONFIG_DAIBEE_OTA_IMAGE_TYPE;
    req.payload.file_version           = CONFIG_DAIBEE_OTA_FILE_VERSION;
    ESP_LOGI(TAG, "query next image (current 0x%08x)", (unsigned)CONFIG_DAIBEE_OTA_FILE_VERSION);
    ezb_zcl_ota_upgrade_query_next_image_cmd_req(&req);
}

bool OtaClient::onRawFrame(const ezb_zcl_raw_frame_t *frame)
{
    if (!frame || !frame->header) {
        return false;
    }
    const ezb_zcl_cmd_hdr_t &h = *frame->header;
    const bool clusterSpecific  = (h.fc & 0x03U) == 0x01U;
    if (h.cluster_id != EZB_ZCL_CLUSTER_ID_OTA_UPGRADE || !clusterSpecific || EZB_ZCL_CMD_FC_IS_MANUF_SPEC(h.fc) ||
        !EZB_ZCL_CMD_FC_IS_TO_CLI_DIRECTION(h.fc) || h.cmd_id != EZB_ZCL_CMD_OTA_UPGRADE_IMAGE_NOTIFY_ID) {
        return false;
    }

    // Payload: type, jitter [, manufacturer code [, image type [, file version]]]
    const uint8_t *p = frame->payload;
    const uint16_t n = frame->payload_length;
    if (!p || n < 2) {
        return false;
    }
    const uint8_t type = p[0];
    if (type >= 1 && n >= 4) {
        uint16_t manuf = p[2] | (p[3] << 8);
        if (manuf != 0xFFFF && manuf != CONFIG_DAIBEE_MANUF_CODE) {
            return false; // not for us
        }
    }
    if (type >= 2 && n >= 6) {
        uint16_t imageType = p[4] | (p[5] << 8);
        if (imageType != 0xFFFF && imageType != CONFIG_DAIBEE_OTA_IMAGE_TYPE) {
            return false;
        }
    }

    // Jitter 1..100: answer with probability jitter/100 (ZHA sends 100).
    const uint8_t jitter = p[1];
    if (jitter == 0 || (jitter < 100 && (esp_random() % 100) >= jitter)) {
        ESP_LOGI(TAG, "image notify ignored (jitter %u)", jitter);
        return false;
    }
    ESP_LOGI(TAG, "image notify from 0x%04x, querying", h.src_addr.u.short_addr);
    esp_zigbee_task_queue_post(queryInZigbeeTask, nullptr); // after the stack has finished with this frame
    return false;
}

static void queryTimerCb(void *)
{
    esp_zigbee_task_queue_post(queryInZigbeeTask, nullptr);
    esp_timer_start_once(s_timer, kQueryPeriodUs);
}

void OtaClient::startPeriodicQuery(uint8_t ep)
{
    s_ep = ep;
    if (!s_timer) {
        const esp_timer_create_args_t args = {
            .callback              = queryTimerCb,
            .arg                   = nullptr,
            .dispatch_method       = ESP_TIMER_TASK,
            .name                  = "ota_query",
            .skip_unhandled_events = true,
        };
        ESP_ERROR_CHECK(esp_timer_create(&args, &s_timer));
    }
    esp_timer_stop(s_timer);
    esp_timer_start_once(s_timer, kFirstQueryDelayUs);
}

void OtaClient::onProgress(ezb_zcl_ota_upgrade_client_progress_message_t &msg)
{
    esp_err_t ret = ESP_OK;

    switch (msg.in.progress) {
    case EZB_ZCL_OTA_UPGRADE_PROGRESS_START:
        ESP_LOGI(TAG, "start: version 0x%08lx, %ld bytes", msg.in.start.file_version, msg.in.start.image_size);
        s_partition = esp_ota_get_next_update_partition(nullptr);
        ESP_GOTO_ON_FALSE(s_partition, ESP_ERR_NOT_FOUND, exit, TAG, "no OTA partition");
        s_parser = esp_zb_create_ota_file_parser(msg.in.start.image_size);
        ESP_GOTO_ON_FALSE(s_parser, ESP_ERR_NO_MEM, exit, TAG, "no parser");
        ret = esp_ota_begin(s_partition, 0, &s_handle);
        break;

    case EZB_ZCL_OTA_UPGRADE_PROGRESS_RECEIVING:
        ESP_GOTO_ON_FALSE(s_parser && s_partition, ESP_ERR_INVALID_STATE, exit, TAG, "download not started");
        esp_zb_ota_file_parser_setup(s_parser, msg.in.receiving.block_size, msg.in.receiving.block);
        do {
            ret = esp_zb_ota_file_parser_process(s_parser);
            if (esp_zb_ota_file_parser_is_element_value(s_parser) && s_parser->element.type == UPGRADE_IMAGE) {
                ESP_GOTO_ON_FALSE(s_parser->element.total <= s_partition->size, ESP_ERR_INVALID_SIZE, exit, TAG,
                                  "image too large");
                ESP_GOTO_ON_ERROR(esp_ota_write(s_handle, s_parser->element.val, s_parser->element.length), exit, TAG,
                                  "write failed");
            }
        } while (ret == ESP_ERR_NOT_FINISHED);
        ret = ESP_OK;
        if ((msg.in.receiving.file_offset / kBlockSize) % 100 == 0) {
            ESP_LOGI(TAG, "receiving %ld / %ld", msg.in.receiving.file_offset, s_parser->total_image_size);
        }
        break;

    case EZB_ZCL_OTA_UPGRADE_PROGRESS_CHECK:
        ESP_GOTO_ON_FALSE(s_parser, ESP_ERR_INVALID_STATE, exit, TAG, "download not started");
        ret = esp_zb_ota_file_parser_check(s_parser);
        break;

    case EZB_ZCL_OTA_UPGRADE_PROGRESS_APPLY:
        ESP_GOTO_ON_ERROR(esp_ota_end(s_handle), exit, TAG, "image invalid");
        ESP_GOTO_ON_ERROR(esp_ota_set_boot_partition(s_partition), exit, TAG, "set boot partition failed");
        ESP_LOGI(TAG, "image ready, version 0x%08lx", msg.in.apply.file_version);
        break;

    case EZB_ZCL_OTA_UPGRADE_PROGRESS_FINISH:
        ESP_LOGW(TAG, "rebooting into new image");
        esp_restart();
        break;

    case EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT:
        ESP_LOGW(TAG, "aborted");
        if (s_handle) {
            esp_ota_abort(s_handle);
            s_handle = 0;
        }
        break;

    default:
        break;
    }

exit:
    if (ret != ESP_OK && s_parser && msg.in.progress != EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT) {
        ESP_LOGE(TAG, "OTA failed: %s", esp_err_to_name(ret));
    }
    if (msg.in.progress == EZB_ZCL_OTA_UPGRADE_PROGRESS_ABORT ||
        msg.in.progress == EZB_ZCL_OTA_UPGRADE_PROGRESS_APPLY || ret != ESP_OK) {
        if (s_parser) {
            esp_zb_free_ota_file_parser(s_parser);
            s_parser = nullptr;
        }
    }
    msg.out.result = ret == ESP_OK ? EZB_ZCL_STATUS_SUCCESS : EZB_ZCL_STATUS_ABORT;
}

void OtaClient::onQueryNextImageRsp(ezb_zcl_ota_upgrade_query_next_image_rsp_message_t &msg)
{
    if (msg.in.image.status == EZB_ZCL_OTA_UPGRADE_STATUS_CODE_SUCCESS) {
        ESP_LOGI(TAG, "update available: version 0x%08lx, %ld bytes", msg.in.image.file_version, msg.in.image.size);
    } else {
        ESP_LOGI(TAG, "no update (status 0x%02x)", msg.in.image.status);
    }
    msg.out.result = EZB_ZCL_STATUS_SUCCESS;
}

} // namespace daibee
