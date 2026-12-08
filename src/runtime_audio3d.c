/* libSceAudio3d (the PS4 3D audio mixer; Concrete Genie's brb driver needs it to start).
 *
 * Ports mix their objects to stereo: each object's PCM for the period (sceAudio3dObjectSetAttributes,
 * PCM attribute) is panned by its position and scaled by its gain; sceAudio3dPortAdvance closes the
 * period into the port's queue and sceAudio3dPortPush hands it on. A thread per port plays the
 * queue through a float stereo AudioOut port at real time (runtime_audio.c paces it); a blocking
 * push waits for room, like the PS4 mixer. AudioOut ports opened through Audio3d are ordinary
 * AudioOut ports. GOW3_AUDIO3D_TRACE=1 logs the first calls. */
#define _GNU_SOURCE
#include "runtime.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define E_NOT_READY ((int32_t)0x80EA0002)
#define E_OUT_OF_MEMORY ((int32_t)0x80EA0003)
#define E_OUT_OF_RESOURCES ((int32_t)0x80EA0004)
#define E_INVALID_PARAMETER ((int32_t)0x80EA0006)
#define E_INVALID_PORT ((int32_t)0x80EA0007)
#define E_INVALID_OBJECT ((int32_t)0x80EA0008)

enum { ATTR_PCM = 1, ATTR_PRIORITY = 2, ATTR_POSITION = 3, ATTR_SPREAD = 4, ATTR_GAIN = 5,
       ATTR_PASSTHROUGH = 6, ATTR_RESET_STATE = 7, ATTR_APP_SPECIFIC = 8, ATTR_AMBISONICS = 9,
       ATTR_RESTRICTED = 10, ATTR_OUTPUT_ROUTE = 11, ATTR_LATE_REVERB = 0x10001,
       ATTR_SPREAD_RADIUS = 0x10002, ATTR_SPREAD_HEIGHT = 0x10003 };

typedef struct {
    uint64_t size_this;
    uint32_t granularity, rate, max_objects, queue_depth, buffer_mode, pad, num_beds;
} OpenParams;
typedef struct { uint32_t id; int32_t pad; const void *value; uint64_t size; } Attribute;
typedef struct { uint32_t format; int32_t pad; const void *buffer; uint32_t samples; } Pcm;

#define PORTS 4
#define MAX_OBJECTS 512
#define MAX_FRAMES 2048
#define MAX_QUEUE 16

typedef struct {
    int used; float gain, x, y, z; uint32_t passthrough;
    int has_pcm; float pcm[MAX_FRAMES]; /* mono, this period */
} Object;
typedef struct {
    int used, stop; uint32_t frames, depth;
    Object *objects; uint32_t max_objects;
    float mix[MAX_FRAMES * 2];            /* the open period, stereo */
    float *queue; uint32_t head, count;   /* closed periods (Advance) */
    uint32_t pushed;                      /* of those, handed on (Push) */
    int32_t out;                          /* AudioOut port */
    pthread_t thread; pthread_mutex_t lock; pthread_cond_t changed;
} Port;
static Port ports[PORTS];
static pthread_mutex_t ports_lock = PTHREAD_MUTEX_INITIALIZER;
static int trace = -1;
static int tracing(void) {
    if (trace < 0) { const char *e = getenv("GOW3_AUDIO3D_TRACE"); trace = e && e[0] == '1' ? 200 : 0; }
    return trace > 0 && trace--;
}
static Port *port_of(uint32_t id) { return id < PORTS && ports[id].used ? &ports[id] : NULL; }

static void *player(void *arg) {
    Port *p = arg;
    float buffer[MAX_FRAMES * 2];
    pthread_mutex_lock(&p->lock);
    while (!p->stop) {
        int have = p->pushed > 0;
        if (have) {
            memcpy(buffer, p->queue + (size_t)p->head * p->frames * 2, sizeof(float) * p->frames * 2);
            p->head = (p->head + 1) % p->depth; --p->count; --p->pushed;
            pthread_cond_broadcast(&p->changed);
        }
        pthread_mutex_unlock(&p->lock);
        /* Nothing pushed in time: silence keeps the device clock (and the game's) running. */
        if (!have) memset(buffer, 0, sizeof(float) * p->frames * 2);
        runtime_audio_output(p->out, buffer);
        pthread_mutex_lock(&p->lock);
    }
    pthread_mutex_unlock(&p->lock);
    return NULL;
}

