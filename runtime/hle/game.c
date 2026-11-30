// What the runtime asks about the running game: the renderers' frame logs, frame pacing and the window's framing.
// Paper Mario: The Thousand-Year Door's main has no symbols of its own (57 exports): its hooks are found by address
// in v1.0.1 (build id 0EFFE4AF1DEC3A79) as they're worked out. Until then the answers here are the neutral ones -
// no area name, never "in play", no widescreen projection - and nothing reads or writes the game's memory.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"
#include "../kernel.h"
#include "../platform.h"
#include "../settings.h"
#include "atmocheats.h"

int g_start_screen;  // runtime/ui/launcher.mm: the start screen is up - before the first boot nothing is loaded

// Current area, for the logs ("-": not known)
const char *game_level_name(void) { return "-"; }

// Frame rate (Video tab "Frame rate", LARECOMP_FPS): the frames presented per second. TTYD's simulation step
// isn't hooked yet, so a rate other than the game's own changes its speed.
int game_frame_rate(void) {
    static int env = -2;
    if (env == -2) {
        int e = getenv("LARECOMP_FPS") ? atoi(getenv("LARECOMP_FPS")) : -1;
        env = e == 30 || e == 60 || e == 90 || e == 120 ? e : -1;
    }
    return env > 0 ? env : g_settings.frame_rate;
}

// The simulation's stats (runtime/nvn/vulkan/exec.c renderer_stats): not hooked yet, so presented frames stand in
static _Atomic uint64_t g_ticks_total, g_sim_ns;
uint64_t game_ticks_total(void) { return g_ticks_total; }
uint64_t game_sim_ns(void) { return g_sim_ns; }

// The update thread's work per frame (the FPS overlay: runtime/nvn/vulkan/exec.c vk_pace_frame): not known yet
uint64_t game_update_busy_ns(void) { return 0; }

// The Switch presents at the display's vsync times the window's present interval and blocks until then; the host
// waits for the frame's deadline the same way (runtime/nvn/objects.c nvnQueuePresentTexture). A frame later than a
// few periods starts the schedule over instead of rushing to catch up. The present is also the game's one known
// per-frame point on its own thread: the mods' Atmosphere cheats run there (runtime/hle/atmocheats.c).
void game_pace_present(int interval) {
    static int once;
    if (!once++) {
        extern KThread *kernel_current_thread(void);
        KThread *t = kernel_current_thread();
        LOG("[pace] frames presented by thread %x\n", t ? t->handle : 0);
    }
    atmo_cheats_frame();
    int fps = game_frame_rate();
    static uint64_t next;
    uint64_t period = (uint64_t)(1e9 * (interval > 0 ? interval : 1) / fps), now = plat_now_ns();
    if (!next || now > next + 4 * period) next = now;
    else plat_sleep_until_ns(next);
    // (idle, not work: the frame pacing's busy time - runtime/nvn/vulkan/exec.c vk_pace_frame - leaves it out)
    extern __thread uint64_t g_blocked_ns;
    g_blocked_ns += plat_now_ns() - now;
    next += period;
    g_ticks_total++;
    g_sim_ns += period;
}

// Cutscene skipping (LARECOMP_SKIP_CINEMATICS): not hooked yet
int rt_skip_cinematics(void) { return 0; }

// Field of view: the game's own until its camera is found
int rt_fov(void) { return g_settings.fov; }

// In play (not a menu, the map, a cutscene or loading): not known yet, so never - the menus' face buttons and keys
// (runtime/hle/input.c) and the mouse left alone
bool game_in_play(void) { return false; }
bool game_played_recently(uint64_t frames) { (void)frames; return false; }

// The game's own screens (Prime's in-game GUI states): none known
uint64_t game_screens_seen_ns(void) { return 0; }
void game_gui_screen(int *now, int *before) { *now = *before = 0; }
bool game_message_screen(void) { return false; }
bool game_map_screen(void) { return false; }

// (Prime's arm cannon field of view: no such draw here)
float rt_gun_view_scale(void) { return 1.0f; }

// The player object, for debug tools: not known yet
uint64_t game_player(void) { return 0; }

// Ultrawide: the render targets widen only once the game's projection follows (not found yet), else the picture
// would be stretched. LARECOMP_NO_WIDE=1 keeps 16:9 then too.
// The picture as wide as the window (Video tab "Aspect ratio": Unlocked, the default): the 3D camera's projection is
// widened (rt_cam_aspect) and the game's 2D boxed into the 16:9 middle (exec.c ui_boxed). Original: 16:9 with bars.
bool widescreen_allowed(void) { return g_settings.aspect == ASPECT_UNLOCKED; }

