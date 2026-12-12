#ifndef KEYSPAN_PROTOCOL_H
#define KEYSPAN_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Keyspan USB Vendor & Product IDs */
#define KEYSPAN_VENDOR_ID                0x06CDu

/* Pre-enumeration Product IDs (EZ-USB AN2131, bcdDevice & 0x8000 != 0) */
#define KEYSPAN_PID_USA28_PRE            0x0101u
#define KEYSPAN_PID_USA28X_PRE           0x0102u
#define KEYSPAN_PID_USA28XB_PRE          0x0113u

/* Post-enumeration (Active) Product IDs */
#define KEYSPAN_PID_USA28_ACTIVE         0x010Fu
#define KEYSPAN_PID_USA28X_ACTIVE        0x0110u /* Shared by USA-28X and USA-28XB */

/* EZ-USB AN2131 firmware download constants */
#define KEYSPAN_EZUSB_CPUCS_ADDR         0x7F92u
#define KEYSPAN_EZUSB_FIRMWARE_LOAD_REQ  0xA0u

/* Clocks */
#define KEYSPAN_USA28_BAUDCLK            1843200u
#define KEYSPAN_USA28X_BAUDCLK           12000000u

/* Endpoint buffer limits */
#define KEYSPAN_MAX_USB_PACKET_LEN       64u
#define KEYSPAN_MAX_TX_PAYLOAD_LEN       63u
#define KEYSPAN_MAX_PORTS                2u

/* LCR bits for USA26/USA28X */
#define KEYSPAN_USA_DATABITS_5           0x00u
#define KEYSPAN_USA_DATABITS_6           0x01u
#define KEYSPAN_USA_DATABITS_7           0x02u
#define KEYSPAN_USA_DATABITS_8           0x03u
#define KEYSPAN_STOPBITS_1               0x00u
#define KEYSPAN_STOPBITS_1_5_OR_2        0x04u
#define KEYSPAN_USA_PARITY_NONE          0x00u
#define KEYSPAN_USA_PARITY_ODD           0x08u
#define KEYSPAN_USA_PARITY_EVEN          0x18u
#define KEYSPAN_USA_PARITY_MARK          0x28u
#define KEYSPAN_USA_PARITY_SPACE         0x38u

/* RX error bits (USA26 STAT byte) */
#define KEYSPAN_RXERROR_OVERRUN          0x02u
#define KEYSPAN_RXERROR_PARITY           0x04u
#define KEYSPAN_RXERROR_FRAMING          0x08u
#define KEYSPAN_RXERROR_BREAK            0x10u

/* USA28 parity bits */
#define KEYSPAN_USA28_RX_PARITY_BIT      0x04u
#define KEYSPAN_USA28_TX_PARITY_BIT      0x01u

typedef enum KeyspanMessageFormat {
    KEYSPAN_MSG_USA26 = 0, /* USA-28X / USA-28XB */
    KEYSPAN_MSG_USA28 = 1  /* Original USA-28 */
} KeyspanMessageFormat;

typedef enum KeyspanParity {
    KEYSPAN_PARITY_NONE  = 0,
    KEYSPAN_PARITY_ODD   = 1,
    KEYSPAN_PARITY_EVEN  = 2,
    KEYSPAN_PARITY_MARK  = 3,
    KEYSPAN_PARITY_SPACE = 4
} KeyspanParity;

typedef struct __attribute__((packed)) KeyspanUSA26PortControlMessage {
    uint8_t setClocking;
    uint8_t baudLo;
    uint8_t baudHi;
    uint8_t externalClock_txClocking;
    uint8_t rxClocking;

    uint8_t setLcr;
    uint8_t lcr;

    uint8_t setFlowControl;
    uint8_t ctsFlowControl;
    uint8_t xonFlowControl;
    uint8_t xonChar;
    uint8_t xoffChar;

    uint8_t setTxTriState_setRts;
    uint8_t txTriState_rts;

    uint8_t setHskoa_setDtr;
    uint8_t hskoa_dtr;

    uint8_t setPrescaler;
    uint8_t prescaler;

    uint8_t forwardingLength;
    uint8_t reportHskiaChanges_dsrFlowControl;
    uint8_t txAckThreshold;
    uint8_t loopbackMode;

    uint8_t _txOn;
    uint8_t _txOff;
    uint8_t txFlush;
    uint8_t txBreak;
    uint8_t rxOn;
    uint8_t rxOff;
    uint8_t rxFlush;
    uint8_t rxForward;
    uint8_t returnStatus;
    uint8_t resetDataToggle;
} KeyspanUSA26PortControlMessage;

