#ifndef DEMO_MODBUS_CODEC_H
#define DEMO_MODBUS_CODEC_H
#include <modbus.h>
/* Adapter is deliberately tied to bundled libmodbus 3.1.12 private ABI.
 * Produces a standard TCP ADU in memory, and never uses a real socket. */
int modbus_encode_reply(modbus_t *context, const uint8_t *request, int length,
                        modbus_mapping_t *mapping, uint8_t *reply);
#endif
