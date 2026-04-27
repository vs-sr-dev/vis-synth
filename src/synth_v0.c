/* synth_v0.c - VIS OPL3 polyphonic synth, Phase 1 / Path A.
 *
 * Hand-controller driven 8-voice polyphonic instrument. Built on the
 * OPL3 init + register-write infrastructure proved in wolfvis_a23.c.
 * Direct A000 framebuffer per A.21 DispDib pattern (see
 * dispdib_test_a21_proven.c reference impl).
 *
 * Inputs (10 hand-controller signals total):
 *   8 melody buttons -> voice 0..7, C major scale C-D-E-F-G-A-B-C+1
 *      Voice 0 (C)   = D-pad UP
 *      Voice 1 (D)   = D-pad LEFT
 *      Voice 2 (E)   = D-pad DOWN
 *      Voice 3 (F)   = D-pad RIGHT
 *      Voice 4 (G)   = button A  (VK_HC1_PRIMARY  = 0x72)
 *      Voice 5 (A)   = button 1  (VK_HC1_F1       = 0x71)
 *      Voice 6 (B)   = button B  (VK_HC1_SECONDARY= 0x75)
 *      Voice 7 (C+1) = button 3  (VK_HC1_F3       = 0x73)
 *   2 modifier buttons:
 *      VK_HC1_F4      (0x74, button "2") -> octave shift cycle (3 levels)
 *      VK_HC1_TOOLBAR (0x76, button "4") -> patch cycle (4 patches)
 *
 * Output: OPL3 (YMF262) at 0x388/0x389. 8-channel polyphony, 1 voice
 * per channel. 4 hardcoded AdLib instrument patches.
 *
 * Visual: 320x200 8-bit chunky. 8 vertical bars, lit when voice active.
 * Octave indicator (3 pips) top-left, patch indicator (4 pips) top-right.
 *
 * No floating point. No libc math. No timer-driven envelope (yet).
 * Note hold = button held; note off = button released.
 */

#include <windows.h>
#include <conio.h>
#include <string.h>
#include <dos.h>     /* MK_FP */

/* === Hand-controller VK codes (per reference_vk_hc1_codes memo) === */
#define VK_HC1_DOWN       0x70
#define VK_HC1_F1         0x71  /* button "1" */
#define VK_HC1_PRIMARY    0x72  /* button "A" */
#define VK_HC1_F3         0x73  /* button "3" */
#define VK_HC1_F4         0x74  /* button "2" -> octave cycle */
#define VK_HC1_SECONDARY  0x75  /* button "B" */
#define VK_HC1_TOOLBAR    0x76  /* button "4" -> patch cycle */
#define VK_HC1_LEFT       0x77
#define VK_HC1_UP         0x78
#define VK_HC1_RIGHT      0x79

/* HC.DLL stub call kept to satisfy WM_KEYDOWN routing requirement
 * (see reference_vis_hc_input_quirks). */
extern void FAR PASCAL hcGetCursorPos(LPPOINT lpp);

/* === Display: DispDib direct A000 (A.21 pattern) === */
extern WORD _A000H;
WORD FAR PASCAL DisplayDib(LPBITMAPINFO, LPSTR, WORD);
#define DD_BEGIN          0x8000
#define DD_END            0x4000
#define DD_MODE_320x200x8 0x0001
#define DD_NOPAL_OR_TASK  0x0040

#define SCR_W 320
#define SCR_H 200
#define BAR_W 40   /* 8 bars * 40 = 320 */

static BYTE __far *g_fb_a000 = NULL;
static BOOL  g_dva_active    = FALSE;
static BITMAPINFO bmi;

/* === OPL3 register write (mirrors wolfvis_a23 OplOut) === */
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

/* OPL2-compatible 9 channels; we use 8. Per-channel operator base
 * offsets (modulator + carrier) for the 0x20/0x40/0x60/0x80/0xE0
 * register banks. */
