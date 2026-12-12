#include <os/log.h>
#include <stdatomic.h>
#include <string.h>
#include <DriverKit/DriverKit.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <DriverKit/IOMemoryMap.h>
#include <SerialDriverKit/SerialDriverKit.h>
#include <SerialDriverKit/SerialPortInterface.h>
#include <USBDriverKit/USBDriverKit.h>

#include "KeyspanUSA28SerialPort.h"
#include "../Shared/KeyspanProtocol.h"

struct RxActionContext {
    uint8_t index;
};

struct TxActionContext {
    uint8_t index;
};

struct KeyspanUSA28SerialPort_IVars {
    uint8_t portIndex;
    uint16_t activeProductId;
    const KeyspanDeviceProfile *profile;

    IOUSBHostPipe *inPipes[2];
    IOUSBHostPipe *outPipes[2];
    IOUSBHostPipe *inAckPipe;
    IOUSBHostPipe *outCtrlPipe;

    IOBufferMemoryDescriptor *inBuffers[2];
    IOBufferMemoryDescriptor *outBuffers[2];
    IOBufferMemoryDescriptor *inAckBuffer;
    IOBufferMemoryDescriptor *outCtrlBuffer;

    OSAction *rxActions[2];
    OSAction *txActions[2];
    OSAction *ackAction;
    OSAction *ctrlAction;

    IOMemoryMap *ifMap;
    IOMemoryMap *rxMap;
    IOMemoryMap *txMap;
    driverkit::serial::SerialPortInterface *serialIface;
    uint8_t *rxRingBase;
    uint8_t *txRingBase;
    uint32_t rxOffset;
    uint32_t txOffset;
    uint32_t rxMask;
    uint32_t txMask;
    uint32_t rxSize;
    uint32_t txSize;

    KeyspanPortConfig config;
    bool active;
    bool rxPaused[2];
    bool txInFlight[2];
    bool ctrlInFlight;
    bool ctrlPending;
    uint8_t pendingResetMode;
    bool pendingIncludeClocking;
    uint8_t outFlip;

    bool cts;
    bool dsr;
    bool ri;
    bool dcd;
};

static inline void RetainPipe(IOUSBHostPipe **slot, IOUSBHostPipe *pipe) {
    *slot = pipe;
    if (pipe) {
        pipe->retain();
    }
}

bool KeyspanUSA28SerialPort::init() {
    if (!super::init()) {
        return false;
    }
    ivars = IONewZero(KeyspanUSA28SerialPort_IVars, 1);
    if (!ivars) {
        return false;
    }
    keyspan_port_config_init_default(&ivars->config);
    return true;
}

void KeyspanUSA28SerialPort::free() {
    if (ivars) {
        OSSafeReleaseNULL(ivars->ifMap);
        OSSafeReleaseNULL(ivars->rxMap);
        OSSafeReleaseNULL(ivars->txMap);
        for (int i = 0; i < 2; ++i) {
            OSSafeReleaseNULL(ivars->rxActions[i]);
            OSSafeReleaseNULL(ivars->txActions[i]);
            OSSafeReleaseNULL(ivars->inBuffers[i]);
            OSSafeReleaseNULL(ivars->outBuffers[i]);
            OSSafeReleaseNULL(ivars->inPipes[i]);
            OSSafeReleaseNULL(ivars->outPipes[i]);
        }
        OSSafeReleaseNULL(ivars->ackAction);
        OSSafeReleaseNULL(ivars->ctrlAction);
        OSSafeReleaseNULL(ivars->inAckBuffer);
        OSSafeReleaseNULL(ivars->outCtrlBuffer);
        OSSafeReleaseNULL(ivars->inAckPipe);
        OSSafeReleaseNULL(ivars->outCtrlPipe);
        IOSafeDeleteNULL(ivars, KeyspanUSA28SerialPort_IVars, 1);
    }
    super::free();
}

