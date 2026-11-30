"""Hand-written replacements for single guest instructions, keyed by guest address (gen.py applies them while lifting).

Paper Mario: The Thousand-Year Door v1.0.1 (main at 0x7000000000, build id 0EFFE4AF1DEC3A79).

Each entry maps an address to a function (gen, address) -> C statement that runs in place of that instruction. Any
change here changes GAMELIB_ID (Makefile): every player's game code is rebuilt after updating.
"""

PATCHES = {}

# The game's allocator (nninitStartup -> 0x70003136b8: nn::mem::StandardAllocator::Initialize(nullptr, size), on the
# SDK's virtual address memory) reserves 62 GB of address space (`mov x2, #0xf80000000`) in the alias region (64 GB on
# a 39-bit console) and backs pages as it uses them. runtime/hle/game.c rt_vamm_reserve gives it 4 GB: more than the
# console's memory, and small enough for the renderer's window onto the game's memory pools.
PATCHES[0x70003136e8] = lambda gen, a: '{ extern uint64_t rt_vamm_reserve(uint64_t); c->x[2] = rt_vamm_reserve(0xf80000000ull); }'

# The game's allocator (0x7000313828), its block from nn::mem::StandardAllocator::Allocate in x0: `mov x20, x0`, then
# runtime/hle/game.c rt_game_alloc_done logs a request that failed (LARECOMP_LOG_ALLOC=<MB>: large ones too).
PATCHES[0x7000313868] = lambda gen, a: '{ c->x[20] = c->x[0]; extern void rt_game_alloc_done(Cpu *); rt_game_alloc_done(c); }'

# The 3D camera's projection (0x700023c304, called from 18 places): its aspect ratio, read from the camera at +0x20
# (`ldr s2, [x19, #0x20]`; set to 16:9 when a room's camera is made, 0x70002f27dc) goes through runtime/hle/game.c
# rt_cam_aspect - wider in an ultrawide window.
PATCHES[0x700023c484] = lambda gen, a: ('{ uint64_t ea = c->x[19] + 0x20ull; extern uint32_t rt_cam_aspect(uint64_t, uint32_t); '
                                        'c->v[2] = rt_cam_aspect(c->x[19], LD32(ea)); }')

# The game's world-to-screen projection (0x70002403bc: a camera, a point; the point on the screen as -1..1, through the
# camera's view and projection), its result stored (`str q2, [x1]`): runtime/hle/game.c rt_proj_out puts x in the
# middle 16:9's terms for the UI that places things over characters - prompts, speech bubbles - when the camera is
# widened (the UI is boxed into the middle 16:9, exec.c ui_boxed).
PATCHES[0x70002404dc] = lambda gen, a: (gen.lift(a).code + ' { extern void rt_proj_out(uint64_t, uint64_t, uint64_t); '
                                        'rt_proj_out(c->x[0], c->x[30], c->x[1]); }')
# Another of the game's world-to-screen projections (0x700024061c: the same, clipped at the camera's near plane), the
# one speech bubbles point their tails with: its camera kept at its start (`ldr q17, [x2]`; one of its two ends
# overwrites x0), its result through rt_proj_out at both ends (`str q2, [x1]`, `str q3, [x1]`).
from lifter import emit_asm_batch as _emit_asm_batch
PATCHES[0x700024061c] = lambda gen, a: ('{ extern void rt_proj_enter(uint64_t); rt_proj_enter(c->x[0]); } '
                                        + (_emit_asm_batch([gen.lift(a).asm]) if gen.lift(a).kind == 'asm' else gen.lift(a).code))
for _a in (0x700024085c, 0x70002408e4):
    PATCHES[_a] = lambda gen, a: (gen.lift(a).code + ' { extern void rt_proj_out_entered(uint64_t, uint64_t); '
                                  'rt_proj_out_entered(c->x[30], c->x[1]); }')

