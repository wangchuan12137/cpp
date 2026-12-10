/* SPDX-License-Identifier: MIT */
#include "ttp_bulk_sender.h"
#include "ttp_batch.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int ttp_bulk_init(struct ttp_bulk_sender *sender, size_t buffer_bytes)
{
    if (!sender || buffer_bytes < 32) {
        errno = EINVAL;
        return -1;
    }
    memset(sender, 0, sizeof(*sender));
    sender->buffer = malloc(buffer_bytes); /* Allocate BEFORE dequeuing data. */
    if (!sender->buffer)
        return -1;
    sender->capacity = buffer_bytes;
    return 0;
}

void ttp_bulk_destroy(struct ttp_bulk_sender *sender)
{
    free(sender->buffer);
    memset(sender, 0, sizeof(*sender));
}

void ttp_bulk_begin_drain(struct ttp_bulk_sender *sender)
{
    sender->draining = true;
}

bool ttp_bulk_pending(const struct ttp_bulk_sender *sender)
{
    return sender->offset < sender->length;
}

int ttp_bulk_read(struct ttp_bulk_sender *sender, int device_fd)
{
    ssize_t n;
    size_t bytes;
    int rc;

    if (!sender->draining || ttp_bulk_pending(sender))
        return 0;
    do {
        n = read(device_fd, sender->buffer, sender->capacity);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            sender->draining = false; /* Now empty; rearm the poll watermark. */
            return 0;
        }
        if (errno == ENODATA)
            sender->draining = false;
        return -1;
    }
    if (!n) {
        errno = EIO; /* Driver is a continuous FIFO, not an EOF stream. */
        return -1;
    }
    bytes = (size_t)n;
    rc = ttp_batch_encode(sender->buffer, &bytes, sender->capacity);
    if (rc) {
        errno = -rc; /* Stop on an unexpected driver/UAPI mismatch. */
        return -1;
    }
    sender->length = bytes;
    sender->offset = 0;
    return 1;
}

int ttp_bulk_flush(struct ttp_bulk_sender *sender, int socket_fd, size_t budget)
{
    while (ttp_bulk_pending(sender) && budget) {
        size_t bytes = sender->length - sender->offset;
        ssize_t sent;

        if (bytes > budget)
            bytes = budget;
        sent = send(socket_fd, sender->buffer + sender->offset, bytes,
                    MSG_DONTWAIT | MSG_NOSIGNAL);
        if (sent > 0) {
            sender->offset += (size_t)sent;
            budget -= (size_t)sent;
            continue;
        }
        if (sent < 0 && errno == EINTR)
            continue;
        if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return 0;
        if (!sent)
            errno = EPIPE;
        return -1;
    }
    if (!ttp_bulk_pending(sender))
        sender->length = sender->offset = 0;
    return 0;
}
