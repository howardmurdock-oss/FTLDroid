/*
 * ftldroid_saves: save slots for FTL: Faster Than Light (Linux x86-64, 1.6.12/1.6.13).
 *
 * This is an x86-64 guest library. Box64 preloads it into the game
 * (BOX64_LD_PRELOAD), next to Hyperspace if that is installed.
 *
 * It adds:
 *   - a SAVE/LOAD button to the pause menu, between CONTROLS and SAVE+QUIT;
 *   - a LOAD GAME button on the game-over screen, next to STATS;
 *   - a slot window with 8 save slots, saved under
 *     <user folder>/ftldroid_saves/<save file name>/slotN.sav.
 *     Slots aren't deleted when a run ends.
 *
 * All drawing goes through the game's own classes: TextButton, WindowFrame,
 * ConfirmWindow, the freetype text functions, and the pause menu's own
 * background image. So the new UI matches vanilla FTL, and any mod that
 * reskins those (Multiverse, for example) reskins it too.
 *
 * Hooks
 *   - MenuScreen and GameOver vtable slots (OnRender, MouseMove, MouseClick).
 *     The game calls these virtually. A wrapper calls whatever the slot held
 *     before, so Hyperspace's own hooks on those functions still run.
 *   - One rel32 call site: CApp::OnExecute -> CApp::OnLoop. This gives a
 *     per-frame hook that runs outside input handling, where saving and
 *     loading happen. The site is found by scanning OnExecute, not by a
 *     fixed address.
 *   - CommandGui::KeyDown -> MenuScreen::KeyDown, so Escape closes the slot
 *     window first.
 *
 * Every address comes from the game executable's own symbol table
 * (FTLDROID_FTL_EXE), so the 1.6.12 and 1.6.13 builds both work.
 *
 * Saving calls WorldManager::SaveGame(), the same call SAVE+QUIT makes, then
 * copies FileHelper::getSaveFile() into the slot. getSaveFile() goes through
 * Hyperspace's hook, so Multiverse's hs_mv_continue.sav is the file copied.
 * Loading copies the slot back, opens the main menu the same way the MAIN
 * MENU command does, and sets the main menu's choice to CONTINUE.
 */

typedef unsigned long size_t;
typedef long ssize_t;
typedef unsigned long uintptr_t;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long u64;
typedef struct FILE FILE;
#define NULL ((void *)0)

/* ------------------------------------------------------------------ libc */
extern char *getenv(const char *);
extern FILE *fopen(const char *, const char *);
extern int fclose(FILE *);
extern size_t fread(void *, size_t, size_t, FILE *);
extern size_t fwrite(const void *, size_t, size_t, FILE *);
extern int fseek(FILE *, long, int);
extern long ftell(FILE *);
extern int fflush(FILE *);
extern void *mmap(void *, size_t, int, int, int, long);
extern int munmap(void *, size_t);
extern int mprotect(void *, size_t, int);
extern void *malloc(size_t);
extern void free(void *);
extern void *memcpy(void *, const void *, size_t);
extern void *memmove(void *, const void *, size_t);
extern void *memset(void *, int, size_t);
extern int memcmp(const void *, const void *, size_t);
extern size_t strlen(const char *);
extern int strcmp(const char *, const char *);
extern char *strrchr(const char *, int);
extern int snprintf(char *, size_t, const char *, ...);
extern long time(long *);
struct tm { long opaque[8]; };
extern struct tm *localtime_r(const long *, struct tm *);
extern size_t strftime(char *, size_t, const char *, const struct tm *);
extern int mkdir(const char *, unsigned);
extern int rename(const char *, const char *);
extern int remove(const char *);
extern ssize_t write(int, const void *, size_t);

#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_PRIVATE 2
#define MAP_ANONYMOUS 0x20
#define MAP_FAILED ((void *)-1)
#define SEEK_SET 0
#define SEEK_END 2

#define EXPORT __attribute__((visibility("default")))
#define AT(p, off, T) (*(T *)((u8 *)(p) + (off)))

/* ------------------------------------------------------------- logging */
static char g_log_path[512];

static void slog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
extern int vsnprintf(char *, size_t, const char *, __builtin_va_list);
static void slog(const char *fmt, ...) {
    char buf[768];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf - 1, fmt, ap);
    __builtin_va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof buf - 2) n = sizeof buf - 2;
    buf[n++] = '\n';
    if (g_log_path[0]) {
        FILE *f = fopen(g_log_path, "a");
        if (f) { fwrite(buf, 1, n, f); fclose(f); return; }
    }
    write(2, buf, n);
}

/* ------------------------------------------------------- game ABI types */
typedef struct { int x, y; } Point;
typedef struct { float r, g, b, a; } GL_Color;
typedef struct { char *p; } StdString;            /* libstdc++ COW std::string */
typedef struct { StdString data; u8 isLiteral; u8 pad[7]; } TextString;
typedef struct { void *begin, *end, *cap; } Vec;

/* Field offsets, from FTL 1.6.13 Linux (the same in 1.6.12). */
#define FW_OPEN          0x08   /* FocusWindow::bOpen */
#define MS_MAINIMAGE     0x20   /* MenuScreen::mainImage (GL_Texture*) */
#define MS_PRIM          0x28   /* MenuScreen::menuPrimitive */
#define MS_WIDTH         0x30   /* MenuScreen::menuWidth */
#define MS_BUTTONS       0x38   /* std::vector<TextButton*> */
#define MS_COMMAND       0x50
#define MS_COMMANDS      0x58   /* std::vector<int> */
#define MS_POSX          0x70
#define MS_POSY          0x74
#define MS_CONFIRM_OPEN  0x80   /* confirmDialog.bOpen */
#define MS_SAVEQUIT      0x300  /* GenericButton* */
#define MS_SHOWCONTROLS  0x308
#define GO_BUTTONS       0x20
#define GO_COMMAND       0x44
#define GO_COMMANDS      0x48
#define GB_POS           0x08
#define GB_ACTIVE        0x48
#define GB_HOVER         0x49
#define TB_SIZEOF        0x100
#define CW_SIZEOF        0x280
#define CW_RESULT        0x278
#define WF_SIZEOF        0x28
#define TEX_W            0x04
#define TEX_H            0x08
#define APP_GUI          0x10
#define APP_WORLD        0x18
#define APP_MENU         0x20   /* MainMenu, bOpen at +0 */
#define MM_CHOICE        0x440
#define CG_GAMEOVER_OPEN (0x20b0 + FW_OPEN)

