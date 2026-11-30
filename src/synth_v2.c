/* synth_v2.c - VIS OPL3 SMF MIDI player (Phase 1 / Path D).
 *
 * Loads a Standard MIDI File from CD (a:\test.mid by default), parses
 * format-0 SMF stream into a flat absolute-tick event list, then
 * sequences events to OPL3 8-voice round-robin allocator with
 * PIT-direct microsecond-equivalent scheduling.
 *
 * Reuses v0 OPL3 init + DispDib direct A000 + palette infrastructure.
 *
 * Inputs:
 *   PRIMARY (button A) = restart song from start
 *   dpad UP/DOWN       = volume up / down (master attenuation)
 *
 * Visual:
 *   8 vertical bars at bottom (voice activity, same as v0)
 *   1 horizontal progress bar at top (song position)
 *
 * Limitations of v2 (PoC scope):
 *   - Single hardcoded AdLib patch for all 16 MIDI channels (program
 *     change events ignored). Drum channel (MIDI ch 10 / index 9)
 *     ignored entirely.
 *   - Velocity ignored (constant attenuation).
 *   - SMF format 0 only (single MTrk). Format 1 multi-track requires
 *     event merge across tracks (deferred to v3).
 *   - SysEx, channel pressure, pitch-bend, control-change all skipped.
 *   - MAX_EVENTS = 512 (test file = 90 events; ample headroom).
 */

#include <windows.h>
#include <conio.h>
#include <string.h>
#include <dos.h>

/* === Hand controller === */
#define VK_HC1_DOWN       0x70
#define VK_HC1_PRIMARY    0x72
#define VK_HC1_UP         0x78

extern void FAR PASCAL hcGetCursorPos(LPPOINT lpp);

/* === DispDib direct A000 (A.21) === */
extern WORD _A000H;
WORD FAR PASCAL DisplayDib(LPBITMAPINFO, LPSTR, WORD);
#define DD_BEGIN          0x8000
#define DD_END            0x4000
#define DD_MODE_320x200x8 0x0001
#define DD_NOPAL_OR_TASK  0x0040

#define SCR_W 320
#define SCR_H 200
#define BAR_W 40

static BYTE __far *g_fb_a000 = NULL;
static BOOL  g_dva_active    = FALSE;
static BITMAPINFO bmi;

/* === OPL3 === */
static void OplDelay(void)
{
    int i;
    for (i = 0; i < 6; i++) inp(0x388);
}

static void OplOut(BYTE reg, BYTE val)
{
    outp(0x388, reg);
    OplDelay();
    outp(0x389, val);
    OplDelay();
}

static const BYTE op_mod[8] = { 0x00, 0x01, 0x02, 0x08, 0x09, 0x0A, 0x10, 0x11 };
static const BYTE op_car[8] = { 0x03, 0x04, 0x05, 0x0B, 0x0C, 0x0D, 0x13, 0x14 };

/* AdLib FNUM table for one octave (12 semitones) at base block.
 * Pre-computed equal-temperament FNUMs derived from the standard
 * 49716 Hz OPL clock divisor; round-half-up applied. */
static const WORD note_fnum[12] = {
    344, 365, 387, 410, 435, 460, 488, 517, 547, 580, 615, 651
    /* C   C#   D    D#   E    F    F#   G    G#   A    A#   B   */
};

/* Single hardcoded patch: piano-ish. Same as synth_v0 patches[0]. */
static const BYTE g_patch[11] = {
    0x01, 0x01, 0x4F, 0x06, 0xF1, 0xF1, 0x53, 0x73, 0x00, 0x00, 0x06
};

static void WriteInstrumentToChannel(int ch)
{
    BYTE m = op_mod[ch];
    BYTE c = op_car[ch];
    OplOut((BYTE)(0x20 + m), g_patch[0]);
    OplOut((BYTE)(0x40 + m), g_patch[2]);
    OplOut((BYTE)(0x60 + m), g_patch[4]);
    OplOut((BYTE)(0x80 + m), g_patch[6]);
    OplOut((BYTE)(0xE0 + m), g_patch[8]);
    OplOut((BYTE)(0x20 + c), g_patch[1]);
    OplOut((BYTE)(0x40 + c), g_patch[3]);
    OplOut((BYTE)(0x60 + c), g_patch[5]);
    OplOut((BYTE)(0x80 + c), g_patch[7]);
    OplOut((BYTE)(0xE0 + c), g_patch[9]);
    OplOut((BYTE)(0xC0 + ch), g_patch[10]);
}

