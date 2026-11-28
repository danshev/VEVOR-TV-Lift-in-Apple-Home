// Desktop test: feed a raw pin-4 byte stream (from a sigrok capture) through the
// firmware's parser and print every change, like the firmware does.
//   sigrok-cli -i CAPTURE.sr -P uart:rx=D3:baudrate=9600 -B uart=rx > bytes.bin
//   cc -I../include ../src/vevor_proto.c parser_test.c -o parser_test && ./parser_test bytes.bin
#include <stdio.h>
#include <string.h>
#include "vevor_proto.h"

int main(int argc, char **argv)
{
    FILE *fp = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!fp) { fprintf(stderr, "usage: %s bytes.bin\n", argv[0]); return 2; }
    vevor_parser_t p; vevor_parser_init(&p);
    unsigned counts[4] = {0}; vevor_frame_t last[4]; int have[4] = {0};
    int c;
    while ((c = fgetc(fp)) != EOF) {
        vevor_frame_t f;
        if (!vevor_parser_feed(&p, (uint8_t)c, &f)) continue;
        counts[f.kind]++;
        if (have[f.kind] && memcmp(last[f.kind].raw, f.raw, 6) == 0) continue;
        last[f.kind] = f; have[f.kind] = 1;
        if (f.kind == VEVOR_STATUS)
            printf("status    h=%u (%.1f cm) dir=%s SS=%02X %s\n", f.height, f.height / 44.0, vevor_dir_name(f.tt), f.ss, vevor_state_name(f.ss));
        else if (f.kind == VEVOR_HEARTBEAT)
            printf("heartbeat TT=%02X dir=%s SS=%02X %s\n", f.tt, vevor_dir_name(f.tt), f.ss, vevor_state_name(f.ss));
        else
            printf("%s %02X %02X %02X %02X %02X %02X\n", f.kind == VEVOR_BOOT ? "boot     " : "OTHER    ",
                   f.raw[0], f.raw[1], f.raw[2], f.raw[3], f.raw[4], f.raw[5]);
    }
    printf("totals: status=%u heartbeat=%u boot=%u other=%u junk=%u\n", counts[0], counts[1], counts[2], counts[3], p.junk);
    return 0;
}
