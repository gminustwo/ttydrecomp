// Achievements: Paper Mario: The Thousand-Year Door's milestones - its chapters and bosses, the partners, the boots
// and hammers, the curses, Mario's levels and a few counts (the milestones of RetroAchievements' set for the GameCube
// game, by LogicalFallacy and Pie345; names and words our own) - earned as they happen in play
// (runtime/hle/achievements.c) and kept in achievements.txt in the data folder, apart from the game's saves. The F1
// menu's Achievements tab and the popup when one is earned: runtime/ui/achievements_ui.mm. Sent to the player's
// RetroAchievements account when logged in: runtime/retroach.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { ACH_STORY, ACH_PARTNERS, ACH_UPGRADES, ACH_GROWTH, ACH_SIDE, ACH_BATTLE, ACH_GROUPS };
// (the picture on each: runtime/ui/achievements_ui.mm draws them)
enum { ACH_BADGE_BOSS, ACH_BADGE_STAR, ACH_BADGE_PARTNER, ACH_BADGE_BOOTS, ACH_BADGE_HAMMER, ACH_BADGE_CURSE,
       ACH_BADGE_LEVEL, ACH_BADGE_PIECE, ACH_BADGE_INN, ACH_BADGE_JUMP, ACH_BADGE_COIN, ACH_BADGE_NOTE,
       ACH_BADGE_BADGE };

typedef struct {
    const char *id;     // kept in achievements.txt: never changed once released
    const char *title, *desc;
    int group, badge;
} AchInfo;

int ach_count(void);
const AchInfo *ach_info(int i);
const char *ach_group_name(int group);
// when it was earned (Unix time), or 0
int64_t ach_earned(int i);
// how far along a counted one is (a level, Star Pieces, nights at an inn, partners at a rank), from the latest play:
// false when it has no count or none is known yet (nothing played since the start). percent: have is a percentage
bool ach_progress(int i, int *have, int *need, bool *percent);
// achievements.txt couldn't be read or written (the tab says so)
bool ach_file_error(void);
// the next one earned since the last call, for the popup (-1: none)
int ach_next_popup(void);

// From the game (runtime/hle/game.c game_pace_present, the game's thread): each presented frame
void achievements_ttyd_frame(void);

// (Metroid Prime's hooks, which TTYD's code still calls - runtime/hle/playlog.c, runtime/services/fs.c: nothing here)
void achievements_frame(uint64_t game_state, uint64_t player_state, uint64_t state_manager);
void achievements_room(const uint8_t id[16], const char *name);
void achievements_save_read(void);

#ifdef __cplusplus
}
#endif
