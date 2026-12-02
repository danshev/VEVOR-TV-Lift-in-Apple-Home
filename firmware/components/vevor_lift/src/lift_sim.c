#include "lift_sim.h"

#include <string.h>

void lift_sim_init(lift_sim_t *s, const lift_sim_cfg_t *cfg, uint32_t now_ms)
{
    memset(s, 0, sizeof(*s));
    s->cfg = *cfg;
    s->pos_milli = (int32_t)cfg->start_height * 1000;
    s->in_rst = cfg->start_in_rst;
    s->last_ms = now_ms;
    s->next_frame_ms = now_ms + cfg->frame_period_ms;
}

uint16_t lift_sim_height(const lift_sim_t *s)
{
    return (uint16_t)((s->pos_milli + 500) / 1000);
}

void lift_sim_command(lift_sim_t *s, uint8_t op)
{
    switch (op) {
    case 0xE1:  // Up. Ignored while the box needs a reset, as on the real unit.
        if (!s->in_rst && !s->resetting) {
            if (s->dir == 0) {
                s->delay_left_ms = s->cfg.start_delay_ms;
                s->ack_left_ms = s->cfg.start_ack_ms;
            }
            s->dir = +1;
            s->last_dir = +1;
            s->coast_left_milli = 0;
        }
        break;
    case 0xE2:  // Down. In rSt this starts the reset drive to the bottom.
        if (s->in_rst) {
            s->in_rst = false;
            s->resetting = true;
        }
        if (s->dir == 0) {
            s->delay_left_ms = s->cfg.start_delay_ms;
            s->ack_left_ms = s->cfg.start_ack_ms;
        }
        s->dir = -1;
        s->last_dir = -1;
        s->coast_left_milli = 0;
        break;
    case 0xE3:  // Release: coast a little, then stop. The reset drive ignores it.
        if (s->ignore_releases > 0) {
            s->ignore_releases--;
            break;
        }
        if (s->ack_left_ms > 0) {
            break;  // too soon after Up/Down: ours ran on until the next E3 (2026-12-01)
        }
        // A Release while already coasting restarts the slow-down, as on our unit:
        // E3 every 300 ms kept it creeping for a minute (bus test 2, 2026-12-01).
        if (s->dir != 0 && !s->resetting) {
            s->coast_left_milli = (int32_t)s->cfg.coast * 1000 + 1;
        }
        break;
    default:
        break;
    }
}

static void advance(lift_sim_t *s, uint32_t dt_ms)
{
    if (s->dir == 0) {
        return;
    }
    s->ack_left_ms = dt_ms < s->ack_left_ms ? s->ack_left_ms - dt_ms : 0;
    if (s->delay_left_ms > 0) {  // the box's soft start: driving, not moving yet
        uint32_t d = dt_ms < s->delay_left_ms ? dt_ms : s->delay_left_ms;
        s->delay_left_ms -= d;
        dt_ms -= d;
        if (dt_ms == 0) {
            return;  // not moving yet (the limit checks below would read "at the limit" as "arrived")
        }
    }
    if (s->jammed) {  // drives without moving; a Release still ends the attempt
        if (s->coast_left_milli > 0) {
            s->coast_left_milli = 0;
            s->dir = 0;
        }
        return;
    }
    uint32_t cps = (s->dir < 0 && s->cfg.speed_down_cps) ? s->cfg.speed_down_cps : s->cfg.speed_cps;
    int32_t step = (int32_t)(cps * dt_ms);  // milli-counts
    if (s->coast_left_milli > 0) {
        if (step >= s->coast_left_milli) {
            step = s->coast_left_milli - 1;
            s->coast_left_milli = 0;
            s->dir = 0;
        } else {
            s->coast_left_milli -= step;
        }
    }
    s->pos_milli += s->dir * step;
    int32_t lo = (int32_t)s->cfg.bottom * 1000, hi = (int32_t)s->cfg.top * 1000;
    if (s->pos_milli <= lo) {
        s->pos_milli = lo;
        s->dir = 0;
        s->coast_left_milli = 0;
        s->resetting = false;  // reset drive finishes at the bottom
    } else if (s->pos_milli >= hi) {
        s->pos_milli = hi;
        s->dir = 0;
        s->coast_left_milli = 0;
    }
}

bool lift_sim_step(lift_sim_t *s, uint32_t now_ms, vevor_frame_t *out)
{
    advance(s, now_ms - s->last_ms);
    s->last_ms = now_ms;
    if ((int32_t)(now_ms - s->next_frame_ms) < 0) {
        return false;
    }
    s->next_frame_ms += s->cfg.frame_period_ms;
    if (s->mute) {
        return false;
    }

    uint8_t dirbits = s->last_dir > 0 ? 0x02 : s->last_dir < 0 ? 0x01 : 0x00;
    uint8_t ss = 0;
    if (s->in_rst) ss = 0x80;
    if (s->resetting) ss = 0x84;
    if (s->dir != 0 && s->ack_left_ms == 0) ss |= 0x04;  // a jammed box still says it's driving

    // Ten height frames, then a heartbeat, as captured on our unit.
    bool heartbeat = (s->frame_no % 11) == 10;
    s->frame_no++;
    uint16_t h = lift_sim_height(s);
    uint8_t raw[VEVOR_FRAME_LEN] = {0x55, 0xAA, (uint8_t)((heartbeat ? 0x9C : 0xAC) | dirbits),
                                    heartbeat ? 0 : (uint8_t)(h & 0xFF), heartbeat ? 0 : (uint8_t)(h >> 8), ss};
    // Run the bytes through the real parser so the simulator can't drift from it.
    vevor_parser_t p;
    vevor_parser_init(&p);
    for (int i = 0; i < VEVOR_FRAME_LEN; i++) {
        if (vevor_parser_feed(&p, raw[i], out)) {
            return true;
        }
    }
    return false;
}
