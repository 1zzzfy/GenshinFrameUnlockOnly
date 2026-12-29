"""Inspect candidate frame-rate accessors in the installed game image.

This is a read-only research tool used to validate the runtime signatures
against real game binaries. It is not part of the shipped application.
"""

from __future__ import annotations

import struct
import sys
from pathlib import Path


DEFAULT_GAME = Path(r"D:\Bin\miHoYo Launcher\games\Genshin Impact Game\YuanShen.exe")


def u32(data: bytes, offset: int) -> int:
    return struct.unpack_from("<I", data, offset)[0]


def main() -> int:
    path = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_GAME
    data = path.read_bytes()
    pe = u32(data, 0x3C)
    sections = []
    count = struct.unpack_from("<H", data, pe + 6)[0]
    optional_size = struct.unpack_from("<H", data, pe + 20)[0]
    table = pe + 24 + optional_size
    for index in range(count):
        entry = table + 40 * index
        name = data[entry : entry + 8].split(b"\0", 1)[0].decode("ascii", "replace")
        virtual_size, virtual_address, raw_size, raw_offset = struct.unpack_from(
            "<IIII", data, entry + 8
        )
        characteristics = u32(data, entry + 36)
        sections.append(
            (name, virtual_address, virtual_size, raw_offset, raw_size, characteristics)
        )
        print(
            f"{name:8} rva={virtual_address:08X} vsize={virtual_size:08X} "
            f"raw={raw_offset:08X}+{raw_size:08X} exec={bool(characteristics & 0x20000000)}"
        )

    def read_rva(rva: int, length: int) -> bytes:
        for _, va, vsize, raw, raw_size, _ in sections:
            if va <= rva and rva + length <= va + max(vsize, raw_size):
                delta = rva - va
                return data[raw + delta : raw + delta + length]
        raise ValueError(f"RVA {rva:08X} is not mapped")

    for address in (0x004D24D0, 0x0121B440, 0x004E46C0, 0x004D2440, 0x004D2510):
        blob = read_rva(address, 48)
        print(f"{address:08X}: {blob[:32].hex(' ').upper()}")

    pattern_text = (
        "8B 05 ?? ?? ?? ?? C3 CC CC CC CC CC CC CC CC CC 89 0D ?? ?? ?? ?? C3"
    )
    tokens = [None if token == "??" else int(token, 16) for token in pattern_text.split()]
    matches = []
    for name, va, vsize, raw, raw_size, characteristics in sections:
        if not characteristics & 0x20000000:
            continue
        size = min(raw_size, vsize)
        blob = data[raw : raw + size]
        cursor = 0
        while True:
            found = blob.find(b"\x8b\x05", cursor)
            if found < 0:
                break
            if all(token is None or blob[found + i] == token for i, token in enumerate(tokens)):
                matches.append(va + found)
            cursor = found + 1
    print(f"frame-pair matches: {len(matches)}")
    for rva in matches:
        blob = read_rva(rva, 23)
        getter_disp = struct.unpack_from("<i", blob, 2)[0]
        setter_disp = struct.unpack_from("<i", blob, 18)[0]
        getter_global = rva + 6 + getter_disp
        setter_global = rva + 22 + setter_disp
        print(
            f"  {rva:08X} getter_global={getter_global:08X} "
            f"setter_global={setter_global:08X}"
        )

    # Count direct near-call xrefs to the known entries and candidates. This
    # helps tell the frame-cap API apart from other similar-looking counters.
    targets = set(matches + [0x004E46C0, 0x004D2440, 0x004D2510])
    callers: dict[int, list[int]] = {target: [] for target in targets}
    for _, va, _, raw, raw_size, characteristics in sections:
        if not characteristics & 0x20000000:
            continue
        blob = data[raw : raw + raw_size]
        cursor = 0
        while True:
            index = blob.find(b"\xe8", cursor)
            if index < 0 or index + 5 > len(blob):
                break
            delta = struct.unpack_from("<i", blob, index + 1)[0]
            target = va + index + 5 + delta
            if target in callers and len(callers[target]) < 100:
                callers[target].append(va + index)
            cursor = index + 1

    for target in sorted(targets):
        found = callers[target]
        print(f"direct callers of {target:08X}: {len(found)}")
        print("  " + " ".join(f"{address:08X}" for address in found[:20]))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
