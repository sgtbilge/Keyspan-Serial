#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../Sources/Shared/KeyspanFirmware.h"
#include "../Sources/Shared/KeyspanProtocol.h"

static void test_firmware_tables(void) {
    assert(kKeyspanUSA28FirmwareCount == 127);
    assert(kKeyspanUSA28XFirmwareCount == 120);

    size_t count = 0;
    const KeyspanFirmwareRecord *r28 = keyspan_firmware_for_pre_pid(KEYSPAN_PID_USA28_PRE, &count);
    assert(r28 == kKeyspanUSA28Firmware && count == 127);

    const KeyspanFirmwareRecord *r28x = keyspan_firmware_for_pre_pid(KEYSPAN_PID_USA28X_PRE, &count);
    assert(r28x == kKeyspanUSA28XFirmware && count == 120);

    const KeyspanFirmwareRecord *r28xb = keyspan_firmware_for_pre_pid(KEYSPAN_PID_USA28XB_PRE, &count);
    assert(r28xb == kKeyspanUSA28XFirmware && count == 120);

    assert(keyspan_firmware_for_pre_pid(0x9999, &count) == NULL && count == 0);
    printf("PASS: test_firmware_tables\n");
}

static void test_profiles(void) {
    assert(keyspan_is_pre_enumeration_pid(0x0101));
    assert(keyspan_is_pre_enumeration_pid(0x0102));
    assert(keyspan_is_pre_enumeration_pid(0x0113));
    assert(!keyspan_is_pre_enumeration_pid(0x0110));

    assert(keyspan_is_active_pid(0x010F));
    assert(keyspan_is_active_pid(0x0110));

    const KeyspanDeviceProfile *p28x = keyspan_profile_for_active_pid(0x0110);
    assert(p28x != NULL);
    assert(p28x->msgFormat == KEYSPAN_MSG_USA26);
    assert(p28x->indatFlip == 0);
    assert(p28x->outdatFlip == 1);
    assert(p28x->indatEndpoints[0] == 0x81 && p28x->indatEndpoints[1] == 0x83);
    assert(p28x->outdatEndpoints[0] == 0x01 && p28x->outdatEndpoints[1] == 0x03);
    assert(p28x->inackEndpoints[0] == 0x85 && p28x->inackEndpoints[1] == 0x86);
    assert(p28x->outcontEndpoints[0] == 0x05 && p28x->outcontEndpoints[1] == 0x06);
    assert(p28x->instatEndpoint == 0x87 && p28x->glocontEndpoint == 0x07);

    const KeyspanDeviceProfile *p28 = keyspan_profile_for_active_pid(0x010F);
    assert(p28 != NULL);
    assert(p28->msgFormat == KEYSPAN_MSG_USA28);
    assert(p28->indatFlip == 1 && p28->outdatFlip == 1);
    printf("PASS: test_profiles\n");
}

static void test_baud_rates(void) {
    uint32_t rates[] = { 300, 1200, 9600, 19200, 31250, 38400, 57600, 115200, 230400 };
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i) {
        uint8_t hi = 0, lo = 0, pre = 0;
        assert(keyspan_usa28x_calc_baud(rates[i], &hi, &lo, &pre));
        assert(pre >= 8);
        uint32_t div = ((uint32_t)hi << 8) | (uint32_t)lo;
        assert(div > 0);
        uint32_t clk = (KEYSPAN_USA28X_BAUDCLK * 8u) / (uint32_t)pre;
        uint32_t actual = clk / (div * 16u);
        uint32_t err = actual > rates[i] ? (actual - rates[i]) : (rates[i] - actual);
        /* Verify accuracy within 2% */
        assert(err * 50u <= rates[i]);
    }
    assert(!keyspan_usa28x_calc_baud(0, NULL, NULL, NULL));

    /* USA-28 port 0 supports 300 baud (16-bit counter); port 1 is 8-bit counter */
    uint8_t u28Hi = 0, u28Lo = 0;
    assert(keyspan_usa28_calc_baud(300, 0, &u28Hi, &u28Lo));
    assert(!keyspan_usa28_calc_baud(300, 1, &u28Hi, &u28Lo));
    assert(keyspan_usa28_calc_baud(9600, 1, &u28Hi, &u28Lo));
    printf("PASS: test_baud_rates\n");
}

