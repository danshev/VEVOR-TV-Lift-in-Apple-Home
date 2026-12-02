// A simulated VEVOR control box, for building and testing without the lift.
//
// It speaks the same protocol as the real box: it accepts the handset opcodes
// (E1 up, E2 down, E3 release) and emits 6-byte status frames every ~75 ms,
// with a heartbeat as every 11th frame. Physics are simple: a constant speed
// each way (no ramp), a fixed coast distance after Release, and hard stops at
// the limits. Defaults come from captures of our unit (notes/RESEARCH.md §4c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "vevor_proto.h"

typedef struct {
    uint16_t bottom;           // counts at the lower limit
    uint16_t top;              // counts at the upper limit
    uint16_t start_height;     // where the simulated lift starts
    uint32_t speed_cps;        // counts per second while moving (up, and down unless set below)
    uint32_t speed_down_cps;   // counts per second going down (0 = same as speed_cps)
    uint16_t coast;            // counts travelled after Release
    uint32_t frame_period_ms;  // the real box sends every 74.6 ms
    bool start_in_rst;         // start like a box after a power cut ("rSt")
    uint32_t start_delay_ms;   // still for this long after Up/Down from rest (0 = instant)
    uint32_t start_ack_ms;     // after Up/Down from rest: no moving flag, and Release is
                               // ignored, for this long (ours: ~90 ms; 0 = instant)
} lift_sim_cfg_t;

typedef struct {
    lift_sim_cfg_t cfg;
    int32_t pos_milli;        // position in 1/1000 counts, for smooth integration
    int dir;                  // +1 up, -1 down, 0 still
    int last_dir;             // for the TT direction bits
    int32_t coast_left_milli; // >0 while coasting after Release
    uint32_t delay_left_ms;   // >0 while waiting out the start delay
    uint32_t ack_left_ms;     // >0 until the box acknowledges Up/Down
    bool in_rst;              // waiting for a Down-hold reset
    bool resetting;           // reset drive running (to the bottom)
    uint32_t last_ms;
    uint32_t next_frame_ms;
    uint32_t frame_no;
    // Fault injection for tests.
    bool mute;                // stop sending frames
    bool jammed;              // accept commands but never move
    uint32_t ignore_releases; // ignore this many Release commands
} lift_sim_t;

void lift_sim_init(lift_sim_t *s, const lift_sim_cfg_t *cfg, uint32_t now_ms);

// Deliver one command opcode from the controller (0xE1, 0xE2, 0xE3).
void lift_sim_command(lift_sim_t *s, uint8_t opcode);

// Advance to now_ms. Returns true and fills *out when a status frame is due.
bool lift_sim_step(lift_sim_t *s, uint32_t now_ms, vevor_frame_t *out);

uint16_t lift_sim_height(const lift_sim_t *s);
