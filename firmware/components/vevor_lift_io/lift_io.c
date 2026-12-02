#include "lift_io.h"

#include <stddef.h>

#include "sdkconfig.h"

static const uint8_t kOpcode[] = {0x00, 0xE1, 0xE2, 0xE3};  // indexed by lift_send_t
static const char *kSendName[] = {"", "UP (E1)", "DOWN (E2)", "RELEASE (E3)"};

void lift_io_ctrl_cfg(lift_cfg_t *out)
{
    *out = (lift_cfg_t){
        .bottom = CONFIG_VEVOR_LIFT_BOTTOM,
        .top = CONFIG_VEVOR_LIFT_TOP,
        .coast = CONFIG_VEVOR_LIFT_COAST,
        .tolerance = 22,           // ~5 mm
        .frame_timeout_ms = 400,   // ~5 missed frames
        .start_timeout_ms = 1500,
        .stall_ms = 1200,
        .max_move_ms = 65000,      // full stroke down is ~50.5 s on our unit
        .release_retry_ms = 1500,  // the box takes ~0.6 s to stop; a faster E3 keeps it creeping
        .settle_ms = 250,
    };
}

const char *lift_io_send_name(lift_send_t cmd)
{
    return (unsigned)cmd < sizeof(kSendName) / sizeof(kSendName[0]) ? kSendName[cmd] : "?";
}

#if CONFIG_VEVOR_LIFT_SIMULATED

static lift_sim_t s_sim;

void lift_io_init(uint32_t now_ms)
{
    const uint32_t span = CONFIG_VEVOR_LIFT_TOP - CONFIG_VEVOR_LIFT_BOTTOM;
    const lift_sim_cfg_t cfg = {
        .bottom = CONFIG_VEVOR_LIFT_BOTTOM,
        .top = CONFIG_VEVOR_LIFT_TOP,
        .start_height = (uint16_t)(CONFIG_VEVOR_LIFT_BOTTOM + span * CONFIG_VEVOR_LIFT_SIM_START_PCT / 100),
        .speed_cps = (uint32_t)CONFIG_VEVOR_LIFT_SIM_SPEED_MM_S * VEVOR_COUNTS_PER_CM / 10,
        .speed_down_cps = (uint32_t)CONFIG_VEVOR_LIFT_SIM_DOWN_SPEED_MM_S * VEVOR_COUNTS_PER_CM / 10,
        .coast = CONFIG_VEVOR_LIFT_COAST,
        .frame_period_ms = 75,
#if CONFIG_VEVOR_LIFT_SIM_START_IN_RST
        .start_in_rst = true,
#else
        .start_in_rst = false,
#endif
        .start_delay_ms = CONFIG_VEVOR_LIFT_SIM_START_DELAY_MS,
    };
    lift_sim_init(&s_sim, &cfg, now_ms);
}

void lift_io_send(lift_send_t cmd)
{
    if (cmd != LIFT_SEND_NONE) {
        lift_sim_command(&s_sim, kOpcode[cmd]);
    }
}

bool lift_io_poll(uint32_t now_ms, vevor_frame_t *out)
{
    return lift_sim_step(&s_sim, now_ms, out);
}

bool lift_io_simulated(void)
{
    return true;
}

lift_sim_t *lift_io_sim(void)
{
    return &s_sim;
}

#elif CONFIG_VEVOR_LIFT_UART
#error "UART transport not written yet: send 55 AA op op op on D8 (GPIO19), parse frames from D9 (GPIO20)"
#endif