/* vtable slots (index from the address point) */
#define VT_DELETE        1
#define VT_SETLOCATION   3      /* GenericButton */
#define VT_SETACTIVE     5
#define VT_BTN_RENDER    7
#define VT_BTN_MOUSEMOVE 8
#define VT_WIN_OPEN      3      /* FocusWindow */
#define VT_WIN_RENDER    8
#define VT_WIN_MOUSEMOVE 9
#define VT_WIN_CLICK     10
#define VT_WIN_KEYDOWN   14

#define CMD_MAINMENU     5      /* CApp: save run, go to main menu */
#define CHOICE_CONTINUE  9      /* MainMenu: load the save file */
#define CMD_STATS        7      /* GameOver: stats button */
#define MY_CMD           0x5A1  /* our pause-menu / game-over button */

#define ROW_PITCH        37     /* pause menu button spacing */

/* ------------------------------------------------------ game functions */
static struct {
    void *(*op_new)(size_t);
    void (*op_delete)(void *);
    void (*str_ctor)(StdString *, const char *, const void *);
    void (*str_dtor)(StdString *);
    void (*tb_ctor)(void *);
    void (*tb_init)(void *, Point, Point, int, const TextString *, int);
    Point (*tb_getsize)(void *);
    void (*tb_setsize)(void *, Point);
    void (*tb_autowidth)(void *, u8, u8, int, int);
    void (*wf_ctor)(void *, int, int, int, int);
    void (*wf_draw)(void *, int, int);
    void (*cw_ctor)(void *);
    void (*cw_settext)(void *, const TextString *, int, u8, const TextString *, const TextString *);
    void (*print)(int, float, float, const StdString *);
    void (*print_center)(int, float, float, const StdString *);
    int (*measure)(int, const StdString *);
    void (*set_color)(GL_Color);
    void (*draw_rect)(float, float, float, float, GL_Color);
    void (*add_tex)(Vec *, float, float, float, float, float, float, float, float);
    void *(*create_multi)(void *, const Vec *, GL_Color);
    void (*destroy_prim)(void *);
    void (*get_text)(StdString *, void *, const StdString *, const StdString *);
    void (*get_save_file)(StdString *);
    void (*get_user_folder)(StdString *);
    void (*save_game)(void *);
    u8 (*is_game_over)(void *);
    u8 (*tutorial_running)(void *);
    void (*app_onloop)(void *);
    u8 (*menu_keydown)(void *, int);
    void *library;      /* Globals::Library (TextLibrary) */
    void *tutorial;     /* TutorialManager::Tutorial */
    /* original vtable entries */
    void (*ms_render)(void *);
    void (*ms_mousemove)(void *, int, int);
    void (*ms_click)(void *, int, int);
    u8 (*ms_keydown)(void *, int);
    void (*go_render)(void *);
    void (*go_mousemove)(void *, int, int);
    void (*go_click)(void *, int, int);
} G;

/* ---------------------------------------------------------- C++ helpers */
static char g_alloc_dummy;

static void str_init(StdString *s, const char *c) { G.str_ctor(s, c, &g_alloc_dummy); }
static void str_free(StdString *s) { G.str_dtor(s); }
static const char *str_c(const StdString *s) { return s->p ? s->p : ""; }

static void ts_init(TextString *t, const char *c, int literal) {
    memset(t, 0, sizeof *t);
    str_init(&t->data, c);
    t->isLiteral = (u8)literal;
}
static void ts_free(TextString *t) { str_free(&t->data); }

static void **vtbl(void *obj) { return *(void ***)obj; }

static void btn_set_location(void *b, int x, int y) {
    ((void (*)(void *, Point))vtbl(b)[VT_SETLOCATION])(b, (Point){x, y});
}
static void btn_set_active(void *b, int on) {
    ((void (*)(void *, u8))vtbl(b)[VT_SETACTIVE])(b, (u8)(on != 0));
}
static void btn_render(void *b) { ((void (*)(void *))vtbl(b)[VT_BTN_RENDER])(b); }
static void btn_mousemove(void *b, int x, int y, int silent) {
    ((void (*)(void *, int, int, u8))vtbl(b)[VT_BTN_MOUSEMOVE])(b, x, y, (u8)silent);
}
static int btn_clicked(void *b, int x, int y) {
    btn_mousemove(b, x, y, 1);
    return AT(b, GB_ACTIVE, u8) && AT(b, GB_HOVER, u8);
}
static Point btn_pos(void *b) { return AT(b, GB_POS, Point); }

/* A TextButton laid out like the game's own (corner inset 4, font 62). */
static void *new_text_button(int x, int y, int w, int h, const char *label, int literal) {
    void *b = G.op_new(TB_SIZEOF);
    memset(b, 0, TB_SIZEOF);
    G.tb_ctor(b);
    TextString t;
    ts_init(&t, label, literal);
    G.tb_init(b, (Point){x, y}, (Point){w, h}, 4, &t, 62);
    ts_free(&t);
    return b;
}

static int vec_count(Vec *v, size_t elsz) { return (int)(((u8 *)v->end - (u8 *)v->begin) / elsz); }

/* Inserts one element; the buffer is reallocated with the game's own
 * operator new/delete, so the game can free it later. */
static void vec_insert(Vec *v, size_t elsz, int at, const void *elem) {
    int n = vec_count(v, elsz);
    if (at < 0 || at > n) at = n;
    u8 *nb = G.op_new((size_t)(n + 1) * elsz);
    if (at) memcpy(nb, v->begin, (size_t)at * elsz);
    memcpy(nb + (size_t)at * elsz, elem, elsz);
    if (n > at) memcpy(nb + (size_t)(at + 1) * elsz, (u8 *)v->begin + (size_t)at * elsz, (size_t)(n - at) * elsz);
    if (v->begin) G.op_delete(v->begin);
    v->begin = nb;
    v->end = nb + (size_t)(n + 1) * elsz;
    v->cap = v->end;
}

static void vec_erase(Vec *v, size_t elsz, int at) {
    int n = vec_count(v, elsz);
    if (at < 0 || at >= n) return;
    u8 *b = v->begin;
    memmove(b + (size_t)at * elsz, b + (size_t)(at + 1) * elsz, (size_t)(n - at - 1) * elsz);
    v->end = b + (size_t)(n - 1) * elsz;
}

