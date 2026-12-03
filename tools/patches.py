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


def _own(gen, a):  # (the instruction's own code, as gen.py would emit it)
    li = gen.lift(a)
    return _emit_asm_batch([li.asm]) if li.kind == 'asm' else li.code


# The game's 2D projections (0x700023bf8c: an orthographic camera's matrix from its bounds - left at +8, right at +0xc,
# bottom +0x10, top +0x14 of the projection's parameters; Origami King's 0x7000266240, the same code): the UI's
# ("camera2d" in the field, "btlCamera2d" in battles: -960..960 by -540..540, the 1920x1080 screen) go through
# runtime/hle/game.c rt_ortho_x - as wide as the window when it's wider than 16:9 (Video tab "Aspect ratio":
# Unlocked), so the 2D is drawn in the window's shape, not stretched, and not boxed into its 16:9 middle (exec.c
# ui_boxed). Each load of left or right: the first two with their base register's write-back (`ldr s0, [x20, #8]!`,
# `ldr s1, [x21, #0xc]!`), then the reloads (`ldr s0, [x20]` / `ldr s1, [x21]`, and `ldr s2, [x20]` / `ldr s3, [x21]`
# for the planes at its end). Each entry: (float register, base register, write-back, offset of the bound).
# (OrigamiRecomp's approach, 2026-12-02.)
ORTHO_X_LOADS = {
    0x700023bfc0: (0, 20, 8, 8),
    0x700023bfc8: (1, 21, 0xc, 0xc),
    0x700023c05c: (0, 20, 0, 8),
    0x700023c060: (1, 21, 0, 0xc),
    0x700023c154: (2, 20, 0, 8),
    0x700023c158: (3, 21, 0, 0xc),
}


def _ortho_x(gen, a):
    s, b, wb, off = ORTHO_X_LOADS[a]
    # (the instruction must be the one described: `ldr sS, [xB, #wb]!` or `ldr sS, [xB]`)
    want = (0xbc400c00 | (wb & 0x1ff) << 12 | b << 5 | s) if wb else (0xbd400000 | b << 5 | s)
    assert gen.word(a) == want, f'{a:#x}: not ldr s{s}, [x{b}{", #%#x]!" % wb if wb else "]"}'
    base = f'c->x[{b}]' if wb else f'(c->x[{b}] - {off:#x}ull)'
    return (f'{{ extern uint32_t rt_ortho_x(uint64_t, uint32_t); uint64_t p = {base}; '
            + (f'c->x[{b}] += {wb:#x}ull; ' if wb else '')
            + f'c->v[{s}] = rt_ortho_x(p, LD32(p + {off:#x}ull)); }}')


for _a in ORTHO_X_LOADS:
    PATCHES[_a] = _ortho_x

# Which 2D projections are the UI's: the camera being made (0x7000247c4c: x2 its settings, a name first; Origami King's
# 0x70002702b0) is noted as it starts (`mov x20, x2`) and forgotten once its setup (0x700023fef8, which makes its
# projection) has run (`add x22, x19, #0x238`); rt_ortho_x widens the projections made meanwhile for "camera2d" /
# "btlCamera2d" - and later ones of the same projection. Not "fade_camera": the fades are drawn through it, and
# stretched across the window they cover it.
PATCHES[0x7000247c68] = lambda gen, a: ('{ extern void rt_camera_making(uint64_t); rt_camera_making(c->x[2]); } '
                                        + _own(gen, a))
PATCHES[0x7000247c78] = lambda gen, a: '{ extern void rt_camera_making(uint64_t); rt_camera_making(0); } ' + _own(gen, a)

