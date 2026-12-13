#ifndef SDL3_SHIM_BUTTON_EDGES_H
#define SDL3_SHIM_BUTTON_EDGES_H

#include <stdbool.h>
#include <stdint.h>

// Button edge detection for the gamepad pump (sdl3_shim_gamepad.c), kept
// free of libnx and SDL so a host test can cover it
// (switch/tests/quick_cycle_test.cpp). The pump publishes one button sample
// per poll; SDL consumers also expect a down or up event per change, which
// this turns the sample stream into.
//
// The first sample after a controller appears only primes the state: a
// button already held at boot or on reconnect sends no down event (its
// release still sends an up, which consumers ignore). A disconnect reports
// every held button as changed against an empty sample, so the pump can
// queue the ups before the removed event and nothing stays stuck down.
typedef struct {
    uint64_t previous;
    bool primed;
} Sdl3ShimButtonEdges;

// Returns the mask of buttons that changed. *effective receives the sample
// the changes are measured against (the current sample, or 0 while
// disconnected), so a changed bit set in *effective went down and a clear
// one went up.
static inline uint64_t sdl3_shim_button_edges_update(Sdl3ShimButtonEdges* edges, uint64_t current,
                                                      bool connected, uint64_t* effective) {
    if (!connected) {
        const uint64_t changed = edges->primed ? edges->previous : 0;
        edges->previous = 0;
        edges->primed = false;
        *effective = 0;
        return changed;
    }
    *effective = current;
    if (!edges->primed) {
        edges->previous = current;
        edges->primed = true;
        return 0;
    }
    const uint64_t changed = edges->previous ^ current;
    edges->previous = current;
    return changed;
}

#endif
