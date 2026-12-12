#include <os/log.h>
#include <DriverKit/DriverKit.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <USBDriverKit/USBDriverKit.h>

#include "KeyspanUSA28Controller.h"
#include "KeyspanUSA28SerialPort.h"
#include "../Shared/KeyspanProtocol.h"

struct KeyspanUSA28Controller_IVars {
    IOUSBHostInterface *interface;
    IOUSBHostDevice *device;
    const KeyspanDeviceProfile *profile;

    IOUSBHostPipe *instatPipe;
    IOUSBHostPipe *glocontPipe;
    IOBufferMemoryDescriptor *instatBuffer;
    OSAction *instatAction;
    bool stopping;

    KeyspanUSA28SerialPort *ports[KEYSPAN_MAX_PORTS];
};

bool KeyspanUSA28Controller::init() {
    if (!super::init()) {
        return false;
    }
    ivars = IONewZero(KeyspanUSA28Controller_IVars, 1);
    return ivars != nullptr;
}

void KeyspanUSA28Controller::free() {
    if (ivars) {
        for (uint8_t i = 0; i < KEYSPAN_MAX_PORTS; ++i) {
            OSSafeReleaseNULL(ivars->ports[i]);
        }
        OSSafeReleaseNULL(ivars->instatAction);
        OSSafeReleaseNULL(ivars->instatBuffer);
        OSSafeReleaseNULL(ivars->instatPipe);
        OSSafeReleaseNULL(ivars->glocontPipe);
        OSSafeReleaseNULL(ivars->device);
        OSSafeReleaseNULL(ivars->interface);
        IOSafeDeleteNULL(ivars, KeyspanUSA28Controller_IVars, 1);
    }
    super::free();
}

static kern_return_t SubmitStatusRead(KeyspanUSA28Controller_IVars *ivars) {
    if (!ivars || ivars->stopping || !ivars->instatPipe || !ivars->instatBuffer || !ivars->instatAction) {
        return kIOReturnNotReady;
    }
    ivars->instatBuffer->SetLength(KEYSPAN_MAX_USB_PACKET_LEN);
    return ivars->instatPipe->AsyncIO(ivars->instatBuffer,
                                      KEYSPAN_MAX_USB_PACKET_LEN,
                                      ivars->instatAction,
                                      0);
}

kern_return_t IMPL(KeyspanUSA28Controller, Start) {
    kern_return_t ret = Start(provider, SUPERDISPATCH);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    IOUSBHostInterface *iface = OSDynamicCast(IOUSBHostInterface, provider);
    if (!iface) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28Controller: provider is not IOUSBHostInterface");
        return kIOReturnBadArgument;
    }

    IOUSBHostDevice *device = nullptr;
    ret = iface->CopyDevice(&device);
    if (ret != kIOReturnSuccess || !device) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28Controller: CopyDevice failed 0x%x", ret);
        return ret != kIOReturnSuccess ? ret : kIOReturnNoDevice;
    }

    const IOUSBDeviceDescriptor *desc = device->CopyDeviceDescriptor();
    if (!desc) {
        OSSafeReleaseNULL(device);
        return kIOReturnNoDevice;
    }
    uint16_t pid = USBToHost16(desc->idProduct);
    IOFree(const_cast<IOUSBDeviceDescriptor *>(desc), sizeof(IOUSBDeviceDescriptor));

    const KeyspanDeviceProfile *profile = keyspan_profile_for_active_pid(pid);
    if (!profile) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28Controller: unsupported active PID 0x%04x", pid);
        OSSafeReleaseNULL(device);
        return kIOReturnUnsupported;
    }

    ret = iface->Open(this, 0, nullptr);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28Controller: Open interface failed 0x%x", ret);
        OSSafeReleaseNULL(device);
        return ret;
    }

    ivars->interface = iface;
    ivars->interface->retain();
    ivars->device = device;
    ivars->profile = profile;
    ivars->stopping = false;

    ret = iface->CopyPipe(profile->instatEndpoint, &ivars->instatPipe);
    if (ret != kIOReturnSuccess || !ivars->instatPipe) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28Controller: CopyPipe(0x%02x) failed 0x%x", profile->instatEndpoint, ret);
        goto fail;
    }

    ret = iface->CopyPipe(profile->glocontEndpoint, &ivars->glocontPipe);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28Controller: CopyPipe(0x%02x) warning 0x%x", profile->glocontEndpoint, ret);
        ivars->glocontPipe = nullptr;
    }

    ret = iface->CreateIOBuffer(kIOMemoryDirectionIn, KEYSPAN_MAX_USB_PACKET_LEN, &ivars->instatBuffer);
    if (ret != kIOReturnSuccess || !ivars->instatBuffer) {
        goto fail;
    }

    ret = CreateActionCompleteStatus(0, &ivars->instatAction);
    if (ret != kIOReturnSuccess || !ivars->instatAction) {
        goto fail;
    }

    static const char *const kPortPropertyKeys[KEYSPAN_MAX_PORTS] = {
        "KeyspanPort0Properties",
        "KeyspanPort1Properties"
    };

    for (uint8_t p = 0; p < profile->numPorts; ++p) {
        IOService *childService = nullptr;
        ret = IOService::Create(this, kPortPropertyKeys[p], &childService);
        if (ret != kIOReturnSuccess || !childService) {
            os_log(OS_LOG_DEFAULT, "KeyspanUSA28Controller: IOService::Create(%s) failed 0x%x", kPortPropertyKeys[p], ret);
            goto fail;
        }

        KeyspanUSA28SerialPort *serialPort = OSDynamicCast(KeyspanUSA28SerialPort, childService);
        if (!serialPort) {
            os_log(OS_LOG_DEFAULT, "KeyspanUSA28Controller: created child is not KeyspanUSA28SerialPort");
            OSSafeReleaseNULL(childService);
            ret = kIOReturnError;
            goto fail;
        }

        IOUSBHostPipe *in0 = nullptr;
        IOUSBHostPipe *in1 = nullptr;
        IOUSBHostPipe *out0 = nullptr;
        IOUSBHostPipe *out1 = nullptr;
        IOUSBHostPipe *inAck = nullptr;
        IOUSBHostPipe *outCtrl = nullptr;

        uint8_t inAddr = profile->indatEndpoints[p];
        uint8_t outAddr = profile->outdatEndpoints[p];

        iface->CopyPipe(inAddr, &in0);
        if (profile->indatFlip) {
            iface->CopyPipe(static_cast<uint8_t>(inAddr + 1u), &in1);
        }
        iface->CopyPipe(outAddr, &out0);
        if (profile->outdatFlip) {
            iface->CopyPipe(static_cast<uint8_t>(outAddr + 1u), &out1);
        }
        iface->CopyPipe(profile->inackEndpoints[p], &inAck);
        iface->CopyPipe(profile->outcontEndpoints[p], &outCtrl);

        ret = serialPort->ConfigurePort(p, pid, in0, in1, out0, out1, inAck, outCtrl);

        OSSafeReleaseNULL(in0);
        OSSafeReleaseNULL(in1);
        OSSafeReleaseNULL(out0);
        OSSafeReleaseNULL(out1);
        OSSafeReleaseNULL(inAck);
        OSSafeReleaseNULL(outCtrl);

        if (ret != kIOReturnSuccess) {
            OSSafeReleaseNULL(childService);
            goto fail;
        }

        ivars->ports[p] = serialPort; /* takes ownership of Create()'s +1 retain */
        serialPort->RegisterService();
    }

    ivars->instatPipe->ClearStall(true);
    ret = SubmitStatusRead(ivars);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28Controller: initial instat read failed 0x%x", ret);
    }

    RegisterService();
    os_log(OS_LOG_DEFAULT, "KeyspanUSA28Controller: started %s (PID 0x%04x, %u ports)",
           profile->modelName, pid, profile->numPorts);
    return kIOReturnSuccess;

