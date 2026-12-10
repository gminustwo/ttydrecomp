// The game's flags, read by name: its scripts' GSWF_* (on / off), GSW_* (numbers) and the story's step - for the
// achievements (runtime/hle/achievements.c) and the logs. The scripts reach them through AngelScript globals of the
// types gswf / gsw / GswEvent (namespace sw), each just the flag's name: gswf's get_v (0x700086e710) hands the name to
// the flag manager - the object the pointer at [GOT 0x7000f0c3e8] points to - which looks it up in a libc++
// std::unordered_map<std::string, bool> at +0x38 (0x70002b0e58: the node's value byte at +0x28); gsw's get_v
// (0x700086f1b0 -> 0x70002b0b0c) in an unordered_map<std::string, int> at +0x08. Found 2026-12-09.
// Maps of libc++: {buckets, bucket count, first node, size, max load factor}; a node {next, hash, key (std::string,
// 24 bytes), value at +0x28}. Read from the game's thread (game_pace_present), between its frames.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"
#include "../log.h"

#define GOT_FLAG_MGR 0x7000f0c3e8ull

static bool heap_ptr(uint64_t p, uint64_t n) { return p >= HEAP_BASE && p + n <= HEAP_BASE + HEAP_MAX; }

uint64_t flags_mgr(void) {
    uint64_t g = *(volatile uint64_t *)(uintptr_t)GOT_FLAG_MGR;
    if (g < 0x7000000000ull || g >= 0x7100000000ull) return 0;
    uint64_t m = *(volatile uint64_t *)(uintptr_t)g;
    return heap_ptr(m, 0x100) ? m : 0;
}

// A libc++ std::string's letters (short: its length * 2 in the first byte, the letters after; long: capacity | 1,
// length, pointer) into out; false when it doesn't look like one
static bool std_string(uint64_t s, char *out, size_t cap) {
    uint8_t b = *(volatile uint8_t *)(uintptr_t)s;
    uint64_t len, data;
    if (!(b & 1)) len = b >> 1, data = s + 1;
    else len = *(volatile uint64_t *)(uintptr_t)(s + 8), data = *(volatile uint64_t *)(uintptr_t)(s + 16);
    if (len == 0 || len >= cap || ((b & 1) && !heap_ptr(data, len))) return false;
    memcpy(out, (const void *)(uintptr_t)data, len);
    out[len] = 0;
    for (uint64_t i = 0; i < len; i++) if (out[i] < 0x20 || out[i] > 0x7e) return false;
    return true;
}

// Each node of the unordered_map at mgr + off: fn(name, node) until it returns true; the number of nodes walked
typedef bool (*NodeFn)(const char *name, uint64_t node, void *ctx);
static int walk(uint64_t map, NodeFn fn, void *ctx) {
    uint64_t node = *(volatile uint64_t *)(uintptr_t)(map + 0x10);
    uint64_t size = *(volatile uint64_t *)(uintptr_t)(map + 0x18);
    int n = 0;
    char name[128];
    while (node && heap_ptr(node, 0x30) && (uint64_t)n <= size) {
        n++;
        if (std_string(node + 0x10, name, sizeof name) && fn(name, node, ctx)) break;
        node = *(volatile uint64_t *)(uintptr_t)node;
    }
    return n;
}

typedef struct { const char *want; uint64_t node; } Find;
static bool find_fn(const char *name, uint64_t node, void *ctx) {
    Find *f = ctx;
    if (strcmp(name, f->want)) return false;
    f->node = node;
    return true;
}

// The flag's node, or 0 when the game has none of that name (not set yet: its value is false / 0)
static uint64_t flag_node(uint64_t off, const char *name) {
    uint64_t m = flags_mgr();
    if (!m) return 0;
    Find f = {name, 0};
    walk(m + off, find_fn, &f);
    return f.node;
}

