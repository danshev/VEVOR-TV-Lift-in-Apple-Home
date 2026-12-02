// VEVOR TV lift: box -> handset status frames (RJ45 pin 4, 9600 8N1).
//
// Every frame the box sends is 6 bytes: 55 AA TT LL HH SS
//   TT high nibble A = height frame, 9 = heartbeat; TT = DC is the boot reply.
//   TT low 2 bits    = last direction (00 none, 01 down, 10 up).
//   LL HH            = height, uint16 little-endian, 44 counts per cm.
//   SS               = state flags (0x04 moving, 0x20 error, 0x80 reset needed).
// See notes/RESEARCH.md sections 3 and 4b.
//
// Plain C with no ESP-IDF dependencies, so it also builds on a desktop for tests.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define VEVOR_FRAME_LEN 6
#define VEVOR_COUNTS_PER_CM 44

typedef enum {
    VEVOR_STATUS,     // TT = Ax: height frame
    VEVOR_HEARTBEAT,  // TT = 9x: every 11th frame, no height
    VEVOR_BOOT,       // TT = Dx: 6x reply to the handset's AB hello (power-up, plug-in)
    VEVOR_OTHER,      // 55 AA header but an unknown TT
} vevor_kind_t;

typedef struct {
    uint8_t raw[VEVOR_FRAME_LEN];
    vevor_kind_t kind;
    uint8_t tt;
    uint8_t ss;
    uint16_t height;  // valid for VEVOR_STATUS only
} vevor_frame_t;

typedef struct {
    uint8_t buf[VEVOR_FRAME_LEN];
    int n;           // bytes collected so far in buf
    uint32_t junk;   // bytes discarded while hunting for 55 AA
} vevor_parser_t;

void vevor_parser_init(vevor_parser_t *p);

// Drop any half-received frame, e.g. after a gap on the line.
void vevor_parser_resync(vevor_parser_t *p);

// Feed one byte. Returns true and fills *out when a complete frame is ready.
bool vevor_parser_feed(vevor_parser_t *p, uint8_t byte, vevor_frame_t *out);

// Human-readable names.
const char *vevor_state_name(uint8_t ss);  // "idle", "moving", "rSt (reset needed)", ...
const char *vevor_dir_name(uint8_t tt);    // "none", "down", "up", "?"
