#ifndef DEMO_PROTOCOL_H
#define DEMO_PROTOCOL_H
#include <stddef.h>
#include <stdint.h>
#define FRAME_HEADER_SIZE 12
#define FRAME_MAX_PAYLOAD 256
#define FRAME_MAX_SIZE (FRAME_HEADER_SIZE + FRAME_MAX_PAYLOAD + 4)
#define FRAME_CONFIG 1
#define FRAME_CONFIG_REPLY 2
#define FRAME_SAMPLE 3
#define FRAME_END 4
#define CONFIG_OK 0
#define CONFIG_FORCED_FAIL 1
#define CONFIG_BAD_SUM 2
#define CONFIG_BAD_DATA 3

typedef struct {
    uint8_t type;
    uint32_t sequence;
    uint16_t payload_length;
    const uint8_t *payload;
    size_t total_length;
} frame_view_t;
uint16_t get_u16(const uint8_t *data);
uint32_t get_u32(const uint8_t *data);
uint64_t get_u64(const uint8_t *data);
void put_u16(uint8_t *data, uint16_t value);
void put_u32(uint8_t *data, uint32_t value);
void put_u64(uint8_t *data, uint64_t value);
uint32_t frame_crc32(const uint8_t *data, size_t length);
size_t frame_build(uint8_t *out, uint8_t type, uint32_t sequence,
                   const uint8_t *payload, uint16_t length);
/* 1 = complete verified frame, 0 = more bytes required, -1 = malformed. */
int frame_parse(const uint8_t *data, size_t length, frame_view_t *view);
#endif