static int vec_find_ptr(Vec *v, void *p) {
    int n = vec_count(v, 8);
    for (int i = 0; i < n; i++) if (((void **)v->begin)[i] == p) return i;
    return -1;
}
static int vec_find_int(Vec *v, int x) {
    int n = vec_count(v, 4);
    for (int i = 0; i < n; i++) if (((int *)v->begin)[i] == x) return i;
    return -1;
}

static void text_lookup(char *out, size_t n, const char *key) {
    StdString k, r;
    str_init(&k, key);
    G.get_text(&r, G.library, &k, (StdString *)((u8 *)G.library + 0x60));
    snprintf(out, n, "%s", str_c(&r));
    str_free(&r);
    str_free(&k);
}

static void print_at(int font, float x, float y, const char *s, int center) {
    StdString t;
    str_init(&t, s);
    if (center) G.print_center(font, x, y, &t);
    else G.print(font, x, y, &t);
    str_free(&t);
}

static int tutorial_running(void) { return G.tutorial_running(G.tutorial) != 0; }

/* ------------------------------------------------------------ files */
#define NUM_SLOTS 8

static char g_slot_dir[512];   /* .../ftldroid_saves/<save name>/ */
static char g_save_file[512];  /* the game's current run file */

static void mkdirs(const char *path) {
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    }
    mkdir(tmp, 0755);
}

static void update_paths(void) {
    StdString s;
    G.get_save_file(&s);
    snprintf(g_save_file, sizeof g_save_file, "%s", str_c(&s));
    str_free(&s);
    G.get_user_folder(&s);
    const char *folder = str_c(&s);
    const char *base = strrchr(g_save_file, '/');
    base = base ? base + 1 : g_save_file;
    char name[128];
    snprintf(name, sizeof name, "%s", base);
    size_t nl = strlen(name);
    if (nl > 4 && !strcmp(name + nl - 4, ".sav")) name[nl - 4] = 0;
    size_t fl = strlen(folder);
    snprintf(g_slot_dir, sizeof g_slot_dir, "%s%sftldroid_saves/%s/", folder,
             (fl && folder[fl - 1] == '/') ? "" : "/", name);
    str_free(&s);
}

static void slot_path(char *out, size_t n, int slot, const char *ext) {
    snprintf(out, n, "%sslot%d.%s", g_slot_dir, slot + 1, ext);
}

/* Copies src to dst through a temporary file, so a failed copy never
 * leaves a half-written save. */
static int copy_file(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    if (!in) return 0;
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.part", dst);
    FILE *out = fopen(tmp, "wb");
    if (!out) { fclose(in); return 0; }
    char buf[16384];
    size_t n, total = 0;
    int ok = 1;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { ok = 0; break; }
        total += n;
    }
    fclose(in);
    if (fclose(out) != 0) ok = 0;
    if (!ok || total == 0) { remove(tmp); return 0; }
    remove(dst);
    if (rename(tmp, dst) != 0) { remove(tmp); return 0; }
    return 1;
}

typedef struct {
    int used;
    char ship[64];
    int sector;
    int difficulty;
    long when;
} SlotInfo;

static SlotInfo g_slots[NUM_SLOTS];

static int rd_int(const u8 *b, size_t n, size_t *o, int *v) {
    if (*o + 4 > n) return 0;
    *v = (int)((u32)b[*o] | (u32)b[*o + 1] << 8 | (u32)b[*o + 2] << 16 | (u32)b[*o + 3] << 24);
    *o += 4;
    return 1;
}

/* Reads the header of a continue.sav: format, DLC flag, difficulty, five
 * run totals, ship name, ship blueprint, then the sector number. */
static void read_slot(int slot) {
    SlotInfo *si = &g_slots[slot];
    memset(si, 0, sizeof *si);
    char path[600];
    slot_path(path, sizeof path, slot, "sav");
    FILE *f = fopen(path, "rb");
    if (!f) return;
    u8 b[1024];
    size_t n = fread(b, 1, sizeof b, f);
    fclose(f);
    if (n < 40) return;
    si->used = 1;
    size_t o = 0;
    int v[8], len, sector;
    for (int i = 0; i < 8; i++) if (!rd_int(b, n, &o, &v[i])) return;
    si->difficulty = v[2];
    if (!rd_int(b, n, &o, &len) || len < 0 || len > 200 || o + (size_t)len > n) return;
    size_t cl = (size_t)len < sizeof si->ship - 1 ? (size_t)len : sizeof si->ship - 1;
    memcpy(si->ship, b + o, cl);
    si->ship[cl] = 0;
    o += (size_t)len;
    if (!rd_int(b, n, &o, &len) || len < 0 || len > 200) return;
    o += (size_t)len;
    if (rd_int(b, n, &o, &sector) && sector > 0 && sector < 100) si->sector = sector;

    slot_path(path, sizeof path, slot, "time");
    f = fopen(path, "rb");
    if (f) {
        char t[32] = {0};
        fread(t, 1, sizeof t - 1, f);
        fclose(f);
        long w = 0;
        for (char *p = t; *p >= '0' && *p <= '9'; p++) w = w * 10 + (*p - '0');
        si->when = w;
    }
}

static void read_all_slots(void) {
    update_paths();
    for (int i = 0; i < NUM_SLOTS; i++) read_slot(i);
}

/* -------------------------------------------------------- slot window */
enum { CTX_NONE, CTX_MENU, CTX_GAMEOVER };
enum { ASK_NONE, ASK_OVERWRITE, ASK_LOAD };
enum { LOAD_IDLE, LOAD_WAIT_MENU, LOAD_WAIT_CONTINUE };

#define WIN_W   640
#define ROW_H   40
#define WIN_TOP 52
#define WIN_BOT 58
#define WIN_H   (WIN_TOP + NUM_SLOTS * ROW_H + WIN_BOT)
#define WIN_X   ((1280 - WIN_W) / 2)
#define WIN_Y   ((720 - WIN_H) / 2)
#define SLOT_BTN_W 84

static struct {
    int ctx;
    void *host;               /* the MenuScreen or GameOver it is open over */
    void *frame;              /* WindowFrame */
    void *save_btn[NUM_SLOTS];
    void *load_btn[NUM_SLOTS];
    void *close_btn;
    void *confirm;            /* ConfirmWindow */
    int ask, ask_slot;
    char status[160];
} W;

