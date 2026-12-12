#include "KeyspanProtocol.h"
#include <string.h>

static const KeyspanDeviceProfile kUSA28Profile = {
    .activeProductId = KEYSPAN_PID_USA28_ACTIVE,
    .modelName = "Keyspan USA-28",
    .msgFormat = KEYSPAN_MSG_USA28,
    .numPorts = 2,
    .indatFlip = 1,
    .outdatFlip = 1,
    .indatEndpoints = { 0x81u, 0x83u },
    .outdatEndpoints = { 0x01u, 0x03u },
    .inackEndpoints = { 0x85u, 0x86u },
    .outcontEndpoints = { 0x05u, 0x06u },
    .instatEndpoint = 0x87u,
    .glocontEndpoint = 0x07u,
    .baudClock = KEYSPAN_USA28_BAUDCLK
};

static const KeyspanDeviceProfile kUSA28XProfile = {
    .activeProductId = KEYSPAN_PID_USA28X_ACTIVE,
    .modelName = "Keyspan USA-28X",
    .msgFormat = KEYSPAN_MSG_USA26,
    .numPorts = 2,
    .indatFlip = 0,
    .outdatFlip = 1,
    .indatEndpoints = { 0x81u, 0x83u },
    .outdatEndpoints = { 0x01u, 0x03u },
    .inackEndpoints = { 0x85u, 0x86u },
    .outcontEndpoints = { 0x05u, 0x06u },
    .instatEndpoint = 0x87u,
    .glocontEndpoint = 0x07u,
    .baudClock = KEYSPAN_USA28X_BAUDCLK
};

bool keyspan_is_pre_enumeration_pid(uint16_t pid) {
    return pid == KEYSPAN_PID_USA28_PRE ||
           pid == KEYSPAN_PID_USA28X_PRE ||
           pid == KEYSPAN_PID_USA28XB_PRE;
}

bool keyspan_is_active_pid(uint16_t pid) {
    return pid == KEYSPAN_PID_USA28_ACTIVE ||
           pid == KEYSPAN_PID_USA28X_ACTIVE;
}

const KeyspanDeviceProfile *keyspan_profile_for_active_pid(uint16_t pid) {
    switch (pid) {
    case KEYSPAN_PID_USA28_ACTIVE:
        return &kUSA28Profile;
    case KEYSPAN_PID_USA28X_ACTIVE:
        return &kUSA28XProfile;
    default:
        return NULL;
    }
}

void keyspan_port_config_init_default(KeyspanPortConfig *cfg) {
    if (!cfg) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->baudRate = 9600u;
    cfg->dataBits = 8u;
    cfg->stopBitsHalf = 2u;
    cfg->parity = KEYSPAN_PARITY_NONE;
    cfg->ctsFlowControl = false;
    cfg->xonFlowControl = false;
    cfg->xonChar = 17u;  /* DC1 / XON */
    cfg->xoffChar = 19u; /* DC3 / XOFF */
    cfg->dtr = false;
    cfg->rts = false;
    cfg->breakOn = false;
    cfg->loopbackMode = false;
}

bool keyspan_usa28x_calc_baud(uint32_t baudRate, uint8_t *baudHi, uint8_t *baudLo, uint8_t *prescaler) {
    if (baudRate == 0u) {
        return false;
    }
    uint64_t b16 = (uint64_t)baudRate * 16ULL;
    if (b16 == 0u || b16 > 0xFFFFFFFFULL) {
        return false;
    }
    uint32_t b16_32 = (uint32_t)b16;
    uint32_t smallestDiff = 0xFFFFFFFFu;
    uint8_t bestPrescaler = 0u;

    for (uint32_t i = 8u; i <= 0xFFu; ++i) {
        uint32_t clk = (KEYSPAN_USA28X_BAUDCLK * 8u) / i;
        uint32_t div = clk / b16_32;
        if (div == 0u) {
            continue;
        }
        uint32_t res = clk / div;
        uint32_t diff = (res > b16_32) ? (res - b16_32) : (b16_32 - res);
        if (diff < smallestDiff) {
            bestPrescaler = (uint8_t)i;
            smallestDiff = diff;
        }
    }

    if (bestPrescaler == 0u) {
        return false;
    }

    uint32_t clk = (KEYSPAN_USA28X_BAUDCLK * 8u) / (uint32_t)bestPrescaler;
    uint32_t div = clk / b16_32;
    if (div == 0u || div > 0xFFFFu) {
        return false;
    }

    if (baudLo) {
        *baudLo = (uint8_t)(div & 0xFFu);
    }
    if (baudHi) {
        *baudHi = (uint8_t)((div >> 8) & 0xFFu);
    }
    if (prescaler) {
        *prescaler = bestPrescaler;
    }
    return true;
}

