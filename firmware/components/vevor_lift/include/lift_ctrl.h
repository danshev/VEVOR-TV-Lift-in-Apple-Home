// Closed-loop "go to height" controller for the VEVOR lift.
//
// The box moves on a single command and keeps moving until it gets a release
// (E3) or reaches a limit. The handset sends E1/E2 once per press and E3 once on
// release (notes/RESEARCH.md section 4b). So this controller sends Up or Down
// once, watches the height in the status frames, and sends Release early enough
// that the lift coasts to the target.
//
// Safety rules, all enforced here:
//   - Refuse to start unless status frames are fresh and the box reports a
//     normal state (no rSt, no error).
//   - Every move ends with Release. Release is re-sent until the box reports
//     that it has stopped. A normal Release (arrived, stop, reversal) waits until
//     the box has reported moving: one sent 20 ms after Down was ignored.
//   - Stop (send Release) if status frames stop arriving, if the lift doesn't
//     start moving, if it stalls, if the box raises a flag, or if a move runs
//     too long.
//   - Duty cycle: the motor isn't rated for continuous running (VEVOR: "cannot
//     work all the time without stopping"; comparable lifts: 10 %, 2 min on and
//     18 min off). Motor time fills an allowance of duty_on_ms that drains at
//     duty_on_ms per duty_off_ms of rest. A move, or a new target mid-move, is
//     refused if its estimated run time doesn't fit. A move already running is
//     never cut short by this.
//
// Plain C with no ESP-IDF calls. The caller owns timing and the UART: feed it
// frames and ticks, and send whatever lift_ctrl_tick() returns.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t bottom;             // height counts when fully lowered
    uint16_t top;                // height counts when fully raised
    uint16_t coast;              // counts the lift travels after Release
    uint16_t tolerance;          // |height - target| <= tolerance counts as arrived
    uint32_t frame_timeout_ms;   // no status frame for this long -> not safe to move
    uint32_t start_timeout_ms;   // no motion this long after a start -> give up
    uint32_t stall_ms;           // height unchanged this long while moving -> stopped
    uint32_t max_move_ms;        // hard cap on any single move
    uint32_t release_retry_ms;   // re-send Release at this interval until stopped
    uint32_t settle_ms;          // height stable this long after Release -> stopped
    uint32_t duty_on_ms;         // run-time allowance (0 = no duty-cycle limit)
    uint32_t duty_off_ms;        // rest that fully refills it
    uint16_t speed_up_cps;       // counts/s going up, for run-time estimates
    uint16_t speed_down_cps;     // counts/s going down
} lift_cfg_t;

// Why the last lift_ctrl_go_to() was refused.
typedef enum {
    LIFT_REFUSE_NONE,
    LIFT_REFUSE_NOT_READY,  // no fresh frames, or the box reports rSt/error
    LIFT_REFUSE_DUTY,       // the motor needs to rest (duty cycle)
} lift_refuse_t;

typedef enum {
    LIFT_IDLE,
    LIFT_MOVING_UP,
    LIFT_MOVING_DOWN,
    LIFT_STOPPING,  // Release sent, waiting for the lift to settle
} lift_phase_t;

// Why the last move ended.
typedef enum {
    LIFT_END_NONE,
    LIFT_END_ARRIVED,    // reached the target (or a limit when the target was the limit)
    LIFT_END_STOPPED,    // stop requested
    LIFT_END_NO_FRAMES,  // status frames stopped arriving
    LIFT_END_NO_START,   // the lift never started moving
    LIFT_END_STALL,      // the lift stopped moving short of the target
    LIFT_END_TIMEOUT,    // move took longer than max_move_ms
    LIFT_END_BOX_FLAG,   // the box raised rSt or an error during the move
} lift_end_t;

// What the caller must transmit now.
typedef enum {
    LIFT_SEND_NONE,
    LIFT_SEND_UP,       // 55 AA E1 E1 E1
    LIFT_SEND_DOWN,     // 55 AA E2 E2 E2
    LIFT_SEND_RELEASE,  // 55 AA E3 E3 E3
} lift_send_t;

typedef struct {
    lift_cfg_t cfg;
    lift_phase_t phase;
    lift_end_t last_end;
    uint16_t target;

    // Latest observation from the box.
    bool have_frame;
    uint16_t height;
    uint8_t ss;
    uint32_t last_frame_ms;

    // Bookkeeping for the current move.
    uint32_t move_start_ms;
    uint32_t last_change_ms;
    uint32_t last_release_ms;
    uint16_t move_start_height;
    bool saw_motion;
    bool box_acked;     // the box has reported its moving flag for this move
    bool pending_go;    // a target is waiting to be started
    bool pending_stop;  // a stop request is waiting to be applied
    lift_end_t stopping_reason;

    // Duty cycle.
    uint32_t duty_used_us;  // motor time not yet rested off
    uint32_t duty_last_ms;  // when duty_used_us was last brought up to date
    bool duty_started;
    lift_refuse_t last_refusal;
} lift_ctrl_t;

void lift_ctrl_init(lift_ctrl_t *c, const lift_cfg_t *cfg);

// Feed every height frame (and heartbeat, with height_valid = false).
void lift_ctrl_on_frame(lift_ctrl_t *c, bool height_valid, uint16_t height, uint8_t ss, uint32_t now_ms);

// True when it is safe to start a move now.
bool lift_ctrl_ready(const lift_ctrl_t *c, uint32_t now_ms);

// Request a move. The target is clamped to [bottom, top]. Returns false (and
// does nothing) if the box isn't ready or the motor must rest; last_refusal says
// which. While moving, the target can be changed; a reversal stops first and
// then starts the other way.
bool lift_ctrl_go_to(lift_ctrl_t *c, uint16_t target, uint32_t now_ms);

// Duty cycle. used = motor time still counted against the allowance. need = the
// estimated run time from the current height to target. wait = how long until a
// move to target would be allowed (0 = now).
uint32_t lift_ctrl_duty_used_ms(lift_ctrl_t *c, uint32_t now_ms);
uint32_t lift_ctrl_duty_need_ms(const lift_ctrl_t *c, uint16_t target);
uint32_t lift_ctrl_duty_wait_ms(lift_ctrl_t *c, uint16_t target, uint32_t now_ms);
// Restore after a reboot (e.g. from flash). With no clock across the reboot, assume
// no rest happened while it was off.
void lift_ctrl_duty_restore(lift_ctrl_t *c, uint32_t used_ms, uint32_t now_ms);

// Request a stop. Safe to call at any time.
void lift_ctrl_stop(lift_ctrl_t *c);

// Run the state machine. Call every 10-50 ms and transmit the result.
lift_send_t lift_ctrl_tick(lift_ctrl_t *c, uint32_t now_ms);

const char *lift_end_name(lift_end_t e);
const char *lift_phase_name(lift_phase_t p);

// Matter WindowCovering positions are in 1/100 % where 0 = fully open and
// 10000 = fully closed. "Open" here means the TV is fully raised.
uint16_t lift_height_to_closed100ths(const lift_cfg_t *cfg, uint16_t height);
uint16_t lift_closed100ths_to_height(const lift_cfg_t *cfg, uint16_t closed100ths);