static struct {
    void *menu;               /* the pause MenuScreen */
    void *button;             /* our SAVE/LOAD TextButton */
    int inserted;
    void *prim;               /* our taller background primitive */
    int prim_width;
    void *prim_tex;
} M;

static struct {
    void *app;
    int pending_save;         /* slot + 1 */
    int load_slot;            /* slot + 1 */
    int load_state;
    int load_frames;
} A;

static void win_build(void) {
    if (W.frame) return;
    W.frame = G.op_new(WF_SIZEOF);
    memset(W.frame, 0, WF_SIZEOF);
    G.wf_ctor(W.frame, 0, 0, WIN_W, WIN_H);
    for (int i = 0; i < NUM_SLOTS; i++) {
        int y = WIN_Y + WIN_TOP + i * ROW_H + (ROW_H - 24) / 2;
        W.save_btn[i] = new_text_button(WIN_X + WIN_W - 24 - 2 * SLOT_BTN_W - 10, y, SLOT_BTN_W, 24, "SAVE", 1);
        W.load_btn[i] = new_text_button(WIN_X + WIN_W - 24 - SLOT_BTN_W, y, SLOT_BTN_W, 24, "LOAD", 1);
    }
    W.close_btn = new_text_button(0, WIN_Y + WIN_H - 40, 120, 24, "button_close", 0);
    G.tb_autowidth(W.close_btn, 1, 0, 3, 120);
    Point sz = G.tb_getsize(W.close_btn);
    btn_set_location(W.close_btn, WIN_X + WIN_W - 24 - sz.x, WIN_Y + WIN_H - 40);
    W.confirm = G.op_new(CW_SIZEOF + 0x80);
    memset(W.confirm, 0, CW_SIZEOF + 0x80);
    G.cw_ctor(W.confirm);
}

static int win_can_save(void) {
    if (W.ctx != CTX_MENU || tutorial_running()) return 0;
    void *gui = A.app ? AT(A.app, APP_GUI, void *) : NULL;
    if (gui && G.is_game_over(gui)) return 0;
    void *sq = AT(W.host, MS_SAVEQUIT, void *);
    return sq ? AT(sq, GB_ACTIVE, u8) != 0 : 1;
}

static void win_refresh(void) {
    read_all_slots();
    int can_save = win_can_save();
    for (int i = 0; i < NUM_SLOTS; i++) {
        btn_set_active(W.save_btn[i], can_save);
        btn_set_active(W.load_btn[i], g_slots[i].used && !tutorial_running());
    }
    btn_set_active(W.close_btn, 1);
}

static void win_open(int ctx, void *host) {
    win_build();
    W.ctx = ctx;
    W.host = host;
    W.ask = ASK_NONE;
    W.status[0] = 0;
    win_refresh();
}

static void win_close(void) {
    W.ctx = CTX_NONE;
    W.host = NULL;
    W.ask = ASK_NONE;
    if (W.confirm) AT(W.confirm, FW_OPEN, u8) = 0;
}

static int confirm_open(void) { return W.confirm && AT(W.confirm, FW_OPEN, u8); }

static void ask(int what, int slot, const char *text) {
    TextString t, yes, no;
    ts_init(&t, text, 1);
    ts_init(&yes, "", 1);    /* empty: the dialog's own YES / NO */
    ts_init(&no, "", 1);
    G.cw_settext(W.confirm, &t, 300, 1, &yes, &no);
    ts_free(&t);
    ts_free(&yes);
    ts_free(&no);
    W.ask = what;
    W.ask_slot = slot;
    ((void (*)(void *))vtbl(W.confirm)[VT_WIN_OPEN])(W.confirm);
}

static void start_load(int slot) {
    A.load_slot = slot + 1;
    A.load_state = LOAD_WAIT_MENU;
    A.load_frames = 0;
    /* The MAIN MENU command: the game saves the current run (unless it is
     * over), cleans up and opens the main menu. Our OnLoop hook then puts
     * the slot in place and picks CONTINUE. */
    if (W.ctx == CTX_MENU) AT(W.host, MS_COMMAND, int) = CMD_MAINMENU;
    else AT(W.host, GO_COMMAND, int) = CMD_MAINMENU;
    slog("load slot %d requested", slot + 1);
    win_close();
}

static void win_do(int what, int slot) {
    if (what == ASK_OVERWRITE) {
        A.pending_save = slot + 1;
        snprintf(W.status, sizeof W.status, "Saving...");
    } else if (what == ASK_LOAD) {
        start_load(slot);
    }
}

static void win_click(int x, int y) {
    if (confirm_open()) {
        ((void (*)(void *, int, int))vtbl(W.confirm)[VT_WIN_CLICK])(W.confirm, x, y);
        if (!confirm_open()) {
            int what = W.ask;
            W.ask = ASK_NONE;
            if (AT(W.confirm, CW_RESULT, u8)) win_do(what, W.ask_slot);
        }
        return;
    }
    char msg[200];
    for (int i = 0; i < NUM_SLOTS; i++) {
        if (btn_clicked(W.save_btn[i], x, y)) {
            if (g_slots[i].used) {
                snprintf(msg, sizeof msg, "Overwrite the game saved in slot %d?", i + 1);
                ask(ASK_OVERWRITE, i, msg);
            } else {
                win_do(ASK_OVERWRITE, i);
            }
            return;
        }
        if (btn_clicked(W.load_btn[i], x, y)) {
            if (W.ctx == CTX_MENU) {
                snprintf(msg, sizeof msg, "Load the game saved in slot %d? Progress since your last save will be lost.", i + 1);
                ask(ASK_LOAD, i, msg);
            } else {
                win_do(ASK_LOAD, i);
            }
            return;
        }
    }
    if (btn_clicked(W.close_btn, x, y)) win_close();
}

static void win_mousemove(int x, int y) {
    if (confirm_open()) {
        ((void (*)(void *, int, int))vtbl(W.confirm)[VT_WIN_MOUSEMOVE])(W.confirm, x, y);
        return;
    }
    for (int i = 0; i < NUM_SLOTS; i++) {
        btn_mousemove(W.save_btn[i], x, y, 0);
        btn_mousemove(W.load_btn[i], x, y, 0);
    }
    btn_mousemove(W.close_btn, x, y, 0);
}

