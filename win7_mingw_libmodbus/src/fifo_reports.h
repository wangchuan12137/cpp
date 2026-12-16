#ifndef FIFO_REPORTS_H
#define FIFO_REPORTS_H
#include <stddef.h>
#include <stdint.h>

#define FIFO_MAX_NODES 256U
typedef struct {
    uint32_t id;
    uint32_t count;
    const uint8_t *samples; /* Network-order signed 32-bit values. */
} fifo_node_view_t;
typedef struct {
    uint32_t cycle;
    uint32_t node_count;
    fifo_node_view_t nodes[FIFO_MAX_NODES];
} fifo_entry_view_t;
typedef struct {
    uint32_t entry_count;
    uint32_t entry_bytes;
    size_t frame_bytes;
} fifo_batch_view_t;

/* 0 incomplete, 1 complete and CRC/layout verified, -1 invalid (errno). */
int fifo_batch_peek(const uint8_t *data, size_t used, size_t limit,
                    fifo_batch_view_t *batch);
int fifo_entry_parse(const uint8_t *data, size_t bytes, fifo_entry_view_t *entry);
#endif