static const BYTE op_mod[8] = { 0x00, 0x01, 0x02, 0x08, 0x09, 0x0A, 0x10, 0x11 };
static const BYTE op_car[8] = { 0x03, 0x04, 0x05, 0x0B, 0x0C, 0x0D, 0x13, 0x14 };

/* === Note table: 8 notes spanning one octave (C major).
 * fnum is the AdLib FNUM at base block. Last note (C+1) uses fnum of C
 * with a +1 block offset to land on the next octave. */
static const WORD note_fnum[8] = {
    344,  /* C  */
    385,  /* D  */
    432,  /* E  */
    458,  /* F  */
    514,  /* G  */
    577,  /* A  */
    647,  /* B  */
    344   /* C (+1 octave via note_block_off) */
};
static const BYTE note_block_off[8] = { 0,0,0,0,0,0,0,1 };

/* === 4 hardcoded AdLib instrument patches.
 * Layout per slot: { mChar, cChar, mScale, cScale, mAttack, cAttack,
 *                    mSus, cSus, mWave, cWave, alFeedCon }.
 * Patches are public-domain canonical-ish AdLib presets, not from
 * Wolf3D AUDIOT (which holds SFX-style instruments unsuitable for
 * sustained melody play). */
static const BYTE patches[4][11] = {
    /* 0 - Soft bell / electric piano feel */
    { 0x01, 0x01, 0x4F, 0x06, 0xF1, 0xF1, 0x53, 0x73, 0x00, 0x00, 0x06 },
    /* 1 - Pipe organ (sustained, full body) */
    { 0x21, 0x31, 0x1E, 0x06, 0xF0, 0xF0, 0xF0, 0xF0, 0x00, 0x00, 0x0A },
    /* 2 - Brass (sharp attack, mid sustain) */
    { 0x31, 0x21, 0x4D, 0x06, 0xF1, 0xF1, 0x32, 0x32, 0x00, 0x00, 0x0E },
    /* 3 - Tubular bell (long decay, sine-derived waves) */
    { 0x07, 0x01, 0x1A, 0x07, 0xF1, 0xF1, 0x82, 0x4D, 0x01, 0x01, 0x06 }
};

/* === Note-routing state === */
static int  g_octave = 1;        /* 0 = low (block 3..4), 1 = mid (4..5), 2 = hi (5..6) */
static int  g_patch  = 0;        /* 0..3 */
static BYTE g_voice_active[8];   /* 1 = sounding, 0 = silent */
static BYTE g_held_prev[8];      /* previous-frame held-state for edge detect */

/* Edge-detect for modifier buttons (octave / patch cycle). */
static BYTE g_prev_oct_btn = 0;
static BYTE g_prev_pat_btn = 0;

static const BYTE note_keys[8] = {
    VK_HC1_UP, VK_HC1_LEFT, VK_HC1_DOWN, VK_HC1_RIGHT,
    VK_HC1_PRIMARY, VK_HC1_F1, VK_HC1_SECONDARY, VK_HC1_F3
};

static void WriteInstrumentToChannel(int ch)
{
    BYTE m = op_mod[ch];
    BYTE c = op_car[ch];
    const BYTE *p = patches[g_patch];
    OplOut((BYTE)(0x20 + m), p[0]);   /* mChar  */
    OplOut((BYTE)(0x40 + m), p[2]);   /* mScale */
    OplOut((BYTE)(0x60 + m), p[4]);   /* mAttack/Decay */
    OplOut((BYTE)(0x80 + m), p[6]);   /* mSus/Release */
    OplOut((BYTE)(0xE0 + m), p[8]);   /* mWave */
    OplOut((BYTE)(0x20 + c), p[1]);   /* cChar  */
    OplOut((BYTE)(0x40 + c), p[3]);   /* cScale */
    OplOut((BYTE)(0x60 + c), p[5]);   /* cAttack/Decay */
    OplOut((BYTE)(0x80 + c), p[7]);   /* cSus/Release */
    OplOut((BYTE)(0xE0 + c), p[9]);   /* cWave */
    OplOut((BYTE)(0xC0 + ch), p[10]); /* alFeedCon */
}

