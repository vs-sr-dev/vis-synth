#!/usr/bin/env python3
"""Generate a small test SMF (format 0) for synth_v2 playback validation.

Output: synth/cd_root_v2/TEST.MID
Content: 120 BPM, 96 PPQN, 4-bar progression I-IV-V-I in C major
         (C-F-G-C), each chord held one bar with bass note on each beat
         and a simple top-voice melody. 4-6 simultaneous voices peak.
         Total duration ~8 seconds.
"""
import pathlib
import struct

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT  = ROOT / "cd_root_v2" / "TEST.MID"

DIVISION = 96         # ticks per quarter note
BPM      = 120
TEMPO_US = 60_000_000 // BPM   # microseconds per quarter note (500_000)


def vlq(n: int) -> bytes:
    """Variable-length quantity encoding (SMF standard)."""
    if n < 0:
        raise ValueError(n)
    out = [n & 0x7F]
    n >>= 7
    while n:
        out.insert(0, (n & 0x7F) | 0x80)
        n >>= 7
    return bytes(out)


def event(delta: int, status: int, *data: int) -> bytes:
    return vlq(delta) + bytes([status, *data])


def meta(delta: int, meta_type: int, payload: bytes) -> bytes:
    return vlq(delta) + bytes([0xFF, meta_type]) + vlq(len(payload)) + payload


# Build a flat (abs_tick, bytes_after_status) timeline, then compute deltas.
timeline = []  # list of (abs_tick, raw_bytes_without_delta)

# Tempo at tick 0
timeline.append((0, bytes([0xFF, 0x51, 0x03]) + TEMPO_US.to_bytes(3, "big")))

# Helper: schedule note-on/off pair on channel 0
def note(start_tick: int, dur_ticks: int, midi_note: int, velocity: int = 100):
    timeline.append((start_tick,                bytes([0x90, midi_note, velocity])))
    timeline.append((start_tick + dur_ticks,    bytes([0x80, midi_note, 0x40])))


# Chord progression I-IV-V-I (C major), 1 bar each = 4 quarter notes = 384 ticks
QN  = DIVISION
BAR = 4 * QN

chords = [
    # (root MIDI, triad notes [bass, mid1, mid2, top])
    (48, [60, 64, 67]),  # C major: bass C3, triad C4-E4-G4
    (53, [60, 65, 69]),  # F major: bass F3, triad C4-F4-A4
    (55, [62, 67, 71]),  # G major: bass G3, triad D4-G4-B4
    (48, [60, 64, 67]),  # C major
]

# Top-voice melody (one note per quarter, descending then resolving)
melody = [
    [72, 71, 72, 74],  # C5 B4 C5 D5
    [76, 74, 72, 71],  # E5 D5 C5 B4
    [74, 71, 74, 76],  # D5 B4 D5 E5
    [72, 67, 64, 60],  # C5 G4 E4 C4 (descending resolve)
]

for bar_idx, (bass, triad) in enumerate(chords):
    bar_start = bar_idx * BAR

    # Bass walking: bass note on each beat (4 quarters)
    for beat in range(4):
        note(bar_start + beat * QN, QN - 4, bass, velocity=110)

    # Triad held for full bar (slight overlap on chord change for legato)
    for n in triad:
        note(bar_start, BAR - 4, n, velocity=90)

    # Melody: one note per beat
    for beat, n in enumerate(melody[bar_idx]):
        note(bar_start + beat * QN, QN - 8, n, velocity=100)

# End of track at the close of bar 4
end_tick = 4 * BAR
timeline.append((end_tick, bytes([0xFF, 0x2F, 0x00])))

# Sort by abs_tick (stable so equal-tick events keep insertion order)
timeline.sort(key=lambda x: x[0])

# Convert to delta-time event stream
prev_tick = 0
track = bytearray()
for abs_tick, payload in timeline:
    delta = abs_tick - prev_tick
    prev_tick = abs_tick
    track += vlq(delta) + payload

# MThd chunk (format 0, 1 track, division)
mthd = b"MThd" + struct.pack(">IHHH", 6, 0, 1, DIVISION)

# MTrk chunk
mtrk = b"MTrk" + struct.pack(">I", len(track)) + bytes(track)

OUT.parent.mkdir(parents=True, exist_ok=True)
OUT.write_bytes(mthd + mtrk)
print(f"Wrote {OUT} ({OUT.stat().st_size} bytes, {len(timeline)} events, "
      f"{end_tick} ticks = {end_tick * TEMPO_US / DIVISION / 1_000_000:.2f} s)")
