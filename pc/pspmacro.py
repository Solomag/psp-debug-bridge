"""The file of a button recording (pspdb record / replay).

One line per state: FRAMES BUTTONS [LX LY]. A frame is 1/59.94 s. BUTTONS are
pspdb names joined by +, or - for none; LX LY is the stick, 0..255, left out
when it is centred. Lines starting with # are comments.
"""
from __future__ import annotations

import struct

STEP = struct.Struct("<HBBI")       # rc_step
MAX_STEPS, CHUNK = 2048, 64         # RC_MACRO_MAX, RC_MACRO_CHUNK
FRAME_S = 1001 / 60000
HEADER = "# pspdb recording: frames (59.94 a second), buttons, stick (0..255)\n"


class MacroError(Exception):
    pass


def to_text(data: bytes, names: dict[str, int]) -> str:
    lines = [HEADER]
    for frames, lx, ly, mask in STEP.iter_unpack(data):
        held = "+".join(n for n, bit in names.items() if mask & bit) or "-"
        lines.append(f"{frames} {held}" + (f" {lx} {ly}" if (lx, ly) != (128, 128) else "") + "\n")
    return "".join(lines)


def from_text(text: str, parse_buttons) -> bytes:
    """parse_buttons(spec) -> mask, raising on an unknown name"""
    out = []
    for number, line in enumerate(text.splitlines(), 1):
        words = line.split("#", 1)[0].split()
        if not words:
            continue
        try:
            if len(words) not in (2, 4):
                raise ValueError
            frames = int(words[0])
            lx, ly = (int(words[2]), int(words[3])) if len(words) == 4 else (128, 128)
            if frames < 1 or not (0 <= lx <= 255 and 0 <= ly <= 255):
                raise ValueError
        except ValueError:
            raise MacroError(f"line {number}: expected FRAMES BUTTONS [LX LY], got {line.strip()!r}")
        mask = 0 if words[1] == "-" else parse_buttons(words[1])
        while frames:                       # a step holds up to 65535 frames
            n = min(frames, 0xFFFF)
            out.append(STEP.pack(n, lx, ly, mask))
            frames -= n
    if not out:
        raise MacroError("nothing to replay")
    if len(out) > MAX_STEPS:
        raise MacroError(f"too long: {len(out)} steps, the PSP holds {MAX_STEPS}")
    return b"".join(out)


def seconds(data: bytes) -> float:
    return sum(step[0] for step in STEP.iter_unpack(data)) * FRAME_S