kern_return_t KeyspanUSA28SerialPort::ConfigurePort(uint8_t portIndex,
                                                    uint16_t activeProductId,
                                                    IOUSBHostPipe *inData0,
                                                    IOUSBHostPipe *inData1,
                                                    IOUSBHostPipe *outData0,
                                                    IOUSBHostPipe *outData1,
                                                    IOUSBHostPipe *inAck,
                                                    IOUSBHostPipe *outControl) {
    if (!ivars) {
        return kIOReturnNoMemory;
    }

    ivars->portIndex = portIndex;
    ivars->activeProductId = activeProductId;
    ivars->profile = keyspan_profile_for_active_pid(activeProductId);
    if (!ivars->profile) {
        return kIOReturnUnsupported;
    }

    RetainPipe(&ivars->inPipes[0], inData0);
    RetainPipe(&ivars->inPipes[1], inData1);
    RetainPipe(&ivars->outPipes[0], outData0);
    RetainPipe(&ivars->outPipes[1], outData1);
    RetainPipe(&ivars->inAckPipe, inAck);
    RetainPipe(&ivars->outCtrlPipe, outControl);

    for (uint8_t i = 0; i < 2; ++i) {
        if (ivars->inPipes[i]) {
            kern_return_t ret = IOBufferMemoryDescriptor::Create(kIOMemoryDirectionIn, KEYSPAN_MAX_USB_PACKET_LEN, 0, &ivars->inBuffers[i]);
            if (ret != kIOReturnSuccess) {
                return ret;
            }
            ret = CreateActionCompleteRx(sizeof(RxActionContext), &ivars->rxActions[i]);
            if (ret != kIOReturnSuccess) {
                return ret;
            }
            auto *ctx = reinterpret_cast<RxActionContext *>(ivars->rxActions[i]->GetReference());
            ctx->index = i;
        }
        if (ivars->outPipes[i]) {
            kern_return_t ret = IOBufferMemoryDescriptor::Create(kIOMemoryDirectionOut, KEYSPAN_MAX_USB_PACKET_LEN, 0, &ivars->outBuffers[i]);
            if (ret != kIOReturnSuccess) {
                return ret;
            }
            ret = CreateActionCompleteTx(sizeof(TxActionContext), &ivars->txActions[i]);
            if (ret != kIOReturnSuccess) {
                return ret;
            }
            auto *ctx = reinterpret_cast<TxActionContext *>(ivars->txActions[i]->GetReference());
            ctx->index = i;
        }
    }

    if (ivars->inAckPipe) {
        kern_return_t ret = IOBufferMemoryDescriptor::Create(kIOMemoryDirectionIn, KEYSPAN_MAX_USB_PACKET_LEN, 0, &ivars->inAckBuffer);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        ret = CreateActionCompleteAck(0, &ivars->ackAction);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
    }

    if (ivars->outCtrlPipe) {
        kern_return_t ret = IOBufferMemoryDescriptor::Create(kIOMemoryDirectionOut, KEYSPAN_MAX_USB_PACKET_LEN, 0, &ivars->outCtrlBuffer);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
        ret = CreateActionCompleteControl(0, &ivars->ctrlAction);
        if (ret != kIOReturnSuccess) {
            return ret;
        }
    }

    return kIOReturnSuccess;
}

kern_return_t IMPL(KeyspanUSA28SerialPort, Start) {
    return Start(provider, SUPERDISPATCH);
}

kern_return_t IMPL(KeyspanUSA28SerialPort, Stop) {
    HwDeactivate();
    DisconnectQueues();
    return Stop(provider, SUPERDISPATCH);
}