bool keyspan_usa28_calc_baud(uint32_t baudRate, uint8_t portNum, uint8_t *baudHi, uint8_t *baudLo) {
    if (baudRate == 0u) {
        return false;
    }
    uint64_t b16 = (uint64_t)baudRate * 16ULL;
    if (b16 == 0u || b16 > KEYSPAN_USA28_BAUDCLK) {
        return false;
    }

    uint32_t div = KEYSPAN_USA28_BAUDCLK / (uint32_t)b16;
    if (div == 0u) {
        return false;
    }

    if (portNum == 0u) {
        if (div > 0xFFFFu) {
            return false;
        }
    } else if (portNum == 1u) {
        if (div > 0xFFu) {
            return false;
        }
    } else {
        return false;
    }

    uint32_t cnt = (uint32_t)(0u - div);
    if (baudLo) {
        *baudLo = (uint8_t)(cnt & 0xFFu);
    }
    if (baudHi) {
        *baudHi = (uint8_t)((cnt >> 8) & 0xFFu);
    }
    return true;
}

static uint8_t encode_usa26_lcr(const KeyspanPortConfig *cfg) {
    uint8_t lcr = 0u;
    switch (cfg->dataBits) {
    case 5: lcr |= KEYSPAN_USA_DATABITS_5; break;
    case 6: lcr |= KEYSPAN_USA_DATABITS_6; break;
    case 7: lcr |= KEYSPAN_USA_DATABITS_7; break;
    case 8:
    default: lcr |= KEYSPAN_USA_DATABITS_8; break;
    }

    if (cfg->stopBitsHalf > 2u) {
        lcr |= KEYSPAN_STOPBITS_1_5_OR_2;
    }

    switch (cfg->parity) {
    case KEYSPAN_PARITY_ODD:   lcr |= KEYSPAN_USA_PARITY_ODD; break;
    case KEYSPAN_PARITY_EVEN:  lcr |= KEYSPAN_USA_PARITY_EVEN; break;
    case KEYSPAN_PARITY_MARK:  lcr |= KEYSPAN_USA_PARITY_MARK; break;
    case KEYSPAN_PARITY_SPACE: lcr |= KEYSPAN_USA_PARITY_SPACE; break;
    case KEYSPAN_PARITY_NONE:
    default:
        lcr |= KEYSPAN_USA_PARITY_NONE;
        break;
    }
    return lcr;
}

