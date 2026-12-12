import XCTest

final class KeyspanProtocolXCTests: XCTestCase {
    func testFirmwareTables() {
        XCTAssertEqual(kKeyspanUSA28FirmwareCount, 127)
        XCTAssertEqual(kKeyspanUSA28XFirmwareCount, 120)

        var count = 0
        let r28 = keyspan_firmware_for_pre_pid(UInt16(KEYSPAN_PID_USA28_PRE), &count)
        XCTAssertNotNil(r28)
        XCTAssertEqual(count, 127)

        let r28x = keyspan_firmware_for_pre_pid(UInt16(KEYSPAN_PID_USA28X_PRE), &count)
        XCTAssertNotNil(r28x)
        XCTAssertEqual(count, 120)

        let r28xb = keyspan_firmware_for_pre_pid(UInt16(KEYSPAN_PID_USA28XB_PRE), &count)
        XCTAssertNotNil(r28xb)
        XCTAssertEqual(count, 120)

        XCTAssertNil(keyspan_firmware_for_pre_pid(0x9999, &count))
        XCTAssertEqual(count, 0)
    }

    func testProfiles() throws {
        XCTAssertTrue(keyspan_is_pre_enumeration_pid(0x0101))
        XCTAssertTrue(keyspan_is_pre_enumeration_pid(0x0102))
        XCTAssertTrue(keyspan_is_pre_enumeration_pid(0x0113))
        XCTAssertFalse(keyspan_is_pre_enumeration_pid(0x0110))

        XCTAssertTrue(keyspan_is_active_pid(0x010F))
        XCTAssertTrue(keyspan_is_active_pid(0x0110))

        let p28xPtr = try XCTUnwrap(keyspan_profile_for_active_pid(0x0110))
        let p28x = p28xPtr.pointee
        XCTAssertEqual(p28x.msgFormat, KEYSPAN_MSG_USA26)
        XCTAssertEqual(p28x.indatFlip, 0)
        XCTAssertEqual(p28x.outdatFlip, 1)
        XCTAssertEqual(p28x.indatEndpoints.0, 0x81)
        XCTAssertEqual(p28x.indatEndpoints.1, 0x83)
        XCTAssertEqual(p28x.outdatEndpoints.0, 0x01)
        XCTAssertEqual(p28x.outdatEndpoints.1, 0x03)
        XCTAssertEqual(p28x.inackEndpoints.0, 0x85)
        XCTAssertEqual(p28x.inackEndpoints.1, 0x86)
        XCTAssertEqual(p28x.outcontEndpoints.0, 0x05)
        XCTAssertEqual(p28x.outcontEndpoints.1, 0x06)
        XCTAssertEqual(p28x.instatEndpoint, 0x87)
        XCTAssertEqual(p28x.glocontEndpoint, 0x07)

        let p28Ptr = try XCTUnwrap(keyspan_profile_for_active_pid(0x010F))
        let p28 = p28Ptr.pointee
        XCTAssertEqual(p28.msgFormat, KEYSPAN_MSG_USA28)
        XCTAssertEqual(p28.indatFlip, 1)
        XCTAssertEqual(p28.outdatFlip, 1)
    }

    func testBaudRates() {
        let rates: [UInt32] = [300, 1200, 9600, 19200, 31250, 38400, 57600, 115200, 230400]
        for rate in rates {
            var hi: UInt8 = 0
            var lo: UInt8 = 0
            var pre: UInt8 = 0
            XCTAssertTrue(keyspan_usa28x_calc_baud(rate, &hi, &lo, &pre))
            XCTAssertGreaterThanOrEqual(pre, 8)
            let div = (UInt32(hi) << 8) | UInt32(lo)
            XCTAssertGreaterThan(div, 0)
            let clk = (UInt32(KEYSPAN_USA28X_BAUDCLK) * 8) / UInt32(pre)
            let actual = clk / (div * 16)
            let err = actual > rate ? (actual - rate) : (rate - actual)
            XCTAssertLessThanOrEqual(err * 50, rate, "Accuracy out of 2% for \(rate) baud")
        }
        XCTAssertFalse(keyspan_usa28x_calc_baud(0, nil, nil, nil))

        var u28Hi: UInt8 = 0
        var u28Lo: UInt8 = 0
        XCTAssertTrue(keyspan_usa28_calc_baud(300, 0, &u28Hi, &u28Lo))
        XCTAssertFalse(keyspan_usa28_calc_baud(300, 1, &u28Hi, &u28Lo))
        XCTAssertTrue(keyspan_usa28_calc_baud(9600, 1, &u28Hi, &u28Lo))
    }

