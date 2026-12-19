#pragma once
// Zigbee OTA Upgrade client (images served by ZHA from its local OTA folder).
// Based on Espressif's ota_client example. All methods run in the Zigbee task.

#include "esp_zigbee.h"

namespace daibee {

class OtaClient {
public:
    // Add the OTA client cluster to an endpoint descriptor.
    static void addToEndpoint(ezb_af_ep_desc_t ep);

    // Configure block size etc. after the device descriptor is registered.
    static void configure(uint8_t ep);

    // Ask the coordinator for a newer image now, then once a day.
    static void startPeriodicQuery(uint8_t ep);

    static void onProgress(ezb_zcl_ota_upgrade_client_progress_message_t &msg);
    static void onQueryNextImageRsp(ezb_zcl_ota_upgrade_query_next_image_rsp_message_t &msg);

    // Every received ZCL frame passes here first. Answers the server's ImageNotify
    // (sent when "Install" is clicked in ZHA) with a QueryNextImageRequest.
    // Never consumes the frame.
    static bool onRawFrame(const ezb_zcl_raw_frame_t *frame);
};

} // namespace daibee