void game_hooks_init(void) {  // (each boot, after dispatch_init)
    extern void motion_hooks_init(void);  // runtime/hle/motion.c
    motion_hooks_init();
}

// The game's allocator reserves `want` bytes of address space for itself at startup (tools/patches.py, 62 GB): it
// gets 4 GB. The Switch gives the game about 3.2 GB of memory in all, so that holds whatever it allocates; and the
// allocator puts its fixed blocks at the bottom of the reservation and everything else top-down from the top, so the
// memory the GPU addresses (the renderer's window onto the heap, exec.c gmem_want: the span of the game's memory
// pools) is as large as the reservation - with 10 GB, the pools spanned 9.8 GB. (test) LARECOMP_VAMM_MB=<n>.
uint64_t rt_vamm_reserve(uint64_t want) {
    uint64_t fit = ALIAS_SIZE - (2ull << 30), cap = 4ull << 30;
    const char *e = getenv("LARECOMP_VAMM_MB");
    if (e && atoi(e) > 0) cap = (uint64_t)atoi(e) << 20;
    if (cap < fit) fit = cap;
    uint64_t got = want < fit ? want : fit;
    LOG("[game] allocator reserves %llu MB of address space (asked for %llu MB)\n", (unsigned long long)(got >> 20),
        (unsigned long long)(want >> 20));
    return got;
}

// The game's allocator (0x7000313828: heaps, size, alignment, heap index - 0 the address-space one, 1-3 the fixed
// blocks nninitStartup carves from it), right after its nn::mem::StandardAllocator::Allocate (tools/patches.py):
// every request that fails is logged (the game crashes on most of them), and with LARECOMP_LOG_ALLOC=<MB> each one of
// at least that many MB. x22 the size, w21 the heap, x0 the block.
void rt_game_alloc_done(Cpu *c) {
    static int64_t min = -2;
    if (min == -2) min = getenv("LARECOMP_LOG_ALLOC") ? (int64_t)atoi(getenv("LARECOMP_LOG_ALLOC")) << 20 : -1;
    uint64_t size = c->x[22];
    if (!size || (c->x[0] && (min < 0 || size < (uint64_t)min))) return;
    static _Atomic int failed;
    if (!c->x[0] && failed++ >= 20) return;
    uint64_t caller = *(uint64_t *)(uintptr_t)(c->x[29] + 8);  // (the function's frame: its caller's lr)
    LOG("[alloc] heap %u: %llu bytes -> %llx%s, from %llx\n", (unsigned)c->x[21], (unsigned long long)size,
        (unsigned long long)c->x[0], c->x[0] ? "" : " (out of memory)", (unsigned long long)caller);
}

// The 3D camera's aspect ratio as its projection is made (tools/patches.py, each time a camera's projection is
// worked out): a camera with the game's 16:9 (1.7777778f, what a room's camera is given) gets the window's shape when
// the picture is wider (Video tab "Aspect ratio": Unlocked; runtime/nvn/output_scale.c widens the render targets to
// match). Other shapes - cameras of the game's own for something else - stay as they are. A change of the widening is
// logged, and (test) LARECOMP_LOG_CAM=1 logs how many projections are worked out, every 300 frames.
static double g_cam_k = 1.0;  // (the widening rt_cam_aspect last applied: rt_proj_out)
uint32_t rt_cam_aspect(uint64_t cam, uint32_t aspect) {
    extern double output_scale_shape(void);
    extern uint64_t renderer_present_count(void);
    static int log_cam = -1;
    static uint64_t counted_at, n;
    static double last_k = 1.0;
    if (log_cam < 0) log_cam = getenv("LARECOMP_LOG_CAM") != NULL;
    if (log_cam) {
        uint64_t fr = renderer_present_count();
        n++;
        if (fr >= counted_at + 300) {
            LOG("[camera] frames %llu-%llu: %llu projections (camera %#llx)\n", (unsigned long long)counted_at,
                (unsigned long long)fr, (unsigned long long)n, (unsigned long long)cam);
            counted_at = fr, n = 0;
        }
    }
    if (aspect != 0x3FE38E39u) return aspect;
    double k = widescreen_allowed() ? output_scale_shape() : 1.0;
    if (!(k > 1.005)) k = 1.0;
    if (k != last_k) {  // (a new window shape or setting: once)
        if (k > 1.0) LOG("[camera] 16:9 projections widened by %.3f (to %.3f:1; camera %#llx)\n", k, 16.0 / 9.0 * k,
                         (unsigned long long)cam);
        else LOG("[camera] 16:9 projections as the game has them\n");
        last_k = k;
    }
    g_cam_k = k;
    if (k == 1.0) return aspect;
    float a = (float)(16.0 / 9.0 * k);
    uint32_t bits;
    memcpy(&bits, &a, sizeof bits);
    return bits;
}

