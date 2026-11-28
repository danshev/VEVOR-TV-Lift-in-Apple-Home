#include "lift_service.h"

#include <stdlib.h>

#include <app-common/zap-generated/attributes/Accessors.h>
#include <esp_log.h>
#include <esp_matter.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <platform/PlatformManager.h>

extern "C" {
#include "lift_ctrl.h"
#include "lift_sim.h"
}

using namespace chip::app::Clusters;
using namespace chip::app::Clusters::WindowCovering;

static const char *TAG = "lift";

// ---------------------------------------------------------------------------
// Configuration. Heights are yepher's measured range (73.0 to 173.0 cm at 44
// counts/cm). Speed, coast and timeouts are placeholders until the replacement
// lift is measured (capture plan section 3).
// ---------------------------------------------------------------------------
static const lift_cfg_t kCfg = {
    .bottom = 3212,
    .top = 7613,
    .coast = 22,               // ~5 mm
    .tolerance = 22,           // ~5 mm
    .frame_timeout_ms = 400,   // ~5 missed frames
    .start_timeout_ms = 1500,
    .stall_ms = 1200,
    .max_move_ms = 90000,
    .release_retry_ms = 300,
    .settle_ms = 250,
};

// The simulated box. Set to 0 once the UART transport replaces it.
#define LIFT_SIMULATED 1
static const lift_sim_cfg_t kSimCfg = {
    .bottom = 3212,
    .top = 7613,
    .start_height = 3212,
    .speed_cps = 110,          // ~2.5 cm/s: a full raise takes ~40 s
    .coast = 22,
    .frame_period_ms = 75,
    .start_in_rst = false,
};

static const uint8_t kOpcode[] = {0x00, 0xE1, 0xE2, 0xE3};  // indexed by lift_send_t
static const char *kSendName[] = {"", "UP (E1)", "DOWN (E2)", "RELEASE (E3)"};

// ---------------------------------------------------------------------------
// Shared state: written by the lift task, read by the Matter thread.
// ---------------------------------------------------------------------------
struct snapshot_t {
    bool have_frame;
    uint16_t height;
    uint8_t ss;
    lift_phase_t phase;
    lift_end_t last_end;
};

static SemaphoreHandle_t s_mutex;
static lift_ctrl_t s_ctrl;
static lift_sim_t s_sim;
static snapshot_t s_snap;
static chip::EndpointId s_endpoint;

static uint32_t now_ms()
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static int raised_pct(uint16_t closed100ths)
{
    return 100 - (closed100ths + 50) / 100;  // Apple Home's number
}

// ---------------------------------------------------------------------------
// Matter thread: copy the lift's state into the WindowCovering attributes.
// ---------------------------------------------------------------------------
static void sync_to_matter(intptr_t)
{
    snapshot_t s;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s = s_snap;
    xSemaphoreGive(s_mutex);
    if (!s.have_frame) {
        return;
    }

    NPercent100ths target;
    Attributes::TargetPositionLiftPercent100ths::Get(s_endpoint, target);
    uint16_t cur = lift_height_to_closed100ths(&kCfg, s.height);
    bool fix_target = false;

    if (s.phase == LIFT_IDLE) {
        bool near_target = !target.IsNull() &&
            abs((int)s.height - (int)lift_closed100ths_to_height(&kCfg, target.Value())) <= 2 * kCfg.tolerance;
        if (s.last_end == LIFT_END_ARRIVED && near_target) {
            cur = target.Value();  // report exactly what was asked for
        } else {
            fix_target = target.IsNull() || target.Value() != cur;  // stopped short, or moved by something else
        }
    }

    NPercent100ths current;
    Attributes::CurrentPositionLiftPercent100ths::Get(s_endpoint, current);
    if (current.IsNull() || current.Value() != cur) {
        LiftPositionSet(s_endpoint, NPercent100ths(cur));
    }
    if (fix_target) {
        Attributes::TargetPositionLiftPercent100ths::Set(s_endpoint, NPercent100ths(cur));
    }
}

// ---------------------------------------------------------------------------
// Matter thread: commands from Apple Home.
// ---------------------------------------------------------------------------
class LiftDelegate : public Delegate {
public:
    CHIP_ERROR HandleMovement(WindowCoveringType type) override
    {
        if (type != WindowCoveringType::Lift) {
            return CHIP_NO_ERROR;
        }
        NPercent100ths target;
        Attributes::TargetPositionLiftPercent100ths::Get(s_endpoint, target);
        if (target.IsNull()) {
            return CHIP_NO_ERROR;
        }
        uint16_t height = lift_closed100ths_to_height(&kCfg, target.Value());
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        bool ok = lift_ctrl_go_to(&s_ctrl, height, now_ms());
        uint8_t ss = s_ctrl.ss;
        bool have_frame = s_ctrl.have_frame;
        uint16_t now_height = s_ctrl.height;
        xSemaphoreGive(s_mutex);
        if (ok) {
            ESP_LOGI(TAG, "Home: go to %d%% raised (height %u)", raised_pct(target.Value()), height);
            return CHIP_NO_ERROR;
        }
        ESP_LOGW(TAG, "Home: go to %d%% refused, box not ready (%s, SS %02X)", raised_pct(target.Value()),
                 have_frame ? "rSt or error" : "no status frames", ss);
        if (have_frame) {  // snap the target back to where the lift really is
            Attributes::TargetPositionLiftPercent100ths::Set(
                s_endpoint, NPercent100ths(lift_height_to_closed100ths(&kCfg, now_height)));
        }
        return CHIP_ERROR_INCORRECT_STATE;
    }

