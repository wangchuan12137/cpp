/* SPDX-License-Identifier: MIT */
#ifndef TTP_BATCH_H
#define TTP_BATCH_H
#include <stddef.h>
#include <stdint.h>

struct ttp_batch_view {
    uint32_t entry_count;
    uint32_t entry_bytes;
    size_t frame_bytes;
};

uint32_t ttp_crc32(const void *data, size_t bytes);
uint32_t ttp_get_be32(const void *data);

/* Converts one native-endian driver read result IN PLACE to the wire frame.
 * input: 16-byte read envelope + entries; output: 8-byte header + entries + CRC.
 * Returns zero or a negative errno value. Does not allocate.
 */
int ttp_batch_encode(void *buffer, size_t *bytes, size_t capacity);

/* TCP receiver: 0 incomplete, 1 complete/verified, negative errno malformed.
 * Checks one frame at the beginning; extra bytes belong to the next frame.
 * view.frame_bytes is also set once an incomplete frame's header is available.
 */
int ttp_batch_peek(const void *buffer, size_t available, size_t max_frame_bytes,
                    struct ttp_batch_view *view);
#endif