kern_return_t IMPL(KeyspanUSA28SerialPort, ConnectQueues) {
    kern_return_t ret = ConnectQueues(ifmd, rxqmd, txqmd,
                                      in_rxqmd, in_txqmd,
                                      in_rxqoffset, in_txqoffset,
                                      in_rxqlogsz, in_txqlogsz,
                                      SUPERDISPATCH);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    IOBufferMemoryDescriptor *ifDesc = ifmd ? *ifmd : nullptr;
    IOMemoryDescriptor *rxDesc = in_rxqmd ? in_rxqmd : (rxqmd ? *rxqmd : nullptr);
    IOMemoryDescriptor *txDesc = in_txqmd ? in_txqmd : (txqmd ? *txqmd : nullptr);

    if (!ifDesc || !rxDesc || !txDesc) {
        return kIOReturnBadArgument;
    }

    ret = ifDesc->CreateMapping(0, 0, 0, 0, 0, &ivars->ifMap);
    if (ret != kIOReturnSuccess || !ivars->ifMap) {
        return ret != kIOReturnSuccess ? ret : kIOReturnNoMemory;
    }
    ret = rxDesc->CreateMapping(0, 0, 0, 0, 0, &ivars->rxMap);
    if (ret != kIOReturnSuccess || !ivars->rxMap) {
        return ret != kIOReturnSuccess ? ret : kIOReturnNoMemory;
    }
    ret = txDesc->CreateMapping(0, 0, 0, 0, 0, &ivars->txMap);
    if (ret != kIOReturnSuccess || !ivars->txMap) {
        return ret != kIOReturnSuccess ? ret : kIOReturnNoMemory;
    }

    ivars->serialIface = reinterpret_cast<driverkit::serial::SerialPortInterface *>(ivars->ifMap->GetAddress());
    ivars->rxRingBase = reinterpret_cast<uint8_t *>(ivars->rxMap->GetAddress());
    ivars->txRingBase = reinterpret_cast<uint8_t *>(ivars->txMap->GetAddress());

    uint8_t rxLog = ivars->serialIface->rxqlogsz ? ivars->serialIface->rxqlogsz : in_rxqlogsz;
    uint8_t txLog = ivars->serialIface->txqlogsz ? ivars->serialIface->txqlogsz : in_txqlogsz;
    ivars->rxOffset = ivars->serialIface->rxqoffset ? ivars->serialIface->rxqoffset : in_rxqoffset;
    ivars->txOffset = ivars->serialIface->txqoffset ? ivars->serialIface->txqoffset : in_txqoffset;
    ivars->rxSize = (1u << rxLog);
    ivars->txSize = (1u << txLog);
    ivars->rxMask = ivars->rxSize - 1u;
    ivars->txMask = ivars->txSize - 1u;

    return kIOReturnSuccess;
}

kern_return_t IMPL(KeyspanUSA28SerialPort, DisconnectQueues) {
    if (ivars) {
        ivars->serialIface = nullptr;
        ivars->rxRingBase = nullptr;
        ivars->txRingBase = nullptr;
        OSSafeReleaseNULL(ivars->ifMap);
        OSSafeReleaseNULL(ivars->rxMap);
        OSSafeReleaseNULL(ivars->txMap);
    }
    return DisconnectQueues(SUPERDISPATCH);
}

static kern_return_t SubmitControlMessage(KeyspanUSA28SerialPort_IVars *ivars,
                                          uint8_t resetMode,
                                          bool includeClocking) {
    if (!ivars || !ivars->profile || !ivars->outCtrlPipe || !ivars->outCtrlBuffer || !ivars->ctrlAction) {
        return kIOReturnNotReady;
    }
    if (ivars->ctrlInFlight) {
        ivars->ctrlPending = true;
        if (resetMode > ivars->pendingResetMode) {
            ivars->pendingResetMode = resetMode;
        }
        ivars->pendingIncludeClocking = ivars->pendingIncludeClocking || includeClocking;
        return kIOReturnSuccess;
    }

    IOAddressSegment seg = {};
    kern_return_t ret = ivars->outCtrlBuffer->GetAddressRange(&seg);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    uint32_t msgLen = 0;
    if (ivars->profile->msgFormat == KEYSPAN_MSG_USA26) {
        KeyspanUSA26PortControlMessage msg;
        keyspan_build_usa26_control(&ivars->config, resetMode, includeClocking, &msg);
        msgLen = sizeof(msg);
        memcpy(reinterpret_cast<void *>(seg.address), &msg, msgLen);
    } else {
        KeyspanUSA28PortControlMessage msg;
        keyspan_build_usa28_control(&ivars->config, ivars->portIndex, resetMode, &msg);
        msgLen = sizeof(msg);
        memcpy(reinterpret_cast<void *>(seg.address), &msg, msgLen);
    }

    ivars->outCtrlBuffer->SetLength(msgLen);
    ivars->ctrlInFlight = true;
    ret = ivars->outCtrlPipe->AsyncIO(ivars->outCtrlBuffer, msgLen, ivars->ctrlAction, 1000);
    if (ret != kIOReturnSuccess) {
        ivars->ctrlInFlight = false;
    }
    return ret;
}

static kern_return_t SubmitRxRead(KeyspanUSA28SerialPort_IVars *ivars, uint8_t idx) {
    if (!ivars || !ivars->active || idx >= 2 || !ivars->inPipes[idx] || !ivars->inBuffers[idx] || !ivars->rxActions[idx]) {
        return kIOReturnNotReady;
    }
    ivars->inBuffers[idx]->SetLength(KEYSPAN_MAX_USB_PACKET_LEN);
    return ivars->inPipes[idx]->AsyncIO(ivars->inBuffers[idx],
                                        KEYSPAN_MAX_USB_PACKET_LEN,
                                        ivars->rxActions[idx],
                                        0);
}

