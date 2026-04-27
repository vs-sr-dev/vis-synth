# VIS synth — session log

Standalone session log for the VIS OPL3 synth project (this `synth/` tree),
split out from the parent `VIS_sessions.md` (Wolf3D port log) at S19 close. The
synth project is a parallel exploration of VIS as a real-time MIDI/audio
platform via Modular Windows + OPL3 (and a custom MAME-VIS bridge for live
MIDI input from host hardware).

Sessions in this log are numbered to match the cross-project VIS session
counter — synth work began at S19 (W3D had closed at S18 the same day with
"Giocabilità molto migliorata"). Future synth-only sessions will continue
the same counter.

---

## Session 19 — 2026-04-26 — synth/v0: VIS OPL3 polyphonic synth (Phase 1, Path A)

### Scope

NEW parallel project under `synth/` in the VIS tree, separate from the W3D port (which closed at S18 with "Giocabilità molto migliorata"). User-stated goal at S18 close: "software molto base con synth midi live". S19 opens with the critical-unknown closure on the MIDI bridge feasibility (open question forecast at S18 wrap).

### Recon (~30 min) — vis.cpp full read closes the headline unknown in the negative

Full read of `src/mame/trs/vis.cpp` from a local MAME 0.287 source tree (1120 LOC, by Carl). Conclusive findings:

- **Zero MIDI / MPU-401 / UART / serial / COM port emulation in MAME-VIS.** Three originally-sketched bridge paths (a-MPU401-emu, b-COM-RS232-MIDI, c-existing-port-poll) all assume hardware that vis.cpp doesn't expose. The only ISA slots are FIXED at `mcd / visaudio / visvga` — no user-configurable slot. Full I/O map: 0x40-5F (PIT), 0x60-65 (KBDC), 0x220-22F (PCM DAC), 0x268-26F (HC pad), 0x318-31A (DS6417 smartcard), 0x388-38B (YMF262 OPL3), 0x3B0-3DF (VGA).
- **Bonus finding** — VIS HAS a 16-bit stereo PCM DAC (`dac_16bit_r2r_device`, DMA channel 7) at 0x220-0x22F. This invalidates the S18 A.23 `reference_adlib_voice_expectation` claim "VIS no DAC". Correct framing: VIS has a Tandy-custom DAC, not SoundBlaster-compatible, which is why Id's vanilla SB driver can't drive it. Opens future opportunity (A.24 W3D digi voice samples, ~2 sessions).

Decision: live MIDI input requires MAME source patching (Path B/C, ~2-3 sessions). Phase 1 = **Path A pad-driven OPL3 synth**, no MAME patch, ships as standalone playable instrument leveraging A.23 OPL3 infrastructure. Path B preserved as future Phase 2.

### Recon (~10 min) — wolfvis_a23.c OPL3 reuse + DispDib direct A000 reuse

Pulled the OPL3 patterns from A.23: `OplOut(reg,val)` (with 6-cycle inp(0x388) delay), `WriteSfxInstrument` 11-register write layout, `InitOpl3` reset sequence. Pulled the DispDib BEGIN/END + `__A000H` selector idiom from A.21 + `dispdib_test_a21_proven.c` reference. AdLib FNUM table for one octave hardcoded from canonical `(C, D, E, F, G, A, B) = (344, 385, 432, 458, 514, 577, 647)` at base block.

### Impl (~30 min, 2 trivial Watcom-syntax fixes, design zero-iter)

`synth/src/synth_v0.c` (~480 LOC). Architecture:

