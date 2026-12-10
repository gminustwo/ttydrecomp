// Achievements (runtime/achievements.h): each one is a moment in play - a chapter's boss beaten, a partner joining, the
// boots or a hammer found, a curse, a level or a count reached - seen as it happens: twice a second the game's own
// state is read, and an achievement is earned when what it asks becomes true. What a file already holds when it's
// loaded isn't earned again: from the title screen into a file (a load, a new game) the next look is the new starting
// point, as RetroAchievements counts them. Cheats don't stop them: they're the player's own. Off by default
// (g_settings.achievements, the Achievements tab): nothing is read or earned until the player turns them on, and
// turning them on in play starts counting from that moment, as a load does.
//
// All read from the game's own data as it runs, nothing changed (runtime/hle/gameflags.c):
// - the story's step (the scripts' GswEvent: "STG3_32"), placed in the game's own list of steps; which script sets
//   which step tells what each one is (gonbaba_win sets STG1_16 then STG1_17: Hooktail beaten, the Diamond Star)
// - the partners in the party and their ranks, Mario's level, the Power Bounce record
// - flags by name: SysItem_<item>_Collected (an item ever had: the boots, the hammers), GSW_ITEM_STARPIECE_NUM (the
//   Star Pieces found), GSW_EVENT_KINOPIO_HOUSE_COUNT (nights at an inn)
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../achievements.h"
#include "../completion.h"
#include "../hle.h"
#include "../paths.h"
#include "../retroach.h"
#include "../settings.h"

// (runtime/hle/gameflags.c)
int flags_step_index(const char *name);
int flags_story_index(void);
int flags_partner_joined(int id);
int flags_partner_rank(int id);
int flags_pouch_u16(unsigned off);
bool flags_read_gswf(const char *const *names, int n, int32_t *out);
bool flags_read_gsw(const char *const *names, int n, int32_t *out);
const char *game_level_name(void);

// ------------------------------------------------------------------ the list
enum Kind {
    K_STEP,       // the story reaches step s
    K_PARTNER,    // partner n joins
    K_ITEM,       // item s is had (its SysItem_<s>_Collected flag)
    K_LEVEL,      // Mario reaches level n
    K_RANK_ALL,   // every partner at rank n or above (1 Super, 2 Ultra)
    K_GSW,        // the number s reaches n
    K_POUCH,      // the pouch's number at offset n2 reaches n
};
typedef struct {
    AchInfo info;
    int kind;
    const char *s;
    int n, n2;
} Ach;
#define A(id, title, desc, group, badge, kind, s, n, n2) {{id, title, desc, ACH_##group, ACH_BADGE_##badge}, kind, s, n, n2}

enum { P_GOOMBELLA = 1, P_KOOPS, P_BOBBERY, P_YOSHI, P_FLURRIE, P_VIVIAN, P_MOWZ };

