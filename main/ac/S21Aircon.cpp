#include "ac/S21Aircon.h"

#include "esp_log.h"
#include "sdkconfig.h"

namespace daibee {

static const char *TAG = "S21Aircon";

#ifdef CONFIG_DAIBEE_S21_POLL_MS
static constexpr TickType_t kPollPeriod = pdMS_TO_TICKS(CONFIG_DAIBEE_S21_POLL_MS);
#else
static constexpr TickType_t kPollPeriod = pdMS_TO_TICKS(3000);
#endif

// Mark the aircon offline after this many poll cycles without any valid answer.
static constexpr int kOfflineAfterFailedPolls = 3;

// ---------------------------------------------------------------------------
// Protocol codec - port from Faikout
// ---------------------------------------------------------------------------
namespace S21Codec {

// TODO(port): replace with the real poll set, e.g. basic status + room/outdoor temperature.
const char   kPollQueries[][2] = {{'F', '1'}};
const size_t kPollQueryCount   = sizeof(kPollQueries) / sizeof(kPollQueries[0]);

bool decode(const S21Frame &response, AcState &state)
{
    // TODO(port): decode response.cmd / response.payload into `state`
    //             (power, mode, setpoint, fan, swing, temperatures ...).
    (void)state;
    ESP_LOGW(TAG, "no decoder for response %c%c (%u bytes) yet", response.cmd[0], response.cmd[1],
             static_cast<unsigned>(response.length));
    return false;
}

size_t encode(const AcState &target, S21Frame *out, size_t maxFrames)
{
    // TODO(port): build the control frame(s) for power/mode/setpoint/fan and swing/powerful/econo.
    (void)target;
    (void)out;
    (void)maxFrames;
    ESP_LOGW(TAG, "no encoder yet, command ignored");
    return 0;
}

} // namespace S21Codec

// ---------------------------------------------------------------------------

void S21Aircon::start(StateListener listener)
{
    listener_ = std::move(listener);
    queue_    = xQueueCreate(8, sizeof(AcCommand));
    configASSERT(queue_);

    if (!link_.init(cfg_)) {
        ESP_LOGE(TAG, "S21 link not available, backend stays offline");
    }
    xTaskCreate(&S21Aircon::taskEntry, "s21", 4096, this, 5, nullptr);
}

bool S21Aircon::submit(const AcCommand &cmd)
{
    return queue_ && xQueueSend(queue_, &cmd, 0) == pdTRUE;
}

void S21Aircon::taskEntry(void *self)
{
    static_cast<S21Aircon *>(self)->run();
}

void S21Aircon::run()
{
    publishIfChanged(); // report "offline" right away

    TickType_t lastPoll = xTaskGetTickCount() - kPollPeriod;
    AcCommand  cmd;
    for (;;) {
        TickType_t elapsed = xTaskGetTickCount() - lastPoll;
        TickType_t wait    = elapsed >= kPollPeriod ? 0 : kPollPeriod - elapsed;

        // Commands wake the task immediately; otherwise poll on schedule.
        if (xQueueReceive(queue_, &cmd, wait) == pdTRUE) {
            send(cmd);
            poll(); // read back what the aircon actually applied
            lastPoll = xTaskGetTickCount();
        } else {
            poll();
            lastPoll = xTaskGetTickCount();
        }
    }
}

void S21Aircon::poll()
{
    bool anyOk = false;
    for (size_t i = 0; i < S21Codec::kPollQueryCount; ++i) {
        S21Frame req;
        req.cmd[0] = S21Codec::kPollQueries[i][0];
        req.cmd[1] = S21Codec::kPollQueries[i][1];

        S21Frame  rsp;
        S21Result res = link_.transact(req, rsp);
        if (res != S21Result::Ok) {
            ESP_LOGD(TAG, "%c%c: %s", req.cmd[0], req.cmd[1], toString(res));
            continue;
        }
        anyOk |= S21Codec::decode(rsp, state_);
    }

    if (anyOk) {
        failedPolls_  = 0;
        state_.online = true;
    } else if (++failedPolls_ >= kOfflineAfterFailedPolls) {
        state_.online = false;
    }
    publishIfChanged();
}

void S21Aircon::send(const AcCommand &cmd)
{
    AcState target = state_;
    cmd.applyTo(target);
    target.setpoint = clampSetpoint(target.setpoint);

    S21Frame frames[4];
    size_t   count = S21Codec::encode(target, frames, 4);
    for (size_t i = 0; i < count; ++i) {
        S21Frame  rsp;
        S21Result res = link_.transact(frames[i], rsp, /*expectResponse=*/false);
        if (res != S21Result::Ok) {
            ESP_LOGW(TAG, "control %c%c failed: %s", frames[i].cmd[0], frames[i].cmd[1], toString(res));
        }
    }
}

void S21Aircon::publishIfChanged()
{
    if (havePublished_ && published_ == state_) {
        return;
    }
    published_     = state_;
    havePublished_ = true;
    if (listener_) {
        listener_(state_);
    }
}

} // namespace daibee