void keyspan_build_usa26_control(const KeyspanPortConfig *cfg,
                                 uint8_t resetMode,
                                 bool includeClocking,
                                 KeyspanUSA26PortControlMessage *outMsg) {
    if (!cfg || !outMsg) {
        return;
    }
    memset(outMsg, 0, sizeof(*outMsg));

    if (includeClocking) {
        outMsg->setClocking = 0xFFu;
        if (!keyspan_usa28x_calc_baud(cfg->baudRate, &outMsg->baudHi, &outMsg->baudLo, &outMsg->prescaler)) {
            outMsg->baudLo = 0u;
            outMsg->baudHi = 125u;
            outMsg->prescaler = 10u;
        }
        outMsg->setPrescaler = 0xFFu;
    }

    outMsg->setLcr = 0xFFu;
    outMsg->lcr = encode_usa26_lcr(cfg);

    outMsg->setFlowControl = 0xFFu;
    outMsg->ctsFlowControl = cfg->ctsFlowControl ? 1u : 0u;
    outMsg->xonFlowControl = cfg->xonFlowControl ? 1u : 0u;
    outMsg->xonChar = cfg->xonChar ? cfg->xonChar : 17u;
    outMsg->xoffChar = cfg->xoffChar ? cfg->xoffChar : 19u;

    outMsg->setTxTriState_setRts = 0xFFu;
    outMsg->txTriState_rts = cfg->rts ? 1u : 0u;

    outMsg->setHskoa_setDtr = 0xFFu;
    outMsg->hskoa_dtr = cfg->dtr ? 1u : 0u;

    outMsg->forwardingLength = 1u;
    outMsg->reportHskiaChanges_dsrFlowControl = 1u;
    outMsg->txAckThreshold = 1u;
    outMsg->loopbackMode = cfg->loopbackMode ? 1u : 0u;

    if (resetMode == 1u) {
        /* Open */
        outMsg->_txOn = 1u;
        outMsg->_txOff = 0u;
        outMsg->txFlush = 0u;
        outMsg->txBreak = cfg->breakOn ? 1u : 0u;
        outMsg->rxOn = 1u;
        outMsg->rxOff = 0u;
        outMsg->rxFlush = 1u;
        outMsg->rxForward = 0u;
        outMsg->returnStatus = 1u;
        outMsg->resetDataToggle = 0xFFu;
    } else if (resetMode == 2u) {
        /* Close */
        outMsg->_txOn = 0u;
        outMsg->_txOff = 1u;
        outMsg->txFlush = 0u;
        outMsg->txBreak = 0u;
        outMsg->rxOn = 0u;
        outMsg->rxOff = 1u;
        outMsg->rxFlush = 1u;
        outMsg->rxForward = 0u;
        outMsg->returnStatus = 0u;
        outMsg->resetDataToggle = 0u;
    } else {
        /* Update */
        outMsg->_txOn = cfg->breakOn ? 0u : 1u;
        outMsg->_txOff = 0u;
        outMsg->txFlush = cfg->txFlush ? 1u : 0u;
        outMsg->txBreak = cfg->breakOn ? 1u : 0u;
        outMsg->rxOn = 0u;
        outMsg->rxOff = 0u;
        outMsg->rxFlush = cfg->rxFlush ? 1u : 0u;
        outMsg->rxForward = 0u;
        outMsg->returnStatus = cfg->returnStatus ? 1u : 0u;
        outMsg->resetDataToggle = 0u;
    }
}

void keyspan_build_usa28_control(const KeyspanPortConfig *cfg,
                                 uint8_t portNum,
                                 uint8_t resetMode,
                                 KeyspanUSA28PortControlMessage *outMsg) {
    if (!cfg || !outMsg) {
        return;
    }
    memset(outMsg, 0, sizeof(*outMsg));

    if (cfg->baudRate == 230400u) {
        outMsg->setBaudRate = 3u;
    } else if (cfg->baudRate == 115200u) {
        outMsg->setBaudRate = 2u;
    } else {
        outMsg->setBaudRate = 1u;
        if (!keyspan_usa28_calc_baud(cfg->baudRate, portNum, &outMsg->baudHi, &outMsg->baudLo)) {
            outMsg->baudLo = 0xFFu;
            outMsg->baudHi = 0xB2u; /* 9600 baud */
        }
    }

    outMsg->parity = (cfg->parity != KEYSPAN_PARITY_NONE) ? 1u : 0u;
    outMsg->ctsFlowControl = cfg->ctsFlowControl ? 1u : 0u;
    outMsg->xonFlowControl = cfg->xonFlowControl ? 1u : 0u;
    outMsg->rts = cfg->rts ? 1u : 0u;
    outMsg->dtr = cfg->dtr ? 1u : 0u;

    outMsg->forwardingLength = 1u;
    outMsg->forwardMs = 10u;
    outMsg->breakThreshold = 45u;
    outMsg->xonChar = cfg->xonChar ? cfg->xonChar : 17u;
    outMsg->xoffChar = cfg->xoffChar ? cfg->xoffChar : 19u;

    if (resetMode == 1u) {
        outMsg->_txOn = 1u;
        outMsg->rxOn = 1u;
        outMsg->rxFlush = 1u;
        outMsg->returnStatus = 1u;
        outMsg->resetDataToggle = 0xFFu;
    } else if (resetMode == 2u) {
        outMsg->_txOff = 1u;
        outMsg->rxOff = 1u;
        outMsg->rxFlush = 1u;
    } else {
        outMsg->_txOn = cfg->breakOn ? 0u : 1u;
        outMsg->txBreak = cfg->breakOn ? 1u : 0u;
        outMsg->txFlush = cfg->txFlush ? 1u : 0u;
        outMsg->rxFlush = cfg->rxFlush ? 1u : 0u;
        outMsg->returnStatus = cfg->returnStatus ? 1u : 0u;
    }
}