static void RewriteAllVoices(void)
{
    int v;
    for (v = 0; v < 8; v++) WriteInstrumentToChannel(v);
}

static void NoteOn(int voice)
{
    WORD fnum = note_fnum[voice];
    int  block = (g_octave + 3) + (int)note_block_off[voice];  /* 3..6 */
    BYTE bhi   = (BYTE)(((fnum >> 8) & 3) | ((block & 7) << 2) | 0x20);
    OplOut((BYTE)(0xA0 + voice), (BYTE)(fnum & 0xFF));
    OplOut((BYTE)(0xB0 + voice), bhi);
    g_voice_active[voice] = 1;
}

static void NoteOff(int voice)
{
    OplOut((BYTE)(0xB0 + voice), 0x00);
    g_voice_active[voice] = 0;
}

static void AllNotesOff(void)
{
    int i;
    for (i = 0; i < 8; i++) {
        OplOut((BYTE)(0xB0 + i), 0x00);
        g_voice_active[i] = 0;
        g_held_prev[i]    = 0;
    }
}

static void InitOpl3(void)
{
    int i;
    for (i = 0xB0; i <= 0xB8; i++) OplOut((BYTE)i, 0x00);  /* key off */
    for (i = 0x40; i <= 0x55; i++) OplOut((BYTE)i, 0x3F);  /* attenuate */
    RewriteAllVoices();
}

/* === VGA palette (direct DAC at 0x3C8/0x3C9) === */
static void SetPaletteEntry(BYTE idx, BYTE r6, BYTE g6, BYTE b6)
{
    outp(0x3C8, idx);
    outp(0x3C9, r6);
    outp(0x3C9, g6);
    outp(0x3C9, b6);
}

static void InitPalette(void)
{
    /* Index 0   - background (deep blue)           */
    /* Index 1-8 - voice colors (active, vivid)     */
    /* Index 9-16- voice colors (idle, dimmed)      */
    /* Index 17  - indicator highlight (white)      */
    SetPaletteEntry(0,   0,  0,  10);

    SetPaletteEntry(1,  63, 10, 10);   /* red     */
    SetPaletteEntry(2,  63, 35, 10);   /* orange  */
    SetPaletteEntry(3,  63, 63, 10);   /* yellow  */
    SetPaletteEntry(4,  10, 63, 10);   /* green   */
    SetPaletteEntry(5,  10, 63, 50);   /* teal    */
    SetPaletteEntry(6,  10, 35, 63);   /* blue    */
    SetPaletteEntry(7,  35, 10, 63);   /* purple  */
    SetPaletteEntry(8,  63, 10, 50);   /* magenta */

    SetPaletteEntry(9,  20,  4,  4);
    SetPaletteEntry(10, 20, 12,  4);
    SetPaletteEntry(11, 20, 20,  4);
    SetPaletteEntry(12,  4, 20,  4);
    SetPaletteEntry(13,  4, 20, 16);
    SetPaletteEntry(14,  4, 12, 20);
    SetPaletteEntry(15, 12,  4, 20);
    SetPaletteEntry(16, 20,  4, 16);

    SetPaletteEntry(17, 60, 60, 60);
}

/* === Drawing (direct A000) === */
static void ClearScreen(void)
{
    int y;
    for (y = 0; y < SCR_H; y++) {
        WORD ofs = (WORD)y * (WORD)SCR_W;
        _fmemset(g_fb_a000 + ofs, 0, SCR_W);
    }
}

