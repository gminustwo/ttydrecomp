// The battle's units, as gameflags.c reads them (a slot's ptr is 0 when it's empty)
#pragma once
#include <stdint.h>
typedef struct { uint64_t ptr; char kind[48]; int32_t hp; } BattleUnit;
int flags_battle_units(BattleUnit out[64]);  // how many there are (-1: no battle state to read)
int flags_battle_turn(void);                 // the battle's turn (-1: not known)