static uint8_t compute_parity_bit(uint8_t byteVal, KeyspanParity parity) {
    uint8_t ones = (uint8_t)__builtin_popcount((unsigned int)byteVal);
    switch (parity) {
    case KEYSPAN_PARITY_ODD:
        return (ones & 1u) ? 0u : KEYSPAN_USA28_TX_PARITY_BIT;
    case KEYSPAN_PARITY_EVEN:
        return (ones & 1u) ? KEYSPAN_USA28_TX_PARITY_BIT : 0u;
    case KEYSPAN_PARITY_MARK:
        return KEYSPAN_USA28_TX_PARITY_BIT;
    case KEYSPAN_PARITY_SPACE:
    case KEYSPAN_PARITY_NONE:
    default:
        return 0u;
    }
}

size_t keyspan_encode_tx_packet(KeyspanMessageFormat fmt,
                                KeyspanParity parity,
                                const uint8_t *payload,
                                size_t payloadLen,
                                uint8_t *outBuf,
                                size_t outBufCapacity) {
    if (!payload || !outBuf || payloadLen == 0u || outBufCapacity < 2u) {
        return 0u;
    }

    if (fmt == KEYSPAN_MSG_USA28 && parity != KEYSPAN_PARITY_NONE) {
        size_t maxPairs = (outBufCapacity - 1u) / 2u;
        if (maxPairs > 31u) {
            maxPairs = 31u;
        }
        size_t n = payloadLen < maxPairs ? payloadLen : maxPairs;
        if (n == 0u) {
            return 0u;
        }
        outBuf[0] = 0x00u; /* RQSTACK */
        for (size_t i = 0u; i < n; ++i) {
            outBuf[1u + i * 2u] = compute_parity_bit(payload[i], parity);
            outBuf[2u + i * 2u] = payload[i];
        }
        return 1u + n * 2u;
    }

    size_t maxData = outBufCapacity - 1u;
    if (maxData > KEYSPAN_MAX_TX_PAYLOAD_LEN) {
        maxData = KEYSPAN_MAX_TX_PAYLOAD_LEN;
    }
    size_t n = payloadLen < maxData ? payloadLen : maxData;
    outBuf[0] = 0x00u; /* RQSTACK */
    memcpy(outBuf + 1u, payload, n);
    return 1u + n;
}

void keyspan_decode_rx_packet(KeyspanMessageFormat fmt,
                              KeyspanParity parity,
                              const uint8_t *inBuf,
                              size_t inLen,
                              uint8_t *outData,
                              size_t maxOut,
                              size_t *outDataLen,
                              KeyspanRxErrors *outErrors) {
    if (outDataLen) {
        *outDataLen = 0u;
    }
    if (outErrors) {
        memset(outErrors, 0, sizeof(*outErrors));
    }
    if (!inBuf || inLen == 0u || !outData || maxOut == 0u) {
        return;
    }

    size_t written = 0u;

    if (fmt == KEYSPAN_MSG_USA26) {
        if ((inBuf[0] & 0x80u) == 0u) {
            if (outErrors && (inBuf[0] & KEYSPAN_RXERROR_OVERRUN)) {
                outErrors->overrun = true;
            }
            for (size_t i = 1u; i < inLen && written < maxOut; ++i) {
                outData[written++] = inBuf[i];
            }
        } else {
            for (size_t i = 0u; i + 1u < inLen && written < maxOut; i += 2u) {
                uint8_t stat = inBuf[i];
                if (outErrors) {
                    if (stat & KEYSPAN_RXERROR_OVERRUN) outErrors->overrun = true;
                    if (stat & KEYSPAN_RXERROR_PARITY)  outErrors->parity = true;
                    if (stat & KEYSPAN_RXERROR_FRAMING) outErrors->framing = true;
                    if (stat & KEYSPAN_RXERROR_BREAK)   outErrors->gotBreak = true;
                }
                outData[written++] = inBuf[i + 1u];
            }
        }
    } else {
        /* KEYSPAN_MSG_USA28 */
        if (parity == KEYSPAN_PARITY_NONE) {
            size_t n = inLen < maxOut ? inLen : maxOut;
            memcpy(outData, inBuf, n);
            written = n;
        } else {
            for (size_t i = 0u; i + 1u < inLen && written < maxOut; i += 2u) {
                uint8_t byteVal = inBuf[i];
                uint8_t stat = inBuf[i + 1u];
                uint8_t rxBit = (stat & KEYSPAN_USA28_RX_PARITY_BIT) ? 1u : 0u;
                uint8_t expBit = compute_parity_bit(byteVal, parity) ? 1u : 0u;
                if (outErrors && rxBit != expBit) {
                    outErrors->parity = true;
                }
                outData[written++] = byteVal;
            }
        }
    }

    if (outDataLen) {
        *outDataLen = written;
    }
}