int flags_gswf(const char *name) {  // a GSWF_* flag: 1 on, 0 off or unknown
    uint64_t n = flag_node(0x38, name);
    return n ? *(volatile uint8_t *)(uintptr_t)(n + 0x28) != 0 : 0;
}

int flags_gsw(const char *name) {  // a GSW_* number (0 unknown)
    uint64_t n = flag_node(0x08, name);
    return n ? *(volatile int32_t *)(uintptr_t)(n + 0x28) : 0;
}

// The story's step (the scripts' GswEvent: "STG3_32"...): a C string at the start of the game's work object (the
// pointer at [GOT 0x7000f0c0f0]; GswEvent's get_v 0x70006599bc makes a std::string of it, 0x7000177244). Its order
// is the game's list in romfs data/event/EventFlg.elf (GswEvent CompareLE 0x7000659e38 -> 0x7000659c9c). False when
// there's none yet.
bool flags_story_step(char *out, size_t cap) {
    uint64_t g = *(volatile uint64_t *)(uintptr_t)0x7000f0c0f0ull;
    if (g < 0x7000000000ull || g >= 0x7100000000ull) return false;
    uint64_t w = *(volatile uint64_t *)(uintptr_t)g;
    if (!heap_ptr(w, 0x40)) return false;
    size_t n = 0;
    for (; n + 1 < cap && n < 0x40; n++) {
        char c = *(volatile char *)(uintptr_t)(w + n);
        if (!c) break;
        if (c < 0x20 || c > 0x7e) return false;
        out[n] = c;
    }
    out[n] = 0;
    return n > 0;
}

