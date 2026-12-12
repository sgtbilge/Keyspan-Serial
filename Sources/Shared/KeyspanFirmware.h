#ifndef KEYSPAN_FIRMWARE_H
#define KEYSPAN_FIRMWARE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct KeyspanFirmwareRecord {
    uint16_t address;
    uint8_t length;
    uint8_t data[64];
} KeyspanFirmwareRecord;

extern const KeyspanFirmwareRecord kKeyspanUSA28Firmware[];
extern const size_t kKeyspanUSA28FirmwareCount;

extern const KeyspanFirmwareRecord kKeyspanUSA28XFirmware[];
extern const size_t kKeyspanUSA28XFirmwareCount;

const KeyspanFirmwareRecord *keyspan_firmware_for_pre_pid(uint16_t pid, size_t *outCount);

#ifdef __cplusplus
}
#endif

#endif /* KEYSPAN_FIRMWARE_H */