static void win_render(void) {
    static const GL_Color white = {1, 1, 1, 1};
    static const GL_Color dim = {0.6f, 0.6f, 0.6f, 1};
    G.draw_rect(0, 0, 1280, 720, (GL_Color){0, 0, 0, 0.8f});
    G.wf_draw(W.frame, WIN_X, WIN_Y);
    G.set_color(white);
    print_at(62, WIN_X + WIN_W / 2, WIN_Y + 18, W.ctx == CTX_MENU ? "SAVED GAMES" : "LOAD GAME", 1);

    char sector_word[64], diff[3][32], line[200], when[64];
    text_lookup(sector_word, sizeof sector_word, "map_sector");
    text_lookup(diff[0], sizeof diff[0], "easy");
    text_lookup(diff[1], sizeof diff[1], "normal");
    text_lookup(diff[2], sizeof diff[2], "hard");

    for (int i = 0; i < NUM_SLOTS; i++) {
        SlotInfo *si = &g_slots[i];
        int y = WIN_Y + WIN_TOP + i * ROW_H;
        char num[8];
        snprintf(num, sizeof num, "%d", i + 1);
        G.set_color(white);
        print_at(62, WIN_X + 30, y + 13, num, 1);
        if (!si->used) {
            G.set_color(dim);
            print_at(13, WIN_X + 52, y + 14, "Empty", 0);
        } else {
            G.set_color(white);
            print_at(62, WIN_X + 52, y + 1, si->ship[0] ? si->ship : "Saved game", 0);
            when[0] = 0;
            if (si->when) {
                struct tm tmv;
                long t = si->when;
                if (localtime_r(&t, &tmv)) strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tmv);
            }
            int d = si->difficulty;
            const char *dn = (d >= 0 && d <= 2) ? diff[d] : "";
            if (si->sector)
                snprintf(line, sizeof line, "%s %d   %s   %s", sector_word, si->sector, dn, when);
            else
                snprintf(line, sizeof line, "%s   %s", dn, when);
            G.set_color(dim);
            print_at(13, WIN_X + 52, y + 23, line, 0);
        }
        if (W.ctx == CTX_MENU) btn_render(W.save_btn[i]);
        btn_render(W.load_btn[i]);
    }
    if (W.status[0]) {
        G.set_color(white);
        print_at(13, WIN_X + 30, WIN_Y + WIN_H - 36, W.status, 0);
    }
    btn_render(W.close_btn);
    G.set_color(white);
    if (confirm_open()) ((void (*)(void *))vtbl(W.confirm)[VT_WIN_RENDER])(W.confirm);
}

/* ---------------------------------------------- pause menu (MenuScreen) */

/* The menu background is optionsUI/escape_main.png, cut in three columns
 * (81 px left, 1 px stretched to menuWidth, 80 px right) like the game
 * does. To make room for one more row, the rows from CONTROLS down are
 * drawn twice, one button pitch apart. */
static void *build_menu_prim(void *menu) {
    void *tex = AT(menu, MS_MAINIMAGE, void *);
    if (!tex) return NULL;
    float W_ = (float)AT(tex, TEX_W, int), H = (float)AT(tex, TEX_H, int);
    if (W_ <= 0 || H <= 0) return NULL;
    float x = (float)AT(menu, MS_POSX, int), y = (float)AT(menu, MS_POSY, int);
    float mw = (float)AT(menu, MS_WIDTH, int);
    /* the band that is repeated: around the CONTROLS row (y 217) */
    float b0 = 211.0f, ext = (float)ROW_PITCH;
    if (b0 + ext > H) { b0 = H - ext; if (b0 < 0) return NULL; }
    struct { float x, w, u0, u1; } col[3] = {
        { x, 81.0f, 0.0f, 81.0f / W_ },
        { x + 81.0f, mw - 161.0f, 81.0f / W_, 82.0f / W_ },
        { x + mw - 80.0f, 80.0f, 82.0f / W_, 162.0f / W_ },
    };
    Vec v = {0};
    for (int c = 0; c < 3; c++) {
        /* rows [0, b0 + ext) in place, then rows [b0, H) moved down by ext */
        G.add_tex(&v, col[c].x, y, col[c].w, b0 + ext, col[c].u0, col[c].u1, 0.0f, (b0 + ext) / H);
        G.add_tex(&v, col[c].x, y + b0 + ext, col[c].w, H - b0, col[c].u0, col[c].u1, b0 / H, 1.0f);
    }
    void *prim = G.create_multi(tex, &v, (GL_Color){1, 1, 1, 1});
    if (v.begin) G.op_delete(v.begin);
    return prim;
}

static void menu_insert(void *menu) {
    Vec *btns = (Vec *)((u8 *)menu + MS_BUTTONS);
    Vec *cmds = (Vec *)((u8 *)menu + MS_COMMANDS);
    void *sq = AT(menu, MS_SAVEQUIT, void *);
    int at = sq ? vec_find_ptr(btns, sq) : -1;
    if (at < 0) at = vec_count(btns, 8);
    Point p = sq ? btn_pos(sq) : (Point){AT(menu, MS_POSX, int) + 0x11, AT(menu, MS_POSY, int) + 0xfe};
    int w = AT(menu, MS_WIDTH, int) - 0x22;
    if (w < 64) w = 128;
    if (!M.button) M.button = new_text_button(p.x, p.y, w, 24, "SAVE/LOAD", 1);
    else { btn_set_location(M.button, p.x, p.y); G.tb_setsize(M.button, (Point){w, 24}); }
    btn_set_active(M.button, 1);
    vec_insert(btns, 8, at, &M.button);
    int c = MY_CMD;
    vec_insert(cmds, 4, at, &c);
    /* everything below moves down one row */
    int n = vec_count(btns, 8);
    for (int i = at + 1; i < n; i++) {
        void *b = ((void **)btns->begin)[i];
        Point bp = btn_pos(b);
        btn_set_location(b, bp.x, bp.y + ROW_PITCH);
    }
    M.inserted = 1;
}

static void menu_remove(void *menu) {
    Vec *btns = (Vec *)((u8 *)menu + MS_BUTTONS);
    Vec *cmds = (Vec *)((u8 *)menu + MS_COMMANDS);
    int at = vec_find_ptr(btns, M.button);
    if (at >= 0) {
        vec_erase(btns, 8, at);
        int ci = vec_find_int(cmds, MY_CMD);
        if (ci >= 0) vec_erase(cmds, 4, ci);
        int n = vec_count(btns, 8);
        for (int i = at; i < n; i++) {
            void *b = ((void **)btns->begin)[i];
            Point bp = btn_pos(b);
            btn_set_location(b, bp.x, bp.y - ROW_PITCH);
        }
    }
    if (M.prim && AT(menu, MS_PRIM, void *) == M.prim) {
        G.destroy_prim(M.prim);
        AT(menu, MS_PRIM, void *) = NULL;
    }
    M.prim = NULL;
    M.inserted = 0;
}