// The game's world-to-screen projections, as they store their result (tools/patches.py; the point's x and y on the screen,
// -1..1, through the camera's view and projection): for the UI that places things over characters - the A prompts
// ("Talk"), speech bubbles' tails and the rest of the 59 callers below (56 turn the result into the screen's 1920x1080
// or 960x540, 3 are in the speech bubbles' code), x goes into the middle 16:9's terms when the camera's projection is
// widened (rt_cam_aspect). The UI is boxed into that middle (exec.c ui_boxed), so a bubble over someone out to the
// side was pulled in toward the middle by the widening (1.33 at 21:9, 2 at 32:9); now it's over them, past the box if
// need be. The game's other callers (no sign of UI in them: game logic, maybe) keep the wider picture's values.
// (Found with a probe of the callers' return addresses during a conversation, and by what each does with the result.)
static const uint32_t proj_ui_callers[] = {  // (return addresses, less 0x7000000000; sorted)
    0x2312dc, 0x231f5c, 0x28b0b8, 0x29c00c, 0x29c250, 0x29d754, 0x29f0e4, 0x2a1dd0, 0x2a3e74, 0x3654ac, 0x3bfb40,
    0x454cd8, 0x4ce5b4, 0x61abb0, 0x68e684, 0x6a1828, 0x6a1888, 0x6a1ebc, 0x6a2358, 0x6a23b8, 0x762d4c, 0x78c1fc,
    0x7cd42c, 0x7cd498, 0x7cd698, 0x7cd9e4, 0x7d0800, 0x7d087c, 0x7d8b70, 0x7d8e64, 0x7dbffc, 0x7e583c, 0x7e8b70,
    0x7e8d4c, 0x7f177c, 0x80036c, 0x80050c, 0x8007b0, 0x80093c, 0x800b9c, 0x80dabc, 0x80db4c, 0x81ff58, 0x832bd0,
    0x833710, 0x833f18, 0x834ff0, 0x83dcc4, 0x83ddac, 0x83de08, 0x86c808, 0x86dc78, 0x9673d4, 0x96ff94, 0x979f2c,
    0x98e5f0, 0x9b1054, 0x9e02e4, 0xabe22c
};

static _Thread_local uint64_t g_proj_cam;  // (the camera of the projection running: tools/patches.py)

void rt_proj_out(uint64_t cam, uint64_t ret, uint64_t out_addr) {
    double k = g_cam_k;
    if (k == 1.0) return;
    uint64_t lr = ret - 0x7000000000ull;
    size_t lo = 0, hi = sizeof proj_ui_callers / sizeof proj_ui_callers[0];
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (proj_ui_callers[m] < lr) lo = m + 1;
        else hi = m;
    }
    if (lo == sizeof proj_ui_callers / sizeof proj_ui_callers[0] || proj_ui_callers[lo] != lr) return;
    uint64_t params = cam ? *(uint64_t *)(uintptr_t)(cam + 0x200) : 0;  // (the camera's: near, far, field of view, aspect)
    float *out = (float *)(uintptr_t)out_addr;
    static int log_proj = -1;  // (test) LARECOMP_LOG_PROJ=1: the first few of each caller
    if (log_proj < 0) log_proj = getenv("LARECOMP_LOG_PROJ") != NULL;
    if (log_proj) {
        static uint8_t said[sizeof proj_ui_callers / sizeof proj_ui_callers[0]];
        if (said[lo] < 3) {
            said[lo]++;
            LOG("[proj] from %llx: camera %llx aspect %08x, x %.4f y %.4f\n", (unsigned long long)lr, (unsigned long long)cam,
                params ? *(uint32_t *)(uintptr_t)(params + 0x20) : 0u, out[0], out[1]);
        }
    }
    if (!params || *(uint32_t *)(uintptr_t)(params + 0x20) != 0x3FE38E39u) return;  // (not a widened camera)
    out[0] = (float)(out[0] * k);
}

// (the clipped projection: its camera as it starts, its result as it ends)
void rt_proj_enter(uint64_t cam) { g_proj_cam = cam; }
void rt_proj_out_entered(uint64_t ret, uint64_t out_addr) { rt_proj_out(g_proj_cam, ret, out_addr); }

