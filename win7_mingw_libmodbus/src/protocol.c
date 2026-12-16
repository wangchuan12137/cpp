#include "protocol.h"
#include <string.h>

uint16_t get_u16(const uint8_t *data)
{
    return (uint16_t) (((uint16_t) data[0] << 8) | data[1]);
}
uint32_t get_u32(const uint8_t *data)
{
    return ((uint32_t) get_u16(data) << 16) | get_u16(data + 2);
}
uint64_t get_u64(const uint8_t *data)
{
    return ((uint64_t) get_u32(data) << 32) | get_u32(data + 4);
}
void put_u16(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t) (value >> 8);
    data[1] = (uint8_t) value;
}
void put_u32(uint8_t *data, uint32_t value)
{
    put_u16(data, (uint16_t) (value >> 16));
    put_u16(data + 2, (uint16_t) value);
}
void put_u64(uint8_t *data, uint64_t value)
{
    put_u32(data, (uint32_t) (value >> 32));
    put_u32(data + 4, (uint32_t) value);
}
uint32_t frame_crc32(const uint8_t *data, size_t length)
{
    uint32_t crc = UINT32_C(0xffffffff);
    size_t i;
    for (i = 0; i < length; ++i) {
        unsigned bit;
        crc ^= data[i];
        for (bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    return ~crc;
}
size_t frame_build(uint8_t *out, uint8_t type, uint32_t sequence,
                   const uint8_t *payload, uint16_t length)
{
    size_t total = FRAME_HEADER_SIZE + length + 4;
    if (length > FRAME_MAX_PAYLOAD)
        return 0;
    put_u16(out, 0xa55a);
    out[2] = 1;
    out[3] = type;
    put_u16(out + 4, length);
    put_u16(out + 6, 0);
    put_u32(out + 8, sequence);
    if (length != 0) memcpy(out + FRAME_HEADER_SIZE, payload, length);
    put_u32(out + total - 4, frame_crc32(out, total - 4));
    return total;
}
int frame_parse(const uint8_t *data, size_t length, frame_view_t *view)
{
    size_t total;
    if (length < FRAME_HEADER_SIZE)
        return 0;
    if (get_u16(data) != 0xa55a || data[2] != 1 || get_u16(data + 6) != 0 ||
        get_u16(data + 4) > FRAME_MAX_PAYLOAD)
        return -1;
    total = FRAME_HEADER_SIZE + get_u16(data + 4) + 4;
    if (length < total)
        return 0;
    if (get_u32(data + total - 4) != frame_crc32(data, total - 4))
        return -1;
    view->type = data[3];
    view->sequence = get_u32(data + 8);
    view->payload_length = get_u16(data + 4);
    view->payload = data + FRAME_HEADER_SIZE;
    view->total_length = total;
    return 1;
}
