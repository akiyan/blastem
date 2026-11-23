#ifndef CTRL_FIFO_H_
#define CTRL_FIFO_H_

#include <stdint.h>

void ctrl_fifo_poll(void);
//Waits up to ms for control socket activity instead of sleeping, so a paused
//emulator answers a request without waiting for its next idle tick
void ctrl_fifo_wait(uint32_t ms);

#endif //CTRL_FIFO_H_