bool keyspan_decode_status_packet(KeyspanMessageFormat fmt,
                                  const uint8_t *inBuf,
                                  size_t inLen,
                                  KeyspanPortStatus *outStatus) {
    if (!inBuf || !outStatus) {
        return false;
    }
    memset(outStatus, 0, sizeof(*outStatus));

    if (fmt == KEYSPAN_MSG_USA26) {
        if (inLen == sizeof(KeyspanUSA26PortStatusMessage)) {
            const KeyspanUSA26PortStatusMessage *msg = (const KeyspanUSA26PortStatusMessage *)inBuf;
            outStatus->port = msg->port;
            outStatus->valid = msg->port < KEYSPAN_MAX_PORTS;
            outStatus->isGlobal = (msg->port >= 2u);
            outStatus->cts = (msg->hskia_cts != 0u);
            outStatus->dcd = (msg->gpia_dcd != 0u);
            outStatus->dsr = (msg->dsr != 0u);
            outStatus->ri = (msg->ri != 0u);
            outStatus->txOff = (msg->_txOff != 0u);
            outStatus->txXoff = (msg->_txXoff != 0u);
            outStatus->rxEnabled = (msg->rxEnabled != 0u);
            outStatus->controlResponse = (msg->controlResponse != 0u);
            return true;
        }
        if (inLen == sizeof(KeyspanGlobalStatusMessage)) {
            const KeyspanGlobalStatusMessage *gmsg = (const KeyspanGlobalStatusMessage *)inBuf;
            outStatus->port = gmsg->port;
            outStatus->valid = true;
            outStatus->isGlobal = true;
            return true;
        }
        return false;
    }

    /* KEYSPAN_MSG_USA28 */
    if (inLen == sizeof(KeyspanUSA28PortStatusMessage)) {
        const KeyspanUSA28PortStatusMessage *msg = (const KeyspanUSA28PortStatusMessage *)inBuf;
        outStatus->port = msg->port;
        outStatus->valid = msg->port < KEYSPAN_MAX_PORTS;
        outStatus->isGlobal = (msg->port >= 2u);
        outStatus->cts = (msg->cts != 0u);
        outStatus->dsr = (msg->dsr != 0u);
        outStatus->dcd = (msg->dcd != 0u);
        outStatus->ri = (msg->ri != 0u);
        outStatus->txOff = (msg->_txOff != 0u);
        outStatus->txXoff = (msg->_txXoff != 0u);
        outStatus->dataLost = msg->dataLost;
        outStatus->rxEnabled = (msg->rxEnabled != 0u);
        outStatus->rxBreak = (msg->rxBreak != 0u);
        outStatus->rs232Invalid = (msg->rs232invalid != 0u);
        outStatus->controlResponse = (msg->controlResponse != 0u);
        return true;
    }
    if (inLen == sizeof(KeyspanGlobalStatusMessage)) {
        const KeyspanGlobalStatusMessage *gmsg = (const KeyspanGlobalStatusMessage *)inBuf;
        outStatus->port = gmsg->port;
        outStatus->valid = true;
        outStatus->isGlobal = true;
        return true;
    }
    return false;
}