// (test) LARECOMP_DUMP_FLAGS=<frame>[,<frame>...]: at those presented frames, every map of the flag manager that
// looks like an unordered_map (offsets 0 to 0x200 in steps of 8) written to build/flags_<frame>.txt as
// "<offset> <name> <value as int32> <byte> [<value as a std::string>]"
typedef struct { FILE *f; uint64_t off; } Dump;
static bool dump_fn(const char *name, uint64_t node, void *ctx) {
    Dump *d = ctx;
    char s[128];
    bool str = std_string(node + 0x28, s, sizeof s);
    fprintf(d->f, "%03llx %s %d %u%s%s\n", (unsigned long long)d->off, name,
            *(volatile int32_t *)(uintptr_t)(node + 0x28), *(volatile uint8_t *)(uintptr_t)(node + 0x28),
            str ? " " : "", str ? s : "");
    if (d->off == 0x98) {  // (a map of maps: the inner unordered_map<string, int> at the node's +0x28)
        Dump in = {d->f, 0x980};
        walk(node + 0x28, dump_fn, &in);
    }
    return false;
}
static uint64_t work_obj(void);
void flags_debug_frame(uint64_t frame) {
    static const char *env = (const char *)1;
    if (env == (const char *)1) env = getenv("LARECOMP_DUMP_FLAGS");
    if (!env) return;
    char key[24];
    snprintf(key, sizeof key, "%llu", (unsigned long long)frame);
    const char *p = env;
    bool hit = false;
    while (*p) {
        size_t n = strcspn(p, ",");
        if (n == strlen(key) && !strncmp(p, key, n)) hit = true;
        p += n + (p[n] == ',');
    }
    if (!hit) return;
    uint64_t m = flags_mgr();
    char path[96];
    snprintf(path, sizeof path, "build/flags_%llu.txt", (unsigned long long)frame);
    FILE *f = fopen(path, "w");
    if (!f) return;
    char step[64];
    fprintf(f, "step %s\n", flags_story_step(step, sizeof step) ? step : "-");
    {
        extern int flags_count_on(const char *, const char *);
        extern int flags_tattles(void);
        fprintf(f, "badges %d recipes %d tattles %d\n", flags_count_on("SysItem_ITEM_BADGE_", "_Collected"),
                flags_count_on("GSWF_COOKED_", ""), flags_tattles());
        uint64_t o = *(volatile uint64_t *)(uintptr_t)(0x7000000000ull + 0xece680);
        {   // (the Pianta Parlor's scoreboard: yuu_03 setRanking, 0x7000a24ef0 - work + 0x5760 + i * 0x28: rank, record
            //  float, pianta coins, date)
            uint64_t w = work_obj();
            for (int i = 0; w && heap_ptr(w, 0x5760 + 24 * 0x28) && i < 24; i++) {
                uint64_t e = w + 0x5760 + (uint64_t)i * 0x28;
                char d[40] = "";
                std_string(e + 0x10, d, sizeof d);
                fprintf(f, "ranking %d: rank %d record %.3f monte %d date %s\n", i, *(volatile int32_t *)(uintptr_t)e,
                        (double)*(volatile float *)(uintptr_t)(e + 4), *(volatile int32_t *)(uintptr_t)(e + 8), d);
            }
        }
        {
            uint64_t w = work_obj();
            char b[64];
            fprintf(f, "worn:");
            for (int i = 0; w && i < 200; i++)
                if (std_string(w + 0x23f0 + (uint64_t)i * 0x18, b, sizeof b)) fprintf(f, " %d:%s", i, b);
            fprintf(f, "\n");
        }
        fprintf(f, "tattle object %llx:", (unsigned long long)o);
        for (int i = 0; (heap_ptr(o, 0x1d40) || (o >= 0x7000000000ull && o < 0x7003000000ull)) && i < 12; i++) fprintf(f, " %08x", *(volatile uint32_t *)(uintptr_t)(o + 0x1cf0 + i * 4));
        fprintf(f, "\n");
    }
    {   // (the pouch, [main + 0x2525040]: its first 0x80 bytes - the Cheats tab's 999 writes coins at +0x20)
        uint64_t pp = *(volatile uint64_t *)(uintptr_t)(0x7000000000ull + 0x2525040);
        for (uint64_t o = 0; heap_ptr(pp, 0x80) && o < 0x80; o += 16) {
            fprintf(f, "pouch %03llx:", (unsigned long long)o);
            for (int i = 0; i < 16; i += 2) fprintf(f, " %5u", *(volatile uint16_t *)(uintptr_t)(pp + o + i));
            fprintf(f, "\n");
        }
    }
    {   // (the work object's bytes 0x4600 to 0x4a00: the pouch's numbers, the partners' entries at +0x4788)
        uint64_t g = *(volatile uint64_t *)(uintptr_t)0x7000f0c0f0ull;
        uint64_t w = g >= 0x7000000000ull && g < 0x7100000000ull ? *(volatile uint64_t *)(uintptr_t)g : 0;
        for (uint64_t o = 0x4600; w && heap_ptr(w, 0x4a00) && o < 0x4a00; o += 16) {
            fprintf(f, "work %05llx:", (unsigned long long)o);
            for (int i = 0; i < 16; i++) fprintf(f, " %02x", *(volatile uint8_t *)(uintptr_t)(w + o + i));
            fprintf(f, "\n");
        }
    }
    int maps = 0, total = 0;
    for (uint64_t off = 0; m && off <= 0x200; off += 8) {
        uint64_t map = m + off;
        uint64_t buckets = *(volatile uint64_t *)(uintptr_t)map, nb = *(volatile uint64_t *)(uintptr_t)(map + 8);
        uint64_t first = *(volatile uint64_t *)(uintptr_t)(map + 0x10), size = *(volatile uint64_t *)(uintptr_t)(map + 0x18);
        if (!heap_ptr(buckets, 8) || nb == 0 || nb > (1u << 20) || !heap_ptr(first, 0x30) || !size || size > (1u << 20))
            continue;
        Dump d = {f, off};
        total += walk(map, dump_fn, &d);
        maps++;
    }
    fclose(f);
    LOG("[flags] frame %llu: flag manager %llx, %d maps, %d entries -> %s\n", (unsigned long long)frame,
        (unsigned long long)m, maps, total, path);
}

