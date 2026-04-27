# MAME-VIS custom MIDI bridge patch

This patch adds a `vis_midi_uart_device` to the VIS driver in MAME 0.287, providing live MIDI input from a host MIDI device (USB keyboard, virtual MIDI cable, etc.) to a Win16 application running on emulated VIS via Modular Windows.

Required by [`synth_v3.c`](../src/synth_v3.c) (the LIVE MIDI mode of this project). NOT required for `synth_v0` or `synth_v2`.

## What the patch does

Adds a small ISA16 card to the VIS machine config that:

- Receives MIDI bit-stream from MAME's `midi_port_device` at standard 31250 baud.
- Assembles bytes via MAME's `device_serial_interface` (`rcv_complete` callback) into a 256-byte ring FIFO.
- Exposes a minimal MPU-401-UART-mode register interface at I/O `0x330/0x331`:
  - `0x330` (DATA): read dequeues one byte from the FIFO; returns `0xFF` if empty
  - `0x331` (STATUS): bit 7 (DSR) = `0` when data available; bit 6 (DRR) = `0` always (always ready for command)
  - `0x331` (write): `0xFF` = RESET (drain FIFO); other commands silently accepted
- Default-on slot — no command-line opt-in needed for normal use.

**Why custom (~100 LOC) and not vanilla `mpu401_device`?** MAME's mainline `mpu401_device` requires the proprietary Roland HD6801V0 firmware ROM (`roland__6801v0b55p__15179222.bin`, CRC `65d3a151`) to emulate the MCU on the Roland MPU-401 card. We don't have / can't redistribute that ROM. By emulating only the MPU-401 UART-mode register interface (essentially a passive byte FIFO), we get the same VIS-side compatibility with zero firmware-ROM dependency.

## Applying the patch

Patch is against MAME 0.287 mainline (`src/mame/trs/vis.cpp`).

### From a fresh MAME source tree

```sh
cd <mame_src_root>
git apply path/to/synth/mame-patch/vis.cpp.patch
# OR using GNU patch:
patch -p1 < path/to/synth/mame-patch/vis.cpp.patch
```

### Verify the patch took

```sh
grep -c 'vis_midi_uart_device' src/mame/trs/vis.cpp
# Expect: 8
```

## Building patched MAME (vis-only focused build)

The full MAME tree is large (~3 GB of source) and can take hours to build entirely. A focused build via `SOURCES=` filter compiles only the `vis` driver and its dependencies, producing a smaller (~169 MB) `mame.exe` in ~10 minutes (first build) or ~4 minutes (incremental after `vis.cpp` edit).

### Prerequisites

- msys2 with mingw64 toolchain installed
- GCC 13+ (tested with GCC 15.2.0)
- Python (for MAME's build scripts)

### Build invocation (from msys2 mingw64 shell or any shell with the right env)

```sh
cd <mame_src_root>
export OS=Windows_NT MSYSTEM=MINGW64 MINGW_PREFIX=/mingw64 PATH=/mingw64/bin:$PATH
mingw32-make SOURCES=src/mame/trs/vis.cpp -j8 2>&1 | tee build_vis.log
```

Three env vars are MANDATORY:
- `OS=Windows_NT` — bypasses MAME makefile's `uname -a` detection (modern msys2's output `MINGW64_NT-10.0-...` doesn't match any pattern in MAME's makefile). The cmd.exe-convention env var triggers the makefile's Windows branch.
- `MSYSTEM=MINGW64` — tells MAME makefile we're in mingw64 toolchain context.
- `PATH=/mingw64/bin:$PATH` — first-priority for mingw64 binaries (gcc, mingw32-make, etc.) over msys2's default `/usr/bin`.

### Cross-tree-copy gotcha (PCH co-location)

If you copied a MAME source tree with pre-built artifacts (e.g., `build/` directory of ~1.3 GB) from another location, you may hit a missing-PCH error on first build:

```
fatal error: ../../../../mingw-gcc/obj/x64/Release/emu.h: No such file or directory
```

The precompiled-header file `build/mingw-gcc/obj/x64/Release/emu.h.gch` (245 MB) requires a co-located `emu.h` source that the cross-tree copy may have lost. Fix:

```sh
cp src/emu/emu.h build/mingw-gcc/obj/x64/Release/emu.h
```

Then re-run the build. One-time fix per fresh tree copy.

## Running with live MIDI input

```cmd
mame.exe -rompath <vis_bios_dir> vis -cdrom synth_v3.iso ^
    -window -nomax -skip_gameinfo ^
    -midiin "<host MIDI device name>"
```

Where `<host MIDI device name>` is one of those listed by `mame.exe -listmidi` under "MIDI input ports".

The `-midiin` brief-name shortcut works because `vis_midi_uart_device` exposes exactly one `midiin` image device in the machine config. Deeper slot-path syntax like `-vismidi:vismidi:mdin:midiin "..."` is rejected by MAME's option parser as "unknown option" (undocumented quirk).

## License notes

- The patched file `src/mame/trs/vis.cpp` is **BSD-3-Clause** (per its individual-file license header, `// license:BSD-3-Clause // copyright-holders:Carl`). The patch and any derivative source can be redistributed under BSD-3-Clause with attribution to Carl and to MAME contributors.
- The MAME project **as a whole is GPLv2**. The `mame.exe` binary you build with this patch is GPLv2 by linkage. Do NOT redistribute the binary without complying with GPLv2 (i.e., source-bundle the entire MAME tree). Building locally for personal use is fine; sharing the binary with others triggers the GPL obligation.

## Reference

Originally developed for [`synth_v3.c`](../src/synth_v3.c) live MIDI synth. See parent [`README.md`](../README.md) for the full project context and [`VIS_sessions_synth.md`](../VIS_sessions_synth.md) for the engineering session log including the build-system trap recon.
