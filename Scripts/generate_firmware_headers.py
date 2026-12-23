#!/usr/bin/env python3
"""
Fetch (optional) and convert Keyspan EZ-USB ihex_binrec firmware files
(usa28.fw, usa28x.fw) into pure C header/source files for both DriverKit
(C++20) and user-space Swift/C targets.
"""

import argparse
import fcntl
import hashlib
import os
import pathlib
import struct
import tempfile
import urllib.request

LINUX_FIRMWARE_COMMIT = "9adcf922ee10c5bab85e0c260e6dcd16e3a4e762"
LINUX_FIRMWARE_BASE_URL = (
    f"https://gitlab.com/kernel-firmware/linux-firmware/-/raw/{LINUX_FIRMWARE_COMMIT}/keyspan"
)
FIRMWARE_SPECS = {
    "usa28.fw": "893361e8e47ea6a11824793e3186b462d3ff2f12b2d66d67139837ee4088ecbb",
    "usa28x.fw": "947fbe18c3c83d82baaeb2541c02c2164821abe1b93339bd9cb3f999f9d14ddf",
}


def sha256_file(path: pathlib.Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def ensure_firmware_file(filename: str, expected_sha256: str, cache_dir: pathlib.Path) -> pathlib.Path:
    dest = cache_dir / filename
    if dest.is_file() and sha256_file(dest) == expected_sha256:
        return dest

    cache_dir.mkdir(parents=True, exist_ok=True)
    url = f"{LINUX_FIRMWARE_BASE_URL}/{filename}"
    print(f"Downloading {filename} from linux-firmware ({LINUX_FIRMWARE_COMMIT[:12]})...")
    with urllib.request.urlopen(url, timeout=30) as resp:
        data = resp.read()

    actual = hashlib.sha256(data).hexdigest()
    if actual != expected_sha256:
        raise ValueError(
            f"SHA-256 mismatch for {filename}: expected {expected_sha256}, got {actual}"
        )

    write_atomic(dest, data)
    return dest


def write_atomic(path: pathlib.Path, content: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(dir=path.parent, prefix=f".{path.name}.")
    try:
        with os.fdopen(fd, "wb") as fh:
            fh.write(content)
        os.chmod(tmp_name, 0o644)
        os.replace(tmp_name, path)
    except Exception:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise


def parse_ihex_binrec(path: pathlib.Path):
    data = path.read_bytes()
    records = []
    off = 0
    while off + 6 <= len(data):
        addr, length = struct.unpack(">IH", data[off:off + 6])
        if length == 0:
            break
        payload = data[off + 6:off + 6 + length]
        if len(payload) != length:
            raise ValueError(f"Truncated record in {path} at 0x{off:x}")
        if length > 64:
            raise ValueError(f"Record too large ({length} > 64) in {path} at 0x{off:x}")
        if addr > 0xFFFF:
            raise ValueError(f"Address out of 16-bit EZ-USB range: 0x{addr:x}")
        records.append((addr, payload))
        off += (6 + length + 3) & ~3
    return records

def format_records(name: str, records):
    lines = [f"const KeyspanFirmwareRecord {name}[] = {{"]
    for addr, payload in records:
        hex_bytes = ", ".join(f"0x{b:02X}" for b in payload)
        lines.append(f"    {{ 0x{addr:04X}u, {len(payload):2d}u, {{ {hex_bytes} }} }},")
    lines.append("};")
    lines.append(f"const size_t {name}Count = sizeof({name}) / sizeof({name}[0]);")
    return "\n".join(lines)

def main():
    parser = argparse.ArgumentParser(description="Generate KeyspanFirmware.h/.c from ihex_binrec firmware files.")
    parser.add_argument(
        "ref_dir",
        nargs="?",
        help="Optional local directory containing usa28.fw and usa28x.fw",
    )
    parser.add_argument(
        "--fetch",
        action="store_true",
        help="Download missing firmware files from pinned linux-firmware commit and verify SHA-256",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Regenerate KeyspanFirmware.c even if it already exists",
    )
    args = parser.parse_args()

    repo_root = pathlib.Path(__file__).resolve().parent.parent
    out_dir = repo_root / "Sources" / "Shared"
    cache_dir = repo_root / "build" / "firmware"
    lock_path = cache_dir / ".generate.lock"
    header_path = out_dir / "KeyspanFirmware.h"
    source_path = out_dir / "KeyspanFirmware.c"

    out_dir.mkdir(parents=True, exist_ok=True)
    cache_dir.mkdir(parents=True, exist_ok=True)

    with lock_path.open("a+") as lock_file:
        fcntl.flock(lock_file.fileno(), fcntl.LOCK_EX)

        if not args.force and args.fetch and source_path.is_file() and source_path.stat().st_size > 0:
            if header_path.is_file():
                return

        if args.ref_dir:
            ref_dir = pathlib.Path(args.ref_dir)
            fw_paths = {name: ref_dir / name for name in FIRMWARE_SPECS}
        elif args.fetch:
            fw_paths = {
                name: ensure_firmware_file(name, expected_sha, cache_dir)
                for name, expected_sha in FIRMWARE_SPECS.items()
            }
        else:
            ref_dir = pathlib.Path("/tmp/keyspan_ref")
            fw_paths = {name: ref_dir / name for name in FIRMWARE_SPECS}

        usa28_recs = parse_ihex_binrec(fw_paths["usa28.fw"])
        usa28x_recs = parse_ihex_binrec(fw_paths["usa28x.fw"])

        header = """#ifndef KEYSPAN_FIRMWARE_H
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
"""

        source = f"""#include "KeyspanFirmware.h"

/* Auto-generated by Scripts/generate_firmware_headers.py */
/* Firmware blobs for AnchorChips/Cypress EZ-USB AN2131 (8051) */

{format_records("kKeyspanUSA28Firmware", usa28_recs)}

{format_records("kKeyspanUSA28XFirmware", usa28x_recs)}

const KeyspanFirmwareRecord *keyspan_firmware_for_pre_pid(uint16_t pid, size_t *outCount) {{
    switch (pid) {{
    case 0x0101u: /* USA-28 pre-enumeration */
        if (outCount) *outCount = kKeyspanUSA28FirmwareCount;
        return kKeyspanUSA28Firmware;
    case 0x0102u: /* USA-28X pre-enumeration */
    case 0x0113u: /* USA-28XB pre-enumeration */
        if (outCount) *outCount = kKeyspanUSA28XFirmwareCount;
        return kKeyspanUSA28XFirmware;
    default:
        if (outCount) *outCount = 0;
        return NULL;
    }}
}}
"""

        if not header_path.is_file() or header_path.read_text(encoding="utf-8") != header:
            write_atomic(header_path, header.encode("utf-8"))
        write_atomic(source_path, source.encode("utf-8"))
        print(f"Generated KeyspanFirmware.h/.c (usa28={len(usa28_recs)} records, usa28x={len(usa28x_recs)} records)")

if __name__ == "__main__":
    main()