static void PumpTx(KeyspanUSA28SerialPort_IVars *ivars) {
    if (!ivars || !ivars->active || !ivars->serialIface || !ivars->txRingBase || !ivars->profile) {
        return;
    }

    uint8_t flip = ivars->outFlip;
    if (!ivars->outPipes[flip]) {
        flip = 0;
    }
    if (!ivars->outPipes[flip] || ivars->txInFlight[flip]) {
        return;
    }

    uint32_t pi = __atomic_load_n(&ivars->serialIface->txPI, __ATOMIC_ACQUIRE);
    uint32_t ci = __atomic_load_n(&ivars->serialIface->txCI, __ATOMIC_RELAXED);
    uint32_t avail = pi - ci;
    if (avail == 0) {
        return;
    }

    uint32_t maxPayload = (ivars->profile->msgFormat == KEYSPAN_MSG_USA28 && ivars->config.parity != KEYSPAN_PARITY_NONE)
                              ? 31u
                              : KEYSPAN_MAX_TX_PAYLOAD_LEN;
    uint32_t chunk = avail < maxPayload ? avail : maxPayload;

    uint8_t raw[KEYSPAN_MAX_TX_PAYLOAD_LEN];
    for (uint32_t i = 0; i < chunk; ++i) {
        raw[i] = ivars->txRingBase[ivars->txOffset + ((ci + i) & ivars->txMask)];
    }

    IOAddressSegment seg = {};
    if (ivars->outBuffers[flip]->GetAddressRange(&seg) != kIOReturnSuccess || seg.length < KEYSPAN_MAX_USB_PACKET_LEN) {
        return;
    }

    size_t packetLen = keyspan_encode_tx_packet(ivars->profile->msgFormat,
                                                ivars->config.parity,
                                                raw,
                                                chunk,
                                                reinterpret_cast<uint8_t *>(seg.address),
                                                KEYSPAN_MAX_USB_PACKET_LEN);
    if (packetLen == 0) {
        return;
    }

    __atomic_store_n(&ivars->serialIface->txCI, ci + chunk, __ATOMIC_RELEASE);
    ivars->outBuffers[flip]->SetLength(packetLen);
    ivars->txInFlight[flip] = true;
    kern_return_t ret = ivars->outPipes[flip]->AsyncIO(ivars->outBuffers[flip],
                                                       static_cast<uint32_t>(packetLen),
                                                       ivars->txActions[flip],
                                                       5000);
    if (ret != kIOReturnSuccess) {
        ivars->txInFlight[flip] = false;
    } else if (ivars->profile->outdatFlip && ivars->outPipes[1]) {
        ivars->outFlip = flip ^ 1u;
    }
}

kern_return_t IMPL(KeyspanUSA28SerialPort, HwActivate) {
    kern_return_t ret = HwActivate(SUPERDISPATCH);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    ivars->active = true;
    ivars->outFlip = 0;
    ivars->rxPaused[0] = false;
    ivars->rxPaused[1] = false;

    for (uint8_t i = 0; i < 2; ++i) {
        if (ivars->inPipes[i]) {
            ivars->inPipes[i]->ClearStall(true);
            SubmitRxRead(ivars, i);
        }
        if (ivars->outPipes[i]) {
            ivars->outPipes[i]->ClearStall(true);
        }
    }
    if (ivars->inAckPipe && ivars->inAckBuffer && ivars->ackAction) {
        ivars->inAckPipe->ClearStall(true);
        ivars->inAckBuffer->SetLength(KEYSPAN_MAX_USB_PACKET_LEN);
        ivars->inAckPipe->AsyncIO(ivars->inAckBuffer, KEYSPAN_MAX_USB_PACKET_LEN, ivars->ackAction, 0);
    }
    if (ivars->outCtrlPipe) {
        ivars->outCtrlPipe->ClearStall(true);
    }

    return SubmitControlMessage(ivars, 1, true);
}

