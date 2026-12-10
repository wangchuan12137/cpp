/* SPDX-License-Identifier: MIT */
#ifndef TTP_BULK_SENDER_H
#define TTP_BULK_SENDER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Single event-loop thread; does not own the device/socket descriptors. */
struct ttp_bulk_sender {
    uint8_t *buffer;
    size_t capacity;
    size_t length;
    size_t offset;
    bool draining;
};

int ttp_bulk_init(struct ttp_bulk_sender *sender, size_t buffer_bytes);
void ttp_bulk_destroy(struct ttp_bulk_sender *sender);
void ttp_bulk_begin_drain(struct ttp_bulk_sender *sender);
bool ttp_bulk_pending(const struct ttp_bulk_sender *sender);
/* Read+encode at most one batch. 1 queued, 0 nothing, -1 with errno on error. */
int ttp_bulk_read(struct ttp_bulk_sender *sender, int device_fd);
/* Partial sends/EAGAIN preserve the buffer and offset. Fatal error: -1/errno. */
int ttp_bulk_flush(struct ttp_bulk_sender *sender, int socket_fd, size_t budget);
#endif
