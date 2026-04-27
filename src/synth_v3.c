/* synth_v3.c - VIS OPL3 LIVE MIDI synth via MPU-401 UART (Phase 1 / Path B).
 *
 * Reads MIDI bytes from MPU-401 ISA card at 0x330/0x331 in UART mode,
 * parses the raw MIDI byte stream with running-status, dispatches
 * note-on/off events to the OPL3 8-voice round-robin allocator
 * (verbatim from synth_v2). End-to-end: host MIDI keyboard ->
 * MAME -mpu mpu401 -mpu:mpu401:mdin midiin -> VIS UART poll ->
 * voice allocator -> OPL3 -> speaker.
 *
 * Requires: custom MAME-VIS build with the vis_midi_uart_device patched
 * into vis_state::vis() (see ../mame-patch/vis.cpp.patch in this repo).
 * Standard upstream MAME does NOT have this slot.
 *
 * Inputs (host MIDI keyboard via MAME midiin bridge):
 *   note on / note off -> dispatch to OPL3 voice
 *   all other channel events ignored (program change, CC, pitch bend,
 *   aftertouch, SysEx, real-time)
 *
 * Visual feedback:
 *   8 vertical bars - voice activity (lit on note-on, dim on note-off)
 *   1 small pip top-left - MIDI byte received indicator (flashes)
 *   1 small status pip top-right - MPU init OK (green) / fail (red)
 */

#include <windows.h>
#include <conio.h>
#include <string.h>
#include <dos.h>

/* === Hand controller (no input bound in v3 - kept for HC routing only) === */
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
#define BAR_AREA_Y0 20
#define BAR_AREA_H  180

static BYTE __far *g_fb_a000 = NULL;
static BOOL  g_dva_active    = FALSE;
static BITMAPINFO bmi;

/* === MPU-401 UART mode === */
#define MPU_DATA      0x330   /* read MIDI bytes, write data to host */
#define MPU_STATUS    0x331   /* status reg / command write */

#define MPU_DSR_BIT   0x80    /* status bit 7: 0 = data available at DATA */
#define MPU_DRR_BIT   0x40    /* status bit 6: 0 = ready for command */

#define MPU_CMD_RESET    0xFF
#define MPU_CMD_UART     0x3F
#define MPU_ACK          0xFE

static BOOL g_mpu_ready = FALSE;

/* === OPL3 (verbatim from synth_v2) === */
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

static const WORD note_fnum[12] = {
    344, 365, 387, 410, 435, 460, 488, 517, 547, 580, 615, 651
};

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

/* === Voice allocator (verbatim from synth_v2) === */
static BYTE  g_voice_busy[8];
static BYTE  g_voice_chan[8];
static BYTE  g_voice_note[8];
static DWORD g_voice_age[8];
static DWORD g_age_counter = 0;