kern_return_t IMPL(KeyspanUSA28SerialPort, HwDeactivate) {
    if (ivars && ivars->active) {
        ivars->active = false;
        SubmitControlMessage(ivars, 2, false);
        for (uint8_t i = 0; i < 2; ++i) {
            if (ivars->inPipes[i]) {
                ivars->inPipes[i]->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, this);
            }
            if (ivars->outPipes[i]) {
                ivars->outPipes[i]->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, this);
            }
        }
        if (ivars->inAckPipe) {
            ivars->inAckPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, this);
        }
        if (ivars->outCtrlPipe) {
            ivars->outCtrlPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, this);
        }
    }
    return HwDeactivate(SUPERDISPATCH);
}

void IMPL(KeyspanUSA28SerialPort, RxFreeSpaceAvailable) {
    if (!ivars || !ivars->active) {
        return;
    }
    for (uint8_t i = 0; i < 2; ++i) {
        if (ivars->rxPaused[i]) {
            ivars->rxPaused[i] = false;
            SubmitRxRead(ivars, i);
        }
    }
}

void IMPL(KeyspanUSA28SerialPort, TxDataAvailable) {
    PumpTx(ivars);
}

kern_return_t IMPL(KeyspanUSA28SerialPort, HwResetFIFO) {
    ivars->config.txFlush = tx;
    ivars->config.rxFlush = rx;
    kern_return_t ret = SubmitControlMessage(ivars, 0, false);
    ivars->config.txFlush = false;
    ivars->config.rxFlush = false;
    return ret;
}

kern_return_t IMPL(KeyspanUSA28SerialPort, HwSendBreak) {
    ivars->config.breakOn = sendBreak;
    return SubmitControlMessage(ivars, 0, false);
}

kern_return_t IMPL(KeyspanUSA28SerialPort, HwProgramUART) {
    ivars->config.baudRate = baudRate;
    ivars->config.dataBits = nDataBits;
    ivars->config.stopBitsHalf = nHalfStopBits;

    switch (parity) {
    case PD_RS232_PARITY_ODD:   ivars->config.parity = KEYSPAN_PARITY_ODD; break;
    case PD_RS232_PARITY_EVEN:  ivars->config.parity = KEYSPAN_PARITY_EVEN; break;
    case PD_RS232_PARITY_MARK:  ivars->config.parity = KEYSPAN_PARITY_MARK; break;
    case PD_RS232_PARITY_SPACE: ivars->config.parity = KEYSPAN_PARITY_SPACE; break;
    case PD_RS232_PARITY_NONE:
    case PD_RS232_PARITY_DEFAULT:
    default:
        ivars->config.parity = KEYSPAN_PARITY_NONE;
        break;
    }
    return SubmitControlMessage(ivars, 0, true);
}

kern_return_t IMPL(KeyspanUSA28SerialPort, HwProgramBaudRate) {
    ivars->config.baudRate = baudRate;
    return SubmitControlMessage(ivars, 0, true);
}

kern_return_t IMPL(KeyspanUSA28SerialPort, HwProgramMCR) {
    ivars->config.dtr = dtr;
    ivars->config.rts = rts;
    return SubmitControlMessage(ivars, 0, false);
}

kern_return_t IMPL(KeyspanUSA28SerialPort, HwGetModemStatus) {
    if (cts) *cts = ivars->cts;
    if (dsr) *dsr = ivars->dsr;
    if (ri)  *ri  = ivars->ri;
    if (dcd) *dcd = ivars->dcd;
    return kIOReturnSuccess;
}

kern_return_t IMPL(KeyspanUSA28SerialPort, HwProgramLatencyTimer) {
    (void)latency;
    return kIOReturnSuccess;
}

kern_return_t IMPL(KeyspanUSA28SerialPort, HwProgramFlowControl) {
    ivars->config.ctsFlowControl = (arg & PD_RS232_S_CTS) != 0;
    ivars->config.xonFlowControl = (arg & (PD_RS232_S_TXO | PD_RS232_S_RXO)) != 0;
    ivars->config.xonChar = xon;
    ivars->config.xoffChar = xoff;
    return SubmitControlMessage(ivars, 0, false);
}

void KeyspanUSA28SerialPort::HandleStatusUpdate(bool cts, bool dsr, bool ri, bool dcd) {
    if (!ivars) {
        return;
    }
    ivars->cts = cts;
    ivars->dsr = dsr;
    ivars->ri = ri;
    ivars->dcd = dcd;
    if (ivars->active) {
        SetModemStatus(cts, dsr, ri, dcd);
    }
}

