/* VDP DMA and data port provenance. GPL-3.0-or-later. */
#ifndef VDP_DMA_TRACE_H_
#define VDP_DMA_TRACE_H_

#include <stdint.h>

struct vdp_context;

enum {
	VDP_DMA_OTHER, VDP_DMA_M68K, VDP_DMA_Z80, VDP_DMA_CONTROLLER
};

enum {
	VDP_DMA_NONE, VDP_DMA_MEMORY, VDP_DMA_FILL, VDP_DMA_COPY
};

enum {
	VDP_DMA_PHASE_NONE, VDP_DMA_ACTIVE, VDP_DMA_BLANK, VDP_DMA_DISABLED
};

#define VDP_DMA_UNKNOWN UINT32_MAX

typedef struct {
	uint32_t id;
	uint32_t pc;
	uint64_t first_cycle;
	uint8_t first_phase;
	uint8_t kind;
	uint8_t origin;
	uint8_t first;
	uint8_t last;
} vdp_dma_entry;

extern uint8_t vdp_dma_trace_enabled;

void vdp_dma_trace_open(const char *path);
uint8_t vdp_dma_trace_phase(struct vdp_context *context);
uint64_t vdp_dma_trace_cycle(struct vdp_context *context);
void vdp_dma_trace_command(struct vdp_context *context, uint8_t origin, uint32_t pc);
void vdp_dma_trace_read(struct vdp_context *context, uint32_t bus_source, uint32_t effective_source, uint16_t value);
vdp_dma_entry vdp_dma_trace_queue(struct vdp_context *context);
void vdp_dma_trace_bus_end(struct vdp_context *context, const vdp_dma_entry *entry, uint8_t cd, uint32_t address);
void vdp_dma_trace_commit(struct vdp_context *context, const vdp_dma_entry *entry, uint8_t cd, uint32_t address, uint16_t value, uint8_t bytes);

#endif