# Whole frame steps above 60 FPS. The game's frame-step object (made at 0x70002e7678, kept at main + 0x2525028 and
# reached through the GOT; updated each frame at 0x70002e7750) has five clocks at +0x20, +0x58, +0x90, +0xc8, +0x100,
# each with its step at +0x10, in 60 Hz vsyncs: 2 a frame at 30 FPS, 1 at 60 (the same object as Origami King's).
# Some timers take a clock's step as a whole number - `ldr s0, [xB, #off]` and `fcvtzs wD, s0` right after - and get
# 0 from a step of 0.5 (120 FPS): they stood still. These go through runtime/hle/game.c rt_whole_steps, which adds the
# fractional steps up from frame to frame (the step's address names the clock): 0x70002bd408 and 0x700099367c /
# 0x70009936ec (countdowns, +0x68), 0x70006b107c (a countdown, +0x68), 0x7000526450 (a counter, +0xa0). Found with
# private/tools/step_uses_got.py. Each entry: (destination w, base x, offset).
WHOLE_STEP_SITES = {
    0x70002bd408: (8, 8, 0x68),
    0x7000526450: (8, 8, 0xa0),
    0x70006b107c: (9, 9, 0x68),
    0x700099367c: (9, 9, 0x68),
    0x70009936ec: (9, 9, 0x68),
}


