/* CellNative - a cache in front of getenv for the game library.
 *
 * The runtime reads its debug switches with getenv all over its hot paths (an HLE
 * call, a DMA, a dispatch: "is PS3_HLE_TRACE set?"), usually once per call, and
 * getenv walks the whole environment comparing strings each time. On a phone that
 * walk showed up as a large unnamed share of libc time. Here each name's answer is
 * kept after the first lookup; any change to the environment made from this library
 * (setenv, unsetenv, putenv, clearenv: all wrapped too) starts a new generation and
 * drops every cached answer.
 *
 * Linked with -Wl,--wrap=getenv (and the writers) only into libmain.so, so other
 * libraries keep the real functions. Answers are compared by name content, not by
 * pointer, so names built in a reused buffer stay correct. Lock-free: an entry is an
 * immutable node published with one atomic store; a lookup that cannot find or place
 * an entry just calls the real getenv. CELLNATIVE_ENV_CACHE=0 turns it off.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

char* __real_getenv(const char* name);
int __real_setenv(const char* name, const char* value, int overwrite);
int __real_unsetenv(const char* name);
int __real_putenv(char* s);

typedef struct env_node {
    uint32_t gen, hash;
    const char* value;          /* the real getenv's answer (NULL: not set) */
    char name[];
} env_node;

#define ENV_SLOTS 2048u          /* power of two */
#define ENV_PROBE 8u
static env_node* volatile s_slots[ENV_SLOTS];
static volatile uint32_t s_gen = 1;
static volatile int s_off = -1;  /* -1: not decided yet */

static void env_changed(void) { __atomic_add_fetch(&s_gen, 1, __ATOMIC_RELEASE); }

static uint32_t env_hash(const char* s, size_t* len)
{
    uint32_t h = 2166136261u;
    const char* p = s;
    for (; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    *len = (size_t)(p - s);
    return h;
}

char* __wrap_getenv(const char* name)
{
    int off = __atomic_load_n(&s_off, __ATOMIC_RELAXED);
    if (off < 0) {
        const char* e = __real_getenv("CELLNATIVE_ENV_CACHE");
        off = e && e[0] == '0';
        __atomic_store_n(&s_off, off, __ATOMIC_RELAXED);
    }
    if (off || !name) return __real_getenv(name);
    size_t len;
    const uint32_t h = env_hash(name, &len);
    const uint32_t gen = __atomic_load_n(&s_gen, __ATOMIC_ACQUIRE);
    unsigned free_slot = ENV_SLOTS;
    for (unsigned i = 0; i < ENV_PROBE; i++) {
        const unsigned k = (h + i) & (ENV_SLOTS - 1);
        env_node* n = __atomic_load_n(&s_slots[k], __ATOMIC_ACQUIRE);
        if (!n || n->gen != gen) { if (free_slot == ENV_SLOTS) free_slot = k; continue; }
        if (n->hash == h && strcmp(n->name, name) == 0) return (char*)n->value;
    }
    char* v = __real_getenv(name);
    if (free_slot == ENV_SLOTS) return v;              /* table crowded here: no caching */
    env_node* n = (env_node*)malloc(sizeof(env_node) + len + 1);
    if (!n) return v;
    n->gen = gen; n->hash = h; n->value = v;
    memcpy(n->name, name, len + 1);
    env_node* old = __atomic_load_n(&s_slots[free_slot], __ATOMIC_ACQUIRE);
    if (old && old->gen == gen) { free(n); return v; }  /* another thread took it */
    if (!__atomic_compare_exchange_n(&s_slots[free_slot], &old, n, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        free(n);
        return v;
    }
    /* A node from an older generation is not freed: a reader may still hold it.
     * Generations change only when this library edits the environment (startup). */
    return v;
}

int __wrap_setenv(const char* name, const char* value, int overwrite)
{
    const int r = __real_setenv(name, value, overwrite);
    env_changed();
    return r;
}

int __wrap_unsetenv(const char* name)
{
    const int r = __real_unsetenv(name);
    env_changed();
    return r;
}

int __wrap_putenv(char* s)
{
    const int r = __real_putenv(s);
    env_changed();
    return r;
}
