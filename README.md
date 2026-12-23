# Keyspan USA-28 / USA-28X Driver & Bridge for macOS 27

A modern macOS 27 (Xcode 27.2 / DriverKit 27.2) driver suite for the **Keyspan USA-28** and **Keyspan USA-28X / USA-28XB** Twin Serial Adapters (`VID 0x06CD`).

## Architecture

1. **Shared Protocol & Firmware Core** (`Sources/Shared/`):
   - Pure C99/C11 implementation of the EZ-USB AN2131 firmware loader tables (`usa28.fw`, `usa28x.fw`) and Keyspan wire protocols (`msg_usa28` for original USA-28 and `msg_usa26` for USA-28X / USA-28XB).
   - Shared directly by both the DriverKit `.dext` (C++20) and user-space Swift targets.
2. **Native DriverKit System Extension** (`Sources/Driver/` — `com.triangulum-research.KeyspanUSA28.Driver`):
   - `KeyspanUSA28FirmwareLoader`: Matches pre-enumeration devices (`0x0101`, `0x0102`, `0x0113`), holds the EZ-USB 8051 in reset (`0x7F92 = 1`), downloads the firmware via Vendor Control `0xA0`, and releases reset (`0x7F92 = 0`) to trigger USB re-enumeration.
   - `KeyspanUSA28Controller`: Matches post-enumeration `IOUSBHostInterface` 0 under Config 1 (`0x010F`, `0x0110`), monitors EP `0x87` port status interrupts, and spawns two `KeyspanUSA28SerialPort` (`IOUserSerial`) child services.
   - `KeyspanUSA28SerialPort`: Bridges DriverKit `SerialPortInterface` atomic ring buffers to per-port Bulk IN/OUT/ACK/Control USB pipes.
3. **User-Space `IOUSBHost` + PTY Bridge** (`Sources/KeyspanBridge/`, `Sources/App/`, `Sources/CLI/`):
   - Works **immediately with SIP enabled** and no Apple DriverKit entitlements required.
   - Uploads firmware on plug-in, selects USB Config 1, opens Interface 0, and exposes two standard macOS PTYs symlinked at `/tmp/cu.KeyspanUSA28-1` and `/tmp/cu.KeyspanUSA28-2` (compatible with `screen`, `cu`, `minicom`, Python `pyserial`, etc.), automatically syncing `termios` baud/framing/flow changes to the adapter.

## Building & Testing in Xcode

Open `KeyspanUSA28.xcodeproj` directly in Xcode and use the shared schemes:
- **`KeyspanUSA28`**: Build (`Cmd+B`), Run (`Cmd+R`), or Test (`Cmd+U` runs `KeyspanProtocolTests`).
- **`keyspan-usa28-bridge`**: CLI bridge tool (`--probe`, `--loopback-test`, `--bridge`).
- **`KeyspanUSA28Driver`**: Native DriverKit `.dext` target.

`Debug` builds use ad-hoc signing (`-`) with DriverKit entitlements disabled so local Xcode runs work out of the box with SIP enabled. `Release` builds enable `Automatic` signing and the `.entitlements` files for signed DriverKit distribution—set your own `DEVELOPMENT_TEAM` (and update the `com.triangulum-research.*` bundle ID prefix if distributing).

From the command line (no `xcodegen` needed unless you edit `project.yml`; install it with `brew install xcodegen`):

```bash
xcodebuild -project KeyspanUSA28.xcodeproj -scheme KeyspanUSA28 -configuration Debug build
xcodebuild -project KeyspanUSA28.xcodeproj -scheme KeyspanUSA28 -configuration Debug test
xcodebuild -project KeyspanUSA28.xcodeproj -scheme keyspan-usa28-bridge -configuration Debug build
```

If you modify `project.yml`, regenerate the Xcode project after fetching the firmware:

```bash
python3 Scripts/generate_firmware_headers.py --fetch
xcodegen generate
```

Firmware binaries are **not** stored in this repository. The first build requires internet access (and `python3`, included with Xcode Command Line Tools): the `FetchKeyspanFirmware` aggregate target runs `Scripts/generate_firmware_headers.py --fetch` to download `usa28.fw` and `usa28x.fw` from a pinned commit of the `linux-firmware` repository, verifies their SHA-256 checksums, caches them under `build/firmware/`, and generates the gitignored `Sources/Shared/KeyspanFirmware.c`. For offline builds, place the firmware files in a directory and run `python3 Scripts/generate_firmware_headers.py /path/to/firmware`.

## Usage

### Immediate Use (SIP Enabled)
- Launch **`KeyspanUSA28.app`** for the SwiftUI companion dashboard (live port telemetry, baud/framing/flow controls, DTR/RTS/Break toggles, hardware loopback self-test, and diagnostic log).
- Or run the CLI bridge:
  ```bash
  keyspan-usa28-bridge --probe
  keyspan-usa28-bridge --loopback-test
  keyspan-usa28-bridge --bridge
  ```
  Then connect with any serial terminal:
  ```bash
  screen /tmp/cu.KeyspanUSA28-1 115200
  ```

### Native DriverKit `.dext` Installation
Because macOS gates `com.apple.developer.driverkit*` extensions on Apple-issued entitlements:
- **Production:** Sign `KeyspanUSA28.app` and `KeyspanUSA28Driver.dext` with an Apple Developer Team provisioning profile carrying DriverKit USB (`idVendor = 1741`) and Serial entitlements, then click **Install DriverKit** in `KeyspanUSA28.app`.
- **Local Development:** Disable SIP in Recovery (`csrutil disable`), run `systemextensionsctl developer on`, and click **Install DriverKit** in `KeyspanUSA28.app`.