def _whole_step(gen, a):
    d, b, off = WHOLE_STEP_SITES[a]
    # (the instructions must be the ones described: `fcvtzs wD, s0` here, `ldr s0, [xB, #off]` before it)
    assert gen.word(a) == 0x1e380000 | d, f'{a:#x}: not fcvtzs w{d}, s0'
    assert gen.word(a - 4) == 0xbd400000 | (off // 4) << 10 | b << 5, f'{a - 4:#x}: not ldr s0, [x{b}, #{off:#x}]'
    return (f'{{ extern int32_t rt_whole_steps(uint64_t, float, uint64_t); '
            f'c->x[{d}] = (uint32_t)rt_whole_steps(c->x[{b}] + {off:#x}ull, VSF32(0), {a:#x}ull); }}')


for _a in WHOLE_STEP_SITES:
    PATCHES[_a] = _whole_step


# ------------------------------------------------------------ built-in mods (the Video and Gameplay tabs)
# Fl4sh's mods for this game (Fl4sh9174 on GitHub, GameBanana mod 515215), made for emulators as code patches to v1.0.1,
# here as switches: each entry is the instruction a mod puts at that address, and the game runs it while the mod's
# setting is on (runtime/hle/game.c rt_mod), its own instruction otherwise - no rebuild to turn one on or off.
# gen.py emits `if (rt_mod(<id>)) { <the mod's instruction> } else { <the game's> }` (VARIANTS: address ->
# (id, instruction word)). The ids are runtime/hle/game.c's MOD_*.
MOD_FPS60, MOD_LOD, MOD_LIGHT, MOD_TEXT, MOD_NO_COLOR_FILTER, MOD_NO_SHARPEN, MOD_SUPERGUARD = 1, 2, 3, 4, 5, 6, 7
MOD_FPS_FREE = 8
MOD_RES, MOD_RES4K = 9, 10
# (an address several mods change: a list, the first one on runs)
VARIANTS = {
    # The game's own resolution (Fl4sh's resolution mods), from the next start: MOD_RES his 1920x1080 mod - the 3D
    # image's targets, 1600 x 900 docked and 1152 x 648 handheld, made 1920 x 1080 and 1280 x 720 like the rest of the
    # picture; MOD_RES4K his 3840x2160 mod - the 3D and the 1920 x 1080 targets 3840 x 2160 (handheld 1280 x 720), the
    # 1920.0 / 1080.0 the game divides by with them, and its graphics memory pool 0x14180000 -> 0x41400000 bytes for
    # the bigger targets. Each a `movz` / `movk` of a width, height or size; the comments say what the game has there.
    0x700030eecc: (MOD_RES, 0x52808709), 0x700030eed0: (MOD_RES, 0x5280f008),  # 900, 1600
    0x700030f044: [(MOD_RES, 0x52808709), (MOD_RES4K, 0x52810e09)],  # 900
    0x700030f048: [(MOD_RES, 0x5280f008), (MOD_RES4K, 0x5281e008)],  # 1600
    0x700030ee84: [(MOD_RES, 0x5280f009), (MOD_RES4K, 0x5281e009)],  # 1600
    0x700030ee90: [(MOD_RES, 0x5280870a), (MOD_RES4K, 0x52810e0a)],  # 900
    0x700030ef80: [(MOD_RES, 0x5280f009), (MOD_RES4K, 0x5281e009)],  # 1600
    0x700030ef8c: [(MOD_RES, 0x5280870a), (MOD_RES4K, 0x52810e0a)],  # 900
    0x700030ede0: (MOD_RES, 0x52805a09), 0x700030ede4: (MOD_RES, 0x5280a008),  # 648, 1152
    0x700030f080: (MOD_RES, 0x52805a09), 0x700030f084: (MOD_RES, 0x5280a008),  # 648, 1152
    0x700030ed98: [(MOD_RES, 0x5280a009), (MOD_RES4K, 0x5280a009)],  # 1152
    0x700030eda4: [(MOD_RES, 0x52805a0a), (MOD_RES4K, 0x52805a0a)],  # 648
    0x700030effc: [(MOD_RES, 0x5280a009), (MOD_RES4K, 0x5280a009)],  # 1152
    0x700030f008: [(MOD_RES, 0x52805a0a), (MOD_RES4K, 0x52805a0a)],  # 648
    0x700030a220: (MOD_RES4K, 0x52a82808),  # memory pool 0x14180000
    0x700030e4ac: (MOD_RES4K, 0x52810e02), 0x700030e4b0: (MOD_RES4K, 0x5281e001),  # 1080, 1920
    0x700030e768: (MOD_RES4K, 0x52810e04), 0x700030e774: (MOD_RES4K, 0x5281e003),  # 1080, 1920
    0x7000364a54: (MOD_RES4K, 0x5281e008), 0x7000364a5c: (MOD_RES4K, 0x52810e0a),  # 1920, 1080
    0x700030fc20: (MOD_RES4K, 0x5281e009), 0x700030fc28: (MOD_RES4K, 0x52810e0a),  # 1920, 1080
    0x700030aa7c: (MOD_RES4K, 0xd281e008), 0x700030aa88: (MOD_RES4K, 0xf2c10e08),  # 1920, 1080 << 32
    0x700030a24c: (MOD_RES4K, 0x52810e08), 0x700030a25c: (MOD_RES4K, 0xf2c1e009),  # 1080, 1920 << 32
    0x700030fc1c: (MOD_RES4K, 0x52a8ae0b), 0x700030fc2c: (MOD_RES4K, 0x52a8a0eb),  # 1920.0, 1080.0
    # 60 FPS: the game presents every vsync instead of every second (`mov w21, w2` -> `mov w21, #1`: the present
    # interval it sets), a clamp of its frame step left out (`csel w8, w8, w9, gt` -> `csel w8, w8, w8, gt`) and a
    # frame time of 16.67 ms halved (`movk w8, #0x4185, lsl #16` -> `#0x4105`)
    0x7000204740: (MOD_FPS60, 0x52800035),
    0x70002e77d0: (MOD_FPS60, 0x1a88c108),
    0x700059b864: (MOD_FPS60, 0x72a820a8),
    # 90, 120, 144 FPS (with the 60 FPS mod): the frame step as measured - the vsyncs since the last frame as a
    # fraction (0.5 at 120), not rounded to whole ones (`fcvtas w8, s0` then, after the clamp, `scvtf s0, w8`: that one
    # left out, so s0 keeps the fraction). The checks after it (more than the step's limit at [x19 + 0x138] + 10: 2;
    # more than the limit: the limit) stay. Origami King's same code adds 0.1 and truncates instead of rounding.
    0x70002e77d4: (MOD_FPS_FREE, 0xd503201f),
    # Level of detail: objects always drawn at their most detailed (`ldr s0, [x20, #0x10]` -> `fmov s0, #-15.0`)
    0x700020451c: (MOD_LOD, 0x1e35d000),
    # Lighting fix (the code of Lighting Fix V3; its lamp and model files are a mod's own): a light record's first
    # value made unbounded (`ldr q0, [x8, #0x30]` -> `mov w8, #0x6c1c0000`, `str q0, [x24]` -> `str w8, [x24]`) and a
    # pair of 1.0 factors zero (`mov x9, #0x3f8000003f800000` -> `mov x9, xzr`)
    0x700037ccd8: (MOD_LIGHT, 0x52ad8388),
    0x700037cce8: (MOD_LIGHT, 0xb9000308),
    0x7000375dc8: (MOD_LIGHT, 0xaa1f03e9),
    # Faster text: the text's step per frame fixed (`fadd s0, s0, s1` -> `fmov s0, #3.0`; at 60 FPS it otherwise
    # crawls) and text skippable (`tbz w0, #0, ...` -> `mov w0, #1`)
    0x70002967c8: (MOD_TEXT, 0x1e211000),
    0x7000299ed4: (MOD_TEXT, 0x52800020),
    # The game's color filter off (`bl 0x700032ed44` -> `nop`)
    0x700032d74c: (MOD_NO_COLOR_FILTER, 0xd503201f),
    # The game's sharpening filter off (`mov w3, #4` -> `mov w3, #5`: the pass it picks)
    0x7000385084: (MOD_NO_SHARPEN, 0x528000a3),
    # Easy Superguard: a guard counts as a Superguard (`mov w20, #4` -> `mov w20, #5`)
    0x700072472c: (MOD_SUPERGUARD, 0x528000b4),
}

# Fl4sh's other resolution and aspect mods (the same GameBanana page), word for word as his .pchtxt files have them;
# an address another mod changes too gets them all (a list: one resolution and one aspect at a time is ever on).
# MOD_RES720 his 1280x720 Docked mod: the docked 3D targets 1280 x 720, the graphics pool 0x40d50000 bytes, and the
# function at 0x700030eef8 (next to the one setting that size) returning at once (`ret` for its first instruction:
# gen.py lifts it as `return;`). MOD_RES1440,
# MOD_RES3440, MOD_RES8K his 2560x1440, 3440x1440 and 7680x4320 mods: the same sites as his 3840x2160 one (1440p and
# 3440 x 1440 two more, 8K four: a width and a height elsewhere). MOD_UW_* his 16:10, 20:9, 21:9 and 32:9 Ultrawide
# mods: the game's 16:9 aspect (1.7778, `mov` + `movk` of 0x3fe38e39) as 1.6, 2.2222, 2.3889 or 3.5556 at its 20
# cameras and layouts - made for an emulator stretching the 16:9 picture to the window, as the port then does
# (runtime/hle/game.c fl4sh_ultrawide).
MOD_RES720, MOD_RES1440, MOD_RES3440, MOD_RES8K = 11, 12, 13, 14
MOD_UW_16_10, MOD_UW_20_9, MOD_UW_21_9, MOD_UW_32_9 = 15, 16, 17, 18
_FL4SH_MORE = {
    MOD_RES720: {  # [1280x720 Docked]: 4 words
        0x700030a220: 0x52a81aa8, 0x700030eecc: 0x52805a09, 0x700030eed0: 0x5280a008, 0x700030eef8: 0xd65f03c0,
    },
    MOD_RES1440: {  # [2560x1440]: 27 words
        0x700030a220: 0x52a81aa8, 0x700030f044: 0x5280b409, 0x700030f048: 0x52814008, 0x700030ee84: 0x52814009,
        0x700030ee90: 0x5280b40a, 0x700030ef80: 0x52814009, 0x700030ef8c: 0x5280b40a, 0x700030ed98: 0x5280a009,
        0x700030eda4: 0x52805a0a, 0x700030effc: 0x5280a009, 0x700030f008: 0x52805a0a, 0x700030e4ac: 0x5280b402,
        0x700030e4b0: 0x52814001, 0x700030e768: 0x5280b404, 0x700030e774: 0x52814003, 0x7000364a54: 0x52814008,
        0x7000364a5c: 0x5280b40a, 0x700030fc20: 0x52814009, 0x700030fc28: 0x5280b40a, 0x700030aa7c: 0xd2814008,
        0x700030aa88: 0xf2c0b408, 0x700030a24c: 0x5280b408, 0x700030a25c: 0xf2c14009, 0x700030fc1c: 0x52a8a40b,
        0x700030fc2c: 0x52a8968b, 0x7000331584: 0x5281400a, 0x70003315d4: 0x5280b40a,
    },
    MOD_RES3440: {  # [3440x1440]: 27 words
        0x700030a220: 0x52a81aa8, 0x700030f044: 0x5280b409, 0x700030f048: 0x5281ae08, 0x700030ee84: 0x5281ae09,
        0x700030ee90: 0x5280b40a, 0x700030ef80: 0x5281ae09, 0x700030ef8c: 0x5280b40a, 0x700030ed98: 0x5280a009,
        0x700030eda4: 0x52805a0a, 0x700030effc: 0x5280a009, 0x700030f008: 0x52805a0a, 0x700030e4ac: 0x5280b402,
        0x700030e4b0: 0x5281ae01, 0x700030e768: 0x5280b404, 0x700030e774: 0x5281ae03, 0x7000364a54: 0x5281ae08,
        0x7000364a5c: 0x5280b40a, 0x700030fc20: 0x5281ae09, 0x700030fc28: 0x5280b40a, 0x700030aa7c: 0xd281ae08,
        0x700030aa88: 0xf2c0b408, 0x700030a24c: 0x5280b408, 0x700030a25c: 0xf2c1ae09, 0x700030fc1c: 0x52a8aaeb,
        0x700030fc2c: 0x52a8968b, 0x7000331584: 0x5281ae0a, 0x70003315d4: 0x5280b40a,
    },
    MOD_RES8K: {  # [7680x4320]: 29 words
        0x700030a220: 0x52a82808, 0x700030f044: 0x52821c09, 0x700030f048: 0x5283c008, 0x700030ee84: 0x5283c009,
        0x700030ee90: 0x52821c0a, 0x700030ef80: 0x5283c009, 0x700030ef8c: 0x52821c0a, 0x700030ed98: 0x5280a009,
        0x700030eda4: 0x52805a0a, 0x700030effc: 0x5280a009, 0x700030f008: 0x52805a0a, 0x700030e4ac: 0x52821c02,
        0x700030e4b0: 0x5283c001, 0x700030e768: 0x52821c04, 0x700030e774: 0x5283c003, 0x7000364a54: 0x5283c008,
        0x7000364a5c: 0x52821c0a, 0x700030fc20: 0x5283c009, 0x700030fc28: 0x52821c0a, 0x700030aa7c: 0xd283c008,
        0x700030aa88: 0xf2c21c08, 0x700030a24c: 0x52821c08, 0x700030a25c: 0xf2c3c009, 0x700030fc1c: 0x52a8be0b,
        0x700030fc2c: 0x52a8b0eb, 0x7000331558: 0xd503201f, 0x700033155c: 0x7283c008, 0x70003315a8: 0xd503201f,
        0x70003315ac: 0x72821c08,
    },
    MOD_UW_16_10: {  # [16.10 Ultrawide]: 40 words
        0x70009db718: 0xd29999a9, 0x70009db71c: 0xf2a7f989, 0x7000359d18: 0xd29999a9, 0x7000359d1c: 0xf2a7f989,
        0x70009db454: 0xd29999a8, 0x70009db458: 0xf2a7f988, 0x70009be160: 0xd29999a8, 0x70009be164: 0xf2a7f988,
        0x700035aa04: 0xd29999a8, 0x700035aa08: 0xf2a7f988, 0x700035b988: 0x529999a9, 0x700035b98c: 0x72a7f989,
        0x70002cadc0: 0x529999a9, 0x70002cadc4: 0x72a7f989, 0x700023ffb4: 0x529999a9, 0x700023ffb8: 0x72a7f989,
        0x700022dfd0: 0x529999a9, 0x700022dfd4: 0x72a7f989, 0x7000a846a4: 0x529999a8, 0x7000a846a8: 0x72a7f988,
        0x700035d128: 0x529999a8, 0x700035d12c: 0x72a7f988, 0x700035aca0: 0x529999a8, 0x700035aca4: 0x72a7f988,
        0x700035a694: 0x529999a8, 0x700035a698: 0x72a7f988, 0x700035a080: 0x529999a8, 0x700035a084: 0x72a7f988,
        0x7000359d78: 0x529999a8, 0x7000359d7c: 0x72a7f988, 0x70002f2918: 0x529999a8, 0x70002f291c: 0x72a7f988,
        0x70002f27d8: 0x529999a8, 0x70002f27dc: 0x72a7f988, 0x700035b694: 0x529999b9, 0x700035b698: 0x72a7f999,
        0x70009bdfec: 0x529999b4, 0x70009bdff0: 0x72a7f994, 0x70003fc6e0: 0x529999aa, 0x70003fc6e4: 0x72a7f98a,
    },
    MOD_UW_20_9: {  # [20.9 Ultrawide]: 40 words
        0x70009db718: 0xd2871c89, 0x70009db71c: 0xf2a801c9, 0x7000359d18: 0xd2871c89, 0x7000359d1c: 0xf2a801c9,
        0x70009db454: 0xd2871c88, 0x70009db458: 0xf2a801c8, 0x70009be160: 0xd2871c88, 0x70009be164: 0xf2a801c8,
        0x700035aa04: 0xd2871c88, 0x700035aa08: 0xf2a801c8, 0x700035b988: 0x52871c89, 0x700035b98c: 0x72a801c9,
        0x70002cadc0: 0x52871c89, 0x70002cadc4: 0x72a801c9, 0x700023ffb4: 0x52871c89, 0x700023ffb8: 0x72a801c9,
        0x700022dfd0: 0x52871c89, 0x700022dfd4: 0x72a801c9, 0x7000a846a4: 0x52871c88, 0x7000a846a8: 0x72a801c8,
        0x700035d128: 0x52871c88, 0x700035d12c: 0x72a801c8, 0x700035aca0: 0x52871c88, 0x700035aca4: 0x72a801c8,
        0x700035a694: 0x52871c88, 0x700035a698: 0x72a801c8, 0x700035a080: 0x52871c88, 0x700035a084: 0x72a801c8,
        0x7000359d78: 0x52871c88, 0x7000359d7c: 0x72a801c8, 0x70002f2918: 0x52871c88, 0x70002f291c: 0x72a801c8,
        0x70002f27d8: 0x52871c88, 0x70002f27dc: 0x72a801c8, 0x700035b694: 0x52871c99, 0x700035b698: 0x72a801d9,
        0x70009bdfec: 0x52871c94, 0x70009bdff0: 0x72a801d4, 0x70003fc6e0: 0x52871c8a, 0x70003fc6e4: 0x72a801ca,
    },
    MOD_UW_21_9: {  # [21.9 Ultrawide]: 40 words
        0x70009db718: 0xd29c71c9, 0x70009db71c: 0xf2a80309, 0x7000359d18: 0xd29c71c9, 0x7000359d1c: 0xf2a80309,
        0x70009db454: 0xd29c71c8, 0x70009db458: 0xf2a80308, 0x70009be160: 0xd29c71c8, 0x70009be164: 0xf2a80308,
        0x700035aa04: 0xd29c71c8, 0x700035aa08: 0xf2a80308, 0x700035b988: 0x529c71c9, 0x700035b98c: 0x72a80309,
        0x70002cadc0: 0x529c71c9, 0x70002cadc4: 0x72a80309, 0x700023ffb4: 0x529c71c9, 0x700023ffb8: 0x72a80309,
        0x700022dfd0: 0x529c71c9, 0x700022dfd4: 0x72a80309, 0x7000a846a4: 0x529c71c8, 0x7000a846a8: 0x72a80308,
        0x700035d128: 0x529c71c8, 0x700035d12c: 0x72a80308, 0x700035aca0: 0x529c71c8, 0x700035aca4: 0x72a80308,
        0x700035a694: 0x529c71c8, 0x700035a698: 0x72a80308, 0x700035a080: 0x529c71c8, 0x700035a084: 0x72a80308,
        0x7000359d78: 0x529c71c8, 0x7000359d7c: 0x72a80308, 0x70002f2918: 0x529c71c8, 0x70002f291c: 0x72a80308,
        0x70002f27d8: 0x529c71c8, 0x70002f27dc: 0x72a80308, 0x700035b694: 0x529c71d9, 0x700035b698: 0x72a80319,
        0x70009bdfec: 0x529c71d4, 0x70009bdff0: 0x72a80314, 0x70003fc6e0: 0x529c71ca, 0x70003fc6e4: 0x72a8030a,
    },
    MOD_UW_32_9: {  # [32.9 Ultrawide]: 40 words
        0x70009db718: 0xd291c729, 0x70009db71c: 0xf2a80c69, 0x7000359d18: 0xd291c729, 0x7000359d1c: 0xf2a80c69,
        0x70009db454: 0xd291c728, 0x70009db458: 0xf2a80c68, 0x70009be160: 0xd291c728, 0x70009be164: 0xf2a80c68,
        0x700035aa04: 0xd291c728, 0x700035aa08: 0xf2a80c68, 0x700035b988: 0x5291c729, 0x700035b98c: 0x72a80c69,
        0x70002cadc0: 0x5291c729, 0x70002cadc4: 0x72a80c69, 0x700023ffb4: 0x5291c729, 0x700023ffb8: 0x72a80c69,
        0x700022dfd0: 0x5291c729, 0x700022dfd4: 0x72a80c69, 0x7000a846a4: 0x5291c728, 0x7000a846a8: 0x72a80c68,
        0x700035d128: 0x5291c728, 0x700035d12c: 0x72a80c68, 0x700035aca0: 0x5291c728, 0x700035aca4: 0x72a80c68,
        0x700035a694: 0x5291c728, 0x700035a698: 0x72a80c68, 0x700035a080: 0x5291c728, 0x700035a084: 0x72a80c68,
        0x7000359d78: 0x5291c728, 0x7000359d7c: 0x72a80c68, 0x70002f2918: 0x5291c728, 0x70002f291c: 0x72a80c68,
        0x70002f27d8: 0x5291c728, 0x70002f27dc: 0x72a80c68, 0x700035b694: 0x5291c739, 0x700035b698: 0x72a80c79,
        0x70009bdfec: 0x5291c734, 0x70009bdff0: 0x72a80c74, 0x70003fc6e0: 0x5291c72a, 0x70003fc6e4: 0x72a80c6a,
    },
}
for _id, _t in _FL4SH_MORE.items():
    for _a, _w in _t.items():
        _v = VARIANTS.get(_a)
        VARIANTS[_a] = (_id, _w) if _v is None else (_v if isinstance(_v, list) else [_v]) + [(_id, _w)]