- **Audio subsystem**: 8 OPL3 channels (0..7) in OPL2-compat 2-op mode, 1 voice per channel. Per-channel operator-base offsets `op_mod[8] = {0x00,0x01,0x02,0x08,0x09,0x0A,0x10,0x11}` and `op_car[8] = {0x03,0x04,0x05,0x0B,0x0C,0x0D,0x13,0x14}` for the 0x20/0x40/0x60/0x80/0xE0 register banks. `WriteInstrumentToChannel(ch)` uses 11 OplOut writes per A.23 pattern. `NoteOn(voice)` = `OplOut(0xA0+v, fnum_lo); OplOut(0xB0+v, fnum_hi|block<<2|0x20)`. `NoteOff(voice)` = `OplOut(0xB0+v, 0)`.
- **Patch bank**: 4 hardcoded 11-byte AdLib instruments (piano-ish, organ, brass, bell). `RewriteAllVoices()` rewrites all 8 channels' instrument registers when patch cycles.
- **Note table**: 8 notes (C major scale) C-D-E-F-G-A-B-C+1, last note via `note_block_off[7] = 1` to bump to next block. `g_octave` 0..2 maps to base block 3..5 → 3 octaves total range.
- **Input**: `GetAsyncKeyState` polled at 50 Hz from WM_TIMER, edge-detect via `g_held_prev[8]` for note-on/note-off semantics. `hcGetCursorPos` called once per timer to satisfy WM_KEYDOWN routing requirement (A.8 finding). Modifier buttons VK_HC1_F4 (0x74) = octave cycle, VK_HC1_TOOLBAR (0x76) = patch cycle, both edge-detected via `g_prev_oct_btn`/`g_prev_pat_btn` static state.
- **Visual**: 320x200x8 via DispDib BEGIN + direct A000 framebuffer (A.21 pattern). Custom 18-color VGA palette via direct DAC writes to 0x3C8/0x3C9 (one entry: index 0 = bg, 1..8 = active voice colors, 9..16 = idle/dimmed voice colors, 17 = indicator highlight white). 8 vertical bars (40 px wide) lit when voice active. 3-pip octave indicator top-left, 4-pip patch indicator top-right.
- **Lifecycle**: WM_KILLFOCUS calls AllNotesOff to prevent stuck notes when window loses focus. WM_DESTROY calls DisplayDib(DD_END) to restore desktop.

### Trap S19.T1 — Watcom Win16 NE export quirks

Two cosmetic syntax fixes between iter 1 (build fail) and iter 2 (build OK). Neither is a design iteration:

1. `MK_FP` macro lives in `<dos.h>`, not `<windows.h>` (W131 warning + linker `MK_FP_ undefined reference`). Fix: add `#include <dos.h>`.
2. WndProc declared with `static long FAR PASCAL _export ...` — the `static` qualifier prevents external linkage, which blocks the NE EXPORT from resolving the symbol (`SYNTHWNDPROC undefined reference` + `exported symbol SYNTHWNDPROC not found`). Fix: drop `static`, leave `_export`. Pattern matches wolfvis_a23.c WolfVisWndProc declaration verbatim. Both gotchas worth a single dedicated reference memo if future synth experiments grow further; for now, pattern is captured in this session log.

### Bonus finding S19.E1 — VK_HC1_F4 (0x74) and VK_HC1_TOOLBAR (0x76) confirmed working

Memo `reference_vk_hc1_codes.md` (S4 A.6) marked these two slots as "mai osservato" — no W3D milestone needed them, and the SDK doesn't enumerate them. synth/v0 binds them to octave/patch cycle modifiers; user verdict "Funziona tutto, ... l'ottave e il cambio strumenti!" confirms both deliver edge-detect events via GetAsyncKeyState polling. Per vis.cpp INPUT_PORTS, these correspond to physical buttons "2" (BUTTON4 → 0x74) and "4" (BUTTON6 → 0x76). Memo updated with S19 confirmation note. WM_KEYDOWN delivery for these specific VK codes not directly tested (async polling is sufficient for synth use case).

### Result

User test (single iter after Watcom fixes): **"Funziona tutto, tutti e gli 8 tasti, l'ottave e il cambio strumenti!"** All 8 melody buttons, both modifier buttons (octave cycle, patch cycle), polyphony, visual bar feedback all confirmed end-to-end on MAME-VIS at 100% emulation speed.

