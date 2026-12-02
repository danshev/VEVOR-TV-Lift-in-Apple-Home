#include "lift_ctrl.h"

#include <string.h>

#define SS_MOVING 0x04
#define SS_BAD    0xA0  // 0x80 reset needed (rSt), 0x20 error (Er1)

void lift_ctrl_init(lift_ctrl_t *c, const lift_cfg_t *cfg)
{
    memset(c, 0, sizeof(*c));
    c->cfg = *cfg;
    c->phase = LIFT_IDLE;
}

static uint32_t elapsed(uint32_t now, uint32_t then)
{
    return now - then;  // unsigned wrap-safe
}

void lift_ctrl_on_frame(lift_ctrl_t *c, bool height_valid, uint16_t height, uint8_t ss, uint32_t now_ms)
{
    c->ss = ss;
    c->last_frame_ms = now_ms;
    if ((ss & SS_MOVING) && (c->phase == LIFT_MOVING_UP || c->phase == LIFT_MOVING_DOWN)) {
        c->box_acked = true;
    }
    if (!height_valid) {
        return;  // heartbeat: keeps the watchdog fed, carries flags but no height
    }
    if (!c->have_frame || height != c->height) {
        if (c->have_frame && c->phase != LIFT_IDLE) {
            c->saw_motion = true;
        }
        c->last_change_ms = now_ms;
    }
    c->height = height;
    c->have_frame = true;
}

static bool frames_fresh(const lift_ctrl_t *c, uint32_t now_ms)
{
    return c->have_frame && elapsed(now_ms, c->last_frame_ms) <= c->cfg.frame_timeout_ms;
}

bool lift_ctrl_ready(const lift_ctrl_t *c, uint32_t now_ms)
{
    return frames_fresh(c, now_ms) && (c->ss & SS_BAD) == 0;
}

static uint16_t clamp_target(const lift_cfg_t *cfg, uint16_t t)
{
    if (t < cfg->bottom) return cfg->bottom;
    if (t > cfg->top) return cfg->top;
    return t;
}

// ---- Duty cycle -------------------------------------------------------------

#define DUTY_OVERHEAD_MS 1500  // start delay (~0.4 s) plus the stop after Release (~1 s)

static void duty_update(lift_ctrl_t *c, uint32_t now_ms)
{
    if (!c->duty_started) {
        c->duty_started = true;
        c->duty_last_ms = now_ms;
        return;
    }
    uint32_t dt = elapsed(now_ms, c->duty_last_ms);
    c->duty_last_ms = now_ms;
    if (c->phase != LIFT_IDLE) {  // E1/E2 sent until the box has stopped
        uint64_t used = (uint64_t)c->duty_used_us + (uint64_t)dt * 1000;
        c->duty_used_us = used > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)used;
    } else if (c->cfg.duty_off_ms > 0) {
        uint64_t rest = (uint64_t)dt * 1000 * c->cfg.duty_on_ms / c->cfg.duty_off_ms;
        c->duty_used_us = rest >= c->duty_used_us ? 0 : c->duty_used_us - (uint32_t)rest;
    }
}

uint32_t lift_ctrl_duty_used_ms(lift_ctrl_t *c, uint32_t now_ms)
{
    duty_update(c, now_ms);
    return c->duty_used_us / 1000;
}

uint32_t lift_ctrl_duty_need_ms(const lift_ctrl_t *c, uint16_t target)
{
    uint16_t t = clamp_target(&c->cfg, target);
    bool up = t > c->height;
    uint32_t dist = up ? (uint32_t)(t - c->height) : (uint32_t)(c->height - t);
    uint32_t cps = up ? c->cfg.speed_up_cps : c->cfg.speed_down_cps;
    if (cps == 0) cps = 50;
    return dist * 1000 / cps + DUTY_OVERHEAD_MS;
}

uint32_t lift_ctrl_duty_wait_ms(lift_ctrl_t *c, uint16_t target, uint32_t now_ms)
{
    if (c->cfg.duty_on_ms == 0) {
        return 0;
    }
    uint32_t used = lift_ctrl_duty_used_ms(c, now_ms);
    uint32_t need = lift_ctrl_duty_need_ms(c, target);
    if (used + need <= c->cfg.duty_on_ms) {
        return 0;
    }
    uint64_t excess = (uint64_t)(used + need - c->cfg.duty_on_ms);
    return (uint32_t)(excess * c->cfg.duty_off_ms / c->cfg.duty_on_ms);
}