static ABI int32_t a3d_initialize(int64_t reserved) {
    (void)reserved;
    printf("Runtime: Audio3d initialized (stereo object mixer)\n");
    return 0;
}
static ABI int32_t a3d_terminate(void) { return 0; }
static ABI int32_t a3d_port_open(int32_t user, const OpenParams *params, uint32_t *id) {
    (void)user;
    if (!params || !id) return E_INVALID_PARAMETER;
    uint32_t frames = params->granularity ? params->granularity : 256;
    uint32_t depth = params->queue_depth ? params->queue_depth : 2;
    if (frames > MAX_FRAMES || (frames & 0xff)) return E_INVALID_PARAMETER;
    if (depth > MAX_QUEUE) depth = MAX_QUEUE;
    pthread_mutex_lock(&ports_lock);
    int slot = -1;
    for (int i = 0; i < PORTS; ++i) if (!ports[i].used) { slot = i; break; }
    if (slot < 0) { pthread_mutex_unlock(&ports_lock); return E_OUT_OF_RESOURCES; }
    Port *p = &ports[slot];
    memset(p, 0, sizeof(*p));
    p->frames = frames; p->depth = depth;
    p->max_objects = params->max_objects && params->max_objects < MAX_OBJECTS ? params->max_objects : MAX_OBJECTS;
    p->objects = calloc(p->max_objects, sizeof(Object));
    p->queue = calloc((size_t)depth * frames * 2, sizeof(float));
    /* AudioOut type 126 (Audio3d), float stereo (format 4), 48 kHz. */
    p->out = runtime_audio_open(0, 126, 0, frames, 48000, 4);
    if (!p->objects || !p->queue || p->out < 0) {
        int32_t error = p->out < 0 ? p->out : E_OUT_OF_MEMORY;
        free(p->objects); free(p->queue);
        pthread_mutex_unlock(&ports_lock);
        fprintf(stderr, "Audio3d: port open failed (%#x)\n", (unsigned)error);
        return error;
    }
    pthread_mutex_init(&p->lock, NULL);
    pthread_cond_init(&p->changed, NULL);
    p->used = 1;
    pthread_create(&p->thread, NULL, player, p);
    pthread_mutex_unlock(&ports_lock);
    printf("Runtime: Audio3d port %d opened (granularity %u, rate %u, %u objects, queue %u, buffer mode %u, %u beds)\n",
           slot, params->granularity, params->rate, params->max_objects, params->queue_depth,
           params->buffer_mode, params->num_beds);
    *id = (uint32_t)slot;
    return 0;
}
static ABI int32_t a3d_port_close(uint32_t id) {
    pthread_mutex_lock(&ports_lock);
    Port *p = port_of(id);
    if (!p) { pthread_mutex_unlock(&ports_lock); return E_INVALID_PORT; }
    pthread_mutex_lock(&p->lock);
    p->stop = 1;
    pthread_cond_broadcast(&p->changed);
    pthread_mutex_unlock(&p->lock);
    pthread_join(p->thread, NULL);
    runtime_audio_close(p->out);
    free(p->objects); free(p->queue);
    p->used = 0;
    pthread_mutex_unlock(&ports_lock);
    return 0;
}
static const uint32_t supported[] = { ATTR_PCM, ATTR_PRIORITY, ATTR_POSITION, ATTR_SPREAD, ATTR_GAIN,
                                      ATTR_PASSTHROUGH, ATTR_RESET_STATE, ATTR_APP_SPECIFIC,
                                      ATTR_RESTRICTED, ATTR_OUTPUT_ROUTE, ATTR_LATE_REVERB,
                                      ATTR_SPREAD_RADIUS, ATTR_SPREAD_HEIGHT };
