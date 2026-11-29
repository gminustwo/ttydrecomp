"""Hand-written replacements for single guest instructions, keyed by guest address (gen.py applies them while lifting).

Paper Mario: The Thousand-Year Door v1.0.1 (main at 0x7000000000, build id 0EFFE4AF1DEC3A79).

Each entry maps an address to a function (gen, address) -> C statement that runs in place of that instruction. Any
change here changes GAMELIB_ID (Makefile): every player's game code is rebuilt after updating.
"""

PATCHES = {}

# The game's allocator (nninitStartup -> 0x70003136b8: nn::mem::StandardAllocator::Initialize(nullptr, size), on the
# SDK's virtual address memory) reserves 62 GB of address space (`mov x2, #0xf80000000`) in the alias region (64 GB on
# a 39-bit console) and backs pages as it uses them. The guest's window has room for less (runtime/rt.h ALIAS_SIZE):
# runtime/hle/game.c rt_vamm_reserve gives it what fits - far more than the console's 4 GB of memory.
PATCHES[0x70003136e8] = lambda gen, a: '{ extern uint64_t rt_vamm_reserve(uint64_t); c->x[2] = rt_vamm_reserve(0xf80000000ull); }'

# The game's allocator (0x7000313828), its block from nn::mem::StandardAllocator::Allocate in x0: `mov x20, x0`, then
# runtime/hle/game.c rt_game_alloc_done logs a request that failed (LARECOMP_LOG_ALLOC=<MB>: large ones too).
PATCHES[0x7000313868] = lambda gen, a: '{ c->x[20] = c->x[0]; extern void rt_game_alloc_done(Cpu *); rt_game_alloc_done(c); }'
