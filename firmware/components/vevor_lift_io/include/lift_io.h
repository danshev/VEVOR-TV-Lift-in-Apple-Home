// The lift's I/O, for any ESP-IDF app that embeds the VEVOR lift.
//
//   app loop:  lift_io_poll() -> lift_ctrl_on_frame()
//              lift_ctrl_tick() -> lift_io_send()
//
// The transport is picked in menuconfig ("VEVOR lift I/O"): a simulated box, or
// the UART to the real box (D8 TX -> terminal 2, D9 RX <- terminal 4). Calibration lives here too, so the
// protocol, the wiring and the numbers stay in this repo and apps only add
// their own glue (Matter, sequencing, ...).
//
// Not thread-safe: call everything from one task, or under the caller's lock.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "lift_ctrl.h"  // plain C headers without their own extern "C" guards
#include "lift_sim.h"
#include "vevor_proto.h"

// Start the transport. now_ms is the caller's millisecond clock.
void lift_io_init(uint32_t now_ms);

// Transmit a controller command. LIFT_SEND_NONE does nothing.
void lift_io_send(lift_send_t cmd);

// Returns true and fills *out when a frame from the box has arrived. Call it
// until it returns false: more than one frame may be waiting.
bool lift_io_poll(uint32_t now_ms, vevor_frame_t *out);

// The controller configuration: calibration from menuconfig plus timeouts.
void lift_io_ctrl_cfg(lift_cfg_t *out);

// True when the box is simulated.
bool lift_io_simulated(void);

// The simulated box, for fault injection and tests. NULL with a real box.
lift_sim_t *lift_io_sim(void);

// "UP (E1)", "DOWN (E2)", "RELEASE (E3)", or "" for LIFT_SEND_NONE.
const char *lift_io_send_name(lift_send_t cmd);

#ifdef __cplusplus
}
#endif