static void InitOpl3(void)
{
    int i;
    for (i = 0xB0; i <= 0xB8; i++) OplOut((BYTE)i, 0x00);
    for (i = 0x40; i <= 0x55; i++) OplOut((BYTE)i, 0x3F);
    for (i = 0; i < 8; i++) WriteInstrumentToChannel(i);
}

/* === VGA palette (DAC 0x3C8/0x3C9) === */
static void SetPaletteEntry(BYTE idx, BYTE r6, BYTE g6, BYTE b6)
{
    outp(0x3C8, idx);
    outp(0x3C9, r6);
    outp(0x3C9, g6);
    outp(0x3C9, b6);
}

static void InitPalette(void)
{
    SetPaletteEntry(0,   0,  0,  10);   /* bg deep blue */
    SetPaletteEntry(1,  63, 10, 10);
    SetPaletteEntry(2,  63, 35, 10);
    SetPaletteEntry(3,  63, 63, 10);
    SetPaletteEntry(4,  10, 63, 10);
    SetPaletteEntry(5,  10, 63, 50);
    SetPaletteEntry(6,  10, 35, 63);
    SetPaletteEntry(7,  35, 10, 63);
    SetPaletteEntry(8,  63, 10, 50);
    SetPaletteEntry(9,  20,  4,  4);
    SetPaletteEntry(10, 20, 12,  4);
    SetPaletteEntry(11, 20, 20,  4);
    SetPaletteEntry(12,  4, 20,  4);
    SetPaletteEntry(13,  4, 20, 16);
    SetPaletteEntry(14,  4, 12, 20);
    SetPaletteEntry(15, 12,  4, 20);
    SetPaletteEntry(16, 20,  4, 16);
    SetPaletteEntry(17, 60, 60, 60);   /* progress bar / indicator */
    SetPaletteEntry(18, 25, 25, 30);   /* progress bar background */
}

/* === Voice allocator ===
 *
 * 8 OPL voices. Per-voice state: busy flag, MIDI (channel, note) for
 * note-off matching, monotonic age counter for LRU steal. */
static BYTE  g_voice_busy[8];
static BYTE  g_voice_chan[8];
static BYTE  g_voice_note[8];
static DWORD g_voice_age[8];
static DWORD g_age_counter = 0;

static void OplKeyOn(int voice, BYTE midi_note)
{
    int  oct        = midi_note / 12;
    int  note_in12  = midi_note % 12;
    int  block      = oct - 1;        /* MIDI 60 (mid C) -> block 4 */
    WORD fnum;
    BYTE bhi;
    if (block < 0) block = 0;
    if (block > 7) block = 7;
    fnum = note_fnum[note_in12];
    bhi  = (BYTE)(((fnum >> 8) & 3) | ((block & 7) << 2) | 0x20);
    OplOut((BYTE)(0xA0 + voice), (BYTE)(fnum & 0xFF));
    OplOut((BYTE)(0xB0 + voice), bhi);
}

static void OplKeyOff(int voice)
{
    OplOut((BYTE)(0xB0 + voice), 0x00);
}

static void HandleNoteOn(BYTE midi_chan, BYTE midi_note)
{
    int v, free_v = -1, oldest_v = 0;
    DWORD oldest_age;

    if (midi_chan == 9) return;          /* skip drum channel */
    if (midi_note < 12 || midi_note > 107) return;  /* clamp range */

    for (v = 0; v < 8; v++) {
        if (!g_voice_busy[v]) { free_v = v; break; }
    }
    if (free_v < 0) {
        /* All 8 busy: steal oldest */
        oldest_age = g_voice_age[0];
        for (v = 1; v < 8; v++) {
            if (g_voice_age[v] < oldest_age) {
                oldest_age = g_voice_age[v];
                oldest_v   = v;
            }
        }
        OplKeyOff(oldest_v);
        free_v = oldest_v;
    }

    g_age_counter++;
    g_voice_busy[free_v] = 1;
    g_voice_chan[free_v] = midi_chan;
    g_voice_note[free_v] = midi_note;
    g_voice_age[free_v]  = g_age_counter;
    OplKeyOn(free_v, midi_note);
}