/* Keeps our button and background in step with the menu before each use. */
static void menu_sync(void *menu) {
    M.menu = menu;
    int want = !tutorial_running();
    if (want && !M.inserted) menu_insert(menu);
    else if (!want && M.inserted) menu_remove(menu);
    if (!M.inserted) return;

    /* The game rebuilds menuPrimitive (OnLanguageChange, run by every
     * Open) and builds it again in OnRender when it is NULL. Swap ours in. */
    void *cur = AT(menu, MS_PRIM, void *);
    void *tex = AT(menu, MS_MAINIMAGE, void *);
    if (cur != M.prim || M.prim_width != AT(menu, MS_WIDTH, int) || M.prim_tex != tex) {
        /* cur is ours (the width changed) or the game's. If it isn't ours,
         * the game has already destroyed ours: it only clears or replaces
         * menuPrimitive after destroying it. */
        if (cur) G.destroy_prim(cur);
        M.prim = build_menu_prim(menu);
        M.prim_width = AT(menu, MS_WIDTH, int);
        M.prim_tex = tex;
        AT(menu, MS_PRIM, void *) = M.prim;
    }
    btn_set_active(M.button, 1);
}

static void hk_menu_render(void *menu) {
    if (W.ctx == CTX_MENU && (!AT(menu, FW_OPEN, u8) || W.host != menu)) win_close();
    if (AT(menu, FW_OPEN, u8)) menu_sync(menu);
    G.ms_render(menu);
    if (W.ctx == CTX_MENU && W.host == menu && !AT(menu, MS_SHOWCONTROLS, u8)) win_render();
}

static void hk_menu_mousemove(void *menu, int x, int y) {
    if (W.ctx == CTX_MENU && W.host == menu) { win_mousemove(x, y); return; }
    G.ms_mousemove(menu, x, y);
}

static void hk_menu_click(void *menu, int x, int y) {
    if (W.ctx == CTX_MENU && W.host == menu) { win_click(x, y); return; }
    if (AT(menu, FW_OPEN, u8) && !AT(menu, MS_CONFIRM_OPEN, u8)) menu_sync(menu);
    G.ms_click(menu, x, y);
    if (AT(menu, MS_COMMAND, int) == MY_CMD) {
        AT(menu, MS_COMMAND, int) = -1;
        win_open(CTX_MENU, menu);
    }
}

/* Escape with the slot window open closes only the slot window. */
static u8 hk_menu_keydown(void *menu, int key) {
    if (W.ctx == CTX_MENU && W.host == menu) {
        if (confirm_open()) AT(W.confirm, FW_OPEN, u8) = 0;
        else win_close();
        return 1;
    }
    return G.ms_keydown ? G.ms_keydown(menu, key) : G.menu_keydown(menu, key);
}

/* ------------------------------------------------------------ game over */

/* Splits the STATS row in two: STATS and LOAD GAME, same height and gap
 * (22 px) as the buttons below them. GameOver::OpenText deletes and
 * rebuilds every button, so this runs again whenever our command id is
 * missing. */
static void gameover_sync(void *go) {
    Vec *btns = (Vec *)((u8 *)go + GO_BUTTONS);
    Vec *cmds = (Vec *)((u8 *)go + GO_COMMANDS);
    if (vec_find_int(cmds, MY_CMD) >= 0 || tutorial_running()) return;
    int si = vec_find_int(cmds, CMD_STATS);
    if (si < 0 || si >= vec_count(btns, 8)) return;
    void *stats = ((void **)btns->begin)[si];
    Point p = btn_pos(stats);
    Point sz = G.tb_getsize(stats);
    if (sz.x < 120 || sz.y <= 0) return;
    int half = (sz.x - 22) / 2;
    G.tb_setsize(stats, (Point){half, sz.y});
    void *b = new_text_button(p.x + sz.x - half, p.y, half, sz.y, "LOAD GAME", 1);
    btn_set_active(b, 1);
    vec_insert(btns, 8, vec_count(btns, 8), &b);
    int c = MY_CMD;
    vec_insert(cmds, 4, vec_count(cmds, 4), &c);
}

static void hk_go_render(void *go) {
    if (W.ctx == CTX_GAMEOVER && (!AT(go, FW_OPEN, u8) || W.host != go)) win_close();
    if (AT(go, FW_OPEN, u8)) gameover_sync(go);
    G.go_render(go);
    if (W.ctx == CTX_GAMEOVER && W.host == go) win_render();
}

static void hk_go_mousemove(void *go, int x, int y) {
    if (W.ctx == CTX_GAMEOVER && W.host == go) { win_mousemove(x, y); return; }
    G.go_mousemove(go, x, y);
}

static void hk_go_click(void *go, int x, int y) {
    if (W.ctx == CTX_GAMEOVER && W.host == go) { win_click(x, y); return; }
    G.go_click(go, x, y);
    if (AT(go, GO_COMMAND, int) == MY_CMD) {
        AT(go, GO_COMMAND, int) = -1;
        win_open(CTX_GAMEOVER, go);
    }
}

/* ------------------------------------------------------- per-frame hook */
static void do_save(int slot) {
    void *app = A.app;
    void *gui = AT(app, APP_GUI, void *);
    void *world = AT(app, APP_WORLD, void *);
    if (!gui || !world || G.is_game_over(gui)) {
        snprintf(W.status, sizeof W.status, "Can't save now.");
        return;
    }
    G.save_game(world);
    update_paths();
    mkdirs(g_slot_dir);
    char dst[600];
    slot_path(dst, sizeof dst, slot, "sav");
    if (!copy_file(g_save_file, dst)) {
        slog("save: copy %s -> %s failed", g_save_file, dst);
        snprintf(W.status, sizeof W.status, "Couldn't write the save file.");
        return;
    }
    slot_path(dst, sizeof dst, slot, "time");
    FILE *f = fopen(dst, "wb");
    if (f) {
        char t[32];
        int n = snprintf(t, sizeof t, "%ld\n", time(NULL));
        fwrite(t, 1, (size_t)n, f);
        fclose(f);
    }
    slog("saved slot %d (%s)", slot + 1, g_save_file);
    snprintf(W.status, sizeof W.status, "Saved to slot %d.", slot + 1);
    if (W.ctx != CTX_NONE) win_refresh();
}

