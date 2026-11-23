#ifndef CTRL_V2_H_
#define CTRL_V2_H_
#include <stddef.h>
#include <stdio.h>
void ctrl_v2_reset(void);
void ctrl_v2_frame_boundary(void);
void ctrl_v2_safe_stop(int stopped);
char *ctrl_v2_take_response(void);
char *ctrl_v2_command(const char *line, size_t length);
extern int ctrl_v2_debug_stopped;
extern int ctrl_v2_disconnect;
/* --record-memory SPACE:ADDR:LEN[,...] (spaces as the frame trace: ram, cram, vsram, vdp_reg, vram, z80_ram):
 * parse returns 0 on a bad spec; frame writes each range's bytes after a recorded frame and flushes (nonzero on
 * failure); describe gives the ranges as a JSON array's items for the recording's metadata. */
int record_memory_parse(const char *spec);
int record_memory_frame(FILE *f);
void record_memory_describe(char *out, size_t size);
#endif