static const Ach k_ach[] = {
    // The story: each chapter's boss and Crystal Star, and the turns in between (the steps the scripts set there)
    A("blooper", "Calamari Calamity", "Defeat the Blooper in the Rogueport Sewers.", STORY, BOSS, K_STEP, "STG0_19", 0, 0),
    A("hooktail", "Dragon in the Castle", "Defeat Hooktail and take the Diamond Star.", STORY, STAR, K_STEP, "STG1_17", 0, 0),
    A("magnus", "Big Tree, Bigger Robot", "Defeat Magnus von Grapple in the Great Tree and take the Emerald Star.",
      STORY, STAR, K_STEP, "STG2_25", 0, 0),
    A("grubba", "Title Shot", "Defeat Macho Grubba at the Glitz Pit and take the Gold Star.", STORY, STAR, K_STEP,
      "STG3_32", 0, 0),
    A("doopliss_first", "Who's That?", "Beat the mysterious stranger in Creepy Steeple the first time.", STORY, BOSS,
      K_STEP, "STG4_10_02", 0, 0),
    A("doopliss", "Name Reclaimed", "Defeat Doopliss in Creepy Steeple, take back your name and the Ruby Star.", STORY,
      STAR, K_STEP, "STG4_15_03", 0, 0),
    A("crump_keelhaul", "Repel Boarders", "Drive Lord Crump and his X-Nauts off Keelhaul Key.", STORY, BOSS, K_STEP,
      "STG5_43", 0, 0),
    A("smorg", "Last Stop", "Defeat the Smorg on top of the Excess Express.", STORY, BOSS, K_STEP, "STG6_48", 0, 0),
    A("garnet", "Garnet in Hand", "Take the Garnet Star in Poshley Heights.", STORY, STAR, K_STEP, "STG6_54", 0, 0),
    A("fahr_cannon", "Fire the Cannon", "Get the mayor of Fahr Outpost to fire the town's cannon.", STORY, BOSS, K_STEP,
      "STG7_04", 0, 0),
    A("magnus2", "Version Two", "Defeat Magnus von Grapple 2.0 at the X-Naut Fortress and take the Crystal Star.",
      STORY, STAR, K_STEP, "STG7_20", 0, 0),
    A("gloomtail", "The Other Dragon", "Defeat Gloomtail in the Palace of Shadow.", STORY, BOSS, K_STEP, "STG8_04", 0, 0),
    A("sirens", "Encore", "Defeat the Shadow Sirens in the Palace of Shadow.", STORY, BOSS, K_STEP, "STG8_07", 0, 0),
    A("bowser_kammy", "Koopa Troubles", "Defeat Bowser and Kammy in the Palace of Shadow.", STORY, BOSS, K_STEP,
      "STG8_15", 0, 0),
    A("ending", "Happily Ever After", "Finish the last chapter and see the story to its end.", STORY, STAR, K_STEP,
      "STG9_01", 0, 0),
    // The partners
    A("goombella", "Student of Ruins", "Goombella joins the party in Rogueport.", PARTNERS, PARTNER, K_PARTNER, NULL,
      P_GOOMBELLA, 0),
    A("koops", "Coming Out of His Shell", "Koops joins the party in Petalburg.", PARTNERS, PARTNER, K_PARTNER, NULL,
      P_KOOPS, 0),
    A("flurrie", "Grand Entrance", "Madame Flurrie joins the party in Boggly Woods.", PARTNERS, PARTNER, K_PARTNER,
      NULL, P_FLURRIE, 0),
    A("yoshi", "Hatched", "The Yoshi kid joins the party at the Glitz Pit.", PARTNERS, PARTNER, K_PARTNER, NULL,
      P_YOSHI, 0),
    A("vivian", "Out of the Shadows", "Vivian joins the party in Twilight Town.", PARTNERS, PARTNER, K_PARTNER, NULL,
      P_VIVIAN, 0),
    A("bobbery", "Back at Sea", "Admiral Bobbery joins the party.", PARTNERS, PARTNER, K_PARTNER, NULL, P_BOBBERY, 0),
    A("rank_super", "All Super", "Raise every partner to Super Rank.", PARTNERS, PARTNER, K_RANK_ALL, NULL, 1, 0),
    A("rank_ultra", "All Ultra", "Raise every partner to Ultra Rank.", PARTNERS, PARTNER, K_RANK_ALL, NULL, 2, 0),
    // Boots, hammers and the black chests' curses
    A("super_boots", "Higher Ground", "Find the Super Boots.", UPGRADES, BOOTS, K_ITEM, "ITEM_KEY_BOOTS_LV2", 0, 0),
    A("super_hammer", "Spin to Win", "Find the Super Hammer.", UPGRADES, HAMMER, K_ITEM, "ITEM_KEY_KAITEN_HAMMER", 0, 0),
    A("ultra_boots", "Spring in the Step", "Find the Ultra Boots.", UPGRADES, BOOTS, K_ITEM, "ITEM_KEY_BELLOWS", 0, 0),
    A("ultra_hammer", "Heavy Hitter", "Find the Ultra Hammer.", UPGRADES, HAMMER, K_ITEM, "ITEM_KEY_HAMMER_LV3", 0, 0),
    A("curse_plane", "Folded", "Take the plane curse from the black chest in the Rogueport Sewers.", UPGRADES, CURSE,
      K_STEP, "STG0_12_02", 0, 0),
    A("curse_paper", "Paper Thin", "Take the paper curse from the black chest in Hooktail Castle.", UPGRADES, CURSE,
      K_STEP, "STG1_13_01_01", 0, 0),
    A("curse_tube", "Rolled Up", "Take the tube curse from the black chest in Twilight Town.", UPGRADES, CURSE, K_STEP,
      "STG4_04_01", 0, 0),
    A("curse_boat", "Paper Sailor", "Take the boat curse from the black chest in Pirate's Grotto.", UPGRADES, CURSE,
      K_STEP, "STG5_21_01", 0, 0),
    // Mario's growth and a few counts
    A("level_10", "B-List", "Reach level 10.", GROWTH, LEVEL, K_LEVEL, NULL, 10, 0),
    A("level_20", "A-List", "Reach level 20.", GROWTH, LEVEL, K_LEVEL, NULL, 20, 0),
    A("level_30", "Superstar", "Reach level 30.", GROWTH, LEVEL, K_LEVEL, NULL, 30, 0),
    A("star_pieces", "Every Last Piece", "Find all 100 Star Pieces.", GROWTH, PIECE, K_GSW, "GSW_ITEM_STARPIECE_NUM", 100,
      0),
    A("inn_50", "Frequent Guest", "Spend 50 nights at inns.", GROWTH, INN, K_GSW, "GSW_EVENT_KINOPIO_HOUSE_COUNT", 50, 0),
    A("power_bounce_15", "Bounce House", "Land 15 Power Bounce jumps in a row.", GROWTH, JUMP, K_POUCH, NULL, 15, 0x46),
};
#define N_ACH ((int)(sizeof k_ach / sizeof *k_ach))