### Concrete results (S19)

- New project tree: `synth/` with `src/`, `cd_root_v0/`, `build/` (parallel to the existing W3D source tree).
- New: `synth/src/synth_v0.c` (480 LOC), `synth/src/build_synth_v0.bat`, `synth/src/link_synth_v0.lnk`, `synth/src/mkiso_synth_v0.py`.
- New: `synth/cd_root_v0/{AUTOEXEC, SYSTEM.INI, CONTROL.TAT, SYNTHV0.EXE}`.
- New: `synth/build/SYNTHV0.EXE` (3492 B), `synth/build/synth_v0.iso` (58 KB).
- Memory: NEW `project_synth_v0_complete.md`, MEMORY.md restructured to separate "synth" project state from "W3D" project state, `reference_vk_hc1_codes.md` updated with S19.E1 confirmation note.

### Time invested

S19 total ~1h 30m real. Breakdown: ~30m vis.cpp recon + Path A vs B/C/D analysis + writeup. ~10m wolfvis_a23.c OPL3 recon + AdLib FNUM table sourcing. ~30m impl (single design iter). ~5m Watcom syntax fixes (MK_FP + static-export). ~5m mkiso + MAME launch + user test. ~10m memory + session log writeup.

### Eureka

- **S19.E1** — VK_HC1_F4/TOOLBAR confirmed working: closes a long-standing "mai osservato" annotation from S4. The full HC has 10 working input slots, not 8.
- **S19.E2** — vis.cpp recon revealed VIS PCM DAC at 0x220-0x22F. S18 A.23 `reference_adlib_voice_expectation` claim "VIS no DAC" is incorrect; actual story is "VIS has a Tandy-custom DAC, not SB-compatible, so Id's SB driver doesn't drive it". Future W3D milestone A.24 (digi voice samples HALT/Mein Leben! etc) becomes feasible — single biggest SFX-feel multiplier remaining on shipping list.
- **S19.E3** — Path A (pad-driven, no MAME patch) is a complete musical instrument in its own right. Original goal (live MIDI from host) needs a MAME patch (Path B/C) but Path A delivers a playable synth on day 1 with real-VIS portability. Two-phase strategy keeps momentum without committing to MAME source work upfront.
- **Recon-first 15-for-15** — synth/v0 single-iter zero-fix (per design; the 2 Watcom syntax fixes are cosmetic quirks of the toolchain, not design iterations). Pattern still amortizes: 30 min vis.cpp recon prevented committing to a full Path B implementation that may not have been the right phase-1 choice.

### Next-step candidates for S20

1. **synth v1 polish** — Better patches (mine real AdLib bank files like `.SBI` or `.IBK`), sustain pedal mode (held button = sustain on/off), PIT-driven ADSR envelope (per-note attack/release shaping), OPL3 4-op mode for richer FM timbres. ~1 session, low risk.
2. **synth v2 — MIDI file playback (Path D)** — Load `.MID` from CD, parse SMF format, sequence to OPL3 channels. Self-contained classic-MIDI player. Real-VIS-capable. ~1-2 sessions, no MAME patch.
3. **synth v3 — Path B live MIDI via MAME patch** — Add MPU-401 ISA card to vis.cpp machine config + rebuild MAME + write VIS-side MIDI driver poll loop on 0x330/0x331. Original user-stated goal. ~2-3 sessions, mid-risk (MAME source work + custom-binary distribution).
4. **W3D A.24 — VIS PCM DAC digi voices** — Cross-project, separate W3D thread. Requires reverse-engineering vis_audio_device::pcm_w register protocol (lines 151-231 of vis.cpp) into a Win16 DAC driver, plus VSWAP digi-chunk loader (chunks 138+ per AUDIOWL1.H STARTDIGISOUNDS). World-first if it works on real VIS HW. ~2 sessions.

### Session 19 continued (same day) — synth/v2 SMF MIDI player (Phase 1 / Path D)

#### Scope

