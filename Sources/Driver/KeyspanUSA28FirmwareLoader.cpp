#include <os/log.h>
#include <DriverKit/DriverKit.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <USBDriverKit/USBDriverKit.h>

#include "KeyspanUSA28FirmwareLoader.h"
#include "../Shared/KeyspanFirmware.h"
#include "../Shared/KeyspanProtocol.h"

struct KeyspanUSA28FirmwareLoader_IVars {
    IOUSBHostDevice *device;
};

bool KeyspanUSA28FirmwareLoader::init() {
    if (!super::init()) {
        return false;
    }
    ivars = IONewZero(KeyspanUSA28FirmwareLoader_IVars, 1);
    return ivars != nullptr;
}

void KeyspanUSA28FirmwareLoader::free() {
    IOSafeDeleteNULL(ivars, KeyspanUSA28FirmwareLoader_IVars, 1);
    super::free();
}

static kern_return_t WriteEZUSBMemory(IOUSBHostDevice *device,
                                      IOService *client,
                                      IOBufferMemoryDescriptor *scratch,
                                      uint16_t address,
                                      const uint8_t *bytes,
                                      uint16_t length) {
    IOAddressSegment seg = {};
    kern_return_t ret = scratch->GetAddressRange(&seg);
    if (ret != kIOReturnSuccess || seg.length < length) {
        return kIOReturnNoMemory;
    }
    memcpy(reinterpret_cast<void *>(seg.address), bytes, length);
    ret = scratch->SetLength(length);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    uint16_t transferred = 0;
    /* Host-to-device | Vendor | Device (kIOUSBDeviceRequestDirectionOut | kIOUSBDeviceRequestTypeVendor | kIOUSBDeviceRequestRecipientDevice) */
    const uint8_t bmRequestType = 0x40u;
    return device->DeviceRequest(client,
                                 bmRequestType,
                                 KEYSPAN_EZUSB_FIRMWARE_LOAD_REQ,
                                 address,
                                 0,
                                 length,
                                 scratch,
                                 &transferred,
                                 5000);
}

kern_return_t IMPL(KeyspanUSA28FirmwareLoader, Start) {
    kern_return_t ret = Start(provider, SUPERDISPATCH);
    if (ret != kIOReturnSuccess) {
        return ret;
    }

    IOUSBHostDevice *device = OSDynamicCast(IOUSBHostDevice, provider);
    if (!device) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28FirmwareLoader: provider is not IOUSBHostDevice");
        return kIOReturnBadArgument;
    }

    const IOUSBDeviceDescriptor *desc = device->CopyDeviceDescriptor();
    if (!desc) {
        return kIOReturnNoDevice;
    }

    uint16_t vid = USBToHost16(desc->idVendor);
    uint16_t pid = USBToHost16(desc->idProduct);
    uint16_t bcdDevice = USBToHost16(desc->bcdDevice);
    IOFree(const_cast<IOUSBDeviceDescriptor *>(desc), sizeof(IOUSBDeviceDescriptor));

    if (vid != KEYSPAN_VENDOR_ID || (bcdDevice & 0x8000u) == 0u) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28FirmwareLoader: device 0x%04x:0x%04x (bcd=0x%04x) already loaded or unsupported",
               vid, pid, bcdDevice);
        return kIOReturnUnsupported;
    }

    size_t recordCount = 0;
    const KeyspanFirmwareRecord *records = keyspan_firmware_for_pre_pid(pid, &recordCount);
    if (!records || recordCount == 0) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28FirmwareLoader: no firmware found for PID 0x%04x", pid);
        return kIOReturnUnsupported;
    }

    ret = device->Open(this, 0, 0);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28FirmwareLoader: Open failed 0x%x", ret);
        return ret;
    }

    ivars->device = device;
    ivars->device->retain();

    IOBufferMemoryDescriptor *scratch = nullptr;
    ret = IOBufferMemoryDescriptor::Create(kIOMemoryDirectionOut, 64, 0, &scratch);
    if (ret != kIOReturnSuccess || !scratch) {
        device->Close(this, 0);
        OSSafeReleaseNULL(ivars->device);
        return ret != kIOReturnSuccess ? ret : kIOReturnNoMemory;
    }

    uint8_t resetVal = 1u;
    ret = WriteEZUSBMemory(device, this, scratch, KEYSPAN_EZUSB_CPUCS_ADDR, &resetVal, 1);
    if (ret == kIOReturnSuccess) {
        for (size_t i = 0; i < recordCount; ++i) {
            ret = WriteEZUSBMemory(device, this, scratch,
                                   records[i].address,
                                   records[i].data,
                                   records[i].length);
            if (ret != kIOReturnSuccess) {
                os_log(OS_LOG_DEFAULT, "KeyspanUSA28FirmwareLoader: record %zu write failed 0x%x", i, ret);
                break;
            }
        }
    }

    if (ret == kIOReturnSuccess) {
        resetVal = 0u;
        ret = WriteEZUSBMemory(device, this, scratch, KEYSPAN_EZUSB_CPUCS_ADDR, &resetVal, 1);
        os_log(OS_LOG_DEFAULT, "KeyspanUSA28FirmwareLoader: firmware uploaded (%zu records) for PID 0x%04x, status=0x%x",
               recordCount, pid, ret);
    }

    OSSafeReleaseNULL(scratch);
    device->Close(this, 0);
    OSSafeReleaseNULL(ivars->device);

    /* Keep driver attached briefly until re-enumeration terminates pre-enum IOUSBHostDevice */
    return ret;
}

kern_return_t IMPL(KeyspanUSA28FirmwareLoader, Stop) {
    if (ivars && ivars->device) {
        ivars->device->Close(this, 0);
        OSSafeReleaseNULL(ivars->device);
    }
    return Stop(provider, SUPERDISPATCH);
}