// ------------------------------------------------------------------ many at once (the achievements, twice a second)
// Each map walked once: every node's name looked up among the wanted (sorted: bsearch), its value kept
typedef struct { const char *const *names; int n; int32_t *out; bool byte; } Many;
static int cmp_name(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }
static bool many_fn(const char *name, uint64_t node, void *ctx) {
    Many *m = ctx;
    const char *key = name;
    const char *const *hit = bsearch(&key, m->names, (size_t)m->n, sizeof *m->names, cmp_name);
    if (hit) {
        int i = (int)(hit - m->names);
        m->out[i] = m->byte ? *(volatile uint8_t *)(uintptr_t)(node + 0x28) != 0
                            : *(volatile int32_t *)(uintptr_t)(node + 0x28);
    }
    return false;
}
// names: sorted (strcmp); out[i]: the value (0 when the game has none of that name). False when the flags aren't there.
bool flags_read_gswf(const char *const *names, int n, int32_t *out) {
    uint64_t m = flags_mgr();
    memset(out, 0, sizeof *out * (size_t)n);
    if (!m) return false;
    Many mm = {names, n, out, true};
    walk(m + 0x38, many_fn, &mm);
    return true;
}
bool flags_read_gsw(const char *const *names, int n, int32_t *out) {
    uint64_t m = flags_mgr();
    memset(out, 0, sizeof *out * (size_t)n);
    if (!m) return false;
    Many mm = {names, n, out, false};
    walk(m + 0x08, many_fn, &mm);
    return true;
}

// ------------------------------------------------------------------ the work object and the pouch
// The game's work object ([GOT 0x7000f0c0f0]: the story's step at +0, the Game Over skip byte at +0x49ad) and the
// pouch ([main + 0x2525040]), 0 when not made yet (the title screen before a file)
static uint64_t work_obj(void) {
    uint64_t g = *(volatile uint64_t *)(uintptr_t)0x7000f0c0f0ull;
    if (g < 0x7000000000ull || g >= 0x7100000000ull) return 0;
    uint64_t w = *(volatile uint64_t *)(uintptr_t)g;
    return heap_ptr(w, 0x4a00) ? w : 0;
}
static uint64_t pouch_obj(void) {
    uint64_t p = *(volatile uint64_t *)(uintptr_t)(0x7000000000ull + 0x2525040);
    return heap_ptr(p, 0x6000) ? p : 0;
}
// A partner (the GameCube game's numbering: 1 Goombella, 2 Koops, 3 Bobbery, 4 Yoshi, 5 Flurrie, 6 Vivian, 7 Ms.
// Mowz) in the party - pouch::IsPartyAdded (0x7000653220: work + 0x4788 + id * 12, a byte) - and its rank
// (window::GetPartyRank, 0x7000698d90: + 0x4792 + id * 12, 0 Normal, 1 Super, 2 Ultra); -1 when not known
int flags_partner_joined(int id) {
    uint64_t w = work_obj();
    return w && id > 0 && id < 8 ? *(volatile uint8_t *)(uintptr_t)(w + 0x4788 + (uint64_t)id * 12) != 0 : -1;
}
int flags_partner_rank(int id) {
    uint64_t w = work_obj();
    return w && id > 0 && id < 8 ? *(volatile int16_t *)(uintptr_t)(w + 0x4792 + (uint64_t)id * 12) : -1;
}
int flags_shop_points(void) {  // (shop::GetShopPoint, 0x700067f040: work + 0x4762)
    uint64_t w = work_obj();
    return w ? *(volatile int16_t *)(uintptr_t)(w + 0x4762) : -1;
}
// The pouch's numbers (16 bits each; the Glitz Pit save, Chapter 3: HP +0x18 / max +0x1a, FP +0x1c / max +0x1e,
// coins +0x20, Star Power +0x22 / max +0x24, rank +0x30, level +0x32 (11 on its file), BP +0x3c, Star Points +0x3e,
// Star Pieces +0x42, Shine Sprites +0x44, the Power Bounce record +0x46); -1 when not known
int flags_pouch_u16(unsigned off) {
    uint64_t p = pouch_obj();
    return p && off < 0x100 ? *(volatile uint16_t *)(uintptr_t)(p + off) : -1;
}