void IMPL(KeyspanUSA28SerialPort, CompleteRx) {
    if (!ivars || !ivars->active || !action) {
        return;
    }
    auto *ctx = reinterpret_cast<RxActionContext *>(action->GetReference());
    uint8_t idx = ctx ? ctx->index : 0;
    if (status == kIOReturnAborted) {
        return;
    }

    if (status == kIOReturnSuccess && actualByteCount > 0 && ivars->inBuffers[idx] && ivars->profile && ivars->serialIface && ivars->rxRingBase) {
        IOAddressSegment seg = {};
        if (ivars->inBuffers[idx]->GetAddressRange(&seg) == kIOReturnSuccess && seg.length >= actualByteCount) {
            uint8_t decoded[KEYSPAN_MAX_USB_PACKET_LEN];
            size_t decodedLen = 0;
            KeyspanRxErrors errs = {};
            keyspan_decode_rx_packet(ivars->profile->msgFormat,
                                     ivars->config.parity,
                                     reinterpret_cast<const uint8_t *>(seg.address),
                                     actualByteCount,
                                     decoded,
                                     sizeof(decoded),
                                     &decodedLen,
                                     &errs);

            if (errs.overrun || errs.gotBreak || errs.framing || errs.parity) {
                RxError(errs.overrun, errs.gotBreak, errs.framing, errs.parity);
            }

            if (decodedLen > 0) {
                uint32_t pi = __atomic_load_n(&ivars->serialIface->rxPI, __ATOMIC_RELAXED);
                uint32_t ci = __atomic_load_n(&ivars->serialIface->rxCI, __ATOMIC_ACQUIRE);
                uint32_t freeSpace = ivars->rxSize - (pi - ci);
                uint32_t toWrite = decodedLen < freeSpace ? static_cast<uint32_t>(decodedLen) : freeSpace;
                for (uint32_t i = 0; i < toWrite; ++i) {
                    ivars->rxRingBase[ivars->rxOffset + ((pi + i) & ivars->rxMask)] = decoded[i];
                }
                if (toWrite > 0) {
                    __atomic_store_n(&ivars->serialIface->rxPI, pi + toWrite, __ATOMIC_RELEASE);
                    RxDataAvailable();
                }
                if (toWrite < decodedLen) {
                    ivars->rxPaused[idx] = true;
                    return;
                }
            }
        }
    } else if (status != kIOReturnSuccess && ivars->inPipes[idx]) {
        ivars->inPipes[idx]->ClearStall(true);
    }

    SubmitRxRead(ivars, idx);
}

void IMPL(KeyspanUSA28SerialPort, CompleteTx) {
    if (!ivars || !action) {
        return;
    }
    auto *ctx = reinterpret_cast<TxActionContext *>(action->GetReference());
    uint8_t idx = ctx ? ctx->index : 0;
    if (idx < 2) {
        ivars->txInFlight[idx] = false;
    }
    if (status == kIOReturnAborted || !ivars->active) {
        return;
    }
    if (status != kIOReturnSuccess && idx < 2 && ivars->outPipes[idx]) {
        ivars->outPipes[idx]->ClearStall(true);
    }
    TxFreeSpaceAvailable();
    PumpTx(ivars);
}

void IMPL(KeyspanUSA28SerialPort, CompleteAck) {
    if (!ivars || !ivars->active || status == kIOReturnAborted) {
        return;
    }
    if (ivars->inAckPipe && ivars->inAckBuffer && ivars->ackAction) {
        if (status != kIOReturnSuccess) {
            ivars->inAckPipe->ClearStall(true);
        }
        ivars->inAckBuffer->SetLength(KEYSPAN_MAX_USB_PACKET_LEN);
        ivars->inAckPipe->AsyncIO(ivars->inAckBuffer, KEYSPAN_MAX_USB_PACKET_LEN, ivars->ackAction, 0);
    }
}

void IMPL(KeyspanUSA28SerialPort, CompleteControl) {
    if (!ivars) {
        return;
    }
    ivars->ctrlInFlight = false;
    if (status == kIOReturnAborted) {
        return;
    }
    if (ivars->ctrlPending) {
        uint8_t mode = ivars->pendingResetMode;
        bool incClk = ivars->pendingIncludeClocking;
        ivars->ctrlPending = false;
        ivars->pendingResetMode = 0;
        ivars->pendingIncludeClocking = false;
        SubmitControlMessage(ivars, mode, incClk);
    }
}