static void hk_app_onloop(void *app) {
    A.app = app;
    /* the menu or game-over screen was closed under the slot window */
    if (W.ctx != CTX_NONE && W.host && !AT(W.host, FW_OPEN, u8)) win_close();
    if (A.pending_save) {
        int s = A.pending_save - 1;
        A.pending_save = 0;
        do_save(s);
    }
    G.app_onloop(app);

    u8 *mm = (u8 *)app + APP_MENU;
    if (A.load_state == LOAD_WAIT_MENU) {
        if (mm[0]) {
            update_paths();
            char src[600];
            slot_path(src, sizeof src, A.load_slot - 1, "sav");
            if (copy_file(src, g_save_file)) {
                AT(mm, MM_CHOICE, int) = CHOICE_CONTINUE;
                A.load_state = LOAD_WAIT_CONTINUE;
                slog("load: %s -> %s", src, g_save_file);
            } else {
                slog("load: copy %s -> %s failed", src, g_save_file);
                A.load_state = LOAD_IDLE;
            }
        } else if (++A.load_frames > 120) {
            slog("load: main menu never opened");
            A.load_state = LOAD_IDLE;
        }
    } else if (A.load_state == LOAD_WAIT_CONTINUE) {
        if (!mm[0] || ++A.load_frames > 240) A.load_state = LOAD_IDLE;
    }
}

/* -------------------------------------------------------- symbol table */
typedef struct {
    u32 name; u32 type; u64 flags, addr, offset, size; u32 link, info; u64 align, entsize;
} Shdr;
typedef struct { u32 name; u8 info, other; u16 shndx; u64 value, size; } Sym;

static Sym *g_syms;
static size_t g_nsyms;
static char *g_strs;
static size_t g_strsz;

static int load_symtab(const char *exe) {
    FILE *f = fopen(exe, "rb");
    if (!f) return 0;
    u8 eh[64];
    if (fread(eh, 1, 64, f) != 64 || memcmp(eh, "\177ELF\2\1", 6)) { fclose(f); return 0; }
    u64 shoff = AT(eh, 0x28, u64);
    u16 shentsize = AT(eh, 0x3a, u16), shnum = AT(eh, 0x3c, u16);
    if (shentsize != sizeof(Shdr) || !shnum) { fclose(f); return 0; }
    Shdr *sh = malloc(sizeof(Shdr) * shnum);
    fseek(f, (long)shoff, SEEK_SET);
    if (fread(sh, sizeof(Shdr), shnum, f) != shnum) { free(sh); fclose(f); return 0; }
    int ok = 0;
    for (int i = 0; i < shnum; i++) {
        if (sh[i].type != 2 /* SHT_SYMTAB */ || sh[i].link >= shnum) continue;
        Shdr *st = &sh[sh[i].link];
        g_syms = malloc(sh[i].size);
        g_strs = malloc(st->size + 1);
        fseek(f, (long)sh[i].offset, SEEK_SET);
        size_t a = fread(g_syms, 1, sh[i].size, f);
        fseek(f, (long)st->offset, SEEK_SET);
        size_t b = fread(g_strs, 1, st->size, f);
        g_strs[st->size] = 0;
        g_nsyms = sh[i].size / sizeof(Sym);
        g_strsz = st->size;
        ok = a == sh[i].size && b == st->size;
        break;
    }
    free(sh);
    fclose(f);
    return ok;
}

static Sym *find_sym(const char *name) {
    for (size_t i = 0; i < g_nsyms; i++) {
        Sym *s = &g_syms[i];
        if (s->name < g_strsz && s->value && !strcmp(g_strs + s->name, name)) return s;
    }
    return NULL;
}

static void *sym(const char *name, int *missing) {
    Sym *s = find_sym(name);
    if (!s) { slog("missing symbol %s", name); (*missing)++; return NULL; }
    return (void *)s->value;
}

/* ---------------------------------------------------------- patching */
static int set_prot(void *addr, size_t len, int prot) {
    uintptr_t a = (uintptr_t)addr & ~(uintptr_t)4095;
    uintptr_t e = ((uintptr_t)addr + len + 4095) & ~(uintptr_t)4095;
    return mprotect((void *)a, e - a, prot);
}

static void *patch_vtable(void *vt_addr_point, int slot, void *fn) {
    void **e = (void **)vt_addr_point + slot;
    void *old = *e;
    if (set_prot(e, 8, PROT_READ | PROT_WRITE) != 0) { slog("mprotect vtable failed"); return NULL; }
    *e = fn;
    set_prot(e, 8, PROT_READ);
    return old;
}

static u8 *g_tramp;
static int g_tramp_used;

static int near_code(uintptr_t a, uintptr_t b) {
    long d = (long)(a - b);
    return d > -0x7ff00000L && d < 0x7ff00000L;
}

/* A page within rel32 reach of the game's code, for jump stubs. */
static int tramp_init(uintptr_t near) {
    if (g_tramp) return 1;
    for (uintptr_t hint = 0x70000000; hint >= 0x10000000; hint -= 0x01000000) {
        void *p = mmap((void *)hint, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) continue;
        if (near_code((uintptr_t)p, near)) { g_tramp = p; return 1; }
        munmap(p, 4096);
    }
    slog("no stub page near the game code");
    return 0;
}

static void *call_target(void *fn, uintptr_t site) {
    if (near_code((uintptr_t)fn, site + 5)) return fn;
    if (!tramp_init(site) || g_tramp_used + 16 > 4096) return NULL;
    u8 *s = g_tramp + g_tramp_used;
    g_tramp_used += 16;
    s[0] = 0x49; s[1] = 0xBB;                       /* movabs r11, fn */
    memcpy(s + 2, &fn, 8);
    s[10] = 0x41; s[11] = 0xFF; s[12] = 0xE3;       /* jmp r11 */
    return s;
}