// ------------------------------------------------------------------ the story's steps, in order
// The game's own list: romfs data/event/EventFlg.elf (an ELF object, zstd): a .data array of pointers to the steps'
// names, each a relocation into .rodata.str1.1 - index i is the i-th step (406, "STG0_00" to "STG9_END"; the
// GameCube game's story sequence numbers 0 to 405). Read once from the player's game files.
#include "../../third_party/zstd/zstd.h"
static char **g_steps;
static int g_nsteps = -1;
static void load_steps(void) {
    g_nsteps = 0;
    if (!g_romfs_dir) return;
    char path[1100];
    snprintf(path, sizeof path, "%s/data/event/EventFlg.elf.zst", g_romfs_dir);
    FILE *f = fopen(path, "rb");
    if (!f) { LOG("[achievements] %s not found: the story's steps aren't known\n", path); return; }
    fseek(f, 0, SEEK_END);
    long zn = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *z = malloc(zn > 0 ? (size_t)zn : 1), *d = NULL;
    size_t got = z ? fread(z, 1, (size_t)zn, f) : 0;
    fclose(f);
    unsigned long long n = got == (size_t)zn ? ZSTD_getFrameContentSize(z, got) : 0;
    if (n && n < (1u << 24) && (d = malloc((size_t)n)) && ZSTD_decompress(d, (size_t)n, z, got) != n) free(d), d = NULL;
    free(z);
    if (!d) { LOG("[achievements] %s couldn't be read\n", path); return; }
    // ELF64: the section headers, then .rela.data's entries (offset, info, addend) into .rodata.str1.1
    uint64_t shoff;
    uint16_t shentsize, shnum, shstrndx;
    memcpy(&shoff, d + 0x28, 8), memcpy(&shentsize, d + 0x3a, 2), memcpy(&shnum, d + 0x3c, 2), memcpy(&shstrndx, d + 0x3e, 2);
    uint64_t ro_off = 0, ro_size = 0, ra_off = 0, ra_size = 0, str_off = 0;
    if (shoff + (uint64_t)shnum * shentsize <= n && shstrndx < shnum) {
        memcpy(&str_off, d + shoff + (uint64_t)shstrndx * shentsize + 0x18, 8);
        for (int i = 0; i < shnum; i++) {
            const uint8_t *sh = d + shoff + (uint64_t)i * shentsize;
            uint32_t name;
            uint64_t off, size;
            memcpy(&name, sh, 4), memcpy(&off, sh + 0x18, 8), memcpy(&size, sh + 0x20, 8);
            const char *nm = str_off + name < n ? (const char *)d + str_off + name : "";
            if (!strcmp(nm, ".rodata.str1.1")) ro_off = off, ro_size = size;
            else if (!strcmp(nm, ".rela.data")) ra_off = off, ra_size = size;
        }
    }
    int count = (int)(ra_size / 24);
    if (!ro_size || !count || ra_off + ra_size > n || ro_off + ro_size > n) {
        LOG("[achievements] %s: not as expected\n", path);
        free(d);
        return;
    }
    g_steps = calloc((size_t)count, sizeof *g_steps);
    for (int i = 0; i < count; i++) {
        uint64_t r_off;
        int64_t add;
        memcpy(&r_off, d + ra_off + (uint64_t)i * 24, 8), memcpy(&add, d + ra_off + (uint64_t)i * 24 + 16, 8);
        int at = (int)(r_off / 8);
        if (at < count && add >= 0 && (uint64_t)add < ro_size) g_steps[at] = strdup((const char *)d + ro_off + add);
    }
    g_nsteps = count;
    free(d);
    LOG("[achievements] the story's steps: %d (%s to %s)\n", count, g_steps[0] ? g_steps[0] : "?",
        g_steps[count - 1] ? g_steps[count - 1] : "?");
}
// A step's place in the story (-1: not a step, or the list isn't known)
int flags_step_index(const char *name) {
    if (g_nsteps < 0) load_steps();
    for (int i = 0; i < g_nsteps; i++)
        if (g_steps[i] && !strcmp(g_steps[i], name)) return i;
    return -1;
}
// The story's step now, as its place (-1: none yet)
int flags_story_index(void) {
    char s[64];
    return flags_story_step(s, sizeof s) ? flags_step_index(s) : -1;
}

