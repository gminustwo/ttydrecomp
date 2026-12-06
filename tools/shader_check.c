// shader_check: every shader binary in decompressed game files run through the port's translator
// (runtime/nvn/maxwell/translate.c), to find the ones it can't translate before a player meets them in play.
//
//   cc -O1 -Iruntime/nvn -o build/shader_check tools/shader_check.c runtime/nvn/maxwell/translate.c -lm
//   build/shader_check <file>...   (TTYD: romfs shaders/*.bfsha.zst and effect files, each unpacked with `zstd -d`)
//
// Each NVN shader binary (the 0x30-byte header, magic 0x12345678, then the program header) is translated as the
// program header's stage says, with a default key (GLSL, as the Vulkan renderer asks). Prints one line per failure:
// the file, the binary's offset in it, the stage and the translator's message; then a count per message. Nothing of the
// shaders themselves is printed. Jump tables (BRX) need the program's constants, which the files don't place: those
// failures are counted apart.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "maxwell/shader.h"

static uint8_t *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = len > 0 ? malloc((size_t)len + 0x10000) : NULL;  // (zeros after: a translator reading past the end)
    if (d && fread(d, 1, (size_t)len, f) != (size_t)len) free(d), d = NULL;
    fclose(f);
    if (d) memset(d + len, 0, 0x10000), *n = (size_t)len;
    return d;
}

static struct { char msg[160]; int count; } g_msgs[256];
static int g_nmsgs;
static void count_msg(const char *m) {
    char key[160];
    snprintf(key, sizeof key, "%s", m);
    char *code = strstr(key, " (code");  // (the same message for every binary: no addresses)
    if (code) *code = 0;
    for (int i = 0; i < g_nmsgs; i++)
        if (!strcmp(g_msgs[i].msg, key)) { g_msgs[i].count++; return; }
    if (g_nmsgs < 256) snprintf(g_msgs[g_nmsgs].msg, sizeof g_msgs[0].msg, "%s", key), g_msgs[g_nmsgs++].count = 1;
}

int main(int argc, char **argv) {
    static const char *const names[] = {"vertex", "fragment", "geometry", "tess control", "tess eval"};
    int total[5] = {0}, failed[5] = {0}, jump = 0;
    for (int a = 1; a < argc; a++) {
        size_t n = 0;
        uint8_t *d = read_file(argv[a], &n);
        if (!d) { fprintf(stderr, "%s: can't read\n", argv[a]); continue; }
        const char *base = strrchr(argv[a], '/');
        base = base ? base + 1 : argv[a];
        for (size_t off = 0; off + 0x80 <= n; off += 4) {
            if (*(const uint32_t *)(d + off) != 0x12345678u) continue;
            uint32_t sph0 = *(const uint32_t *)(d + off + 0x30);
            int stage;
            switch ((sph0 >> 10) & 0xF) {
            case 1: stage = STAGE_VERTEX; break;
            case 5: stage = STAGE_FRAGMENT; break;
            case 4: stage = STAGE_GEOMETRY; break;
            case 2: stage = STAGE_TESS_CTRL; break;
            case 3: stage = STAGE_TESS_EVAL; break;
            default: continue;
            }
            // (SPH type 1 for vertex / tessellation / geometry, 2 for fragment: otherwise data that looks like a header)
            if ((sph0 & 0x1F) != (stage == STAGE_FRAGMENT ? 2u : 1u)) continue;
            ShaderKey key;
            memset(&key, 0, sizeof key);
            key.glsl = 1;
            // as far as the next binary (they start 256-byte aligned)
            size_t lim = n - off;
            for (size_t o = off + 0x100; o + 4 <= n; o += 0x100)
                if (*(const uint32_t *)(d + o) == 0x12345678u) { lim = o - off; break; }
            ShaderInfo *s = maxwell_translate(d + off, lim, stage, &key);
            // The program's constants follow its code from a 256-byte boundary (the runtime is told where - the
            // program's control section - and stops there); read as code, they are "unknown instructions". Then: again,
            // stopping at the boundary before that one, as many times as that moves the end back.
            for (int tries = 0; s && !s->msl && tries < 8; tries++) {
                unsigned at = 0;
                if (sscanf(s->error, "unknown instruction %*s at %x", &at) != 1) break;
                size_t cut = ((size_t)at + 0x80) & ~(size_t)0xFF;
                if (cut <= 0x80 || cut >= lim) break;
                lim = cut;
                maxwell_free(s);
                s = maxwell_translate(d + off, lim, stage, &key);
            }
            total[stage]++;
            if (s && s->msl && getenv("SHCHECK_GLSL")) {  // (SHCHECK_GLSL=<dir>: each translation, to compile with glslc)
                char path[600];
                snprintf(path, sizeof path, "%s/%s_%zx.%s", getenv("SHCHECK_GLSL"), base, off,
                         stage == STAGE_FRAGMENT ? "frag" : stage == STAGE_VERTEX ? "vert" : "glsl");
                FILE *g = fopen(path, "wb");
                if (g) fputs(s->msl, g), fclose(g);
            }
            if (s && !s->msl) {
                if (strstr(s->error, "jump table") || strstr(s->error, "BRX")) jump++;
                else {
                    failed[stage]++;
                    count_msg(s->error);
                    printf("%s +%#zx %s: %s\n", base, off, names[stage], s->error);
                }
            }
            if (s) maxwell_free(s);
        }
        free(d);
    }
    printf("\n");
    for (int i = 0; i < 5; i++)
        if (total[i]) printf("%s: %d binaries, %d failed\n", names[i], total[i], failed[i]);
    printf("jump tables (need the program's constants, not checked here): %d\n", jump);
    for (int i = 0; i < g_nmsgs; i++) printf("%5d  %s\n", g_msgs[i].count, g_msgs[i].msg);
    return 0;
}
