#include "vevor_proto.h"

#include <string.h>

void vevor_parser_init(vevor_parser_t *p)
{
    memset(p, 0, sizeof(*p));
}

void vevor_parser_resync(vevor_parser_t *p)
{
    p->junk += (uint32_t)p->n;
    p->n = 0;
}

static void classify(vevor_frame_t *f)
{
    f->tt = f->raw[2];
    f->ss = f->raw[5];
    f->height = 0;
    if ((f->tt & 0xF0) == 0xD0) {  // DC at power-up, DE after a handset plug-in (same TT low bits)
        f->kind = VEVOR_BOOT;
    } else if ((f->tt & 0xF0) == 0xA0) {
        f->kind = VEVOR_STATUS;
        f->height = (uint16_t)(f->raw[3] | (f->raw[4] << 8));
    } else if ((f->tt & 0xF0) == 0x90) {
        f->kind = VEVOR_HEARTBEAT;
    } else {
        f->kind = VEVOR_OTHER;
    }
}

bool vevor_parser_feed(vevor_parser_t *p, uint8_t b, vevor_frame_t *out)
{
    switch (p->n) {
    case 0:  // hunting for 0x55
        if (b == 0x55) {
            p->buf[p->n++] = b;
        } else {
            p->junk++;
        }
        return false;
    case 1:  // need 0xAA right after 0x55
        if (b == 0xAA) {
            p->buf[p->n++] = b;
        } else if (b == 0x55) {
            p->junk++;  // the earlier 0x55 was junk; this one may start a frame
        } else {
            p->junk += 2;
            p->n = 0;
        }
        return false;
    default:  // payload: any byte value is valid here, including 0x55
        p->buf[p->n++] = b;
        if (p->n < VEVOR_FRAME_LEN) {
            return false;
        }
        memcpy(out->raw, p->buf, VEVOR_FRAME_LEN);
        classify(out);
        p->n = 0;
        return true;
    }
}

const char *vevor_state_name(uint8_t ss)
{
    switch (ss) {
    case 0x00: return "idle";
    case 0x04: return "moving";
    case 0x80: return "rSt (reset needed)";
    case 0x84: return "reset drive running";
    case 0xA0: return "Er1 (no Hall signal)";
    default:   return "unknown";
    }
}

const char *vevor_dir_name(uint8_t tt)
{
    switch (tt & 0x03) {
    case 0: return "none";
    case 1: return "down";
    case 2: return "up";
    default: return "?";
    }
}