typedef struct __attribute__((packed)) KeyspanUSA26PortStatusMessage {
    uint8_t port;
    uint8_t hskia_cts;
    uint8_t gpia_dcd;
    uint8_t dsr;
    uint8_t ri;
    uint8_t _txOff;
    uint8_t _txXoff;
    uint8_t rxEnabled;
    uint8_t controlResponse;
} KeyspanUSA26PortStatusMessage;

typedef struct __attribute__((packed)) KeyspanUSA28PortControlMessage {
    uint8_t setBaudRate;
    uint8_t baudLo;
    uint8_t baudHi;

    uint8_t parity;
    uint8_t ctsFlowControl;
    uint8_t xonFlowControl;
    uint8_t rts;
    uint8_t dtr;

    uint8_t forwardingLength;
    uint8_t forwardMs;
    uint8_t breakThreshold;
    uint8_t xonChar;
    uint8_t xoffChar;

    uint8_t _txOn;
    uint8_t _txOff;
    uint8_t txFlush;
    uint8_t txForceXoff;
    uint8_t txBreak;
    uint8_t rxOn;
    uint8_t rxOff;
    uint8_t rxFlush;
    uint8_t rxForward;
    uint8_t returnStatus;
    uint8_t resetDataToggle;
} KeyspanUSA28PortControlMessage;

typedef struct __attribute__((packed)) KeyspanUSA28PortStatusMessage {
    uint8_t port;
    uint8_t cts;
    uint8_t dsr;
    uint8_t dcd;
    uint8_t ri;
    uint8_t _txOff;
    uint8_t _txXoff;
    uint8_t dataLost;
    uint8_t rxEnabled;
    uint8_t rxBreak;
    uint8_t rs232invalid;
    uint8_t controlResponse;
} KeyspanUSA28PortStatusMessage;

typedef struct __attribute__((packed)) KeyspanGlobalControlMessage {
    uint8_t sendGlobalStatus;
    uint8_t resetStatusToggle;
    uint8_t resetStatusCount;
} KeyspanGlobalControlMessage;

typedef struct __attribute__((packed)) KeyspanGlobalStatusMessage {
    uint8_t port;
    uint8_t sendGlobalStatus;
    uint8_t resetStatusCount;
} KeyspanGlobalStatusMessage;

#ifdef __cplusplus
static_assert(sizeof(KeyspanUSA26PortControlMessage) == 32, "USA26 control msg must be 32 bytes");
static_assert(sizeof(KeyspanUSA26PortStatusMessage) == 9, "USA26 status msg must be 9 bytes");
static_assert(sizeof(KeyspanUSA28PortControlMessage) == 24, "USA28 control msg must be 24 bytes");
static_assert(sizeof(KeyspanUSA28PortStatusMessage) == 12, "USA28 status msg must be 12 bytes");
static_assert(sizeof(KeyspanGlobalControlMessage) == 3, "Global control msg must be 3 bytes");
#else
_Static_assert(sizeof(KeyspanUSA26PortControlMessage) == 32, "USA26 control msg must be 32 bytes");
_Static_assert(sizeof(KeyspanUSA26PortStatusMessage) == 9, "USA26 status msg must be 9 bytes");
_Static_assert(sizeof(KeyspanUSA28PortControlMessage) == 24, "USA28 control msg must be 24 bytes");
_Static_assert(sizeof(KeyspanUSA28PortStatusMessage) == 12, "USA28 status msg must be 12 bytes");
_Static_assert(sizeof(KeyspanGlobalControlMessage) == 3, "Global control msg must be 3 bytes");
#endif

