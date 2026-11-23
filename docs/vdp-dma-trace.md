# VDP DMA and data port trace

`blastem --vdp-dma-trace trace.tsv [other options] game.cue` records the Genesis
VDP's DMA commands and CPU data port writes. The output carries provenance and
master-clock timing. Use `-e` alongside it for register updates or VDP state
reconstruction. Limit the run with `-b FRAMES` or `--record PREFIX FRAMES`
when detailed per-write output would be large.

The tab-delimited header describes each event. Numeric fields are decimal,
addresses are byte addresses, and `-` marks a field that has no value.

| Event | Description |
|---|---|
| `command` | The VDP accepted a DMA command. Records the initiator, destination, auto-increment, length register and programmed source. Zero length encodes 65,536 transfer units. Memory moves words. Fill and copy use byte repeat units. |
| `first_read` / `second_read` | First two memory DMA bus accesses, each with the requested bus address, the address of the returned value, and the value entering the FIFO. The Sega CD Word RAM latch can return a previous bus read. Its initial prefetch has no effective source address in this trace. |
| `bus_end` | The length counter reaches zero and the DMA busy bit clears. FIFO writes can follow this event. |
| `write` | A logical destination write from DMA or a CPU. When 64 KiB VRAM splits a word over two slots, `first_cycle` and `first_phase` describe the first byte and `cycle` and `phase` describe the second. |
| `first_write` / `complete` | The first and last DMA transfer units finished at the destination. `bytes=0` means the VDP consumed the unit without a destination write. |

The `id` links one DMA command to its reads and writes. A CPU write has ID
zero and its own origin and value. For Main 68000 port accesses, `pc` identifies
the instruction when the core has a mapped instruction address. This can
distinguish a CPU write that repairs a DMA destination from the DMA's write.
The CPU operand address is outside the VDP and has no source field here.

The `frame` value is the VDP's scanout counter. `vcounter` and `hslot` are its
beam counters. `phase` reports the VDP model's `active`, `blank`, or `disabled`
state at the event. The clock includes normal cycle-counter rebases. A run
stopped during DMA can end with queued writes outstanding. Start from reset
for a complete trace of commands. State loading can reset the clock and
discards the provenance of DMA already in progress.
