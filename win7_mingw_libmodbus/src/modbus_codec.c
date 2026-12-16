#include "net.h"
#include "modbus_codec.h"
#include "protocol.h"
#include <modbus-private.h>
#include <errno.h>
#include <string.h>

typedef struct {
    uint8_t *output;
} capture_t;

static ssize_t capture_send(modbus_t *context, const uint8_t *data, int length)
{
    capture_t *capture = (capture_t *) context->backend_data;
    if (length < 0 || length > MODBUS_TCP_MAX_ADU_LENGTH) {
        errno = EINVAL;
        return -1;
    }
    memcpy(capture->output, data, (size_t) length);
    return length;
}

static int capture_flush(modbus_t *context)
{
    (void) context;
    return 0;
}

static int exception_reply(const uint8_t *request, uint8_t *reply, uint8_t code)
{
    memcpy(reply, request, 7);
    put_u16(reply + 4, 3);
    reply[7] = request[7] | 0x80;
    reply[8] = code;
    return 9;
}

int modbus_encode_reply(modbus_t *context, const uint8_t *request, int length,
                        modbus_mapping_t *mapping, uint8_t *reply)
{
    modbus_t local;
    modbus_backend_t backend;
    capture_t capture;
    uint8_t function;
    if (length < 8 || length > MODBUS_TCP_MAX_ADU_LENGTH ||
        get_u16(request + 2) != 0 || get_u16(request + 4) + 6 != length)
        return -1;
    function = request[7];
    switch (function) {
    case MODBUS_FC_READ_HOLDING_REGISTERS:
    case MODBUS_FC_WRITE_SINGLE_REGISTER:
        if (length != 12)
            return exception_reply(request, reply, MODBUS_EXCEPTION_ILLEGAL_DATA_VALUE);
        break;
    case MODBUS_FC_WRITE_MULTIPLE_REGISTERS:
        if (length < 13 || length != 13 + request[12] ||
            (unsigned) request[12] != (unsigned) get_u16(request + 10) * 2U)
            return exception_reply(request, reply, MODBUS_EXCEPTION_ILLEGAL_DATA_VALUE);
        break;
    default:
        return exception_reply(request, reply, MODBUS_EXCEPTION_ILLEGAL_FUNCTION);
    }
    /* modbus_reply still performs quantity/address checks, updates mapping,
     * and encodes the exact standard response. Replace only its I/O backend
     * in a stack copy, so it cannot block/flush either real connection.
     * Invalid-quantity paths have a zero sleep duration and a no-op flush. */
    local = *context;
    backend = *context->backend;
    capture.output = reply;
    backend.send = capture_send;
    backend.flush = capture_flush;
    local.backend = &backend;
    local.backend_data = &capture;
    local.debug = 0;
    local.error_recovery = MODBUS_ERROR_RECOVERY_NONE;
    local.response_timeout.tv_sec = 0;
    local.response_timeout.tv_usec = 0;
    return modbus_reply(&local, request, length, mapping);
}