void lift_ctrl_duty_restore(lift_ctrl_t *c, uint32_t used_ms, uint32_t now_ms)
{
    duty_update(c, now_ms);
    if (used_ms > c->cfg.duty_on_ms * 2) used_ms = c->cfg.duty_on_ms * 2;
    if (used_ms * 1000 > c->duty_used_us) c->duty_used_us = used_ms * 1000;
}

// ---- Moves ------------------------------------------------------------------

bool lift_ctrl_go_to(lift_ctrl_t *c, uint16_t target, uint32_t now_ms)
{
    if (!lift_ctrl_ready(c, now_ms)) {
        c->last_refusal = LIFT_REFUSE_NOT_READY;
        return false;
    }
    if (c->cfg.duty_on_ms > 0 && lift_ctrl_duty_wait_ms(c, target, now_ms) > 0) {
        c->last_refusal = LIFT_REFUSE_DUTY;  // the current move (if any) carries on
        return false;
    }
    c->last_refusal = LIFT_REFUSE_NONE;
    c->target = clamp_target(&c->cfg, target);
    c->pending_go = true;
    c->pending_stop = false;
    return true;
}

void lift_ctrl_stop(lift_ctrl_t *c)
{
    c->pending_go = false;
    c->pending_stop = true;
}

static lift_send_t begin_release(lift_ctrl_t *c, lift_end_t why, uint32_t now_ms)
{
    c->phase = LIFT_STOPPING;
    c->stopping_reason = why;
    c->last_release_ms = now_ms;
    c->last_change_ms = now_ms;  // settle timer starts now
    return LIFT_SEND_RELEASE;
}

static bool is_limit(const lift_ctrl_t *c, uint16_t t)
{
    return t == c->cfg.top || t == c->cfg.bottom;
}

static lift_send_t start_move(lift_ctrl_t *c, uint32_t now_ms)
{
    c->pending_go = false;
    int32_t diff = (int32_t)c->target - (int32_t)c->height;
    if (diff <= (int32_t)c->cfg.tolerance && diff >= -(int32_t)c->cfg.tolerance) {
        c->last_end = LIFT_END_ARRIVED;
        return LIFT_SEND_NONE;
    }
    c->phase = diff > 0 ? LIFT_MOVING_UP : LIFT_MOVING_DOWN;
    c->move_start_ms = now_ms;
    c->last_change_ms = now_ms;
    c->move_start_height = c->height;
    c->saw_motion = false;
    c->box_acked = false;
    c->last_end = LIFT_END_NONE;
    return diff > 0 ? LIFT_SEND_UP : LIFT_SEND_DOWN;
}