static const char *const k_groups[ACH_GROUPS] = {"Story", "Partners", "Boots, hammers and curses", "Mario"};

// ------------------------------------------------------------------ earned: achievements.txt
// One line per achievement earned: its id and when (Unix time). Read once; each new one appended.
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t g_earned[N_ACH];
static bool g_loaded, g_file_bad;
static int g_popup[16], g_npopup;  // earned, waiting for the popup

static void file_path(char *out, size_t n) {
    const char *e = getenv("LARECOMP_ACHIEVEMENTS_FILE");  // (tests)
    if (e && *e) snprintf(out, n, "%s", e);
    else snprintf(out, n, "%s/achievements.txt", rt_data_root());
}

static void load_locked(void) {
    if (g_loaded) return;
    g_loaded = true;
    char path[1100], line[256], id[64];
    file_path(path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;  // (none yet)
    while (fgets(line, sizeof line, f)) {
        long long when;
        if (sscanf(line, "%63s %lld", id, &when) != 2 || when <= 0) continue;
        for (int i = 0; i < N_ACH; i++)
            if (!strcmp(id, k_ach[i].info.id) && !g_earned[i]) g_earned[i] = when;
    }
    if (ferror(f)) g_file_bad = true;
    fclose(f);
}

static void award(int i, const char *why) {
    pthread_mutex_lock(&g_lock);
    load_locked();
    if (g_earned[i]) { pthread_mutex_unlock(&g_lock); return; }
    int64_t now = (int64_t)time(NULL);
    g_earned[i] = now;
    char path[1100];
    file_path(path, sizeof path);
    FILE *f = fopen(path, "ab");
    bool ok = f && fprintf(f, "%s %lld\n", k_ach[i].info.id, (long long)now) > 0;
    if (f && fclose(f)) ok = false;
    if (!ok) g_file_bad = true;
    if (g_settings.ach_popups && g_npopup < (int)(sizeof g_popup / sizeof *g_popup)) g_popup[g_npopup++] = i;
    pthread_mutex_unlock(&g_lock);
    LOG("[achievements] earned \"%s\" (%s)%s\n", k_ach[i].info.title, why, ok ? "" : " - achievements.txt not written");
    ra_earned();  // (logged in to RetroAchievements: sent to the account, runtime/retroach.c)
}

// ------------------------------------------------------------------ the look, twice a second
// The flags the list asks about, by name (sorted, for gameflags.c's one walk), and the steps' places
static const char *g_gswf[N_ACH], *g_gsw[N_ACH];
static char g_item_flag[N_ACH][80];
static int g_ngswf, g_ngsw, g_step_at[N_ACH];
static bool g_prepared;
static int cmp_str(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }
static void prepare(void) {
    g_prepared = true;
    for (int i = 0; i < N_ACH; i++) {
        const Ach *a = &k_ach[i];
        g_step_at[i] = a->kind == K_STEP ? flags_step_index(a->s) : -1;
        if (a->kind == K_STEP && g_step_at[i] < 0) LOG("[achievements] \"%s\": no step %s in the game's list\n", a->info.title, a->s);
        if (a->kind == K_ITEM) {
            snprintf(g_item_flag[i], sizeof g_item_flag[i], "SysItem_%s_Collected", a->s);
            g_gswf[g_ngswf++] = g_item_flag[i];
        }
        if (a->kind == K_GSW) g_gsw[g_ngsw++] = a->s;
    }
    qsort(g_gswf, (size_t)g_ngswf, sizeof *g_gswf, cmp_str);
    qsort(g_gsw, (size_t)g_ngsw, sizeof *g_gsw, cmp_str);
}
static int find_name(const char *const *list, int n, const char *name) {
    const char *const *hit = bsearch(&name, list, (size_t)n, sizeof *list, cmp_str);
    return hit ? (int)(hit - list) : -1;
}

// One look: each achievement's count (have) and whether it's met; false when the game isn't in a file yet
typedef struct {
    bool ok;
    int step, level, ranks_at[3];  // ranks_at[r]: partners at rank r or above
    int32_t gswf[N_ACH], gsw[N_ACH];
} Look;
static bool look(Look *l) {
    memset(l, 0, sizeof *l);
    const char *map = game_level_name();
    if (!strcmp(map, "-") || !strncmp(map, "dmo", 3)) return false;  // (the title screen: no file yet)
    l->step = flags_story_index();
    l->level = flags_pouch_u16(0x32);
    if (l->step < 0 || l->level < 0) return false;
    for (int r = 0; r < 3; r++)
        for (int id = 1; id < 8; id++) l->ranks_at[r] += flags_partner_joined(id) > 0 && flags_partner_rank(id) >= r;
    if (!flags_read_gswf(g_gswf, g_ngswf, l->gswf) || !flags_read_gsw(g_gsw, g_ngsw, l->gsw)) return false;
    l->ok = true;
    return true;
}
static int count_of(const Look *l, int i, int *need) {
    const Ach *a = &k_ach[i];
    *need = 1;
    switch (a->kind) {
    case K_STEP: return g_step_at[i] >= 0 && l->step >= g_step_at[i];
    case K_PARTNER: return flags_partner_joined(a->n) > 0;
    case K_ITEM: { int k = find_name(g_gswf, g_ngswf, g_item_flag[i]); return k >= 0 && l->gswf[k]; }
    case K_LEVEL: *need = a->n; return l->level;
    case K_RANK_ALL: *need = 7; return l->ranks_at[a->n < 3 ? a->n : 2];
    case K_GSW: { int k = find_name(g_gsw, g_ngsw, a->s); *need = a->n; return k >= 0 ? l->gsw[k] : 0; }
    case K_POUCH: { int v = flags_pouch_u16((unsigned)a->n2); *need = a->n; return v > 0 ? v : 0; }
    }
    return 0;
}

static bool g_met[N_ACH];        // what each asked at the last look (the starting point after a load)
static bool g_base_ok;           // g_met holds a look from this file
static char g_last_map[32] = "-";
static bool g_was_on;
static struct { bool ok; int have[N_ACH], need[N_ACH]; } g_shown;  // (the tab's counts: the latest look)

void achievements_ttyd_frame(void) {
    static unsigned frame;
    if (++frame % 15) return;  // (twice a second at 30 FPS)
    if (!g_prepared) prepare();
    // from the title screen into a file (a load, a new game, back to the title): a new starting point
    const char *map = game_level_name();
    bool title = !strcmp(map, "-") || !strncmp(map, "dmo", 3), was_title = !strcmp(g_last_map, "-") ||
                 !strncmp(g_last_map, "dmo", 3);
    if (title != was_title) g_base_ok = false;
    snprintf(g_last_map, sizeof g_last_map, "%s", map);
    if (!g_settings.achievements) { g_was_on = false, g_base_ok = false; return; }
    if (!g_was_on) g_was_on = true, g_base_ok = false;  // (turned on: from now on)
    Look l;
    if (!look(&l)) return;
    bool met[N_ACH];
    pthread_mutex_lock(&g_lock);
    g_shown.ok = true;
    for (int i = 0; i < N_ACH; i++) {
        int need, have = count_of(&l, i, &need);
        met[i] = have >= need;
        g_shown.have[i] = have, g_shown.need[i] = need;
    }
    pthread_mutex_unlock(&g_lock);
    if (!g_base_ok) {
        memcpy(g_met, met, sizeof met);
        g_base_ok = true;
        int already = 0;
        char ids[1024] = "";
        size_t at = 0;
        for (int i = 0; i < N_ACH; i++)
            if (met[i]) {
                already++;
                int w = snprintf(ids + at, sizeof ids - at, "%s%s", at ? " " : "", k_ach[i].info.id);
                if (w > 0 && at + (size_t)w < sizeof ids) at += (size_t)w;
            }
        LOG("[achievements] counting from here (area %s, step %d, level %d): %d of %d already met by this file%s%s\n",
            map, l.step, l.level, already, N_ACH, already ? ": " : "", ids);
        const char *t = getenv("LARECOMP_ACH_TEST_FORGET");  // (test) that one as if not met yet: earned next look
        for (int i = 0; t && i < N_ACH; i++)
            if (!strcmp(t, k_ach[i].info.id)) g_met[i] = false;
        return;
    }
    for (int i = 0; i < N_ACH; i++) {
        if (met[i] && !g_met[i]) {
            char why[96];
            snprintf(why, sizeof why, "area %s, step %d", map, l.step);
            award(i, why);
        }
        g_met[i] = met[i];
    }
}

RT_ON_RESET(achievements_reset) {
    g_base_ok = false;
    snprintf(g_last_map, sizeof g_last_map, "-");
}

// (Metroid Prime's hooks: nothing here)
void achievements_frame(uint64_t gs, uint64_t ps, uint64_t sm) { (void)gs, (void)ps, (void)sm; }
void achievements_room(const uint8_t id[16], const char *name) { (void)id, (void)name; }
void achievements_save_read(void) {}

// ------------------------------------------------------------------ for the UI
int ach_count(void) { return N_ACH; }
const AchInfo *ach_info(int i) { return i >= 0 && i < N_ACH ? &k_ach[i].info : NULL; }
const char *ach_group_name(int g) { return g >= 0 && g < ACH_GROUPS ? k_groups[g] : ""; }

int64_t ach_earned(int i) {
    if (i < 0 || i >= N_ACH) return 0;
    pthread_mutex_lock(&g_lock);
    load_locked();
    int64_t t = g_earned[i];
    pthread_mutex_unlock(&g_lock);
    return t;
}

bool ach_file_error(void) {
    pthread_mutex_lock(&g_lock);
    load_locked();
    bool bad = g_file_bad;
    pthread_mutex_unlock(&g_lock);
    return bad;
}

bool ach_progress(int i, int *have, int *need, bool *percent) {
    if (i < 0 || i >= N_ACH) return false;
    int k = k_ach[i].kind;
    if (k != K_LEVEL && k != K_RANK_ALL && k != K_GSW && k != K_POUCH) return false;
    *percent = false;
    pthread_mutex_lock(&g_lock);
    bool ok = g_shown.ok;
    *have = g_shown.have[i], *need = g_shown.need[i];
    pthread_mutex_unlock(&g_lock);
    if (ok && *have > *need) *have = *need;
    return ok;
}

int ach_next_popup(void) {
    pthread_mutex_lock(&g_lock);
    int i = -1;
    if (g_npopup) {
        i = g_popup[0];
        memmove(g_popup, g_popup + 1, sizeof *g_popup * --g_npopup);
    }
    pthread_mutex_unlock(&g_lock);
    return i;
}

// ------------------------------------------------------------------ completion (Metroid Prime's: none here)
bool completion_get(Completion *out) { (void)out; return false; }
const char *completion_area_name(int a) { (void)a; return ""; }
int completion_upgrade_count(void) { return 0; }
const char *completion_upgrade_name(int i) { (void)i; return ""; }
const char *completion_artifact_name(int i) { (void)i; return ""; }