static void OplKeyOn(int voice, BYTE midi_note)
{
    int  oct       = midi_note / 12;
    int  note_in12 = midi_note % 12;
    int  block     = oct - 1;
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

    if (midi_chan == 9) return;
    if (midi_note < 12 || midi_note > 107) return;

    for (v = 0; v < 8; v++) {
        if (!g_voice_busy[v]) { free_v = v; break; }
    }
    if (free_v < 0) {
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

/* === MPU-401 UART init (poll-based, no IRQ) ===
 * Standard sequence: wait DRR=0 -> write UART command -> wait for ACK
 * (0xFE) on DATA port. Some clones don't ACK; we tolerate timeout. */

static int InitMpu401(void)
{
    long i;
    /* Drain any leftover bytes */
    for (i = 0; i < 256; i++) {
        if (inp(MPU_STATUS) & MPU_DSR_BIT) break;
        (void)inp(MPU_DATA);
    }
    /* Wait DRR=0 */
    for (i = 0; i < 200000L; i++) {
        if (!(inp(MPU_STATUS) & MPU_DRR_BIT)) break;
    }
    if (i == 200000L) return 1;
    /* Send UART mode command */
    outp(MPU_STATUS, MPU_CMD_UART);
    /* Wait for ACK on data (best-effort; if no ACK in time we still
     * proceed - some MPU-401 implementations / MAME emulation may
     * not ACK the UART switch). */
    for (i = 0; i < 200000L; i++) {
        if (!(inp(MPU_STATUS) & MPU_DSR_BIT)) {
            BYTE b = inp(MPU_DATA);
            if (b == MPU_ACK) return 0;
            /* Else ignore - data byte arrived faster than ack? */
        }
    }
    return 0;  /* tolerate missing ACK */
}

/* === MIDI byte stream parser (running status) === */

static BYTE g_run_status   = 0;
static BYTE g_data[2];
static int  g_data_count   = 0;
static int  g_data_needed  = 0;
static BOOL g_in_sysex     = FALSE;

static volatile BYTE g_rx_blink_ticks = 0;

static void ProcessMidiByte(BYTE b)
{
    g_rx_blink_ticks = 6;   /* visual indicator: ~120 ms at 50 Hz poll */

    /* Real-time messages can interleave anywhere - skip */
    if (b >= 0xF8) return;

    /* SysEx end */
    if (b == 0xF7) {
        g_in_sysex   = FALSE;
        g_run_status = 0;
        return;
    }
    if (g_in_sysex) return;  /* drop sysex payload */

    /* SysEx begin */
    if (b == 0xF0) {
        g_in_sysex   = TRUE;
        g_run_status = 0;
        return;
    }

    /* System common (other) - clears running status */
    if (b >= 0xF1 && b <= 0xF6) {
        g_run_status = 0;
        return;
    }

    if (b & 0x80) {
        /* Channel status byte */
        BYTE hi = (BYTE)(b & 0xF0);
        g_run_status  = b;
        g_data_count  = 0;
        g_data_needed = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
        return;
    }

    /* Data byte */
    if (g_run_status == 0) return;

    g_data[g_data_count++] = b;
    if (g_data_count >= g_data_needed) {
        BYTE hi   = (BYTE)(g_run_status & 0xF0);
        BYTE chan = (BYTE)(g_run_status & 0x0F);
        if (hi == 0x90 && g_data[1] != 0) {
            HandleNoteOn(chan, g_data[0]);
        } else if (hi == 0x80 || (hi == 0x90 && g_data[1] == 0)) {
            HandleNoteOff(chan, g_data[0]);
        }
        /* Other channel events (CC, PC, PB, AT, poly AT) ignored */
        g_data_count = 0;   /* ready for next event with same status */
    }
}

static void DrainMpu401(void)
{
    int safety = 256;     /* cap per poll to avoid timer starvation */
    while (safety-- > 0) {
        if (inp(MPU_STATUS) & MPU_DSR_BIT) break;
        ProcessMidiByte((BYTE)inp(MPU_DATA));
    }
}

/* === VGA palette (verbatim from v2) === */
static void SetPaletteEntry(BYTE idx, BYTE r6, BYTE g6, BYTE b6)
{
    outp(0x3C8, idx);
    outp(0x3C9, r6);
    outp(0x3C9, g6);
    outp(0x3C9, b6);
}

static void InitPalette(void)
{
    SetPaletteEntry(0,   0,  0,  10);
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
    SetPaletteEntry(17, 60, 60, 60);    /* status pip ON / RX flash */
    SetPaletteEntry(18, 25, 25, 30);    /* dim background pip */
    SetPaletteEntry(19, 60, 10, 10);    /* MPU FAIL red */
    SetPaletteEntry(20, 10, 60, 10);    /* MPU OK green */
}

/* === Drawing === */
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

static void DrawIndicators(void)
{
    int  x, y;
    BYTE rx_col = g_rx_blink_ticks ? 17 : 18;
    BYTE st_col = g_mpu_ready ? 20 : 19;

    /* RX pip top-left (8x8 at x=4, y=4) */
    for (y = 4; y < 12; y++) {
        WORD ofs = (WORD)y * (WORD)SCR_W;
        for (x = 4; x < 12; x++) g_fb_a000[ofs + x] = rx_col;
    }
    /* MPU status pip top-right (8x8 at x=308, y=4) */
    for (y = 4; y < 12; y++) {
        WORD ofs = (WORD)y * (WORD)SCR_W;
        for (x = 308; x < 316; x++) g_fb_a000[ofs + x] = st_col;
    }
}

/* === Polling timer === */
#define POLL_HZ 50
#define POLL_MS (1000 / POLL_HZ)

static void PollAndService(void)
{
    POINT pt;
    pt.x = 0; pt.y = 0;
    hcGetCursorPos((LPPOINT)&pt);

    /* Drain MPU UART byte stream and dispatch */
    if (g_mpu_ready) DrainMpu401();

    if (g_rx_blink_ticks) g_rx_blink_ticks--;

    if (g_dva_active) {
        DrawAllVoiceBars();
        DrawIndicators();
    }
}

/* === WndProc + WinMain === */
long FAR PASCAL _export SynthV3WndProc(HWND hWnd, UINT msg,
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
    static const char CLASS_NAME[] = "SynthV3";
    WNDCLASS wc;
    HWND     hWnd;
    MSG      msg;

    (void)cmd;

    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = SynthV3WndProc;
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

    hWnd = CreateWindow(CLASS_NAME, "SynthV3",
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

    /* Init MPU-401 in UART mode. If init returns non-zero, status pip
     * stays red and DrainMpu401 is skipped. */
    if (InitMpu401() == 0) {
        g_mpu_ready = TRUE;
    }

    if (g_dva_active) {
        InitPalette();
        ClearScreen();
        DrawAllVoiceBars();
        DrawIndicators();
    }

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