typedef struct KeyspanDeviceProfile {
    uint16_t activeProductId;
    const char *modelName;
    KeyspanMessageFormat msgFormat;
    uint8_t numPorts;
    uint8_t indatFlip;
    uint8_t outdatFlip;
    uint8_t indatEndpoints[KEYSPAN_MAX_PORTS];
    uint8_t outdatEndpoints[KEYSPAN_MAX_PORTS];
    uint8_t inackEndpoints[KEYSPAN_MAX_PORTS];
    uint8_t outcontEndpoints[KEYSPAN_MAX_PORTS];
    uint8_t instatEndpoint;
    uint8_t glocontEndpoint;
    uint32_t baudClock;
} KeyspanDeviceProfile;

typedef struct KeyspanPortConfig {
    uint32_t baudRate;
    uint8_t dataBits;      /* 5, 6, 7, 8 */
    uint8_t stopBitsHalf;  /* 2 = 1 stop, 3 = 1.5 stop, 4 = 2 stop */
    KeyspanParity parity;
    bool ctsFlowControl;
    bool xonFlowControl;
    uint8_t xonChar;
    uint8_t xoffChar;
    bool dtr;
    bool rts;
    bool breakOn;
    bool loopbackMode;
    bool txFlush;
    bool rxFlush;
    bool returnStatus;
} KeyspanPortConfig;

typedef struct KeyspanRxErrors {
    bool overrun;
    bool parity;
    bool framing;
    bool gotBreak;
} KeyspanRxErrors;

typedef struct KeyspanPortStatus {
    uint8_t port;
    bool valid;
    bool isGlobal;
    bool cts;
    bool dsr;
    bool dcd;
    bool ri;
    bool txOff;
    bool txXoff;
    bool rxEnabled;
    bool rxBreak;
    bool rs232Invalid;
    bool controlResponse;
    uint8_t dataLost;
} KeyspanPortStatus;

/* Device & Firmware Classification */
bool keyspan_is_pre_enumeration_pid(uint16_t pid);
bool keyspan_is_active_pid(uint16_t pid);
const KeyspanDeviceProfile *keyspan_profile_for_active_pid(uint16_t pid);

/* Default port configuration (9600 8N1, DTR/RTS asserted) */
void keyspan_port_config_init_default(KeyspanPortConfig *cfg);

/* Baud calculations (return true on valid rate, false if invalid) */
bool keyspan_usa28x_calc_baud(uint32_t baudRate, uint8_t *baudHi, uint8_t *baudLo, uint8_t *prescaler);
bool keyspan_usa28_calc_baud(uint32_t baudRate, uint8_t portNum, uint8_t *baudHi, uint8_t *baudLo);

/* Build control messages: resetMode: 0=update, 1=open, 2=close */
void keyspan_build_usa26_control(const KeyspanPortConfig *cfg,
                                 uint8_t resetMode,
                                 bool includeClocking,
                                 KeyspanUSA26PortControlMessage *outMsg);

void keyspan_build_usa28_control(const KeyspanPortConfig *cfg,
                                 uint8_t portNum,
                                 uint8_t resetMode,
                                 KeyspanUSA28PortControlMessage *outMsg);

/* Encode/Decode bulk TX & RX data packets */
size_t keyspan_encode_tx_packet(KeyspanMessageFormat fmt,
                                KeyspanParity parity,
                                const uint8_t *payload,
                                size_t payloadLen,
                                uint8_t *outBuf,
                                size_t outBufCapacity);

void keyspan_decode_rx_packet(KeyspanMessageFormat fmt,
                              KeyspanParity parity,
                              const uint8_t *inBuf,
                              size_t inLen,
                              uint8_t *outData,
                              size_t maxOut,
                              size_t *outDataLen,
                              KeyspanRxErrors *outErrors);

/* Decode EP 0x87 status packets */
bool keyspan_decode_status_packet(KeyspanMessageFormat fmt,
                                  const uint8_t *inBuf,
                                  size_t inLen,
                                  KeyspanPortStatus *outStatus);

#ifdef __cplusplus
}
#endif

#endif /* KEYSPAN_PROTOCOL_H */