static void test_control_and_data_packets(void) {
    KeyspanPortConfig cfg;
    keyspan_port_config_init_default(&cfg);
    cfg.baudRate = 115200;
    cfg.dataBits = 8;
    cfg.stopBitsHalf = 2;
    cfg.parity = KEYSPAN_PARITY_EVEN;
    cfg.ctsFlowControl = true;
    cfg.dtr = true;
    cfg.rts = true;
    cfg.loopbackMode = true;

    KeyspanUSA26PortControlMessage m26;
    keyspan_build_usa26_control(&cfg, 1, true, &m26);
    assert(m26.setClocking == 0xFF);
    assert(m26.setPrescaler == 0xFF);
    assert(m26.setLcr == 0xFF);
    assert(m26.lcr == (KEYSPAN_USA_DATABITS_8 | KEYSPAN_STOPBITS_1 | KEYSPAN_USA_PARITY_EVEN));
    assert(m26.ctsFlowControl == 1 && m26.xonFlowControl == 0);
    assert(m26.loopbackMode == 1);
    assert(m26._txOn == 1 && m26.rxOn == 1 && m26.rxFlush == 1 && m26.resetDataToggle == 0xFF);

    /* TX encode USA26 */
    const uint8_t payload[] = { 'A', 'B', 'C', 'D' };
    uint8_t pkt[64];
    size_t pktLen = keyspan_encode_tx_packet(KEYSPAN_MSG_USA26, KEYSPAN_PARITY_NONE, payload, sizeof(payload), pkt, sizeof(pkt));
    assert(pktLen == 5);
    assert(pkt[0] == 0x00);
    assert(memcmp(pkt + 1, payload, 4) == 0);

    /* TX encode USA28 with odd parity */
    pktLen = keyspan_encode_tx_packet(KEYSPAN_MSG_USA28, KEYSPAN_PARITY_ODD, payload, 2, pkt, sizeof(pkt));
    assert(pktLen == 5);
    assert(pkt[0] == 0x00);
    /* 'A' = 0x41 (2 ones -> odd parity bit = 1) */
    assert(pkt[1] == 0x01 && pkt[2] == 'A');
    /* 'B' = 0x42 (2 ones -> odd parity bit = 1) */
    assert(pkt[3] == 0x01 && pkt[4] == 'B');

    /* RX decode USA26 normal mode (0x80 clear) */
    uint8_t rxNormal[] = { 0x00, 'H', 'i', '!' };
    uint8_t out[64];
    size_t outLen = 0;
    KeyspanRxErrors errs;
    keyspan_decode_rx_packet(KEYSPAN_MSG_USA26, KEYSPAN_PARITY_NONE, rxNormal, sizeof(rxNormal), out, sizeof(out), &outLen, &errs);
    assert(outLen == 3 && memcmp(out, "Hi!", 3) == 0);
    assert(!errs.overrun && !errs.parity && !errs.framing && !errs.gotBreak);

    /* RX decode USA26 error mode (0x80 set) */
    uint8_t rxErr[] = { 0x80 | KEYSPAN_RXERROR_PARITY, 'X', 0x80 | KEYSPAN_RXERROR_FRAMING, 'Y' };
    keyspan_decode_rx_packet(KEYSPAN_MSG_USA26, KEYSPAN_PARITY_NONE, rxErr, sizeof(rxErr), out, sizeof(out), &outLen, &errs);
    assert(outLen == 2 && out[0] == 'X' && out[1] == 'Y');
    assert(errs.parity && errs.framing && !errs.overrun);

    /* Status decode USA26 */
    KeyspanUSA26PortStatusMessage st26 = {
        .port = 1,
        .hskia_cts = 1,
        .gpia_dcd = 1,
        .dsr = 0,
        .ri = 1,
        ._txOff = 0,
        ._txXoff = 0,
        .rxEnabled = 1,
        .controlResponse = 1
    };
    KeyspanPortStatus st;
    assert(keyspan_decode_status_packet(KEYSPAN_MSG_USA26, (const uint8_t *)&st26, sizeof(st26), &st));
    assert(st.valid && !st.isGlobal && st.port == 1);
    assert(st.cts && st.dcd && !st.dsr && st.ri && st.rxEnabled && st.controlResponse);

    printf("PASS: test_control_and_data_packets\n");
}

int main(void) {
    test_firmware_tables();
    test_profiles();
    test_baud_rates();
    test_control_and_data_packets();
    printf("All KeyspanProtocolTests passed.\n");
    return 0;
}
