/* Recomp Achievements (third_party/RecompAchievements): the game's trophy unlocks, passed on to
 * RecompLauncher as native achievements with their trophy ids. The launcher hosts the list that
 * names them; the trophy file in the copy is encrypted, so the runtime sends ids only.
 *
 * Started without RecompLauncher (no RL_SESSION) the library does nothing, and no thread is made.
 * RL_ACH_TEST=1 (or a list file) shows every message on the console without the launcher.
 * Builds without GOW3_ACHIEVEMENTS (unit tests, the Linux shared-library build) keep the calls
 * as no-ops. */
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>

#ifdef GOW3_ACHIEVEMENTS
#include <rl_achievements.h>
#include <pthread.h>
#include <time.h>

static pthread_once_t once = PTHREAD_ONCE_INIT;
static int active;

/* The library hears from the launcher (and finds it again after a drop) in rl_ach_frame. The
 * game's frames are on the GPU side, so a host thread calls it at about 60 Hz instead. */
static void *frames(void *unused) {
    (void)unused;
    const struct timespec tick = {0, 16666667};
    for (;;) {
        rl_ach_frame();
        nanosleep(&tick, NULL);
    }
    return NULL;
}

static void start(void) {
    const char *session = getenv("RL_SESSION"), *test = getenv("RL_ACH_TEST");
    if (!(session && *session) && !(test && *test)) return;
    int connected = rl_ach_init("", NULL, NULL);   /* trophies only: no console memory rules */
    pthread_t thread;
    if (!pthread_create(&thread, NULL, frames, NULL)) pthread_detach(thread);
    active = 1;
    printf("Achievements: Recomp Achievements %s\n",
           connected ? "connected to RecompLauncher" : "in test mode (RL_ACH_TEST)");
}

void runtime_achievements_start(void) { pthread_once(&once, start); }

void runtime_achievements_trophy(int32_t id) {
    pthread_once(&once, start);
    if (active && id >= 0) rl_ach_native((uint32_t)id);
}

void runtime_achievements_save_loaded(void) {
    pthread_once(&once, start);
    if (active) rl_ach_save_loaded();
}
#else
void runtime_achievements_start(void) {}
void runtime_achievements_trophy(int32_t id) { (void)id; }
void runtime_achievements_save_loaded(void) {}
#endif