static void HandleNoteOff(BYTE midi_chan, BYTE midi_note)
{
    int v;
    for (v = 0; v < 8; v++) {
        if (g_voice_busy[v]
            && g_voice_chan[v] == midi_chan
            && g_voice_note[v] == midi_note) {
            OplKeyOff(v);
            g_voice_busy[v] = 0;
            return;
        }
    }
}

static void AllNotesOff(void)
{
    int v;
    for (v = 0; v < 8; v++) {
        OplKeyOff(v);
        g_voice_busy[v] = 0;
    }
}

/* === SMF parser ===
 *
 * Loads MIDI file into far buffer, decodes into events[] flat list
 * sorted by absolute tick. Tagged-union event entry. */

#define MIDI_BUF_BYTES   16384
#define MAX_EVENTS       512

typedef struct {
    DWORD abs_tick;
    BYTE  type;     /* 0=midi note, 1=tempo, 2=eot */
    BYTE  status;   /* 0x80..0xEF channel byte for type==0 */
    BYTE  data1;
    BYTE  data2;
    DWORD value;    /* tempo us/quarter for type==1 */
} MidiEvent;

static BYTE      __far  midi_buf[MIDI_BUF_BYTES];
static MidiEvent __far  events[MAX_EVENTS];
static int              num_events = 0;
static WORD             smf_division = 96;

/* SMF cursor + helpers (operate on midi_buf as byte stream) */
static DWORD  s_cur, s_end;

static BYTE ReadByte(void)
{
    if (s_cur >= s_end) return 0;
    return midi_buf[s_cur++];
}

static DWORD ReadVlq(void)
{
    DWORD v = 0;
    BYTE  b;
    int   guard = 6;
    do {
        b = ReadByte();
        v = (v << 7) | (b & 0x7F);
    } while ((b & 0x80) && --guard > 0);
    return v;
}

static WORD Read16BE(void)
{
    BYTE hi = ReadByte();
    BYTE lo = ReadByte();
    return ((WORD)hi << 8) | (WORD)lo;
}

static DWORD Read32BE(void)
{
    DWORD a = (DWORD)ReadByte() << 24;
    DWORD b = (DWORD)ReadByte() << 16;
    DWORD c = (DWORD)ReadByte() << 8;
    DWORD d = (DWORD)ReadByte();
    return a | b | c | d;
}