// ------------------------------------------------------------------ logs: counted, not named one by one
// Flags on whose names start with prefix and end with suffix (the badge log: "SysItem_ITEM_BADGE_" ... "_Collected";
// the recipe log: "GSWF_COOKED_" - gor_01_Cooking's cooking_flag sets GSWF_COOKED_<dish>); -1 when not known
typedef struct { const char *pre, *suf; int n; } Prefix;
static bool prefix_fn(const char *name, uint64_t node, void *ctx) {
    Prefix *p = ctx;
    size_t lp = strlen(p->pre), ls = strlen(p->suf), ln = strlen(name);
    if (ln >= lp + ls && !strncmp(name, p->pre, lp) && !strcmp(name + ln - ls, p->suf) &&
        *(volatile uint8_t *)(uintptr_t)(node + 0x28))
        p->n++;
    return false;
}
int flags_count_on(const char *prefix, const char *suffix) {
    uint64_t m = flags_mgr();
    if (!m) return -1;
    Prefix p = {prefix, suffix ? suffix : "", 0};
    walk(m + 0x38, prefix_fn, &p);
    return p.n;
}
// The Tattle log: a bit per entry of the game's list (romfs data/battle/data_Monosiri.elf) in the object the pointer
// at main + 0xece680 points to (a static of main's, 0x7002555578 in v1.0.1), from +0x1cfc (the check at 0x7000790e70:
// that bit, or a GSWF_BTL_MONOSIRI_<kind> flag); how many are on among the first 256 (-1: not known)
static bool main_ptr(uint64_t p, uint64_t n) { return p >= 0x7000000000ull && p + n <= 0x7003000000ull; }
int flags_tattles(void) {
    uint64_t o = *(volatile uint64_t *)(uintptr_t)(0x7000000000ull + 0xece680);
    if (!main_ptr(o, 0x1cfc + 32) && !heap_ptr(o, 0x1cfc + 32)) return -1;
    int n = 0;
    for (int i = 0; i < 8; i++) n += __builtin_popcount(*(volatile uint32_t *)(uintptr_t)(o + 0x1cfc + i * 4));
    return n;
}