lift_send_t lift_ctrl_tick(lift_ctrl_t *c, uint32_t now_ms)
{
    const lift_cfg_t *k = &c->cfg;
    duty_update(c, now_ms);

    switch (c->phase) {
    case LIFT_IDLE:
        c->pending_stop = false;
        if (c->pending_go) {
            if (!lift_ctrl_ready(c, now_ms)) {
                c->pending_go = false;
                c->last_end = frames_fresh(c, now_ms) ? LIFT_END_BOX_FLAG : LIFT_END_NO_FRAMES;
                return LIFT_SEND_NONE;
            }
            return start_move(c, now_ms);
        }
        return LIFT_SEND_NONE;

    case LIFT_MOVING_UP:
    case LIFT_MOVING_DOWN: {
        bool up = c->phase == LIFT_MOVING_UP;
        // A Release before the box has acknowledged Up/Down is ignored, and the lift
        // runs on until the retry. Hold normal releases until the moving flag shows
        // (or start_timeout_ms passes). Safety releases below don't wait.
        bool may_release = c->box_acked || c->saw_motion || elapsed(now_ms, c->move_start_ms) > k->start_timeout_ms;
        if (c->pending_stop && may_release) {
            c->pending_stop = false;
            return begin_release(c, LIFT_END_STOPPED, now_ms);
        }
        if (!frames_fresh(c, now_ms)) {
            return begin_release(c, LIFT_END_NO_FRAMES, now_ms);
        }
        if (c->ss & SS_BAD) {
            return begin_release(c, LIFT_END_BOX_FLAG, now_ms);
        }
        if (elapsed(now_ms, c->move_start_ms) > k->max_move_ms) {
            return begin_release(c, LIFT_END_TIMEOUT, now_ms);
        }
        if (!c->saw_motion && elapsed(now_ms, c->move_start_ms) > k->start_timeout_ms) {
            return begin_release(c, LIFT_END_NO_START, now_ms);
        }
        if (c->saw_motion && elapsed(now_ms, c->last_change_ms) > k->stall_ms) {
            // Stopped by itself. At a limit that we were heading for, that's success.
            int32_t off = (int32_t)c->target - (int32_t)c->height;
            if (off < 0) off = -off;
            bool done = is_limit(c, c->target) && off <= (int32_t)(k->tolerance + k->coast);
            return begin_release(c, done ? LIFT_END_ARRIVED : LIFT_END_STALL, now_ms);
        }
        if (!may_release) {
            return LIFT_SEND_NONE;  // safety checks above still apply
        }
        if (c->pending_go) {
            // Target changed mid-move. Same direction: carry on. Reversal: stop first.
            bool want_up = c->target > c->height;
            if (want_up != up) {
                return begin_release(c, LIFT_END_STOPPED, now_ms);  // pending_go stays set
            }
            c->pending_go = false;
        }
        // Heading for a limit: let the box stop itself at its end stop, so a full
        // raise or lower reaches the true end. Otherwise release early by `coast`.
        if (!is_limit(c, c->target)) {
            int32_t remaining = up ? (int32_t)c->target - c->height : (int32_t)c->height - c->target;
            if (remaining <= (int32_t)k->coast) {
                return begin_release(c, LIFT_END_ARRIVED, now_ms);
            }
        }
        return LIFT_SEND_NONE;
    }

    case LIFT_STOPPING:
        if (c->pending_stop) {
            c->pending_stop = false;  // already stopping
            c->pending_go = false;
            c->stopping_reason = LIFT_END_STOPPED;
        }
        // Stopped once the box clears its moving flag and the height has settled.
        if ((c->ss & SS_MOVING) == 0 && elapsed(now_ms, c->last_change_ms) >= k->settle_ms) {
            c->phase = LIFT_IDLE;
            c->last_end = c->stopping_reason;
            if (c->pending_go && lift_ctrl_ready(c, now_ms)) {
                return start_move(c, now_ms);  // the second half of a reversal
            }
            c->pending_go = false;
            return LIFT_SEND_NONE;
        }
        if (elapsed(now_ms, c->last_release_ms) >= k->release_retry_ms) {
            c->last_release_ms = now_ms;
            return LIFT_SEND_RELEASE;  // keep asking until it has stopped
        }
        return LIFT_SEND_NONE;
    }
    return LIFT_SEND_NONE;
}

const char *lift_end_name(lift_end_t e)
{
    switch (e) {
    case LIFT_END_NONE:      return "none";
    case LIFT_END_ARRIVED:   return "arrived";
    case LIFT_END_STOPPED:   return "stopped";
    case LIFT_END_NO_FRAMES: return "no status frames";
    case LIFT_END_NO_START:  return "lift did not start";
    case LIFT_END_STALL:     return "stalled";
    case LIFT_END_TIMEOUT:   return "move timed out";
    case LIFT_END_BOX_FLAG:  return "box reported rSt/error";
    }
    return "?";
}

const char *lift_phase_name(lift_phase_t p)
{
    switch (p) {
    case LIFT_IDLE:        return "idle";
    case LIFT_MOVING_UP:   return "moving up";
    case LIFT_MOVING_DOWN: return "moving down";
    case LIFT_STOPPING:    return "stopping";
    }
    return "?";
}

uint16_t lift_height_to_closed100ths(const lift_cfg_t *cfg, uint16_t height)
{
    height = clamp_target(cfg, height);
    uint32_t span = (uint32_t)(cfg->top - cfg->bottom);
    if (span == 0) return 0;
    return (uint16_t)(((uint32_t)(cfg->top - height) * 10000u + span / 2) / span);
}

uint16_t lift_closed100ths_to_height(const lift_cfg_t *cfg, uint16_t closed100ths)
{
    if (closed100ths > 10000) closed100ths = 10000;
    uint32_t span = (uint32_t)(cfg->top - cfg->bottom);
    return (uint16_t)(cfg->top - (span * closed100ths + 5000u) / 10000u);
}