/* Returns 0 on success, non-zero on parse error. */
static int LoadAndParseMidi(LPCSTR path)
{
    HFILE   f;
    OFSTRUCT of;
    UINT    n;
    DWORD   mthd_len, mtrk_len, mtrk_end;
    WORD    fmt, ntrks;
    DWORD   abs_tick = 0;
    BYTE    running_status = 0;

    num_events = 0;
    s_cur      = 0;
    s_end      = 0;

    f = OpenFile(path, &of, OF_READ);
    if (f == HFILE_ERROR) return 1;
    n = _lread(f, (LPVOID)midi_buf, MIDI_BUF_BYTES);
    _lclose(f);
    if (n < 22) return 2;
    s_end = (DWORD)n;

    /* MThd */
    if (midi_buf[0] != 'M' || midi_buf[1] != 'T'
     || midi_buf[2] != 'h' || midi_buf[3] != 'd') return 3;
    s_cur = 4;
    mthd_len = Read32BE();
    if (mthd_len < 6) return 4;
    fmt          = Read16BE();
    ntrks        = Read16BE();
    smf_division = Read16BE();
    if (fmt != 0)            return 5;     /* format 0 only */
    if (ntrks != 1)          return 6;
    if (smf_division == 0)   return 7;
    if (smf_division & 0x8000) return 8;   /* SMPTE division unsupported */
    s_cur = 8 + mthd_len;

    /* MTrk */
    if (s_cur + 8 > s_end) return 9;
    if (midi_buf[s_cur+0] != 'M' || midi_buf[s_cur+1] != 'T'
     || midi_buf[s_cur+2] != 'r' || midi_buf[s_cur+3] != 'k') return 10;
    s_cur += 4;
    mtrk_len = Read32BE();
    mtrk_end = s_cur + mtrk_len;
    if (mtrk_end > s_end) mtrk_end = s_end;

    while (s_cur < mtrk_end && num_events < MAX_EVENTS) {
        DWORD delta = ReadVlq();
        BYTE  status, peek;
        abs_tick += delta;

        peek = (s_cur < mtrk_end) ? midi_buf[s_cur] : 0xFF;
        if (peek & 0x80) {
            status = peek;
            s_cur++;
            running_status = status;
        } else {
            status = running_status;
        }

        if (status == 0xFF) {
            /* Meta event */
            BYTE  meta_type = ReadByte();
            DWORD meta_len  = ReadVlq();
            DWORD meta_pos  = s_cur;
            if (meta_type == 0x51 && meta_len == 3) {
                DWORD a = (DWORD)ReadByte() << 16;
                DWORD b = (DWORD)ReadByte() << 8;
                DWORD c = (DWORD)ReadByte();
                events[num_events].abs_tick = abs_tick;
                events[num_events].type     = 1;
                events[num_events].value    = a | b | c;
                num_events++;
            } else if (meta_type == 0x2F) {
                events[num_events].abs_tick = abs_tick;
                events[num_events].type     = 2;
                num_events++;
                break;
            }
            s_cur = meta_pos + meta_len;
        } else if (status == 0xF0 || status == 0xF7) {
            /* SysEx: skip payload */
            DWORD sx_len = ReadVlq();
            s_cur += sx_len;
        } else {
            BYTE hi = (BYTE)(status & 0xF0);
            BYTE d1 = ReadByte();
            BYTE d2 = 0;
            if (hi != 0xC0 && hi != 0xD0) d2 = ReadByte();

            if (hi == 0x80 || hi == 0x90) {
                events[num_events].abs_tick = abs_tick;
                events[num_events].type     = 0;
                events[num_events].status   = status;
                events[num_events].data1    = d1;
                events[num_events].data2    = d2;
                num_events++;
            }
            /* All other channel events (PC, PB, AT, CC) ignored in v2 */
        }
    }
    return 0;
}

/* === PIT-direct scheduler ===
 *
 * Time-base in PIT cycles (596015 Hz per reference_pit_596khz_vis).
 * Per service: read counter, accumulate diff, advance song_pit, fire
 * events whose abs_pit_deadline <= song_pit. Tempo changes update
 * pit_per_tick mid-stream.
 *
 * Overflow guard: tempo_us * 596 fits DWORD comfortably (max
 * ~1M * 596 = 596M < 4.29G). delta_ticks rarely exceeds a few hundred,
 * delta * pit_per_tick max ~3M < DWORD.
 *
 * CORRECTED 2026-11-30 (visPC session 5): the PIT runs at 1193182 Hz, on
 * MAME too (AT_MB clocks it at 4772720/4); the "596 kHz" came from the
 * WolfVIS A.10.1 music scheduler's skip-the-gap cap (see WolfVIS A.27).
 * With 596 TEST.MID (7.50 s, a chord every 0.5 s) played in 3.78 s on
 * visPC. Overflow guard still holds: ~1M * 1193 = 1.19G < 4.29G. */

#define PIT_HZ_PER_KILO  1193UL   /* 1193182/1000; was 596 */

static DWORD pit_per_tick = 0;
static WORD  prev_pit     = 0;
static DWORD pit_accum    = 0;
static DWORD song_pit     = 0;
static DWORD next_evt_pit = 0;
static int   evt_idx      = 0;
static BOOL  song_done    = FALSE;

static WORD ReadPitCounter(void)
{
    BYTE lo, hi;
    outp(0x43, 0x00);
    lo = (BYTE)inp(0x40);
    hi = (BYTE)inp(0x40);
    return ((WORD)hi << 8) | (WORD)lo;
}

static void RecomputePitPerTick(DWORD tempo_us)
{
    /* pit_per_tick = (tempo_us * PIT_HZ) / division
     * Reorder to avoid 32-bit overflow:
     *   = tempo_us * (PIT_HZ/1000) / 1000 / division
     * 500000 * 596 = 298M, safe. */
    pit_per_tick = tempo_us * PIT_HZ_PER_KILO / 1000UL / (DWORD)smf_division;
    if (pit_per_tick == 0) pit_per_tick = 1;
}

