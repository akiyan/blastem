/* VDP DMA and data port provenance. GPL-3.0-or-later. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include "util.h"
#include "vdp.h"

uint8_t vdp_dma_trace_enabled;
static FILE *trace;
static uint32_t next_id;

static const char *kind_names[] = {"-", "memory", "fill", "copy"};
static const char *phase_names[] = {"-", "active", "blank", "disabled"};
static const char *origin_names[] = {"other", "m68k", "z80", "dma"};

static const char *target_name(uint8_t cd)
{
	switch (cd & 0xF) {
	case 1: return "vram";
	case 3: return "cram";
	case 5: return "vsram";
	default: return "other";
	}
}

static void trace_finish(void)
{
	if (fclose(trace) != 0) {
		fputs("Failed to close the VDP DMA trace\n", stderr);
		_Exit(1);
	}
	trace = NULL;
}

void vdp_dma_trace_open(const char *path)
{
	trace = fopen(path, "wx");
	if (!trace) {
		fatal_error("Unable to create VDP DMA trace %s\n", path);
	}
	if (atexit(trace_finish)) {
		fclose(trace);
		trace = NULL;
		fatal_error("Unable to register VDP DMA trace cleanup\n");
	}
	if (fputs("event\tcycle\tframe\tvcounter\thslot\tphase\tid\tkind\ttarget\taddress\t"
		"increment\twords\tbus_source\teffective_source\tvalue\torigin\tpc\tbytes\tfirst_cycle\tfirst_phase\n", trace) < 0) {
		fatal_error("Failed to write the VDP DMA trace\n");
	}
	vdp_dma_trace_enabled = 1;
}

uint64_t vdp_dma_trace_cycle(vdp_context *context)
{
	return context->dma_trace_offset + context->cycles;
}

static const char *number(char *buffer, uint32_t value)
{
	if (value == VDP_DMA_UNKNOWN) {
		return "-";
	}
	snprintf(buffer, 11, "%" PRIu32, value);
	return buffer;
}

static void emit(vdp_context *context, const char *event, const vdp_dma_entry *entry, uint8_t cd,
	uint32_t address, uint32_t increment, uint32_t words, uint32_t bus_source,
	uint32_t effective_source, uint32_t value, uint32_t bytes)
{
	char options[7][11];
	char first_cycle[21];
	const char *first = "-";
	if (entry->first_phase) {
		snprintf(first_cycle, sizeof(first_cycle), "%" PRIu64, entry->first_cycle);
		first = first_cycle;
	}
	if (fprintf(trace, "%s\t%" PRIu64 "\t%u\t%u\t%u\t%s\t%u\t%s\t%s\t%u\t"
		"%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n",
		event, vdp_dma_trace_cycle(context), context->frame, context->vcounter, context->hslot,
		phase_names[vdp_dma_trace_phase(context)], entry->id, kind_names[entry->kind], target_name(cd), address,
		number(options[0], increment), number(options[1], words), number(options[2], bus_source),
		number(options[3], effective_source), number(options[4], value), origin_names[entry->origin],
		number(options[5], entry->pc), number(options[6], bytes), first, phase_names[entry->first_phase]) < 0) {
		fatal_error("Failed to write the VDP DMA trace\n");
	}
}

static uint16_t remaining_words(vdp_context *context)
{
	return (context->regs[REG_DMALEN_H] << 8) | context->regs[REG_DMALEN_L];
}

void vdp_dma_trace_command(vdp_context *context, uint8_t origin, uint32_t pc)
{
	uint8_t high = context->regs[REG_DMASRC_H];
	uint32_t source = (context->regs[REG_DMASRC_M] << 8) | context->regs[REG_DMASRC_L];
	uint32_t words = remaining_words(context);
	uint8_t kind;
	if (!(high & 0x80)) {
		kind = VDP_DMA_MEMORY;
		source = (high << 17) | (source << 1);
	} else if (high & 0x40) {
		kind = VDP_DMA_COPY;
	} else {
		kind = VDP_DMA_FILL;
		source = VDP_DMA_UNKNOWN;
	}
	context->dma_trace_id = ++next_id;
	context->dma_trace_units = 0;
	vdp_dma_entry entry = {.id = context->dma_trace_id, .kind = kind, .origin = origin, .pc = pc};
	emit(context, "command", &entry, context->cd, context->address, context->regs[REG_AUTOINC],
		words ? words : 65536, source, VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN);
}

void vdp_dma_trace_read(vdp_context *context, uint32_t bus_source, uint32_t effective_source, uint16_t value)
{
	vdp_dma_entry entry = {.id = context->dma_trace_id, .kind = VDP_DMA_MEMORY,
		.origin = VDP_DMA_CONTROLLER, .pc = VDP_DMA_UNKNOWN};
	emit(context, context->dma_trace_units ? "second_read" : "first_read", &entry, context->cd, context->address,
		VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN, bus_source, effective_source, value, 2);
}

vdp_dma_entry vdp_dma_trace_queue(vdp_context *context)
{
	uint8_t high = context->regs[REG_DMASRC_H];
	uint8_t kind = VDP_DMA_MEMORY;
	if (high & 0x80) {
		kind = (high & 0x40) ? VDP_DMA_COPY : VDP_DMA_FILL;
	}
	return (vdp_dma_entry){
		.id = context->dma_trace_id,
		.kind = kind,
		.origin = VDP_DMA_CONTROLLER,
		.pc = VDP_DMA_UNKNOWN,
		.first = context->dma_trace_units++ == 0,
		.last = remaining_words(context) == 1,
	};
}

void vdp_dma_trace_bus_end(vdp_context *context, const vdp_dma_entry *entry, uint8_t cd, uint32_t address)
{
	emit(context, "bus_end", entry, cd, address, VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN,
		VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN);
}

void vdp_dma_trace_commit(vdp_context *context, const vdp_dma_entry *entry, uint8_t cd, uint32_t address, uint16_t value, uint8_t bytes)
{
	if (bytes) {
		emit(context, "write", entry, cd, address, VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN,
			VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN, value, bytes);
	}
	if (entry->id && entry->first) {
		emit(context, "first_write", entry, cd, address, VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN,
			VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN, value, bytes);
	}
	if (entry->id && entry->last) {
		emit(context, "complete", entry, cd, address, VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN,
			VDP_DMA_UNKNOWN, VDP_DMA_UNKNOWN, value, bytes);
	}
}