static ABI int32_t a3d_attributes_supported(uint32_t id, uint32_t *list, uint32_t *count) {
    if (!port_of(id)) return E_INVALID_PORT;
    if (!count) return E_INVALID_PARAMETER;
    const uint32_t n = sizeof(supported) / sizeof(*supported);
    if (list) memcpy(list, supported, sizeof(uint32_t) * (*count < n ? *count : n));
    *count = n;
    return 0;
}
static ABI int32_t a3d_port_set_attribute(uint32_t id, uint32_t attribute, const void *value, uint64_t size) {
    (void)value;
    if (tracing()) fprintf(stderr, "Audio3d: port %u attribute %#x (%llu bytes)\n", id, attribute, (unsigned long long)size);
    return port_of(id) ? 0 : E_INVALID_PORT;
}
static ABI int32_t a3d_object_reserve(uint32_t id, uint32_t *object) {
    Port *p = port_of(id);
    if (!p) return E_INVALID_PORT;
    if (!object) return E_INVALID_PARAMETER;
    pthread_mutex_lock(&p->lock);
    for (uint32_t i = 0; i < p->max_objects; ++i) if (!p->objects[i].used) {
        Object *o = &p->objects[i];
        memset(o, 0, sizeof(*o));
        o->used = 1; o->gain = 1.0f; o->z = 1.0f;
        pthread_mutex_unlock(&p->lock);
        *object = i;
        return 0;
    }
    pthread_mutex_unlock(&p->lock);
    return E_OUT_OF_RESOURCES;
}
static ABI int32_t a3d_object_unreserve(uint32_t id, uint32_t object) {
    Port *p = port_of(id);
    if (!p) return E_INVALID_PORT;
    if (object >= p->max_objects || !p->objects[object].used) return E_INVALID_OBJECT;
    p->objects[object].used = 0;
    return 0;
}
static float sample_of(const Pcm *pcm, uint32_t i) {
    if (pcm->format == 1) { float v; memcpy(&v, (const char *)pcm->buffer + i * 4, 4); return v; }
    int16_t v; memcpy(&v, (const char *)pcm->buffer + i * 2, 2); return v / 32768.0f;
}
static ABI int32_t a3d_object_set_attributes(uint32_t id, uint32_t object, uint64_t count, const Attribute *attributes) {
    Port *p = port_of(id);
    if (!p) return E_INVALID_PORT;
    if (object >= p->max_objects || !p->objects[object].used) return E_INVALID_OBJECT;
    if (count && !attributes) return E_INVALID_PARAMETER;
    Object *o = &p->objects[object];
    pthread_mutex_lock(&p->lock);
    for (uint64_t a = 0; a < count; ++a) {
        const Attribute *at = &attributes[a];
        if (tracing()) fprintf(stderr, "Audio3d: object %u attribute %#x (%llu bytes)\n", object, at->id, (unsigned long long)at->size);
        switch (at->id) {
        case ATTR_PCM:
            if (at->value && at->size >= sizeof(Pcm)) {
                const Pcm *pcm = at->value;
                uint32_t n = pcm->samples < p->frames ? pcm->samples : p->frames;
                if (pcm->buffer && pcm->format <= 1) {
                    for (uint32_t i = 0; i < n; ++i) o->pcm[i] = sample_of(pcm, i);
                    for (uint32_t i = n; i < p->frames; ++i) o->pcm[i] = 0;
                    o->has_pcm = 1;
                }
            }
            break;
        case ATTR_POSITION:
            if (at->value && at->size >= 12) { const float *v = at->value; o->x = v[0]; o->y = v[1]; o->z = v[2]; }
            break;
        case ATTR_GAIN:
            if (at->value && at->size >= 4) memcpy(&o->gain, at->value, 4);
            break;
        case ATTR_PASSTHROUGH:
            if (at->value && at->size >= 4) memcpy(&o->passthrough, at->value, 4);
            break;
        case ATTR_RESET_STATE:
            o->gain = 1.0f; o->x = o->y = 0; o->z = 1.0f; o->passthrough = 0; o->has_pcm = 0;
            break;
        default:
            break;
        }
    }
    pthread_mutex_unlock(&p->lock);
    return 0;
}
/* Stereo pan of a listener-space position (x right, z ahead): equal power, never fully one side. */
static void pan(const Object *o, float *left, float *right) {
    if (o->passthrough == 1) { *left = 1; *right = 0; return; }
    if (o->passthrough == 2) { *left = 0; *right = 1; return; }
    const float d = sqrtf(o->x * o->x + o->y * o->y + o->z * o->z);
    const float s = d > 1e-6f ? o->x / d : 0.0f;               /* -1 left .. 1 right */
    const float angle = (0.5f + 0.4f * s) * 1.5707963f;        /* 0.1 .. 0.9 of the arc */
    *left = cosf(angle) * 1.41421356f * 0.7071f;
    *right = sinf(angle) * 1.41421356f * 0.7071f;
}
static ABI int32_t a3d_port_advance(uint32_t id) {
    Port *p = port_of(id);
    if (!p) return E_INVALID_PORT;
    pthread_mutex_lock(&p->lock);
    if (p->count == p->depth) { pthread_mutex_unlock(&p->lock); return E_NOT_READY; }
    memset(p->mix, 0, sizeof(float) * p->frames * 2);
    for (uint32_t i = 0; i < p->max_objects; ++i) {
        Object *o = &p->objects[i];
        if (!o->used || !o->has_pcm) continue;
        float l, r; pan(o, &l, &r);
        l *= o->gain; r *= o->gain;
        for (uint32_t f = 0; f < p->frames; ++f) { p->mix[f * 2] += o->pcm[f] * l; p->mix[f * 2 + 1] += o->pcm[f] * r; }
        o->has_pcm = 0; /* PCM is per period */
    }
    for (uint32_t f = 0; f < p->frames * 2; ++f) {
        float v = p->mix[f];
        p->mix[f] = v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
    }
    const uint32_t tail = (p->head + p->count) % p->depth;
    memcpy(p->queue + (size_t)tail * p->frames * 2, p->mix, sizeof(float) * p->frames * 2);
    ++p->count;
    pthread_mutex_unlock(&p->lock);
    return 0;
}
/* blocking 1 (sync): returns once the queue has room for the next period. */
static ABI int32_t a3d_port_push(uint32_t id, uint32_t blocking) {
    Port *p = port_of(id);
    if (!p) return E_INVALID_PORT;
    pthread_mutex_lock(&p->lock);
    p->pushed = p->count;
    pthread_cond_broadcast(&p->changed);
    if (blocking) while (!p->stop && p->count >= p->depth) pthread_cond_wait(&p->changed, &p->lock);
    pthread_mutex_unlock(&p->lock);
    return 0;
}
static ABI int32_t a3d_audioout_open(uint32_t id, int32_t user, int32_t type, int32_t index, uint32_t length,
                                     uint32_t freq, uint32_t param) {
    if (!port_of(id)) return E_INVALID_PORT;
    const int32_t handle = runtime_audio_open(user, type, index, length, freq, param);
    printf("Runtime: Audio3d AudioOut port (type %d, %u frames, format %u) -> %#x\n", type, length, param & 0xff,
           (unsigned)handle);
    return handle;
}
static ABI int32_t a3d_audioout_close(int32_t handle) { return runtime_audio_close(handle); }
static ABI int32_t a3d_audioout_outputs(const void *params, uint32_t count) { return runtime_audio_outputs(params, count); }

static const RuntimeExport exports[] = {
    {"sceAudio3dInitialize", a3d_initialize}, {"sceAudio3dTerminate", a3d_terminate},
    {"sceAudio3dPortOpen", a3d_port_open}, {"sceAudio3dPortClose", a3d_port_close},
    {"sceAudio3dPortGetAttributesSupported", a3d_attributes_supported},
    {"sceAudio3dPortSetAttribute", a3d_port_set_attribute},
    {"sceAudio3dPortAdvance", a3d_port_advance}, {"sceAudio3dPortPush", a3d_port_push},
    {"sceAudio3dObjectReserve", a3d_object_reserve}, {"sceAudio3dObjectUnreserve", a3d_object_unreserve},
    {"sceAudio3dObjectSetAttributes", a3d_object_set_attributes},
    {"sceAudio3dAudioOutOpen", a3d_audioout_open}, {"sceAudio3dAudioOutClose", a3d_audioout_close},
    {"sceAudio3dAudioOutOutputs", a3d_audioout_outputs},
};
uintptr_t runtime_audio3d_resolve(const char *name) { return RUNTIME_LOOKUP(exports, name); }
