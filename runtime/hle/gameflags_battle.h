// The battle's units, as gameflags.c reads them (a slot's ptr is 0 when it's empty)
#pragma once
#include <stdint.h>
// (statuses as the unit's status getter 0x700071aef0 reads them - its kinds are the STATUS_* constants, 0 Allergic,
// 12/13 Attack Up/Down, 14/15 Defense Up/Down, 19 Fast: turns and power, s32s at +0x48c to +0x500)
typedef struct {
    uint64_t ptr;
    char kind[48];
    int32_t hp;
    int32_t allergic, atk_turns, atk, def_turns, def, fast;  // (+0x4d4, +0x4c0, +0x4c4, +0x4c8, +0x4cc, +0x4e8)
} BattleUnit;
int flags_battle_units(BattleUnit out[64]);  // how many there are (-1: no battle state to read)
int flags_battle_turn(void);                 // the battle's turn (-1: not known)