    func testControlAndDataPackets() {
        var cfg = KeyspanPortConfig()
        keyspan_port_config_init_default(&cfg)
        cfg.baudRate = 115200
        cfg.dataBits = 8
        cfg.stopBitsHalf = 2
        cfg.parity = KEYSPAN_PARITY_EVEN
        cfg.ctsFlowControl = true
        cfg.dtr = true
        cfg.rts = true
        cfg.loopbackMode = true

        var m26 = KeyspanUSA26PortControlMessage()
        keyspan_build_usa26_control(&cfg, 1, true, &m26)
        XCTAssertEqual(m26.setClocking, 0xFF)
        XCTAssertEqual(m26.setPrescaler, 0xFF)
        XCTAssertEqual(m26.setLcr, 0xFF)
        XCTAssertEqual(m26.lcr, UInt8(KEYSPAN_USA_DATABITS_8 | KEYSPAN_STOPBITS_1 | KEYSPAN_USA_PARITY_EVEN))
        XCTAssertEqual(m26.ctsFlowControl, 1)
        XCTAssertEqual(m26.xonFlowControl, 0)
        XCTAssertEqual(m26.loopbackMode, 1)
        XCTAssertEqual(m26._txOn, 1)
        XCTAssertEqual(m26.rxOn, 1)
        XCTAssertEqual(m26.rxFlush, 1)
        XCTAssertEqual(m26.resetDataToggle, 0xFF)

        // TX encode USA26
        let payload: [UInt8] = [0x41, 0x42, 0x43, 0x44] // "ABCD"
        var pkt = [UInt8](repeating: 0, count: 64)
        var pktLen = keyspan_encode_tx_packet(KEYSPAN_MSG_USA26, KEYSPAN_PARITY_NONE, payload, payload.count, &pkt, pkt.count)
        XCTAssertEqual(pktLen, 5)
        XCTAssertEqual(pkt[0], 0x00)
        XCTAssertEqual(Array(pkt[1..<5]), payload)

        // TX encode USA28 with odd parity
        pktLen = keyspan_encode_tx_packet(KEYSPAN_MSG_USA28, KEYSPAN_PARITY_ODD, payload, 2, &pkt, pkt.count)
        XCTAssertEqual(pktLen, 5)
        XCTAssertEqual(pkt[0], 0x00)
        XCTAssertEqual(pkt[1], 0x01)
        XCTAssertEqual(pkt[2], 0x41)
        XCTAssertEqual(pkt[3], 0x01)
        XCTAssertEqual(pkt[4], 0x42)

        // RX decode USA26 normal mode (0x80 clear)
        let rxNormal: [UInt8] = [0x00, 0x48, 0x69, 0x21] // "Hi!"
        var out = [UInt8](repeating: 0, count: 64)
        var outLen = 0
        var errs = KeyspanRxErrors()
        keyspan_decode_rx_packet(KEYSPAN_MSG_USA26, KEYSPAN_PARITY_NONE, rxNormal, rxNormal.count, &out, out.count, &outLen, &errs)
        XCTAssertEqual(outLen, 3)
        XCTAssertEqual(Array(out[0..<3]), [0x48, 0x69, 0x21])
        XCTAssertFalse(errs.overrun)
        XCTAssertFalse(errs.parity)
        XCTAssertFalse(errs.framing)
        XCTAssertFalse(errs.gotBreak)

        // RX decode USA26 error mode (0x80 set)
        let rxErr: [UInt8] = [
            UInt8(0x80 | KEYSPAN_RXERROR_PARITY), 0x58,
            UInt8(0x80 | KEYSPAN_RXERROR_FRAMING), 0x59
        ]
        keyspan_decode_rx_packet(KEYSPAN_MSG_USA26, KEYSPAN_PARITY_NONE, rxErr, rxErr.count, &out, out.count, &outLen, &errs)
        XCTAssertEqual(outLen, 2)
        XCTAssertEqual(out[0], 0x58)
        XCTAssertEqual(out[1], 0x59)
        XCTAssertTrue(errs.parity)
        XCTAssertTrue(errs.framing)
        XCTAssertFalse(errs.overrun)

        // Status decode USA26
        var st26 = KeyspanUSA26PortStatusMessage(
            port: 1,
            hskia_cts: 1,
            gpia_dcd: 1,
            dsr: 0,
            ri: 1,
            _txOff: 0,
            _txXoff: 0,
            rxEnabled: 1,
            controlResponse: 1
        )
        var st = KeyspanPortStatus()
        let decoded = withUnsafeBytes(of: &st26) { raw in
            keyspan_decode_status_packet(
                KEYSPAN_MSG_USA26,
                raw.bindMemory(to: UInt8.self).baseAddress,
                MemoryLayout<KeyspanUSA26PortStatusMessage>.size,
                &st
            )
        }
        XCTAssertTrue(decoded)
        XCTAssertTrue(st.valid)
        XCTAssertFalse(st.isGlobal)
        XCTAssertEqual(st.port, 1)
        XCTAssertTrue(st.cts)
        XCTAssertTrue(st.dcd)
        XCTAssertFalse(st.dsr)
        XCTAssertTrue(st.ri)
        XCTAssertTrue(st.rxEnabled)
        XCTAssertTrue(st.controlResponse)
    }
}