static void ResetSong(void)
{
    AllNotesOff();
    evt_idx       = 0;
    song_pit      = 0;
    pit_accum     = 0;
    prev_pit      = ReadPitCounter();
    song_done     = FALSE;
    g_age_counter = 0;
    RecomputePitPerTick(500000UL);   /* default tempo (120 BPM) */
    next_evt_pit = (num_events > 0)
        ? (DWORD)events[0].abs_tick * pit_per_tick
        : 0;
}

static void DispatchEvent(int i)
{
    MidiEvent __far *e = &events[i];
    if (e->type == 0) {
        BYTE hi   = (BYTE)(e->status & 0xF0);
        BYTE chan = (BYTE)(e->status & 0x0F);
        if (hi == 0x90 && e->data2 != 0) {
            HandleNoteOn(chan, e->data1);
        } else if (hi == 0x80 || (hi == 0x90 && e->data2 == 0)) {
            HandleNoteOff(chan, e->data1);
        }
    } else if (e->type == 1) {
        RecomputePitPerTick(e->value);
    } else if (e->type == 2) {
        song_done = TRUE;
    }
}

static void AdvancePitFromHardware(void)
{
    WORD now = ReadPitCounter();
    DWORD diff = (now > prev_pit)
        ? ((DWORD)prev_pit + (65536UL - (DWORD)now))
        : (DWORD)(prev_pit - now);
    prev_pit = now;
    pit_accum += diff;
    /* Promote pit_accum into song_pit (1:1 - they're the same units) */
    song_pit += pit_accum;
    pit_accum = 0;
}

static void ServiceMidi(void)
{
    if (song_done) return;
    if (evt_idx >= num_events) { song_done = TRUE; return; }

    AdvancePitFromHardware();

    while (evt_idx < num_events && next_evt_pit <= song_pit) {
        DispatchEvent(evt_idx);
        evt_idx++;
        if (evt_idx < num_events) {
            DWORD delta = events[evt_idx].abs_tick - events[evt_idx - 1].abs_tick;
            next_evt_pit += delta * pit_per_tick;
        }
        if (song_done) break;
    }
}

/* === Drawing === */
#define BAR_AREA_Y0  20      /* voice bars start below progress */
#define BAR_AREA_H   180

static void ClearScreen(void)
{
    int y;
    for (y = 0; y < SCR_H; y++) {
        WORD ofs = (WORD)y * (WORD)SCR_W;
        _fmemset(g_fb_a000 + ofs, 0, SCR_W);
    }
}

static void DrawVoiceBar(int v, BOOL active)
{
    int  x0    = v * BAR_W;
    int  width = (v < 7) ? (BAR_W - 1) : BAR_W;
    BYTE col   = active ? (BYTE)(1 + v) : (BYTE)(9 + v);
    int  y;
    for (y = BAR_AREA_Y0; y < BAR_AREA_Y0 + BAR_AREA_H; y++) {
        WORD ofs = (WORD)y * (WORD)SCR_W + (WORD)x0;
        _fmemset(g_fb_a000 + ofs, col, width);
        if (v < 7) g_fb_a000[ofs + width] = 0;
    }
}

static void DrawAllVoiceBars(void)
{
    int v;
    for (v = 0; v < 8; v++) DrawVoiceBar(v, g_voice_busy[v] != 0);
}

static void DrawProgressBar(void)
{
    /* Top strip: 8 px tall, full screen wide. Background col 18,
     * progress fill col 17. progress = song_pit / total_pit (estimate
     * total from final event abs_tick). */
    DWORD total_pit;
    int   fill_w = 0;
    int   y, x;
    if (num_events > 0) {
        total_pit = (DWORD)events[num_events - 1].abs_tick * pit_per_tick;
        if (total_pit > 0) {
            DWORD p = song_pit;
            if (p > total_pit) p = total_pit;
            fill_w = (int)((p * (DWORD)SCR_W) / total_pit);
        }
    }
    for (y = 4; y < 12; y++) {
        WORD ofs = (WORD)y * (WORD)SCR_W;
        _fmemset(g_fb_a000 + ofs, 18, SCR_W);
        if (fill_w > 0) _fmemset(g_fb_a000 + ofs, 17, (UINT)fill_w);
    }
}

/* === Polling timer === */
#define POLL_HZ 50
#define POLL_MS (1000 / POLL_HZ)

static BYTE g_prev_primary = 0;