/* Points every "call old" inside [start, start+size) at fn. */
static int patch_calls(Sym *func, void *old, void *fn) {
    if (!func || !old) return 0;
    u8 *p = (u8 *)func->value, *end = p + func->size;
    int n = 0;
    for (; p + 5 <= end; p++) {
        if (*p != 0xE8) continue;
        int rel;
        memcpy(&rel, p + 1, 4);
        if ((uintptr_t)(p + 5) + (long)rel != (uintptr_t)old) continue;
        void *t = call_target(fn, (uintptr_t)p);
        if (!t) return n;
        int nrel = (int)((long)((uintptr_t)t - (uintptr_t)(p + 5)));
        if (set_prot(p, 5, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) { slog("mprotect code failed"); return n; }
        memcpy(p + 1, &nrel, 4);
        set_prot(p, 5, PROT_READ | PROT_EXEC);
        n++;
        p += 4;
    }
    return n;
}

/* --------------------------------------------------------------- init */
__attribute__((constructor)) static void ftldroid_saves_init(void) {
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg) snprintf(g_log_path, sizeof g_log_path, "%s/FasterThanLight/ftldroid_saves.log", xdg);
    const char *exe = getenv("FTLDROID_FTL_EXE");
    if (!exe) exe = "FTL.amd64";
    if (!load_symtab(exe)) { slog("can't read the symbol table of %s; save slots disabled", exe); return; }

    int miss = 0;
    G.op_new = sym("_Znwm", &miss);
    G.op_delete = sym("_ZdlPv", &miss);
    G.str_ctor = sym("_ZNSsC1EPKcRKSaIcE", &miss);
    G.str_dtor = sym("_ZNSsD1Ev", &miss);
    G.tb_ctor = sym("_ZN10TextButtonC1Ev", &miss);
    G.tb_init = sym("_ZN10TextButton6OnInitE5PointS0_iRK10TextStringi", &miss);
    G.tb_getsize = sym("_ZN10TextButton7GetSizeEv", &miss);
    G.tb_setsize = sym("_ZN10TextButton7SetSizeE5Point", &miss);
    G.tb_autowidth = sym("_ZN10TextButton12SetAutoWidthEbbii", &miss);
    G.wf_ctor = sym("_ZN11WindowFrameC1Eiiii", &miss);
    G.wf_draw = sym("_ZN11WindowFrame4DrawEii", &miss);
    G.cw_ctor = sym("_ZN13ConfirmWindowC1Ev", &miss);
    G.cw_settext = sym("_ZN13ConfirmWindow7SetTextERK10TextStringibS2_S2_", &miss);
    G.print = sym("_ZN8freetype10easy_printEiffRKSs", &miss);
    G.print_center = sym("_ZN8freetype16easy_printCenterEiffRKSs", &miss);
    G.measure = sym("_ZN8freetype17easy_measureWidthEiRKSs", &miss);
    G.set_color = sym("_ZN8CSurface11GL_SetColorE8GL_Color", &miss);
    G.draw_rect = sym("_ZN8CSurface11GL_DrawRectEffff8GL_Color", &miss);
    G.add_tex = sym("_ZN8CSurface14AddTexVerticesEPSt6vectorI12GL_TexVertexSaIS1_EEffffffff", &miss);
    G.create_multi = sym("_ZN8CSurface28GL_CreateMultiImagePrimitiveEP10GL_TextureRKSt6vectorI12GL_TexVertexSaIS3_EE8GL_Color", &miss);
    G.destroy_prim = sym("_ZN8CSurface19GL_DestroyPrimitiveEP12GL_Primitive", &miss);
    G.get_text = sym("_ZN11TextLibrary7GetTextERKSsS1_", &miss);
    G.get_save_file = sym("_ZN10FileHelper11getSaveFileEv", &miss);
    G.get_user_folder = sym("_ZN10FileHelper13getUserFolderEv", &miss);
    G.save_game = sym("_ZN12WorldManager8SaveGameEv", &miss);
    G.is_game_over = sym("_ZN10CommandGui10IsGameOverEv", &miss);
    G.tutorial_running = sym("_ZN15TutorialManager7RunningEv", &miss);
    G.app_onloop = sym("_ZN4CApp6OnLoopEv", &miss);
    G.menu_keydown = sym("_ZN10MenuScreen7KeyDownEi", &miss);
    G.library = sym("_ZN7Globals7LibraryE", &miss);
    G.tutorial = sym("_ZN15TutorialManager8TutorialE", &miss);
    void *vt_menu = sym("_ZTV10MenuScreen", &miss);
    void *vt_go = sym("_ZTV8GameOver", &miss);
    Sym *on_execute = find_sym("_ZN4CApp9OnExecuteEv");
    Sym *gui_keydown = find_sym("_ZN10CommandGui7KeyDownEib");
    if (miss || !on_execute) { slog("this FTL build isn't supported; save slots disabled"); return; }

    /* the per-frame hook comes first: without it nothing can save or load */
    if (patch_calls(on_execute, G.app_onloop, (void *)hk_app_onloop) != 1) {
        slog("can't hook CApp::OnLoop; save slots disabled");
        return;
    }
    void *ap_menu = (u8 *)vt_menu + 16, *ap_go = (u8 *)vt_go + 16;
    G.ms_render = patch_vtable(ap_menu, VT_WIN_RENDER, (void *)hk_menu_render);
    G.ms_mousemove = patch_vtable(ap_menu, VT_WIN_MOUSEMOVE, (void *)hk_menu_mousemove);
    G.ms_click = patch_vtable(ap_menu, VT_WIN_CLICK, (void *)hk_menu_click);
    G.ms_keydown = patch_vtable(ap_menu, VT_WIN_KEYDOWN, (void *)hk_menu_keydown);
    G.go_render = patch_vtable(ap_go, VT_WIN_RENDER, (void *)hk_go_render);
    G.go_mousemove = patch_vtable(ap_go, VT_WIN_MOUSEMOVE, (void *)hk_go_mousemove);
    G.go_click = patch_vtable(ap_go, VT_WIN_CLICK, (void *)hk_go_click);
    if (!G.ms_render || !G.ms_mousemove || !G.ms_click || !G.go_render || !G.go_mousemove || !G.go_click) {
        slog("vtable hooks failed");
        return;
    }
    int k = patch_calls(gui_keydown, G.menu_keydown, (void *)hk_menu_keydown);
    slog("ftldroid_saves ready (%s, %d key hook%s)", exe, k, k == 1 ? "" : "s");
    free(g_syms);
    free(g_strs);
    g_syms = NULL;
    g_strs = NULL;
}

EXPORT int ftldroid_saves_version = 1;