S19 close at synth/v0 left 4 candidate next-steps. User chose Path D (synth v2 = MIDI file playback): "self-contained classic-music player, real-VIS-capable, no MAME patch, technically novel (SMF parsing + voice allocation + tempo)".

#### Recon (~10 min)

Pulled patterns from `wolfvis_a23.c`:
- `OpenFile + _lread + _llseek` for CD file loading (same A.4 VSWAP pattern).
- `ReadPitCounter + AdvancePitCount + accumulator-loop` ServiceMusic IMF pattern (PIT_HZ ≈ 596015 from `reference_pit_596khz_vis`).
- `LoadSfx` chunk read + parse + offset-based decode pattern.

Pulled standard AdLib equal-temperament FNUM table (12 semitones, base block) — pre-computed from OPL clock divisor. MIDI note -> (block, fnum_in_octave): `oct = note/12; note_in_oct = note%12; block = oct - 1` (MIDI 60 mid C -> block 4 ✓).

#### Impl (~45 min, single design iter, build clean first try)

`synth/src/synth_v2.c` (~520 LOC). Architecture:

- **Test SMF generator** (`synth/tools/make_test_mid.py`, 90 events, 8 sec): I-IV-V-I C major progression (C-F-G-C, 1 bar each), bass walking on each beat, triad held for full bar, melody one note per beat. ~6-voice peak polyphony — exercises voice allocator without saturating 8-voice OPL pool.
- **SMF parser** (`LoadAndParseMidi`): MThd validation (format 0 only, single MTrk, ticks-per-quarter division), MTrk byte-stream walk with running-status, VLQ delta decoding, abs_tick accumulation. Emits flat MidiEvent[512] far array (tagged union: type=0 channel midi event, type=1 tempo meta, type=2 end-of-track). Skipped: SysEx, CC, PC, PB, AT (ignored at parse time, not in events[]).
- **Voice allocator**: 8 OPL channels, per-voice (busy, chan, note, age) state. AllocVoice prefers free, steals oldest by monotonic age counter if all busy. ReleaseVoice matches (chan, note) for SMF note-off semantics. Drum channel (MIDI ch 9) skipped entirely (PoC simplification).
- **Single hardcoded patch** (synth_v0 patches[0] piano-ish, replicated to all 8 channels at InitOpl3 time). Program change events ignored.
- **PIT-direct scheduler** (`ServiceMidi`): time-base in PIT cycles (not us, avoids round-trip conversions). `pit_per_tick = tempo_us * 596 / 1000 / division` (PIT_HZ_PER_KILO = 596 ≈ 596015/1000, ~0.0025% drift). Recomputed on each 0xFF 0x51 tempo meta event. Per service: read counter + accumulate diff + advance song_pit + dispatch all events with abs_pit_deadline <= song_pit. Two ServiceMidi call sites per WM_TIMER (before + after redraw) per A.23 sfx-timing-tradeoff lesson — prevents accumulator burst even under per-frame draw cost.
- **Visual** (320x200 direct A000): 8 voice bars at bottom (BAR_AREA_Y0=20, BAR_AREA_H=180) showing live voice activity, 8-px progress bar at top (y=4..12) showing song_pit/total_pit. Custom palette via direct DAC writes (same as v0 + idx 18 = progress-bg, idx 17 = progress-fill). Parse-fail signaled via top-row red bar.
- **Lifecycle**: WM_TIMER at 50 Hz triggers PollAndService. PRIMARY = restart song. WM_KILLFOCUS = AllNotesOff. WM_DESTROY = DispDib DD_END + AllNotesOff.

#### Result

User test (single iter, build clean first try): **"Da musicista, confermo progressione I-IV-V-I corretta"**. Authoritative musician-validated:
- Pitch math (MIDI note -> AdLib FNUM/block via 12-semitone table + octave-derived block).
- Tempo handling (default 120 BPM at division 96, 8-sec total per `make_test_mid.py` calculation).
- Voice allocation (chord+bass+melody = 4-6 simultaneous voices, fit within 8-voice budget, no perceived voice-steal artifacts).