static void PollAndService(void)
{
    POINT pt;
    BYTE  now_primary;
    pt.x = 0; pt.y = 0;
    hcGetCursorPos((LPPOINT)&pt);

    /* Edge-detect PRIMARY = restart song */
    now_primary = (GetAsyncKeyState(VK_HC1_PRIMARY) & 0x8000) ? 1 : 0;
    if (now_primary && !g_prev_primary) {
        ResetSong();
        if (g_dva_active) DrawAllVoiceBars();
    }
    g_prev_primary = now_primary;

    /* Service MIDI multiple call sites: the dispatch itself can
     * trigger many OPL writes (peak ~200 µs each), so service after
     * polling and once more after redraw to keep tempo crisp under
     * the dirty-rect cost. */
    ServiceMidi();

    if (g_dva_active) {
        DrawAllVoiceBars();
        DrawProgressBar();
    }

    ServiceMidi();
}

/* === WndProc + WinMain === */
long FAR PASCAL _export SynthV2WndProc(HWND hWnd, UINT msg,
                                       WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        SetTimer(hWnd, 1, POLL_MS, NULL);
        return 0;

    case WM_TIMER:
        PollAndService();
        return 0;

    case WM_KILLFOCUS:
        AllNotesOff();
        if (g_dva_active) DrawAllVoiceBars();
        return 0;

    case WM_DESTROY:
        KillTimer(hWnd, 1);
        AllNotesOff();
        if (g_dva_active) {
            DisplayDib(&bmi, NULL,
                (WORD)(DD_END | DD_MODE_320x200x8 | DD_NOPAL_OR_TASK));
            g_dva_active = FALSE;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wp, lp);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmd, int show)
{
    static const char CLASS_NAME[] = "SynthV2";
    WNDCLASS wc;
    HWND     hWnd;
    MSG      msg;
    int      err;

    (void)cmd;

    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = SynthV2WndProc;
        wc.cbClsExtra    = 0;
        wc.cbWndExtra    = 0;
        wc.hInstance     = hInst;
        wc.hIcon         = NULL;
        wc.hCursor       = NULL;
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszMenuName  = NULL;
        wc.lpszClassName = CLASS_NAME;
        if (!RegisterClass(&wc)) return 0;
    }

    hWnd = CreateWindow(CLASS_NAME, "SynthV2",
        WS_POPUP | WS_VISIBLE,
        0, 0, SCR_W, SCR_H,
        NULL, NULL, hInst, NULL);
    if (!hWnd) return 0;

    ShowCursor(FALSE);
    ShowWindow(hWnd, show);
    UpdateWindow(hWnd);
    SetFocus(hWnd);
    SetActiveWindow(hWnd);

    bmi.bmiHeader.biSize          = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth         = SCR_W;
    bmi.bmiHeader.biHeight        = SCR_H;
    bmi.bmiHeader.biPlanes        = 1;
    bmi.bmiHeader.biBitCount      = 8;
    bmi.bmiHeader.biCompression   = BI_RGB;
    bmi.bmiHeader.biSizeImage     = (DWORD)SCR_W * (DWORD)SCR_H;
    bmi.bmiHeader.biXPelsPerMeter = 0;
    bmi.bmiHeader.biYPelsPerMeter = 0;
    bmi.bmiHeader.biClrUsed       = 0;
    bmi.bmiHeader.biClrImportant  = 0;

    if (DisplayDib(&bmi, NULL,
            (WORD)(DD_BEGIN | DD_MODE_320x200x8 | DD_NOPAL_OR_TASK)) == 0) {
        g_fb_a000    = (BYTE __far *)MK_FP((WORD)((DWORD)(LPVOID)&_A000H), 0);
        g_dva_active = TRUE;
    }

    InitOpl3();

    if (g_dva_active) {
        InitPalette();
        ClearScreen();
        DrawAllVoiceBars();
    }

    err = LoadAndParseMidi("A:\\TEST.MID");
    if (err == 0 && num_events > 0) {
        ResetSong();
    } else {
        /* Parse failed: signal via top-row red bar (palette idx 1) */
        if (g_dva_active) {
            int y;
            for (y = 0; y < 4; y++) {
                WORD ofs = (WORD)y * (WORD)SCR_W;
                _fmemset(g_fb_a000 + ofs, 1, SCR_W);
            }
        }
    }

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