// ------------------------------------------------------------------ the battle's units
// [main + 0xece680] (a static of main's) + 0x38 + i * 8, 64 of them (btl::unit::GetHP 0x700072afa0 and
// GetUnitKindBase 0x7000728910 read them so): the kind's name (UNITKIND_ENEMY_*, UNITKIND_MARIO, UNITKIND_PARTY_*) a
// std::string at +0x18, the HP an s32 at +0x46c (KillUnit, 0x700065cb30, sets it to 0). Empty slots: ptr 0.
#include "gameflags_battle.h"
int flags_battle_units(BattleUnit *out) {
    uint64_t b = *(volatile uint64_t *)(uintptr_t)(0x7000000000ull + 0xece680);
    if (!main_ptr(b, 0x38 + 64 * 8) && !heap_ptr(b, 0x38 + 64 * 8)) return -1;
    int n = 0;
    for (int i = 0; i < 64; i++) {
        uint64_t u = *(volatile uint64_t *)(uintptr_t)(b + 0x38 + (uint64_t)i * 8);
        out[i].ptr = 0;
        if (!(heap_ptr(u, 0x470) || main_ptr(u, 0x470)) || !std_string(u + 0x18, out[i].kind, sizeof out[i].kind)) continue;
        out[i].ptr = u;
        out[i].hp = *(volatile int32_t *)(uintptr_t)(u + 0x46c);
        out[i].allergic = *(volatile int32_t *)(uintptr_t)(u + 0x4d4);
        out[i].atk_turns = *(volatile int32_t *)(uintptr_t)(u + 0x4c0), out[i].atk = *(volatile int32_t *)(uintptr_t)(u + 0x4c4);
        out[i].def_turns = *(volatile int32_t *)(uintptr_t)(u + 0x4c8), out[i].def = *(volatile int32_t *)(uintptr_t)(u + 0x4cc);
        out[i].fast = *(volatile int32_t *)(uintptr_t)(u + 0x4e8);
        n++;
    }
    return n;
}
int flags_battle_count(void) {  // (the units there now; 0 outside a battle)
    static BattleUnit u[64];
    int n = flags_battle_units(u);
    return n > 0 ? n : 0;
}
int flags_battle_turn(void) {  // the battle's turn (GetTurn, 0x700065d4b0: an s32 at battle + 4); -1 not known
    uint64_t b = *(volatile uint64_t *)(uintptr_t)(0x7000000000ull + 0xece680);
    if (!main_ptr(b, 8) && !heap_ptr(b, 8)) return -1;
    return *(volatile int32_t *)(uintptr_t)(b + 4);
}
// Badges worn: pouch's EquipCheckBadge (0x7000656070) counts the item ids equal to id among 200 std::strings at
// work + 0x23f0, 0x18 apart ("ITEM_BADGE_2BAI_DAMAGE"); -1 when not known
int flags_badge_worn(const char *id) {
    uint64_t w = work_obj();
    if (!w || !heap_ptr(w, 0x23f0 + 200 * 0x18)) return -1;
    int n = 0;
    char s[64];
    for (int i = 0; i < 200; i++)
        if (std_string(w + 0x23f0 + (uint64_t)i * 0x18, s, sizeof s) && !strcmp(s, id)) n++;
    return n;
}
// The Pianta Parlor's scoreboards (gor_03's cabinet; yuu.bin SetYuu0nRankingData -> yuu_0n setRanking, 0x7000a24ef0
// and its copies): per game the top 5 results, best first, 0x28 apart - rank s32, record float, pianta coins s32,
// the date - at work + 0x54f0 (Plane, yuu_00), + 0x55c0 (Boat, yuu_01), + 0x5690 (Tube, yuu_02), + 0x5760 (Paper,
// yuu_03). The best record and the most coins of a game's table (false: none or not known).
bool flags_minigame_best(unsigned table, float *record, int *coins) {
    uint64_t w = work_obj();
    if (!w || !heap_ptr(w, table + 5 * 0x28)) return false;
    bool any = false;
    *record = 0, *coins = 0;
    for (int i = 0; i < 5; i++) {
        uint64_t e = w + table + (uint64_t)i * 0x28;
        float r = *(volatile float *)(uintptr_t)(e + 4);
        int m = *(volatile int32_t *)(uintptr_t)(e + 8);
        if (r > *record) *record = r;
        if (m > *coins) *coins = m;
        any = any || r > 0;
    }
    return any;
}
// The Paper Game's best placement (its race's rank - yuu_03 alone has getNowRanking): the lowest rank above 0 among its
// table's filled entries (0: none)
int flags_paper_best_rank(void) {
    uint64_t w = work_obj();
    if (!w || !heap_ptr(w, 0x5760 + 5 * 0x28)) return 0;
    int best = 0;
    for (int i = 0; i < 5; i++) {
        uint64_t e = w + 0x5760 + (uint64_t)i * 0x28;
        int r = *(volatile int32_t *)(uintptr_t)e;
        float rec = *(volatile float *)(uintptr_t)(e + 4);
        if (rec > 0 && r > 0 && (!best || r < best)) best = r;
    }
    return best;
}