fail:
    Stop(provider, SUPERDISPATCH);
    return ret != kIOReturnSuccess ? ret : kIOReturnError;
}

kern_return_t IMPL(KeyspanUSA28Controller, Stop) {
    if (ivars) {
        ivars->stopping = true;
        if (ivars->instatPipe) {
            ivars->instatPipe->Abort(kIOUSBAbortSynchronous, kIOReturnAborted, this);
        }
        for (uint8_t i = 0; i < KEYSPAN_MAX_PORTS; ++i) {
            if (ivars->ports[i]) {
                ivars->ports[i]->Terminate(0);
                OSSafeReleaseNULL(ivars->ports[i]);
            }
        }
        OSSafeReleaseNULL(ivars->instatAction);
        OSSafeReleaseNULL(ivars->instatBuffer);
        OSSafeReleaseNULL(ivars->instatPipe);
        OSSafeReleaseNULL(ivars->glocontPipe);
        if (ivars->interface) {
            ivars->interface->Close(this, 0);
            OSSafeReleaseNULL(ivars->interface);
        }
        OSSafeReleaseNULL(ivars->device);
    }
    return Stop(provider, SUPERDISPATCH);
}

void IMPL(KeyspanUSA28Controller, CompleteStatus) {
    if (!ivars || ivars->stopping) {
        return;
    }

    if (status == kIOReturnSuccess && actualByteCount > 0 && ivars->profile && ivars->instatBuffer) {
        IOAddressSegment seg = {};
        if (ivars->instatBuffer->GetAddressRange(&seg) == kIOReturnSuccess && seg.length >= actualByteCount) {
            KeyspanPortStatus decoded = {};
            const uint8_t *bytes = reinterpret_cast<const uint8_t *>(seg.address);
            if (keyspan_decode_status_packet(ivars->profile->msgFormat, bytes, actualByteCount, &decoded)) {
                if (!decoded.isGlobal && decoded.port < KEYSPAN_MAX_PORTS && ivars->ports[decoded.port]) {
                    ivars->ports[decoded.port]->HandleStatusUpdate(decoded.cts,
                                                                   decoded.dsr,
                                                                   decoded.ri,
                                                                   decoded.dcd);
                }
            }
        }
    } else if (status == kIOReturnAborted) {
        return;
    } else if (status != kIOReturnSuccess && ivars->instatPipe) {
        ivars->instatPipe->ClearStall(true);
    }

    SubmitStatusRead(ivars);
}
