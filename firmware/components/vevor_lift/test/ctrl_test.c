// Desktop tests: the motion controller driving the simulated box.
//   cc -Wall -Wextra -I../include ../src/*.c ctrl_test.c -o ctrl_test && ./ctrl_test
#include <stdio.h>
#include <stdlib.h>

#include "lift_ctrl.h"
#include "lift_sim.h"

static int failures, checks;
#define CHECK(cond, ...)                                              \
    do {                                                              \
        checks++;                                                     \
        if (!(cond)) {                                                \
            failures++;                                               \
            printf("    FAIL line %d: %s -- ", __LINE__, #cond);      \
            printf(__VA_ARGS__);                                      \
            printf("\n");                                             \
        }                                                             \
    } while (0)

// Same numbers the firmware uses, measured on our unit (notes/RESEARCH.md §4c):
// 26 mm/s up, 20 mm/s down, ~55 counts of coast, 0.4 s before it moves.
static const lift_cfg_t CFG = {
    .bottom = 3212, .top = 7613, .coast = 55, .tolerance = 22,
    .frame_timeout_ms = 400, .start_timeout_ms = 1500, .stall_ms = 1200,
    .max_move_ms = 65000, .release_retry_ms = 1500, .settle_ms = 250,
};
static const lift_sim_cfg_t SIM = {
    .bottom = 3212, .top = 7613, .start_height = 3212, .speed_cps = 114, .speed_down_cps = 88,
    .coast = 55, .frame_period_ms = 75, .start_in_rst = false, .start_delay_ms = 400,
    .start_ack_ms = 90,  // ours shows moving ~90 ms after E1/E2 and ignores an earlier E3
};

typedef struct {
    lift_ctrl_t c;
    lift_sim_t s;
    uint32_t t;
    int sent[4];  // indexed by lift_send_t
    uint32_t first_release_t;
} rig_t;

static void rig_init(rig_t *r, const lift_sim_cfg_t *sim)
{
    r->t = 1000;
    lift_ctrl_init(&r->c, &CFG);
    lift_sim_init(&r->s, sim, r->t);
    for (int i = 0; i < 4; i++) r->sent[i] = 0;
    r->first_release_t = 0;
}

static const uint8_t OPCODE[4] = {0, 0xE1, 0xE2, 0xE3};

static void run(rig_t *r, uint32_t ms)
{
    for (uint32_t end = r->t + ms; r->t < end;) {
        r->t += 10;
        vevor_frame_t f;
        if (lift_sim_step(&r->s, r->t, &f)) {
            lift_ctrl_on_frame(&r->c, f.kind == VEVOR_STATUS, f.height, f.ss, r->t);
        }
        lift_send_t out = lift_ctrl_tick(&r->c, r->t);
        if (out != LIFT_SEND_NONE) {
            r->sent[out]++;
            if (out == LIFT_SEND_RELEASE && r->first_release_t == 0) r->first_release_t = r->t;
            lift_sim_command(&r->s, OPCODE[out]);
        }
    }
}

// Run until the controller is idle again (after at least one tick), or give up.
static void run_until_idle(rig_t *r, uint32_t max_ms)
{
    uint32_t start = r->t;
    do {
        run(r, 10);
    } while (r->c.phase != LIFT_IDLE && r->t - start < max_ms);
}

static int absdiff(int a, int b) { return a > b ? a - b : b - a; }

static void t_go_to_middle(void)
{
    printf("go to 50%% from the bottom\n");
    rig_t r;
    rig_init(&r, &SIM);
    run(&r, 300);
    uint16_t target = lift_closed100ths_to_height(&CFG, 5000);
    CHECK(lift_ctrl_go_to(&r.c, target, r.t), "refused");
    run_until_idle(&r, 60000);
    int h = lift_sim_height(&r.s);
    CHECK(r.c.last_end == LIFT_END_ARRIVED, "end=%s", lift_end_name(r.c.last_end));
    CHECK(absdiff(h, target) <= CFG.tolerance, "height %d target %u", h, target);
    CHECK(r.sent[LIFT_SEND_UP] == 1, "up sent %d times", r.sent[LIFT_SEND_UP]);
    CHECK(r.sent[LIFT_SEND_DOWN] == 0, "down sent");
    CHECK(r.sent[LIFT_SEND_RELEASE] >= 1, "no release");
    printf("    arrived at %d (target %u, off by %d counts = %.1f mm)\n", h, target, h - target,
           (h - target) / 4.4);
}

static void t_full_raise_and_lower(void)
{
    printf("full raise, then full lower (box stops itself at its limits)\n");
    rig_t r;
    rig_init(&r, &SIM);
    run(&r, 300);
    uint32_t t0 = r.t;
    CHECK(lift_ctrl_go_to(&r.c, CFG.top, r.t), "refused");
    run_until_idle(&r, 90000);
    uint32_t up_ms = r.t - t0;
    CHECK(lift_sim_height(&r.s) == CFG.top, "height %u", lift_sim_height(&r.s));
    CHECK(r.c.last_end == LIFT_END_ARRIVED, "end=%s", lift_end_name(r.c.last_end));
    CHECK(r.sent[LIFT_SEND_RELEASE] >= 1, "a move must end with release");
    t0 = r.t;
    CHECK(lift_ctrl_go_to(&r.c, CFG.bottom, r.t), "refused");
    run_until_idle(&r, 90000);
    uint32_t down_ms = r.t - t0;
    CHECK(lift_sim_height(&r.s) == CFG.bottom, "height %u", lift_sim_height(&r.s));
    CHECK(r.c.last_end == LIFT_END_ARRIVED, "end=%s", lift_end_name(r.c.last_end));
    // Measured on our unit: 38.3 s up, 50.1 s down; both well inside max_move_ms.
    CHECK(up_ms > 37000 && up_ms < 41000, "full raise took %u ms", up_ms);
    CHECK(down_ms > 48500 && down_ms < 53000, "full lower took %u ms", down_ms);
    CHECK(down_ms + 10000 < CFG.max_move_ms, "max_move_ms too tight for a full lower");
    printf("    full raise %u ms, full lower %u ms\n", up_ms, down_ms);
}

static void t_stop_mid_move(void)
{
    printf("stop mid-move\n");
    rig_t r;
    rig_init(&r, &SIM);
    run(&r, 300);
    lift_ctrl_go_to(&r.c, CFG.top, r.t);
    run(&r, 5000);
    uint32_t stop_t = r.t;
    lift_ctrl_stop(&r.c);
    run_until_idle(&r, 5000);
    CHECK(r.first_release_t - stop_t <= 20, "release %u ms after stop", r.first_release_t - stop_t);
    CHECK(r.c.last_end == LIFT_END_STOPPED, "end=%s", lift_end_name(r.c.last_end));
    uint16_t h = lift_sim_height(&r.s);
    run(&r, 2000);
    CHECK(lift_sim_height(&r.s) == h, "still moving after stop");
}

static void t_start_delay(void)
{
    printf("box with a 300 ms soft start at 35 mm/s\n");
    lift_sim_cfg_t sim = SIM;
    sim.speed_cps = 154;  // 35 mm/s
    sim.start_delay_ms = 300;
    rig_t r;
    rig_init(&r, &sim);
    run(&r, 300);
    uint32_t t0 = r.t;
    CHECK(lift_ctrl_go_to(&r.c, CFG.top, r.t), "refused");
    run(&r, 250);
    CHECK(lift_sim_height(&r.s) == CFG.bottom, "moved during the start delay");
    run_until_idle(&r, 90000);
    CHECK(lift_sim_height(&r.s) == CFG.top, "height %u", lift_sim_height(&r.s));
    CHECK(r.c.last_end == LIFT_END_ARRIVED, "end=%s", lift_end_name(r.c.last_end));
    uint32_t ms = r.t - t0;
    CHECK(ms > 28600 && ms < 31000, "full raise took %u ms", ms);
    uint16_t target = lift_closed100ths_to_height(&CFG, 5000);
    CHECK(lift_ctrl_go_to(&r.c, target, r.t), "refused");
    run_until_idle(&r, 60000);
    CHECK(absdiff(lift_sim_height(&r.s), target) <= CFG.tolerance, "height %u target %u", lift_sim_height(&r.s), target);
    printf("    full raise %u ms\n", ms);
}

static void t_reversal(void)
{
    printf("change of mind: going up, then asked to go below the start\n");
    lift_sim_cfg_t sim = SIM;
    sim.start_height = 5000;
    rig_t r;
    rig_init(&r, &sim);
    run(&r, 300);
    lift_ctrl_go_to(&r.c, 7000, r.t);
    run(&r, 3000);
    lift_ctrl_go_to(&r.c, 4000, r.t);
    run_until_idle(&r, 5000);  // the stop
    run_until_idle(&r, 60000); // the move down
    int h = lift_sim_height(&r.s);
    CHECK(absdiff(h, 4000) <= CFG.tolerance, "height %d", h);
    CHECK(r.sent[LIFT_SEND_UP] == 1 && r.sent[LIFT_SEND_DOWN] == 1, "up %d down %d", r.sent[LIFT_SEND_UP],
          r.sent[LIFT_SEND_DOWN]);
    CHECK(r.c.last_end == LIFT_END_ARRIVED, "end=%s", lift_end_name(r.c.last_end));
}

static void t_retarget_same_direction(void)
{
    printf("new target in the same direction: no second start command\n");
    rig_t r;
    rig_init(&r, &SIM);
    run(&r, 300);
    lift_ctrl_go_to(&r.c, 5000, r.t);
    run(&r, 2000);
    lift_ctrl_go_to(&r.c, 6000, r.t);
    run_until_idle(&r, 60000);
    CHECK(r.sent[LIFT_SEND_UP] == 1, "up sent %d times", r.sent[LIFT_SEND_UP]);
    CHECK(absdiff(lift_sim_height(&r.s), 6000) <= CFG.tolerance, "height %u", lift_sim_height(&r.s));
}

static void t_frames_stop(void)
{
    printf("status frames stop mid-move -> release within the frame timeout\n");
    rig_t r;
    rig_init(&r, &SIM);
    run(&r, 300);
    lift_ctrl_go_to(&r.c, CFG.top, r.t);
    run(&r, 3000);
    uint32_t mute_t = r.t;
    r.s.mute = true;
    run(&r, 3500);
    CHECK(r.first_release_t > mute_t, "no release after frames stopped");
    CHECK(r.first_release_t - mute_t <= CFG.frame_timeout_ms + 100, "release %u ms after mute",
          r.first_release_t - mute_t);
    CHECK(r.sent[LIFT_SEND_RELEASE] >= 3, "release should keep repeating: %d", r.sent[LIFT_SEND_RELEASE]);
    CHECK(!lift_ctrl_go_to(&r.c, CFG.bottom, r.t), "must refuse to move without frames");
}

static void t_refuse_in_rst(void)
{
    printf("box in rSt (after a power cut) -> refuse, send nothing\n");
    lift_sim_cfg_t sim = SIM;
    sim.start_in_rst = true;
    rig_t r;
    rig_init(&r, &sim);
    run(&r, 300);
    CHECK(!lift_ctrl_go_to(&r.c, 5000, r.t), "accepted a move in rSt");
    run(&r, 1000);
    CHECK(r.sent[1] + r.sent[2] + r.sent[3] == 0, "sent something");
}

static void t_refuse_before_frames(void)
{
    printf("no status frame seen yet -> refuse\n");
    rig_t r;
    rig_init(&r, &SIM);
    CHECK(!lift_ctrl_go_to(&r.c, 5000, r.t), "accepted a move with no frames");
}

static void t_jammed(void)
{
    printf("box accepts the command but nothing moves (like Er1) -> give up and release\n");
    lift_sim_cfg_t sim = SIM;
    sim.start_height = 5000;
    rig_t r;
    rig_init(&r, &sim);
    r.s.jammed = true;
    run(&r, 300);
    lift_ctrl_go_to(&r.c, 6000, r.t);
    uint32_t t0 = r.t;
    run(&r, 4000);
    CHECK(r.first_release_t > 0, "never released");
    CHECK(r.first_release_t - t0 <= CFG.start_timeout_ms + 100, "released after %u ms", r.first_release_t - t0);
    CHECK(r.c.last_end == LIFT_END_NO_START, "end=%s", lift_end_name(r.c.last_end));
}

static void t_release_retry(void)
{
    printf("box ignores the first two releases -> controller keeps sending until it stops\n");
    rig_t r;
    rig_init(&r, &SIM);
    run(&r, 300);
    lift_ctrl_go_to(&r.c, 5000, r.t);
    r.s.ignore_releases = 2;
    run_until_idle(&r, 60000);
    CHECK(r.sent[LIFT_SEND_RELEASE] >= 3, "release sent %d times", r.sent[LIFT_SEND_RELEASE]);
    uint16_t h = lift_sim_height(&r.s);
    run(&r, 2000);
    CHECK(lift_sim_height(&r.s) == h, "still moving");
    printf("    stopped at %u, %d counts past 5000 because of the ignored releases\n", h, h - 5000);
}

static void t_single_release(void)
{
    printf("a normal stop needs one release (a repeat restarts the box's slow-down)\n");
    rig_t r;
    rig_init(&r, &SIM);
    run(&r, 300);
    lift_ctrl_go_to(&r.c, 6000, r.t);
    run_until_idle(&r, 60000);
    CHECK(r.sent[LIFT_SEND_RELEASE] == 1, "release sent %d times", r.sent[LIFT_SEND_RELEASE]);
    CHECK(absdiff(lift_sim_height(&r.s), 6000) <= CFG.tolerance, "height %u", lift_sim_height(&r.s));
}

static void t_tiny_move(void)
{
    printf("tiny move (target within coast): Release waits for the box's moving flag\n");
    rig_t r;
    rig_init(&r, &SIM);
    run(&r, 300);
    lift_ctrl_go_to(&r.c, 6000, r.t);
    run_until_idle(&r, 60000);
    uint16_t h0 = lift_sim_height(&r.s);
    int rel0 = r.sent[LIFT_SEND_RELEASE];
    uint32_t t0 = r.t;
    CHECK(lift_ctrl_go_to(&r.c, h0 - 40, r.t), "refused");
    run_until_idle(&r, 10000);
    uint16_t h = lift_sim_height(&r.s);
    CHECK(r.sent[LIFT_SEND_RELEASE] - rel0 == 1, "release sent %d times", r.sent[LIFT_SEND_RELEASE] - rel0);
    CHECK(r.t - t0 < 2500, "took %u ms", r.t - t0);
    CHECK(h0 - h < 120, "moved %d counts for a 40-count request", h0 - h);
    printf("    asked for -40, moved %d counts in %u ms\n", h0 - h, r.t - t0);
}

// Duty cycle as in the firmware: 120 s of motor time, refilled over 18 min of rest.
static void rig_init_duty(rig_t *r)
{
    lift_cfg_t cfg = CFG;
    cfg.duty_on_ms = 120000;
    cfg.duty_off_ms = 1080000;
    cfg.speed_up_cps = 114;
    cfg.speed_down_cps = 88;
    rig_init(r, &SIM);
    lift_ctrl_init(&r->c, &cfg);
}

static void t_duty_cycle(void)
{
    printf("duty cycle: 120 s on per 18 min; refuse what won't fit, never cut a move short\n");
    rig_t r;
    rig_init_duty(&r);
    run(&r, 300);
    CHECK(lift_ctrl_go_to(&r.c, CFG.top, r.t), "first raise refused");
    run_until_idle(&r, 90000);
    CHECK(lift_ctrl_go_to(&r.c, CFG.bottom, r.t), "first lower refused");
    run_until_idle(&r, 90000);
    uint32_t used = lift_ctrl_duty_used_ms(&r.c, r.t);
    CHECK(used > 85000 && used < 100000, "used %u ms after a full raise and lower", used);

    // Another full raise (~40 s) doesn't fit in what's left (~28 s).
    CHECK(!lift_ctrl_go_to(&r.c, CFG.top, r.t), "second full raise allowed at %u ms used", used);
    CHECK(r.c.last_refusal == LIFT_REFUSE_DUTY, "refusal %d", r.c.last_refusal);
    uint32_t wait = lift_ctrl_duty_wait_ms(&r.c, CFG.top, r.t);
    CHECK(wait > 60000 && wait < 300000, "wait %u ms", wait);
    run(&r, 1000);
    CHECK(r.sent[LIFT_SEND_UP] == 1, "an Up was sent after the refusal");

    // A short move still fits.
    CHECK(lift_ctrl_go_to(&r.c, CFG.bottom + 400, r.t), "short move refused");
    run_until_idle(&r, 30000);
    CHECK(absdiff(lift_sim_height(&r.s), CFG.bottom + 400) <= CFG.tolerance, "height %u", lift_sim_height(&r.s));

    // Mid-move: a new target that doesn't fit is refused, and the current move carries on.
    run(&r, 100000);  // rest 100 s: refills ~11 s, so ~86 s still used
    uint16_t mid = CFG.bottom + 1200;
    CHECK(lift_ctrl_go_to(&r.c, mid, r.t), "move to %u refused", mid);
    run(&r, 2000);
    CHECK(r.c.phase == LIFT_MOVING_UP, "not moving");
    CHECK(!lift_ctrl_go_to(&r.c, CFG.top, r.t), "retarget to the top allowed");
    run_until_idle(&r, 30000);
    CHECK(r.c.last_end == LIFT_END_ARRIVED, "end=%s", lift_end_name(r.c.last_end));
    CHECK(absdiff(lift_sim_height(&r.s), mid) <= CFG.tolerance, "height %u, wanted %u", lift_sim_height(&r.s), mid);

    // After the full rest, the full raise is allowed again.
    run(&r, 1080000);
    CHECK(lift_ctrl_duty_used_ms(&r.c, r.t) == 0, "not fully rested: %u", lift_ctrl_duty_used_ms(&r.c, r.t));
    CHECK(lift_ctrl_go_to(&r.c, CFG.top, r.t), "full raise refused after 18 min rest");
    printf("    after a full raise and lower: %u ms used; a second raise must wait %.1f min\n", used, wait / 60000.0);
}

static void t_duty_restore(void)
{
    printf("duty cycle after a reboot: restored allowance is honoured\n");
    rig_t r;
    rig_init_duty(&r);
    run(&r, 300);
    lift_ctrl_duty_restore(&r.c, 110000, r.t);
    CHECK(!lift_ctrl_go_to(&r.c, CFG.top, r.t), "full raise allowed with 110 s used");
    CHECK(lift_ctrl_go_to(&r.c, CFG.bottom + 300, r.t), "4 s move refused with 110 s used");
}

static void t_already_there(void)
{
    printf("target within tolerance -> nothing sent\n");
    rig_t r;
    rig_init(&r, &SIM);
    run(&r, 300);
    lift_ctrl_go_to(&r.c, CFG.bottom + 10, r.t);
    run(&r, 1000);
    CHECK(r.sent[1] + r.sent[2] + r.sent[3] == 0, "sent something");
    CHECK(r.c.last_end == LIFT_END_ARRIVED, "end=%s", lift_end_name(r.c.last_end));
}

static void t_percent_mapping(void)
{
    printf("Matter %% mapping: 0 = raised (top), 10000 = lowered (bottom)\n");
    CHECK(lift_closed100ths_to_height(&CFG, 0) == CFG.top, "0 -> %u", lift_closed100ths_to_height(&CFG, 0));
    CHECK(lift_closed100ths_to_height(&CFG, 10000) == CFG.bottom, "10000 -> %u",
          lift_closed100ths_to_height(&CFG, 10000));
    CHECK(lift_height_to_closed100ths(&CFG, CFG.top) == 0, "top");
    CHECK(lift_height_to_closed100ths(&CFG, CFG.bottom) == 10000, "bottom");
    for (uint16_t p = 0; p <= 10000; p += 1) {
        uint16_t back = lift_height_to_closed100ths(&CFG, lift_closed100ths_to_height(&CFG, p));
        if (absdiff(back, p) > 2) {
            CHECK(0, "%u -> %u", p, back);
            break;
        }
    }
    CHECK(lift_height_to_closed100ths(&CFG, 100) == 10000, "below range clamps");
    CHECK(lift_height_to_closed100ths(&CFG, 9000) == 0, "above range clamps");
}

int main(void)
{
    t_go_to_middle();
    t_full_raise_and_lower();
    t_stop_mid_move();
    t_start_delay();
    t_reversal();
    t_retarget_same_direction();
    t_frames_stop();
    t_refuse_in_rst();
    t_refuse_before_frames();
    t_jammed();
    t_release_retry();
    t_single_release();
    t_tiny_move();
    t_duty_cycle();
    t_duty_restore();
    t_already_there();
    t_percent_mapping();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