97.10% MAME emulation speed during playback (vs 100% on v0). The ~3% gap = ServiceMidi dispatch cost on note-heavy beats (4-voice simultaneous note-on/off = 8-12 OplOut writes per beat ≈ 250 us) + DrawAllVoiceBars+DrawProgressBar each WM_TIMER tick (~10 KB framebuffer writes). Acceptable for PoC.

#### Trap / Gotcha

None. Watcom syntax lessons absorbed from v0 (#include <dos.h> for MK_FP, no static on _export WndProc, mandatory IMPORT hcGetCursorPos to keep WM_KEYDOWN routed). Build clean first try.

#### Eureka

- **S19.E4 — Pre-parse to flat event list dramatically simplifies SMF playback.** Vanilla SMF playback engines walk the byte stream live (decode VLQ + status per event), which is fine on modern hardware but on a 286 the parsing overhead per event interleaves with OPL dispatch unpredictably. Pre-parse at load time means ServiceMidi sees a sorted flat array — pure deadline-comparison + dispatch loop, no parsing-state to maintain. 10 KB memory cost (MidiEvent x 512 = 20 B/entry x 512) for clean separation of concerns.
- **S19.E5 — PIT cycles as the canonical timeline avoids cycles->us->cycles round-trip.** `pit_per_tick = tempo_us * 596 / 1000 / division` collapses three units into one and lets the deadline comparison stay in DWORD-cycles arithmetic. Tempo changes mid-stream just update pit_per_tick; existing deadlines stay valid (they were computed from prior pit_per_tick), future deltas use new value. No global rescale needed.
- **S19.E6 — Recon-first 16-for-16.** Two synth milestones (v0 + v2) in one session, both single-iter zero-fix. Recon time per milestone: ~10 min on canonical reference (wolfvis_a23.c for both). Cost-benefit ratio holds: ~10 min recon prevents the ~10-20 min iter cycle that would arise from skipping it.

#### Concrete results (S19 cont)

- New: `synth/src/synth_v2.c` (~520 LOC), `synth/src/build_synth_v2.bat`, `synth/src/link_synth_v2.lnk`, `synth/src/mkiso_synth_v2.py`.
- New: `synth/tools/make_test_mid.py` (test SMF generator, 90 events, 8-sec I-IV-V-I).
- New: `synth/cd_root_v2/{AUTOEXEC, SYSTEM.INI, CONTROL.TAT, SYNTHV2.EXE, TEST.MID}`.
- New: `synth/build/SYNTHV2.EXE` (28162 B), `synth/build/synth_v2.iso` (86 KB).
- Memory: NEW `project_synth_v2_complete.md`, MEMORY.md project-state list updated.

#### Time invested

S19 cont ~1 h real. Breakdown: ~5m Path D scope decision. ~10m wolfvis_a23.c LoadSfx+ServiceMusic recon + AdLib note-FNUM table sourcing. ~10m make_test_mid.py + run. ~30m synth_v2.c impl. ~5m mkiso + MAME launch + user verdict. ~5m memory + session log writeup.

#### Next-step candidates (after S19 close)

1. **synth v2.1 polish** — Velocity -> per-voice attenuation, program change -> multi-patch (hardcoded GM-ish bank or mined `.SBI`/`.IBK` files), format-1 multi-track support (event merge across tracks), dirty-flag for voice-bar redraw to recover the 3% emu cost. ~45-60 min, low risk.
2. **synth v3 — Path B live MIDI via MAME patch** — Add MPU-401 ISA card to vis.cpp machine config + rebuild MAME-VIS + write VIS-side MPU UART driver poll loop on 0x330/0x331 (parse status byte, dispatch via existing voice allocator from v2). Original user-stated synth goal "live MIDI from host keyboard". ~2-3 sessions, mid-risk (MAME source patch + rebuild dependency).
3. **W3D A.24 — VIS PCM DAC digi voices** — Cross-project, separate W3D thread. World-first if it runs on real VIS hardware (vis.cpp pcm_w protocol partially inferred by Carl, undocumented elsewhere). ~2 sessions.

S19 cont (v2 close) here. Continued the same day with synth/v3 (live MIDI via Path B).

### Session 19 continued (cross-day, 2026-04-26 -> 2026-04-27) — synth/v3 LIVE MIDI via custom MAME bridge

#### Scope

S19 closed v2 with original goal "synth midi live" still pending. v0 (pad-driven Path A) and v2 (file-based Path D) were stepping stones. User confirmed proceeding with Path B = live MIDI from host keyboard, requiring MAME source patching for MIDI bridge hardware.

#### Source tree decision (~5 min)

Initial copy of an existing focused-build MAME source tree rejected — the focused-build had only one driver enabled (not `vis`), so the binary lacked the VIS driver entirely. User redirected to a full MAME 0.287 source tree available locally (2.17 GB, includes pre-built artifacts and `src/mame/trs/vis.cpp`). Robocopy 88 sec into `tools/mame-src/` (in the parent VIS pipeline tree) for strict isolation: any in-place edits stay scoped to this project, with no risk of contaminating the source tree of unrelated work.

#### MAME build infrastructure recon (~15 min, 4 traps caught)

**Trap S19.T2-MAME** — OS detection failure. msys2 `uname -a` output `MINGW64_NT-10.0-26200 x86_64 unknown` doesn't match any pattern in MAME makefile (line 240). Fix: explicit `OS=Windows_NT MSYSTEM=MINGW64 MINGW_PREFIX=/mingw64 PATH=/mingw64/bin:$PATH` env vars passed to bash before make. Standard mingw64 shell sets these automatically; plain `bash -lc` does not.

**Trap S19.T3-MAME** — PCH co-location. Cross-tree copy preserved `build/mingw-gcc/obj/x64/Release/emu.h.gch` (245 MB precompiled header) but lost the co-located `emu.h` source that gcc needs alongside .gch. Build failed with `fatal error: ../../../../mingw-gcc/obj/x64/Release/emu.h: No such file or directory`. Fix: `cp src/emu/emu.h build/mingw-gcc/obj/x64/Release/emu.h` (one-time after fresh tree copy).

**Trap S19.T4-MAME** — Roland ROM dependency. Vanilla mainline `mpu401_device` requires firmware ROM (`roland__6801v0b55p__15179222.bin`, CRC 65d3a151) for HD6801V0 MCU emulation. We don't have/redistribute. Same issue with `pcmidi` card (Music Quest, separate firmware ROM). Fix: write custom UART-only MIDI device that emulates only the MPU-401-UART-mode register interface (no MCU, no firmware), bridged to MAME's midi_port_device. ~100 LOC C++ added inline to vis.cpp. ROM-free, BSD-3-Clause-compatible, redistributable.

**Trap S19.T5-MAME** — Slot path command-line syntax. `-vismidi:vismidi:mdin:midiin "Arturia KeyStep 37"` rejected as "unknown option" by MAME's parser. Workaround: brief-name shortcut `-midiin "Arturia KeyStep 37"` works IF the device's brief name is unique in the machine config (one midiin slot in our vismidi card = unique). Undocumented quirk.

#### MAME custom device impl (~30 min)

`vis_midi_uart_device` added inline to `src/mame/trs/vis.cpp` in the patched MAME tree (~100 LOC; see `mame-patch/vis.cpp.patch`). Pattern:
- `device_serial_interface` for bit-stream rx at 31250 baud (MIDI standard), bytes assembled in `rcv_complete()` and pushed to 256-byte ring FIFO.
- ISA16 card with I/O install at 0x330/0x331 mirroring MPU-401 UART mode register layout. STATUS bit 7 (DSR) = 0 when FIFO has data, bit 6 (DRR) = 0 always (always ready for cmd).
- `device_add_mconfig` adds child `mdin` slot of type midi_port_device, defaulting to "midiin" (the host-bridge image device). User passes host MIDI device name via `-midiin "<name>"`.
- Default-on `ISA16_SLOT(config, "vismidi", 0, "mb:isabus", vis_cards, "vismidi", true)` in `vis_state::vis()` — no opt-in needed.
- Two builds: first full focused-build ~10 min (initial vis driver compile path), then incremental ~4 min (only vis.cpp + libmame_mame.a + relink) after the vis_midi_uart device added.

#### VIS-side impl (~30 min, single iter zero-fix)

`synth/src/synth_v3.c` (~360 LOC). Architecture = strip of synth_v2 + MPU UART driver:
- Removed: SMF parser, MidiEvent flat array, PIT µs scheduler, song-progress bar.
- Added: `InitMpu401()` (write 0x3F UART command, tolerate missing ACK from custom bridge), `DrainMpu401()` (poll 0x331 status bit 7, drain bytes to `ProcessMidiByte` parser, max 256 bytes per poll for timer-starvation guard).
- MIDI byte parser with running status: status byte detection (b & 0x80), data byte count tracking (1 for PC/CC, 2 for note-on/off/CC/PB/AT), realtime byte skip (>= 0xF8), SysEx skip (0xF0..0xF7), system-common reset (0xF1..0xF6). Note-on/off dispatched to v2's `HandleNoteOn`/`HandleNoteOff` voice allocator verbatim.
- Visual: 8 voice bars (lit on note-on), RX flash pip top-left (6-tick decay = 120 ms at 50 Hz), MPU init status pip top-right (green=OK, red=fail).

#### Result

User test: **"Tutto funzionante - i 138 secondi sono io che mi stavo divertendo a suonare"**. Two-minute-plus engaged-play session. Live MIDI from real Arturia KeyStep 37 USB-MIDI keyboard plays cleanly through OPL3 voices with 8-voice polyphony.

99.46% MAME emulation speed during play (vs 97.65% baseline silent VIS) — actually HIGHER than baseline. MIDI processing overhead is negligible at typical play rate (one note-on per finger, ~20 bytes/sec maximum for chord clusters); the dominant cost remains OPL3 register writes which are bounded by note-on rate, not MIDI-byte rate.

#### Trap / Gotcha (S19 cont 2)

(Captured in MAME-side recon section above as S19.T2..T5. No VIS-side traps; synth_v3.c built clean first try after Watcom syntax lessons fully absorbed.)

#### Eureka

- **S19.E7 — Custom UART-only bridge bypasses ROM dependency entirely.** Original plan was vanilla `mpu401_device` which needed Roland firmware ROM (proprietary, can't redistribute). The pivot to custom `vis_midi_uart_device` (~100 LOC, models only the 0x330/0x331 register interface in UART mode, no MCU emulation) made the project BSD-3-Clause-clean AND simpler than the alternative. Generalizable: when MAME mainline emulation requires copyrighted firmware, custom minimal-functionality device often beats fighting ROM acquisition.
- **S19.E8 — Brief-name image device shortcut beats deep slot path.** MAME's `-midiin "<host_dev>"` works because there's exactly one midiin in the machine config. Spent ~10 min trying `-vismidi:vismidi:mdin:midiin` syntax variants before finding the brief-name workaround. Future MAME custom devices: keep image devices unique by brief name to enable command-line ergonomics.
- **S19.E9 — Recon-first 17-for-17.** Three synth milestones shipped in one session (v0 + v2 + v3), all single-iter zero-fix at design level. Cumulative recon time across the three: ~30 min (vis.cpp full read for v0 + wolfvis_a23 OPL3 reuse for v0/v2/v3 + MAME mpu401.cpp/midiin.cpp/midi.h reads for v3). Cumulative iter saved by recon-first: estimated 5-8 design iters at ~15-20 min each = ~2 hours of avoided rework. Pattern continues to amortize 4-6x.
- **S19.E10 — Cross-project source mining.** A locally-available full MAME source tree (originally checked out for an unrelated project) was reusable as the VIS pipeline's MAME source base. Generalizable: when a project needs a heavy dependency, check what's already on disk from sibling work before downloading fresh — source trees and toolchains are reusable assets across projects.

#### Concrete results (S19 cont, cross-day)

- New: `synth/src/synth_v3.c` (~360 LOC), `synth/src/build_synth_v3.bat`, `synth/src/link_synth_v3.lnk`, `synth/src/mkiso_synth_v3.py`.
- New: `synth/cd_root_v3/{AUTOEXEC, SYSTEM.INI, CONTROL.TAT, SYNTHV3.EXE}`.
- New: `synth/build/SYNTHV3.EXE` (3844 B), `synth/build/synth_v3.iso` (58 KB).
- New: `tools/mame-src/` in the parent VIS pipeline (full MAME 0.287 source, 2.17 GB, gitignored from both repos; `vis.cpp` patched with `vis_midi_uart_device`, captured as `synth/mame-patch/vis.cpp.patch` for redistribution).
- New: `tools/mame-src/mame.exe` (169 MB, vis-only focused-build with custom MIDI bridge; not redistributed — GPL obligation if shipped, build locally from patched source).
- Memory: NEW `project_synth_v3_complete.md`, NEW `reference_mame_vis_custom_build.md`, MEMORY.md project-state list updated with synth/v3 + build flow links.

#### Time invested

S19 cont 2 ~3 h real total (including Path B prereq decisions, MAME source acquisition, build-system recon for traps T2-T5, custom device impl, VIS-side impl, test). Breakdown:
- Path B vs A vs D scope decision after v2 close: ~10m
- MAME source tree selection (focused-build candidate rejected for missing vis driver, full source tree adopted, robocopy into pipeline): ~10m
- Build-system recon + 4 traps: ~30m total (each trap ~5-15 min)
- Custom device class (vis_midi_uart_device) impl: ~30m
- First full focused-build: ~10m wall (background)
- Incremental rebuild after device add: ~4m wall (background)
- VIS-side synth_v3.c impl: ~30m
- Slot-syntax exploration before brief-name workaround: ~15m
- Test launch + user verdict + writeup: ~30m

#### Headline user verdicts (full trilogy)

- v0: "Funziona tutto, tutti e gli 8 tasti, l'ottave e il cambio strumenti!"
- v2: "Da musicista, confermo progressione I-IV-V-I corretta"
- v3: "Tutto funzionante - i 138 secondi sono io che mi stavo divertendo a suonare"

S19 closes here. Phase 1 complete (3 paths shipped). Recon-first 17-for-17 across all three milestones in one cross-day session.

#### Next-step candidates (post-Phase-1)

1. **synth v4 polish** — multi-patch via MIDI program change (mine real `.SBI` AdLib bank), velocity -> per-voice attenuation (0x40+c_op write at note-on), sustain pedal mode (CC #64), pitch bend, OPL3 4-op rich timbres. ~1-2 sessions, low risk.
2. **W3D A.24 — VIS PCM DAC digi voices** — Cross-project, separate W3D thread. Custom MAME device pattern from synth_v3 shows the path: same vis.cpp can host another homebrew-friendly device, but we already have the vis_audio_device PCM bridge in mainline — just need the Win16 driver. Standalone PoC then W3D integration. ~2 sessions. Single biggest SFX-feel multiplier remaining for W3D.
3. **synth v5 — SoundFont/.SBI patch bank loader** — Replace single hardcoded patch with runtime patch bank from CD. Combine with v4 program change handling = full "GM-ish" general MIDI rendering.
4. **synth v6 — recording / loopback** — capture played MIDI to .MID file on CD (write via _lwrite). Or record OPL3 register stream to .IMF for later playback in v2-style player.