static void DrawBar(int v, BOOL active)
{
    int   x0    = v * BAR_W;
    int   width = (v < 7) ? (BAR_W - 1) : BAR_W;  /* 1-px gap right */
    BYTE  col   = active ? (BYTE)(1 + v) : (BYTE)(9 + v);
    int   y;
    for (y = 0; y < SCR_H; y++) {
        WORD ofs = (WORD)y * (WORD)SCR_W + (WORD)x0;
        _fmemset(g_fb_a000 + ofs, col, width);
        if (v < 7) g_fb_a000[ofs + width] = 0;
    }
}

static void DrawAllBars(void)
{
    int v;
    for (v = 0; v < 8; v++) DrawBar(v, g_voice_active[v] != 0);
}

static void DrawIndicator(void)
{
    int i, x, y;
    /* Octave: 3 pips top-left */
    for (i = 0; i < 3; i++) {
        BYTE col = (i == g_octave) ? 17 : 0;
        int  x0  = 4 + i * 6;
        for (y = 4; y < 8; y++) {
            WORD ofs = (WORD)y * (WORD)SCR_W + (WORD)x0;
            for (x = 0; x < 4; x++) g_fb_a000[ofs + x] = col;
        }
    }
    /* Patch: 4 pips top-right */
    for (i = 0; i < 4; i++) {
        BYTE col = (i == g_patch) ? 17 : 0;
        int  x0  = SCR_W - 28 + i * 6;
        for (y = 4; y < 8; y++) {
            WORD ofs = (WORD)y * (WORD)SCR_W + (WORD)x0;
            for (x = 0; x < 4; x++) g_fb_a000[ofs + x] = col;
        }
    }
}

/* === Polling timer (50 Hz) === */
#define POLL_HZ 50
#define POLL_MS (1000 / POLL_HZ)

static void PollAndUpdate(void)
{
    int   v;
    BOOL  changed = FALSE;
    BYTE  now_oct, now_pat;
    POINT pt;

    pt.x = 0; pt.y = 0;
    hcGetCursorPos((LPPOINT)&pt);   /* keep WM_KEYDOWN routing alive */

    /* Edge-detect 8 melody keys */
    for (v = 0; v < 8; v++) {
        BYTE held = (GetAsyncKeyState(note_keys[v]) & 0x8000) ? 1 : 0;
        if (held && !g_held_prev[v]) {
            NoteOn(v);
            changed = TRUE;
        } else if (!held && g_held_prev[v]) {
            NoteOff(v);
            changed = TRUE;
        }
        g_held_prev[v] = held;
    }

    /* Edge-detect modifier keys */
    now_oct = (GetAsyncKeyState(VK_HC1_F4)      & 0x8000) ? 1 : 0;
    now_pat = (GetAsyncKeyState(VK_HC1_TOOLBAR) & 0x8000) ? 1 : 0;
    if (now_oct && !g_prev_oct_btn) {
        g_octave = (g_octave + 1) % 3;
        changed  = TRUE;
    }
    if (now_pat && !g_prev_pat_btn) {
        g_patch = (g_patch + 1) & 3;
        RewriteAllVoices();
        changed = TRUE;
    }
    g_prev_oct_btn = now_oct;
    g_prev_pat_btn = now_pat;

    if (changed && g_dva_active) {
        DrawAllBars();
        DrawIndicator();
    }
}

/* === Window proc === */
long FAR PASCAL _export SynthWndProc(HWND hWnd, UINT msg,
                                     WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        SetTimer(hWnd, 1, POLL_MS, NULL);
        return 0;

    case WM_TIMER:
        PollAndUpdate();
        return 0;

    case WM_KILLFOCUS:
        AllNotesOff();
        if (g_dva_active) DrawAllBars();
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

/* === WinMain === */
int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR cmd, int show)
{
    static const char CLASS_NAME[] = "SynthV0";
    WNDCLASS wc;
    HWND     hWnd;
    MSG      msg;

    (void)cmd;

    if (!hPrev) {
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = SynthWndProc;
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

    hWnd = CreateWindow(CLASS_NAME, "SynthV0",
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
        DrawAllBars();
        DrawIndicator();
    }

    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
