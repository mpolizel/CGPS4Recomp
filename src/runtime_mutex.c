/* Linux pthread-backed opaque PS4 mutex handles. No guest threads yet. */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <errno.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif
typedef struct { int type; } GuestAttr;
/* The guest's own libc (libc.prx, linked natively) touches fields of the FreeBSD struct
 * pthread_mutex behind a handle (m_flags/m_count at +0x20..): the handle has that struct's size,
 * zeroed, or those writes land in the next heap block (it corrupted winpthreads' mutex object). */
/* owner: the holding thread's system id, for the hang report only. */
typedef struct { pthread_mutex_t native; uint32_t magic; uint32_t owner; uint8_t guest_view[0x80 - 16]; } GuestMutex;
#define MUTEX_MAGIC 0x4d757458u
#ifdef _WIN32
#define SELF_ID() ((uint32_t)GetCurrentThreadId())
#else
#define SELF_ID() 1u
#endif
#define SET_OWNER(m, id) __atomic_store_n(&(m)->owner, (id), __ATOMIC_RELAXED)
/* Who waits for which mutex right now (contended locks only), for the hang report. */
static struct MutexWait { uint32_t thread; GuestMutex **mutex; } mutex_waits[256];
static struct MutexWait *wait_begin(GuestMutex **mutex) {
    const uint32_t self = SELF_ID();
    for (unsigned i = 0; i < 256; ++i) {
        struct MutexWait *w = &mutex_waits[(self / 4 + i) & 255];
        uint32_t empty = 0;
        if (__atomic_compare_exchange_n(&w->thread, &empty, self, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            __atomic_store_n(&w->mutex, mutex, __ATOMIC_RELEASE);
            return w;
        }
    }
    return NULL;
}
static void wait_end(struct MutexWait *w) {
    if (!w) return;
    __atomic_store_n(&w->mutex, NULL, __ATOMIC_RELAXED);
    __atomic_store_n(&w->thread, 0, __ATOMIC_RELEASE);
}
void runtime_mutex_wait_report(FILE *out) {
    for (unsigned i = 0; i < 256; ++i) {
        const uint32_t thread = __atomic_load_n(&mutex_waits[i].thread, __ATOMIC_ACQUIRE);
        GuestMutex **at = __atomic_load_n(&mutex_waits[i].mutex, __ATOMIC_ACQUIRE);
        GuestMutex *m = thread && at ? *at : NULL;
        if ((uintptr_t)m >= 0x10000)
            fprintf(out, "  thread %u waits for mutex %p, last held by thread %u\n", thread, (void *)at,
                    __atomic_load_n(&m->owner, __ATOMIC_RELAXED));
    }
}
static size_t created, locks, unlocks;
static int32_t orbis_error(int e) {
    if (!e) return 0;
    unsigned code;
    switch (e) {
    case EPERM: code=1; break;
    case ENOMEM: code=12; break;
    case EBUSY: code=16; break;
    case EINVAL: code=22; break;
    case EAGAIN: code=35; break;
    case EDEADLK: code=11; break;
    default: fprintf(stderr, "STOP: unmapped host pthread error %d\n", e); exit(21);
    }
    return (int32_t)(UINT32_C(0x80020000) | code);
}
static ABI int32_t attr_init(GuestAttr **out) {
    if (!out) return orbis_error(EINVAL);
    GuestAttr *attr = malloc(sizeof(*attr));
    if (!attr) return orbis_error(ENOMEM);
    attr->type = 1; *out = attr; return 0;
}
static ABI int32_t attr_type(GuestAttr **attr, int type) {
    if (!attr || !*attr || type < 1 || type > 4) return orbis_error(EINVAL);
    (*attr)->type = type; return 0;
}
/* Priority protocols need a PS4 scheduler; the value is validated and recorded only. */
static ABI int32_t attr_protocol(GuestAttr **attr, int protocol) {
    if (!attr || !*attr || protocol < 0 || protocol > 2) return orbis_error(EINVAL);
    return 0;
}
static ABI int32_t attr_destroy(GuestAttr **attr) {
    if (!attr || !*attr) return orbis_error(EINVAL);
    free(*attr); *attr = NULL; return 0;
}
static ABI int32_t mutex_init(GuestMutex **out, GuestAttr **attr, const char *name) {
    (void)name;
    if (!out || (attr && !*attr)) return orbis_error(EINVAL);
    int type = attr ? (*attr)->type : 1;
    if (type < 1 || type > 4) return orbis_error(EINVAL);
    GuestMutex *mutex = calloc(1, sizeof(*mutex));
    if (!mutex) return orbis_error(ENOMEM);
    pthread_mutexattr_t native_attr;
    int e = pthread_mutexattr_init(&native_attr);
    if (e) { free(mutex); return orbis_error(e); }
    int native_type = type == 2 ? PTHREAD_MUTEX_RECURSIVE : type == 3 ? PTHREAD_MUTEX_NORMAL : PTHREAD_MUTEX_ERRORCHECK;
    e = pthread_mutexattr_settype(&native_attr, native_type);
    if (!e) e = pthread_mutex_init(&mutex->native, &native_attr);
    pthread_mutexattr_destroy(&native_attr);
    if (e) { free(mutex); return orbis_error(e); }
    mutex->magic = MUTEX_MAGIC; *out = mutex; ++created; return 0;
}
static pthread_mutex_t static_init = PTHREAD_MUTEX_INITIALIZER;
/* Statically initialized handles (0/1) are created once, even under contention. */
static int32_t ensure_mutex(GuestMutex **mutex) {
    if (!mutex) return orbis_error(EINVAL);
    uintptr_t value = __atomic_load_n((uintptr_t *)mutex, __ATOMIC_ACQUIRE);
    if (value == 2) return orbis_error(EINVAL);
    if (value >= 2) {
        const GuestMutex *m = (const GuestMutex *)value;
        if (value < 0x10000 || m->magic != MUTEX_MAGIC) {
            fprintf(stderr, "mutex: bad handle %p at %p\n", (void *)value, (void *)mutex);
            return orbis_error(EINVAL);
        }
        return 0;
    }
    pthread_mutex_lock(&static_init);
    int32_t e = 0;
    if ((uintptr_t)*mutex < 2) {
        GuestMutex *created_mutex = NULL;
        e = mutex_init(&created_mutex, NULL, NULL);
        if (!e) __atomic_store_n(mutex, created_mutex, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&static_init);
    return e;
}
static int32_t mutex_lock_impl(GuestMutex **mutex) {
    int32_t e = ensure_mutex(mutex);
    if (e) return e;
    GuestMutex *m = *mutex;
    int native = pthread_mutex_trylock(&m->native);
    if (native == EBUSY) {
        struct MutexWait *w = wait_begin(mutex);
        native = pthread_mutex_lock(&m->native);
        wait_end(w);
    }
    e = orbis_error(native);
    if (!e) { SET_OWNER(m, SELF_ID()); ++locks; }
    return e;
}
/* GOW3_WAIT_SITES: each export the guest calls measures, so its return address is the call site. */
static ABI int32_t mutex_lock(GuestMutex **mutex) {
    RUNTIME_WAIT_BEGIN();
    const int32_t e = mutex_lock_impl(mutex);
    RUNTIME_WAIT_END(9, 0);
    return e;
}
static ABI int32_t mutex_trylock(GuestMutex **mutex) {
    int32_t e = ensure_mutex(mutex);
    if (e) return e;
    e = orbis_error(pthread_mutex_trylock(&(*mutex)->native));
    if (!e) { SET_OWNER(*mutex, SELF_ID()); ++locks; }
    return e;
}
static ABI int32_t mutex_unlock(GuestMutex **mutex) {
    if (!mutex || (uintptr_t)*mutex == 2) return orbis_error(EINVAL);
    if ((uintptr_t)*mutex < 2) return orbis_error(EPERM);
    int32_t e = orbis_error(pthread_mutex_unlock(&(*mutex)->native));
    if (!e) ++unlocks;
    return e;
}
/* Destroyed mutexes are retired through a ring and only freed after many later destroys: a game
 * may destroy a mutex while another thread is still leaving an unlock or a condition wait on it
 * (the PS4 kernel tolerates it; freeing at once crashed inside winpthread with NpToolkit2). */
#define RETIRED 8192
static GuestMutex *retired[RETIRED];
static size_t retired_next;
static pthread_mutex_t retired_lock = PTHREAD_MUTEX_INITIALIZER;
static ABI int32_t mutex_destroy(GuestMutex **mutex) {
    if (!mutex || (uintptr_t)*mutex == 2) return orbis_error(EINVAL);
    if ((uintptr_t)*mutex < 2) return 0;
    GuestMutex *dead = *mutex;
    if (pthread_mutex_trylock(&dead->native)) return orbis_error(EBUSY); /* still held */
    pthread_mutex_unlock(&dead->native);
    dead->magic = 0x44656164u; /* retired: a later use is reported (ensure_mutex) */
    *mutex = (GuestMutex *)(uintptr_t)2;
    pthread_mutex_lock(&retired_lock);
    GuestMutex *oldest = retired[retired_next];
    retired[retired_next] = dead;
    retired_next = (retired_next + 1) % RETIRED;
    pthread_mutex_unlock(&retired_lock);
    if (oldest) {
        oldest->magic = 0;
        pthread_mutex_destroy(&oldest->native);
        free(oldest);
    }
    return 0;
}
static int deadline_after(struct timespec *end, uint64_t usec) {
    if (clock_gettime(CLOCK_REALTIME, end)) return errno;
    uint64_t ns = (uint64_t)end->tv_nsec + (usec % 1000000) * 1000;
    end->tv_sec += (time_t)(usec / 1000000 + ns / 1000000000);
    end->tv_nsec = (long)(ns % 1000000000);
    return 0;
}
static int32_t timed_error(int e) { return e == ETIMEDOUT ? (int32_t)UINT32_C(0x8002003c) : orbis_error(e); }
static ABI int32_t mutex_timedlock(GuestMutex **mutex, uint32_t usec) {
    int32_t e = ensure_mutex(mutex);
    if (e) return e;
    struct timespec end;
    if (deadline_after(&end, usec)) return orbis_error(EINVAL);
    e = timed_error(pthread_mutex_timedlock(&(*mutex)->native, &end));
    if (!e) { SET_OWNER(*mutex, SELF_ID()); ++locks; }
    return e;
}
/* Condition variables: opaque handles over host pthread_cond (CLOCK_REALTIME,
 * like FreeBSD's default), sharing the host mutex behind GuestMutex. */
/* seq: the WaitOnAddress word of the futex condition variables (futex_cond_wait). */
typedef struct { pthread_cond_t native; volatile int seq; uint8_t guest_view[0x40 - 12]; } GuestCond; /* sized like GuestMutex's note */
static size_t conds, waits, wakeups;
static ABI int32_t cond_init(GuestCond **out, void **attr, const char *name) {
    (void)attr; (void)name;
    if (!out) return orbis_error(EINVAL);
    GuestCond *c = calloc(1, sizeof(*c));
    if (!c) return orbis_error(ENOMEM);
    int e = pthread_cond_init(&c->native, NULL);
    if (e) { free(c); return orbis_error(e); }
    c->seq = 0;
    *out = c; ++conds; return 0;
}
static int32_t ensure_cond(GuestCond **cond) {
    if (!cond) return orbis_error(EINVAL);
    if (__atomic_load_n((uintptr_t *)cond, __ATOMIC_ACQUIRE) >= 2) return 0;
    pthread_mutex_lock(&static_init);
    int32_t e = 0;
    if ((uintptr_t)*cond < 2) {
        GuestCond *c = NULL;
        e = cond_init(&c, NULL, NULL);
        if (!e) __atomic_store_n(cond, c, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&static_init);
    return e;
}
static ABI int32_t cond_destroy(GuestCond **cond) {
    if (!cond) return orbis_error(EINVAL);
    if ((uintptr_t)*cond < 2) return 0;
    /* Retired like mutexes: a woken waiter may still be returning through it. */
    static GuestCond *retired_conds[RETIRED];
    static size_t next;
    GuestCond *dead = *cond;
    *cond = NULL;
    pthread_mutex_lock(&retired_lock);
    GuestCond *oldest = retired_conds[next];
    retired_conds[next] = dead;
    next = (next + 1) % RETIRED;
    pthread_mutex_unlock(&retired_lock);
    if (oldest) {
        pthread_cond_destroy(&oldest->native);
        free(oldest);
    }
    return 0;
}
/* From the Uncharted port (29 Oct 2026, default on there after A/B of 3 games x 3 CPU configs:
 * 1% lows up to +31%): guest condition variables as a sequence word waited on with WaitOnAddress
 * (wake = increment + WakeByAddress) instead of winpthreads' semaphore-based pthread_cond, which
 * is slow for the many signals and broadcasts of a job system. GOW3_FUTEX_COND=0: winpthreads. */
#ifdef _WIN32
static int futex_cond_enabled(void) {
    static int value = -1;
    if (value < 0) { const char *e = getenv("GOW3_FUTEX_COND"); value = !(e && e[0] == '0'); }
    return value;
}
/* 0 or ETIMEDOUT; the mutex is held again on return. end = CLOCK_REALTIME deadline or NULL. */
static int futex_cond_wait(GuestCond *c, GuestMutex *m, const struct timespec *end) {
    int seen = __atomic_load_n(&c->seq, __ATOMIC_ACQUIRE);
    DWORD ms = INFINITE;
    if (end) {
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        int64_t left = ((int64_t)end->tv_sec - (int64_t)now.tv_sec) * 1000000000LL + (end->tv_nsec - now.tv_nsec);
        if (left <= 0) return ETIMEDOUT;
        ms = (DWORD)((left + 999999) / 1000000);
    }
    SET_OWNER(m, 0);
    pthread_mutex_unlock(&m->native);
    BOOL woke = WaitOnAddress((volatile VOID *)&c->seq, &seen, sizeof(seen), ms);
    DWORD error = woke ? 0 : GetLastError();
    if (pthread_mutex_trylock(&m->native)) {
        struct MutexWait *w = wait_begin(&m);
        pthread_mutex_lock(&m->native);
        wait_end(w);
    }
    SET_OWNER(m, SELF_ID());
    if (!woke && error == ERROR_TIMEOUT && end) {
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        if (now.tv_sec > end->tv_sec || (now.tv_sec == end->tv_sec && now.tv_nsec >= end->tv_nsec)) return ETIMEDOUT;
    }
    return 0; /* woken, or early: a spurious wakeup */
}
static void futex_cond_wake(GuestCond *c, int all) {
    __atomic_add_fetch(&c->seq, 1, __ATOMIC_SEQ_CST);
    if (all) WakeByAddressAll((PVOID)&c->seq); else WakeByAddressSingle((PVOID)&c->seq);
}
#else
static int futex_cond_enabled(void) { return 0; }
static int futex_cond_wait(GuestCond *c, GuestMutex *m, const struct timespec *end) { (void)c; (void)m; (void)end; return EINVAL; }
static void futex_cond_wake(GuestCond *c, int all) { (void)c; (void)all; }
#endif
static int32_t cond_wait_impl(GuestCond **cond, GuestMutex **mutex) {
    int32_t e = ensure_cond(cond);
    if (e) return e;
    if (!mutex || (uintptr_t)*mutex < 3) return orbis_error(EINVAL);
    ++waits;
    return orbis_error(futex_cond_enabled() ? futex_cond_wait(*cond, *mutex, NULL)
                                            : pthread_cond_wait(&(*cond)->native, &(*mutex)->native));
}
static ABI int32_t cond_wait(GuestCond **cond, GuestMutex **mutex) {
    RUNTIME_WAIT_BEGIN();
    const int32_t e = cond_wait_impl(cond, mutex);
    RUNTIME_WAIT_END(5, 0);
    return e;
}
static int32_t cond_wait_until(GuestCond **cond, GuestMutex **mutex, const struct timespec *end) {
    int32_t e = ensure_cond(cond);
    if (e) return e;
    if (!mutex || (uintptr_t)*mutex < 3 || !end) return orbis_error(EINVAL);
    ++waits;
    return timed_error(futex_cond_enabled() ? futex_cond_wait(*cond, *mutex, end)
                                            : pthread_cond_timedwait(&(*cond)->native, &(*mutex)->native, end));
}
static ABI int32_t cond_timedwait(GuestCond **cond, GuestMutex **mutex, uint32_t usec) {
    struct timespec end;
    if (deadline_after(&end, usec)) return orbis_error(EINVAL);
    RUNTIME_WAIT_BEGIN();
    const int32_t e = cond_wait_until(cond, mutex, &end);
    RUNTIME_WAIT_END(6, (uint64_t)usec * 1000);
    return e;
}
static ABI int32_t cond_signal(GuestCond **cond) {
    int32_t e = ensure_cond(cond);
    if (e) return e;
    ++wakeups;
    if (futex_cond_enabled()) { futex_cond_wake(*cond, 0); return 0; }
    return orbis_error(pthread_cond_signal(&(*cond)->native));
}
static ABI int32_t cond_broadcast(GuestCond **cond) {
    int32_t e = ensure_cond(cond);
    if (e) return e;
    ++wakeups;
    if (futex_cond_enabled()) { futex_cond_wake(*cond, 1); return 0; }
    return orbis_error(pthread_cond_broadcast(&(*cond)->native));
}
/* PS4 struct timespec is {int64 sec, int64 nsec}, identical to Linux x86-64. */
typedef struct { int64_t sec, nsec; } GuestTimespec;
static int32_t cond_abs_timedwait_impl(GuestCond **cond, GuestMutex **mutex, const GuestTimespec *abs) {
    if (!abs || abs->nsec < 0 || abs->nsec >= 1000000000) return orbis_error(EINVAL);
    struct timespec end = {.tv_sec = (time_t)abs->sec, .tv_nsec = (long)abs->nsec};
    return cond_wait_until(cond, mutex, &end);
}
/* The time left until an absolute deadline (the clock pthread_cond_timedwait uses), for the report. */
static uint64_t until_deadline_ns(const GuestTimespec *abs) {
    if (!abs || !runtime_wait_sites_enabled()) return 0;
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    const int64_t left = (abs->sec - (int64_t)now.tv_sec) * 1000000000 + (abs->nsec - now.tv_nsec);
    return left > 0 ? (uint64_t)left : 0;
}
/* POSIX pthread APIs return positive guest errno values, unlike scePthread. */
static int32_t posix_result(int32_t result) { return result ? (int32_t)((uint32_t)result & 0xffff) : 0; }
static ABI int32_t posix_attr_init(GuestAttr **out) { return posix_result(attr_init(out)); }
static ABI int32_t posix_attr_type(GuestAttr **attr,int type) { return posix_result(attr_type(attr,type)); }
static ABI int32_t posix_attr_destroy(GuestAttr **attr) { return posix_result(attr_destroy(attr)); }
static ABI int32_t posix_mutex_init(GuestMutex **out,GuestAttr **attr) { return posix_result(mutex_init(out,attr,NULL)); }
static ABI int32_t posix_mutex_destroy(GuestMutex **m) { return posix_result(mutex_destroy(m)); }
static ABI int32_t posix_mutex_lock(GuestMutex **m) {
    RUNTIME_WAIT_BEGIN();
    const int32_t e = mutex_lock_impl(m);
    RUNTIME_WAIT_END(9, 0);
    return posix_result(e);
}
static ABI int32_t posix_mutex_trylock(GuestMutex **m) { return posix_result(mutex_trylock(m)); }
static ABI int32_t posix_mutex_unlock(GuestMutex **m) { return posix_result(mutex_unlock(m)); }
static ABI int32_t posix_cond_init(GuestCond **c, void **a) { return posix_result(cond_init(c, a, NULL)); }
static ABI int32_t posix_cond_destroy(GuestCond **c) { return posix_result(cond_destroy(c)); }
static ABI int32_t posix_cond_wait(GuestCond **c, GuestMutex **m) {
    RUNTIME_WAIT_BEGIN();
    const int32_t e = cond_wait_impl(c, m);
    RUNTIME_WAIT_END(5, 0);
    return posix_result(e);
}
static ABI int32_t posix_cond_timedwait(GuestCond **c, GuestMutex **m, const GuestTimespec *t) {
    const uint64_t requested = until_deadline_ns(t);
    RUNTIME_WAIT_BEGIN();
    const int32_t e = cond_abs_timedwait_impl(c, m, t);
    RUNTIME_WAIT_END(6, requested);
    return posix_result(e);
}
static ABI int32_t posix_cond_signal(GuestCond **c) { return posix_result(cond_signal(c)); }
static ABI int32_t posix_cond_broadcast(GuestCond **c) { return posix_result(cond_broadcast(c)); }
static ABI int32_t condattr_init(void **attr) {
    if (!attr) return (int32_t)0x80020016; /* EINVAL */
    *attr=calloc(1,16);
    return *attr ? 0 : (int32_t)0x8002000C; /* ENOMEM */
}
static ABI int32_t condattr_destroy(void **attr) {
    if (!attr || !*attr) return (int32_t)0x80020016;
    free(*attr); *attr=NULL; return 0;
}
uintptr_t runtime_mutex_resolve(const char *name) {
    if (!strcmp(name,"m5-2bsNfv7s#libkernel")) return (uintptr_t)condattr_init;
    if (!strcmp(name,"waPcxYiR3WA#libkernel")) return (uintptr_t)condattr_destroy;
    if (!strcmp(name,"0TyVk4MSLt0#libkernel")) return (uintptr_t)posix_cond_init;
    if (!strcmp(name,"RXXqi4CtF8w#libkernel")) return (uintptr_t)posix_cond_destroy;
    if (!strcmp(name,"Op8TBGY5KHg#libkernel")) return (uintptr_t)posix_cond_wait;
    if (!strcmp(name,"27bAgiJmOh0#libkernel")) return (uintptr_t)posix_cond_timedwait;
    if (!strcmp(name,"2MOy+rUfuhQ#libkernel")) return (uintptr_t)posix_cond_signal;
    if (!strcmp(name,"mkx2fVhNMsg#libkernel")) return (uintptr_t)posix_cond_broadcast;
    if (!strcmp(name,"2Tb92quprl0#libkernel")) return (uintptr_t)cond_init;
    if (!strcmp(name,"g+PZd2hiacg#libkernel")) return (uintptr_t)cond_destroy;
    if (!strcmp(name,"WKAXJ4XBPQ4#libkernel")) return (uintptr_t)cond_wait;
    if (!strcmp(name,"BmMjYxmew1w#libkernel")) return (uintptr_t)cond_timedwait;
    if (!strcmp(name,"kDh-NfxgMtE#libkernel")) return (uintptr_t)cond_signal;
    if (!strcmp(name,"JGgj7Uvrl+A#libkernel")) return (uintptr_t)cond_broadcast;
    if (!strcmp(name,"IafI2PxcPnQ#libkernel")) return (uintptr_t)mutex_timedlock;
    if (!strcmp(name,"dQHWEsJtoE4#libkernel")) return (uintptr_t)posix_attr_init;
    if (!strcmp(name,"mDmgMOGVUqg#libkernel")) return (uintptr_t)posix_attr_type;
    if (!strcmp(name,"HF7lK46xzjY#libkernel")) return (uintptr_t)posix_attr_destroy;
    if (!strcmp(name,"ttHNfU+qDBU#libkernel")) return (uintptr_t)posix_mutex_init;
    if (!strcmp(name,"ltCfaGr2JGE#libkernel")) return (uintptr_t)posix_mutex_destroy;
    if (!strcmp(name,"7H0iTOciTLo#libkernel")) return (uintptr_t)posix_mutex_lock;
    if (!strcmp(name,"K-jXhbt2gn4#libkernel")) return (uintptr_t)posix_mutex_trylock;
    if (!strcmp(name,"2Z+PpY6CaJg#libkernel")) return (uintptr_t)posix_mutex_unlock;
    if (!strcmp(name, "F8bUHwAG284#libkernel")) return (uintptr_t)attr_init;
    if (!strcmp(name, "iMp8QpE+XO4#libkernel")) return (uintptr_t)attr_type;
    if (!strcmp(name, "smWEktiyyG0#libkernel")) return (uintptr_t)attr_destroy;
    if (!strcmp(name, "1FGvU0i9saQ#libkernel")) return (uintptr_t)attr_protocol;
    if (!strcmp(name, "cmo1RIYva9o#libkernel")) return (uintptr_t)mutex_init;
    if (!strcmp(name, "9UK1vLZQft4#libkernel")) return (uintptr_t)mutex_lock;
    if (!strcmp(name, "upoVrzMHFeE#libkernel")) return (uintptr_t)mutex_trylock;
    if (!strcmp(name, "tn3VlD0hG60#libkernel")) return (uintptr_t)mutex_unlock;
    if (!strcmp(name, "2Of0f+3mhhE#libkernel")) return (uintptr_t)mutex_destroy;
    return 0;
}
void runtime_mutex_report(void) {
    printf("Runtime: mutexes created=%zu, locks=%zu, unlocks=%zu\n", created, locks, unlocks);
    printf("Runtime: condition variables created=%zu, waits=%zu, wakeups=%zu\n", conds, waits, wakeups);
}

