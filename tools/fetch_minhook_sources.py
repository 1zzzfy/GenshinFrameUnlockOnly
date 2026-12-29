"""Fetch the official MinHook C sources at a pinned commit.

Run from the project root. The downloaded files are placed under
third_party/minhook/include and third_party/minhook/src.
"""

from __future__ import annotations

import base64
import json
import pathlib
import time
import urllib.request


COMMIT = "e1a9a8dc1cb777e789fe310bdf11928f86dbc81a"
FILES = [
    "include/MinHook.h",
    "src/buffer.c",
    "src/buffer.h",
    "src/hook.c",
    "src/trampoline.c",
    "src/trampoline.h",
    "src/hde/hde64.c",
    "src/hde/hde64.h",
    "src/hde/hde32.c",
    "src/hde/hde32.h",
    "src/hde/pstdint.h",
    "src/hde/table64.h",
    "src/hde/table32.h",
]


def main() -> None:
    root = pathlib.Path("third_party/minhook")
    for name in FILES:
        url = (
            "https://api.github.com/repos/TsudaKageyu/minhook/contents/"
            f"{name}?ref={COMMIT}"
        )
        request = urllib.request.Request(
            url, headers={"User-Agent": "frameunlock-build"}
        )
        for attempt in range(3):
            try:
                with urllib.request.urlopen(request, timeout=30) as response:
                    document = json.load(response)
                content = base64.b64decode(document["content"])
                destination = root / name
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.write_bytes(content)
                print(f"{name}: {len(content)} bytes", flush=True)
                break
            except Exception:
                if attempt == 2:
                    raise
                time.sleep(1)


if __name__ == "__main__":
    main()