    CHIP_ERROR HandleStopMotion() override
    {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        lift_ctrl_stop(&s_ctrl);
        xSemaphoreGive(s_mutex);
        ESP_LOGI(TAG, "Home: stop");
        return CHIP_NO_ERROR;  // the cluster then sets target = current
    }
};

static LiftDelegate s_delegate;

Delegate *lift_service_delegate()
{
    return &s_delegate;
}

// ---------------------------------------------------------------------------
// Lift task: the control loop.
// ---------------------------------------------------------------------------
static void transport_send(lift_send_t out)
{
#if LIFT_SIMULATED
    lift_sim_command(&s_sim, kOpcode[out]);
#else
#error "UART transport not written yet: send 55 AA op op op on D8 (GPIO19)"
#endif
}

static bool transport_poll(uint32_t now, vevor_frame_t *f)
{
#if LIFT_SIMULATED
    return lift_sim_step(&s_sim, now, f);
#endif
}

static void lift_task(void *)
{
    TickType_t wake = xTaskGetTickCount();
    lift_phase_t logged_phase = LIFT_IDLE;
    lift_end_t logged_end = LIFT_END_NONE;
    uint32_t last_sync = 0;
    uint16_t synced_height = 0;

    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(20));
        uint32_t now = now_ms();

        xSemaphoreTake(s_mutex, portMAX_DELAY);
        vevor_frame_t f;
        if (transport_poll(now, &f) && (f.kind == VEVOR_STATUS || f.kind == VEVOR_HEARTBEAT)) {
            lift_ctrl_on_frame(&s_ctrl, f.kind == VEVOR_STATUS, f.height, f.ss, now);
        }
        lift_send_t out = lift_ctrl_tick(&s_ctrl, now);
        if (out != LIFT_SEND_NONE) {
            transport_send(out);
        }
        s_snap = {s_ctrl.have_frame, s_ctrl.height, s_ctrl.ss, s_ctrl.phase, s_ctrl.last_end};
        snapshot_t s = s_snap;
        uint16_t target = s_ctrl.target;
        xSemaphoreGive(s_mutex);

        if (out != LIFT_SEND_NONE) {
            ESP_LOGI(TAG, "send %s at height %u", kSendName[out], s.height);
        }
        bool phase_changed = s.phase != logged_phase;
        if (phase_changed) {
            ESP_LOGI(TAG, "%s -> %s (height %u, target %u)", lift_phase_name(logged_phase), lift_phase_name(s.phase),
                     s.height, target);
            if (s.phase == LIFT_IDLE) {
                ESP_LOGI(TAG, "move ended: %s at height %u (%d%% raised)", lift_end_name(s.last_end), s.height,
                         raised_pct(lift_height_to_closed100ths(&kCfg, s.height)));
            }
            logged_phase = s.phase;
        }
        if (s.last_end != logged_end && s.phase == LIFT_IDLE && !phase_changed) {
            ESP_LOGI(TAG, "request ended: %s", lift_end_name(s.last_end));  // e.g. refused, already there
        }
        logged_end = s.last_end;

        // Push to Matter on any phase change, and at most every 250 ms while the height changes.
        bool height_changed = s.height != synced_height;
        if (s.have_frame && (phase_changed || (height_changed && now - last_sync >= 250) || now - last_sync >= 5000)) {
            synced_height = s.height;
            last_sync = now;
            if (chip::DeviceLayer::PlatformMgr().ScheduleWork(sync_to_matter, 0) != CHIP_NO_ERROR) {
                ESP_LOGW(TAG, "could not schedule a Matter update");
            }
        }
    }
}

void lift_service_init(chip::EndpointId endpoint)
{
    s_endpoint = endpoint;
    s_mutex = xSemaphoreCreateMutex();
    lift_ctrl_init(&s_ctrl, &kCfg);
#if LIFT_SIMULATED
    lift_sim_init(&s_sim, &kSimCfg, now_ms());
    ESP_LOGW(TAG, "SIMULATED lift: no UART, nothing is transmitted to a real box");
#endif
}

void lift_service_start()
{
    xTaskCreate(lift_task, "lift", 4096, nullptr, 6, nullptr);
}
