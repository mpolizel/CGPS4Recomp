/* libScePad on SDL3 gamepads, with a keyboard fallback. SDL events are pumped
 * by the window thread (gpu/shim/window.cpp); here state is only sampled.
 *
 * Default keyboard layout (GOW3_KEY_MAP changes the buttons, see apply_button_map):
 *   WASD left stick, arrow keys right stick, Space Cross, LShift Circle,
 *   E Square, Q Triangle, 1 L1, 3 R1, R L2, F R2, Z L3, C R3,
 *   Enter Options, Tab left touchpad, Backspace right touchpad,
 *   IJKL d-pad (I up, K down, J left, L right). */
#define _GNU_SOURCE
#include "runtime.h"
#include "gpu/gow3gpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <SDL3/SDL.h>
#include <sys/stat.h>
#include <unistd.h>
#include <math.h>

#define ERR_INVALID_ARG ((int32_t)0x80920001)
#define ERR_INVALID_HANDLE ((int32_t)0x80920003)
#define ERR_ALREADY_OPENED ((int32_t)0x80920004)
#define ERR_NOT_INITIALIZED ((int32_t)0x80920005)
#define PAD_HANDLE 1

enum {
    BTN_L3=0x2, BTN_R3=0x4, BTN_OPTIONS=0x8, BTN_UP=0x10, BTN_RIGHT=0x20, BTN_DOWN=0x40, BTN_LEFT=0x80,
    BTN_L2=0x100, BTN_R2=0x200, BTN_L1=0x400, BTN_R1=0x800, BTN_TRIANGLE=0x1000, BTN_CIRCLE=0x2000,
    BTN_CROSS=0x4000, BTN_SQUARE=0x8000, BTN_TOUCHPAD=0x100000,
};
typedef struct { uint16_t x, y; uint8_t id, reserve[3]; } PadTouch;
typedef struct {
    uint32_t buttons;
    uint8_t left_x, left_y, right_x, right_y;
    uint8_t l2, r2, analog_padding[2];
    float orientation[4], acceleration[3], angular_velocity[3];
    uint8_t touch_count, touch_reserve[3];
    uint32_t touch_held_time;
    PadTouch touches[2];
    uint8_t connected, pad0[3];
    uint64_t timestamp;
    uint8_t extension[16];
    uint8_t connected_count, reserve[2], unique_length, unique[12];
} PadData;
typedef struct {
    float pixel_density; uint16_t resolution_x, resolution_y;
    uint8_t dead_zone_left, dead_zone_right, connection_type, connected_count;
    uint8_t connected, pad[3];
    int32_t device_class;
    uint8_t reserve[8];
} ControllerInfo;
_Static_assert(sizeof(PadData)==120,"OrbisPadData layout");
_Static_assert(sizeof(PadTouch)==8,"OrbisPadTouch layout");
_Static_assert(__builtin_offsetof(PadData,touches)==60,"OrbisPadData touch offset");
_Static_assert(__builtin_offsetof(PadData,timestamp)==80,"OrbisPadData timestamp offset");
_Static_assert(sizeof(ControllerInfo)==28,"OrbisPadControllerInformation layout");

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static int initialized, opened, sdl_ready;
#define MAX_GAMEPADS 8
static SDL_Gamepad *gamepads[MAX_GAMEPADS];
static int gamepad_count;
static uint64_t gamepad_scan_us;
static size_t reads;
static uint8_t connected_count;

static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000000u+(uint64_t)t.tv_nsec/1000u; }
static uint8_t axis(int16_t v) { int x=(v+32768)>>8; return (uint8_t)(x<0 ? 0 : x>255 ? 255 : x); }
static uint8_t trigger(int16_t v) { int x=v>>7; return (uint8_t)(x<0 ? 0 : x>255 ? 255 : x); }
static uint16_t touch_axis(float v, int max) {
    return (uint16_t)(v<=0.0f ? 0 : v>=1.0f ? max : (int)(v*max+0.5f));
}
static void touch_click(PadData *d, int right) {
    d->buttons|=BTN_TOUCHPAD;
    d->touch_count=1;
    d->touches[0]=(PadTouch){.x=right ? 1440 : 480,.y=471,.id=0};
}

/* The motion sensors of the open gamepads (DualShock 4, DualSense, Switch Pro...). SDL gives every
 * gyroscope and accelerometer sample as an event, in the PS4's axes (x right, y up, z toward the
 * player), in rad/s and m/s2. A watch adds them up as they come (a pad sends up to 1000 a second,
 * the game reads 60), in its own lock: SDL calls it from whichever thread pumps the events.
 * The orientation turns with the gyroscope; gravity slowly corrects its tilt. */
typedef struct { float x, y, z, w; } Quat;
typedef struct {
    SDL_JoystickID id;
    int has_accel, has_gyro_sample;
    Quat q, reference;          /* pad to world; the pose scePadResetOrientation made the centre */
    float accel[3], rate[3];    /* m/s2; rad/s less the bias */
    float turned[3], turned_s;  /* turn and time since the last read: their quotient is the mean rate */
    float bias[3], still_min[3], still_max[3], still_sum[3], still_s; int still_count;
    uint64_t last_ns;
} Motion;
static Motion motions[MAX_GAMEPADS];
static pthread_mutex_t motion_lock=PTHREAD_MUTEX_INITIALIZER;
static SDL_JoystickID motion_active; /* the pad used last */
#define GRAVITY 9.80665f

static Quat quat_mul(Quat a, Quat b) {
    return (Quat){a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y, a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
                  a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w, a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
static Quat quat_unit(Quat q) {
    const float n=sqrtf(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    return n>1e-6f ? (Quat){q.x/n,q.y/n,q.z/n,q.w/n} : (Quat){0,0,0,1};
}
/* World up (0,1,0) in the pad's frame. */
static void quat_up(Quat q, float up[3]) {
    up[0]=2.0f*(q.x*q.y+q.w*q.z); up[1]=1.0f-2.0f*(q.x*q.x+q.z*q.z); up[2]=2.0f*(q.y*q.z-q.w*q.x);
}
/* The error between the measured and the assumed up, as a turn of the pad; 0 while the pad is
 * shaken (the accelerometer then shows more than gravity). */
static int motion_tilt_error(const Motion *m, float error[3]) {
    const float *a=m->accel, n=sqrtf(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]);
    if (!m->has_accel || n<0.85f*GRAVITY || n>1.15f*GRAVITY) return 0;
    float up[3]; quat_up(m->q,up);
    error[0]=(a[1]*up[2]-a[2]*up[1])/n; error[1]=(a[2]*up[0]-a[0]*up[2])/n; error[2]=(a[0]*up[1]-a[1]*up[0])/n;
    return 1;
}
/* A pad lying still for a second shows its gyroscope's bias (a hand never holds it that still). */
static void motion_bias(Motion *m, const float gyro[3], float dt) {
    int still=1;
    for (int i=0;i<3;++i) {
        if (!m->still_count || gyro[i]<m->still_min[i]) m->still_min[i]=gyro[i];
        if (!m->still_count || gyro[i]>m->still_max[i]) m->still_max[i]=gyro[i];
        if (m->still_max[i]-m->still_min[i]>0.015f || fabsf(gyro[i])>0.15f) still=0;
    }
    if (!still) { m->still_count=0; m->still_s=0; memset(m->still_sum,0,sizeof(m->still_sum)); return; }
    for (int i=0;i<3;++i) m->still_sum[i]+=gyro[i];
    ++m->still_count; m->still_s+=dt;
    if (m->still_s<1.0f) return;
    for (int i=0;i<3;++i) m->bias[i]=m->still_sum[i]/(float)m->still_count;
    m->still_count=0; m->still_s=0; memset(m->still_sum,0,sizeof(m->still_sum));
}
static void motion_gyro(Motion *m, const float gyro[3], uint64_t ns) {
    float dt=m->last_ns && ns>m->last_ns ? (float)(ns-m->last_ns)*1e-9f : 0.0f;
    m->last_ns=ns;
    if (dt>0.1f) dt=0.0f;
    motion_bias(m,gyro,dt);
    for (int i=0;i<3;++i) { m->rate[i]=gyro[i]-m->bias[i]; m->turned[i]+=m->rate[i]*dt; }
    m->turned_s+=dt;
    float turn[3]={m->rate[0]*dt,m->rate[1]*dt,m->rate[2]*dt}, error[3];
    if (motion_tilt_error(m,error)) {
        if (!m->has_gyro_sample) { /* start at the tilt the pad is held in */
            for (int step=0;step<200 && motion_tilt_error(m,error);++step)
                m->q=quat_unit(quat_mul(m->q,(Quat){error[0]*0.25f,error[1]*0.25f,error[2]*0.25f,1.0f}));
            m->has_gyro_sample=1;
        } else for (int i=0;i<3;++i) turn[i]+=error[i]*0.5f*dt;
    } else if (!m->has_accel) m->has_gyro_sample=1;
    const float angle=sqrtf(turn[0]*turn[0]+turn[1]*turn[1]+turn[2]*turn[2]);
    const float s=angle>1e-6f ? sinf(angle*0.5f)/angle : 0.5f;
    m->q=quat_unit(quat_mul(m->q,(Quat){turn[0]*s,turn[1]*s,turn[2]*s,cosf(angle*0.5f)}));
}
static Motion *find_motion(SDL_JoystickID id) {
    for (int i=0;id && i<MAX_GAMEPADS;++i) if (motions[i].id==id) return &motions[i];
    return NULL;
}
static bool SDLCALL motion_watch(void *user, SDL_Event *event) {
    (void)user;
    if (event->type!=SDL_EVENT_GAMEPAD_SENSOR_UPDATE) return true;
    const SDL_GamepadSensorEvent *e=&event->gsensor;
    pthread_mutex_lock(&motion_lock);
    Motion *m=find_motion(e->which);
    if (m && e->sensor==SDL_SENSOR_ACCEL) { memcpy(m->accel,e->data,sizeof(m->accel)); m->has_accel=1; }
    else if (m && e->sensor==SDL_SENSOR_GYRO) motion_gyro(m,e->data,e->sensor_timestamp ? e->sensor_timestamp : e->timestamp);
    pthread_mutex_unlock(&motion_lock);
    return true;
}
/* Turns a new pad's sensors on; 1 when it has a gyroscope. */
static int motion_open(SDL_Gamepad *g) {
    static int watching;
    if (!SDL_GamepadHasSensor(g,SDL_SENSOR_GYRO)) return 0;
    if (!watching) watching=SDL_AddEventWatch(motion_watch,NULL);
    const SDL_JoystickID id=SDL_GetGamepadID(g);
    int added=0;
    pthread_mutex_lock(&motion_lock);
    for (int i=0;i<MAX_GAMEPADS && !added;++i) if (!motions[i].id) {
        motions[i]=(Motion){.id=id,.q={0,0,0,1},.reference={0,0,0,1}}; added=1;
    }
    pthread_mutex_unlock(&motion_lock);
    if (SDL_GamepadHasSensor(g,SDL_SENSOR_ACCEL)) SDL_SetGamepadSensorEnabled(g,SDL_SENSOR_ACCEL,true);
    if (added && SDL_SetGamepadSensorEnabled(g,SDL_SENSOR_GYRO,true)) return 1;
    printf("Runtime: the motion sensor of %s could not be turned on: %s\n",SDL_GetGamepadName(g),SDL_GetError());
    pthread_mutex_lock(&motion_lock);
    Motion *m=added ? find_motion(id) : NULL;
    if (m) m->id=0;
    pthread_mutex_unlock(&motion_lock);
    return 0;
}
static void motion_close(SDL_JoystickID id) {
    pthread_mutex_lock(&motion_lock);
    Motion *m=find_motion(id);
    if (m) m->id=0;
    pthread_mutex_unlock(&motion_lock);
    if (motion_active==id) motion_active=0;
}

/* Joysticks SDL has no gamepad mapping for are named once in the log (they cannot be read). */
static void report_unmapped_joysticks(void) {
    static SDL_JoystickID reported[16];
    static int reported_count;
    int count=0;
    SDL_JoystickID *ids=SDL_GetJoysticks(&count);
    for (int i=0;ids && i<count;++i) {
        if (SDL_IsGamepad(ids[i])) continue;
        int seen=0;
        for (int j=0;j<reported_count;++j) seen|=reported[j]==ids[i];
        if (seen || reported_count==16) continue;
        reported[reported_count++]=ids[i];
        const char *name=SDL_GetJoystickNameForID(ids[i]);
        printf("Runtime: joystick without a gamepad mapping (not used): %s (USB %04x:%04x)\n",name ? name : "?",
               SDL_GetJoystickVendorForID(ids[i]),SDL_GetJoystickProductForID(ids[i]));
    }
    SDL_free(ids);
}
/* Opens every gamepad SDL knows about and returns how many are open; called under lock. All of
 * them are read: with only the first one, a second device listed before the pad in use (a
 * virtual pad, a wheel, a receiver) left that pad unread (issue #25). */
static int current_gamepads(void) {
    if (!sdl_ready) { /* hotplug hints, as in gpu/shim/window.cpp (whichever starts SDL first) */
        SDL_SetHint(SDL_HINT_JOYSTICK_THREAD,"1");
        if (!access("/run/.containerenv",F_OK) || !access("/.dockerenv",F_OK)) {
            SDL_SetHint("SDL_JOYSTICK_DISABLE_UDEV","1");
            SDL_SetHint(SDL_HINT_HIDAPI_UDEV,"0");
        }
    }
    if (!sdl_ready) sdl_ready = SDL_WasInit(SDL_INIT_GAMEPAD) ? 1 : SDL_InitSubSystem(SDL_INIT_GAMEPAD) ? 1 : -1;
    if (sdl_ready<0) return 0;
    int open=0;
    for (int i=0;i<gamepad_count;++i) {
        if (SDL_GamepadConnected(gamepads[i])) { gamepads[open++]=gamepads[i]; continue; }
        printf("Runtime: gamepad disconnected: %s\n",SDL_GetGamepadName(gamepads[i]));
        motion_close(SDL_GetGamepadID(gamepads[i]));
        SDL_CloseGamepad(gamepads[i]);
    }
    gamepad_count=open;
    /* New pads: looked for once a second (and at once while none is open). */
    const uint64_t now=now_us();
    if (gamepad_count && now-gamepad_scan_us<1000000u) return gamepad_count;
    gamepad_scan_us=now;
    int count=0;
    SDL_JoystickID *ids=SDL_GetGamepads(&count);
    for (int i=0;ids && i<count && gamepad_count<MAX_GAMEPADS;++i) {
        if (SDL_GetGamepadFromID(ids[i])) continue;
        SDL_Gamepad *g=SDL_OpenGamepad(ids[i]);
        if (!g) { printf("Runtime: gamepad %s could not be opened: %s\n",SDL_GetGamepadNameForID(ids[i]),SDL_GetError()); continue; }
        gamepads[gamepad_count++]=g;
        ++connected_count;
        printf("Runtime: gamepad connected: %s (USB %04x:%04x, %d open, motion sensor: %s)\n",SDL_GetGamepadName(g),
               SDL_GetGamepadVendor(g),SDL_GetGamepadProduct(g),gamepad_count,motion_open(g) ? "yes" : "no");
    }
    SDL_free(ids);
    report_unmapped_joysticks();
    return gamepad_count;
}
/* Button sources: a host button or key and the PS4 button it presses. The defaults below can be
 * changed per PS4 button with GOW3_PAD_MAP (gamepad) and GOW3_KEY_MAP (keyboard), e.g.
 * GOW3_KEY_MAP="cross=Q,square=Left Shift" or GOW3_PAD_MAP="cross=b,circle=a": comma-separated
 * <ps4 button>=<SDL key or gamepad button name>. A mapped PS4 button loses its default sources.
 * Sticks, triggers and the overlay shortcuts are not remapped. */
static const struct { const char *name; uint32_t ps; } ps_names[]={
    {"cross",BTN_CROSS}, {"circle",BTN_CIRCLE}, {"square",BTN_SQUARE}, {"triangle",BTN_TRIANGLE},
    {"l1",BTN_L1}, {"r1",BTN_R1}, {"l2",BTN_L2}, {"r2",BTN_R2}, {"l3",BTN_L3}, {"r3",BTN_R3},
    {"options",BTN_OPTIONS}, {"touchpad",BTN_TOUCHPAD},
    {"up",BTN_UP}, {"down",BTN_DOWN}, {"left",BTN_LEFT}, {"right",BTN_RIGHT},
};
typedef struct { int source; uint32_t ps; } ButtonSource;
typedef struct { ButtonSource entries[48]; size_t count; } ButtonMap;
static ButtonMap pad_map={{
    {SDL_GAMEPAD_BUTTON_SOUTH,BTN_CROSS}, {SDL_GAMEPAD_BUTTON_EAST,BTN_CIRCLE},
    {SDL_GAMEPAD_BUTTON_WEST,BTN_SQUARE}, {SDL_GAMEPAD_BUTTON_NORTH,BTN_TRIANGLE},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,BTN_L1}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,BTN_R1},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK,BTN_L3}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK,BTN_R3},
    {SDL_GAMEPAD_BUTTON_START,BTN_OPTIONS}, {SDL_GAMEPAD_BUTTON_BACK,BTN_TOUCHPAD},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD,BTN_TOUCHPAD},
    {SDL_GAMEPAD_BUTTON_DPAD_UP,BTN_UP}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN,BTN_DOWN},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT,BTN_LEFT}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT,BTN_RIGHT},
},15};
static ButtonMap key_map={{
    {SDL_SCANCODE_SPACE,BTN_CROSS}, {SDL_SCANCODE_LSHIFT,BTN_CIRCLE}, {SDL_SCANCODE_E,BTN_SQUARE},
    {SDL_SCANCODE_Q,BTN_TRIANGLE}, {SDL_SCANCODE_1,BTN_L1}, {SDL_SCANCODE_3,BTN_R1},
    {SDL_SCANCODE_R,BTN_L2}, {SDL_SCANCODE_F,BTN_R2}, {SDL_SCANCODE_Z,BTN_L3}, {SDL_SCANCODE_C,BTN_R3},
    {SDL_SCANCODE_RETURN,BTN_OPTIONS},
    {SDL_SCANCODE_I,BTN_UP}, {SDL_SCANCODE_K,BTN_DOWN}, {SDL_SCANCODE_J,BTN_LEFT}, {SDL_SCANCODE_L,BTN_RIGHT},
},15};

static char *trim(char *text) {
    while (*text==' ' || *text=='\t') ++text;
    char *end=text+strlen(text);
    while (end>text && (end[-1]==' ' || end[-1]=='\t' || end[-1]=='\r' || end[-1]=='\n')) *--end=0;
    return text;
}

/* Applies a GOW3_PAD_MAP/GOW3_KEY_MAP value; returns how many entries were used. Bad entries are
 * logged and skipped, so their PS4 button keeps its default. */
static int apply_button_map(ButtonMap *map, const char *spec, bool keyboard) {
    if (!spec || !*spec) return 0;
    char copy[1024];
    snprintf(copy,sizeof(copy),"%s",spec);
    int used=0;
    char *entry=copy;
    while (entry) {
        char *next=strchr(entry,',');
        if (next) *next++=0;
        char *eq=strchr(entry,'=');
        if (!eq) {
            if (*trim(entry)) printf("Runtime: pad map: ignored '%s' (expected button=name)\n",trim(entry));
            entry=next;
            continue;
        }
        *eq=0;
        const char *button=trim(entry), *name=trim(eq+1);
        entry=next;
        uint32_t ps=0;
        for (size_t i=0;i<sizeof(ps_names)/sizeof(*ps_names);++i) if (!SDL_strcasecmp(button,ps_names[i].name)) ps=ps_names[i].ps;
        const int source=!*name ? -1 : keyboard ? (int)SDL_GetScancodeFromName(name) : (int)SDL_GetGamepadButtonFromString(name);
        if (!ps || source<=(keyboard ? (int)SDL_SCANCODE_UNKNOWN : (int)SDL_GAMEPAD_BUTTON_INVALID)) {
            printf("Runtime: pad map: ignored '%s=%s'\n",button,name);
            continue;
        }
        size_t kept=0;
        for (size_t i=0;i<map->count;++i) if (map->entries[i].ps!=ps) map->entries[kept++]=map->entries[i];
        map->count=kept;
        if (map->count<sizeof(map->entries)/sizeof(*map->entries)) map->entries[map->count++]=(ButtonSource){source,ps};
        ++used;
    }
    return used;
}

static void load_button_maps(void) {
    static bool loaded;
    if (loaded) return;
    loaded=true;
    const int pad=apply_button_map(&pad_map,getenv("GOW3_PAD_MAP"),false);
    const int keys=apply_button_map(&key_map,getenv("GOW3_KEY_MAP"),true);
    if (pad || keys) printf("Runtime: pad map: %d gamepad and %d keyboard buttons remapped\n",pad,keys);
}

static void key_axis(uint8_t *axis, bool negative, bool positive) {
    if (negative || positive) *axis=(uint8_t)(128-(negative ? 128 : 0)+(positive ? 127 : 0));
}
/* GOW3_PAD_STICK_GYRO=mouse: the mouse moves the motion sensor and its left and right buttons are
 * R2 and L2. The window (gpu/shim/window.cpp) holds the pointer while the game has the focus and no
 * menu is open; only then do its events count. Added up here in the window's thread. */
static struct { float x, y; uint32_t buttons; int watching; } mouse;
static bool SDLCALL mouse_watch(void *user, SDL_Event *event) {
    (void)user;
    const int motion=event->type==SDL_EVENT_MOUSE_MOTION, down=event->type==SDL_EVENT_MOUSE_BUTTON_DOWN;
    if (!motion && !down && event->type!=SDL_EVENT_MOUSE_BUTTON_UP) return true;
    if (motion || down) {
        SDL_Window *window=SDL_GetWindowFromID(motion ? event->motion.windowID : event->button.windowID);
        if (!window || !SDL_GetWindowRelativeMouseMode(window)) return true;
    }
    pthread_mutex_lock(&motion_lock);
    if (motion) { mouse.x+=event->motion.xrel; mouse.y+=event->motion.yrel; }
    else {
        const uint32_t ps=event->button.button==SDL_BUTTON_LEFT ? BTN_R2 : event->button.button==SDL_BUTTON_RIGHT ? BTN_L2 : 0;
        if (down) mouse.buttons|=ps;
        else mouse.buttons&=~ps;
    }
    pthread_mutex_unlock(&motion_lock);
    return true;
}
/* The mouse's movement since it was last taken (runtime_camera.c). */
void runtime_pad_mouse_take(float *x, float *y) {
    pthread_mutex_lock(&motion_lock);
    *x=mouse.x; *y=mouse.y; mouse.x=mouse.y=0.0f;
    pthread_mutex_unlock(&motion_lock);
}
static int mouse_aims(void) {
    static int on=-1;
    if (on<0) { const char *env=getenv("GOW3_PAD_STICK_GYRO"); on=env && !strcmp(env,"mouse"); }
    if (on && !mouse.watching && SDL_WasInit(SDL_INIT_VIDEO)) mouse.watching=SDL_AddEventWatch(mouse_watch,NULL);
    return on;
}
static uint32_t mouse_buttons(void) {
    if (!mouse_aims()) return 0;
    pthread_mutex_lock(&motion_lock);
    const uint32_t buttons=mouse.buttons;
    pthread_mutex_unlock(&motion_lock);
    return buttons;
}
/* The mapped buttons of all open gamepads. */
static uint32_t gamepad_buttons(void) {
    uint32_t buttons=0;
    for (int p=0;p<gamepad_count;++p)
        for (size_t i=0;i<pad_map.count;++i)
            if (SDL_GetGamepadButton(gamepads[p],(SDL_GamepadButton)pad_map.entries[i].source)) buttons|=pad_map.entries[i].ps;
    return buttons;
}
/* GOW3_STICK_RANGE=<percent> (launcher: Stick range): that much tilt counts as a full push, for
 * sticks that never reach the edge (some hall-effect pads, issue #36). Default 100. */
static int16_t stick_range(int16_t v) {
    static int range;
    if (!range) {
        const char *env=getenv("GOW3_STICK_RANGE");
        range=env ? atoi(env) : 100;
        if (range<50 || range>100) range=100;
        if (range!=100) printf("Runtime: stick range %d%% (that much tilt is a full push)\n",range);
    }
    const int scaled=v*100/range;
    return (int16_t)(scaled<-32768 ? -32768 : scaled>32767 ? 32767 : scaled);
}
/* A stick of the open gamepad that pushes it furthest (an idle pad's drift does not cover it). */
static void gamepad_stick(SDL_GamepadAxis x_axis, SDL_GamepadAxis y_axis, uint8_t *x, uint8_t *y) {
    int64_t best=-1;
    for (int p=0;p<gamepad_count;++p) {
        const int16_t vx=SDL_GetGamepadAxis(gamepads[p],x_axis), vy=SDL_GetGamepadAxis(gamepads[p],y_axis);
        const int64_t d=(int64_t)vx*vx+(int64_t)vy*vy;
        if (d>best) { best=d; *x=axis(stick_range(vx)); *y=axis(stick_range(vy)); }
    }
}
static uint8_t gamepad_trigger(SDL_GamepadAxis which) {
    uint8_t value=0;
    for (int p=0;p<gamepad_count;++p) {
        const uint8_t v=trigger(SDL_GetGamepadAxis(gamepads[p],which));
        if (v>value) value=v;
    }
    return value;
}
static void sample_host(PadData *d) {
    memset(d,0,sizeof(*d));
    d->left_x=d->left_y=d->right_x=d->right_y=128;
    d->orientation[3]=1.0f;
    d->connected=1; d->connected_count=connected_count ? connected_count : 1;
    d->timestamp=now_us();
    const int pads=current_gamepads();
    if (gow3gpu_overlay_captures_input()) return; /* settings menu open: neutral input */
    const bool *k=SDL_WasInit(SDL_INIT_VIDEO) ? SDL_GetKeyboardState(NULL) : NULL;
    load_button_maps();
    if (pads) {
        d->buttons=gamepad_buttons();
        const uint32_t mapped=d->buttons;
        gamepad_stick(SDL_GAMEPAD_AXIS_LEFTX,SDL_GAMEPAD_AXIS_LEFTY,&d->left_x,&d->left_y);
        gamepad_stick(SDL_GAMEPAD_AXIS_RIGHTX,SDL_GAMEPAD_AXIS_RIGHTY,&d->right_x,&d->right_y);
        d->l2=gamepad_trigger(SDL_GAMEPAD_AXIS_LEFT_TRIGGER); d->r2=gamepad_trigger(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
        if (d->l2>30) d->buttons|=BTN_L2;
        if (d->r2>30) d->buttons|=BTN_R2;
        if (mapped & BTN_L2) d->l2=255;
        if (mapped & BTN_R2) d->r2=255;
        for (int p=0;p<pads && !d->touch_count;++p) {
            SDL_Gamepad *g=gamepads[p];
            if (SDL_GetNumGamepadTouchpads(g)<=0) continue;
            const int fingers=SDL_GetNumGamepadTouchpadFingers(g,0);
            for (int finger=0;finger<fingers && d->touch_count<2;++finger) {
                bool down=false;
                float x=0, y=0;
                if (SDL_GetGamepadTouchpadFinger(g,0,finger,&down,&x,&y,NULL) && down) {
                    d->touches[d->touch_count++]=(PadTouch){.x=touch_axis(x,1919),
                        .y=touch_axis(y,942),.id=(uint8_t)finger};
                }
            }
        }
        // Back/Select on pads without a touch surface is a left-side click.
        if ((d->buttons & BTN_TOUCHPAD) && !d->touch_count) touch_click(d,0);
    }
    /* The keyboard works with or without a gamepad: its buttons add to the pad's, and a stick
     * follows the keys only while one of them is held. */
    if (!k) return;
    d->buttons|=mouse_buttons();
    for (size_t i=0;i<key_map.count;++i) if (k[key_map.entries[i].source]) d->buttons|=key_map.entries[i].ps;
    if (k[SDL_SCANCODE_TAB]) touch_click(d,0);
    if ((d->buttons & BTN_TOUCHPAD) && !d->touch_count) touch_click(d,0); /* a remapped touchpad key */
    if (k[SDL_SCANCODE_BACKSPACE]) touch_click(d,1);
    if (d->buttons & BTN_L2) d->l2=255;
    if (d->buttons & BTN_R2) d->r2=255;
    key_axis(&d->left_x,k[SDL_SCANCODE_A],k[SDL_SCANCODE_D]);
    key_axis(&d->left_y,k[SDL_SCANCODE_W],k[SDL_SCANCODE_S]);
    key_axis(&d->right_x,k[SDL_SCANCODE_LEFT],k[SDL_SCANCODE_RIGHT]);
    key_axis(&d->right_y,k[SDL_SCANCODE_UP],k[SDL_SCANCODE_DOWN]);
}

/* GOW3_PAD_FILE=<file>: scripted input for automated runs. The file holds whitespace-separated
 * tokens, re-read when it changes: button names (cross circle square triangle l1 r1 l2 r2 l3 r3
 * options touchpad touchpad_left touchpad_right up down left right) are held while listed;
 * touchpad defaults to a left-side click; lx= ly= rx= ry= (0..255) override
 * the sticks; mx= my= move the mouse once by that many points (GOW3_PAD_STICK_GYRO=mouse). An empty
 * file releases everything. */
static struct { uint32_t buttons; int stick[4]; int touch_side; } injected={0,{-1,-1,-1,-1},-1};
static int replay_armed;      /* 1 while a GOW3_PAD_REPLAY recording plays, 2 once it ended */
static uint64_t replay_start; /* 0: (re)start at the next sample */
static void read_inject(void) {
    static const char *path; static int checked; static uint64_t last_check; static struct timespec mtime;
    if (!checked) { path=getenv("GOW3_PAD_FILE"); checked=1; }
    if (!path || !*path) return;
    uint64_t now=now_us();
    if (now-last_check<20000) return;
    last_check=now;
    struct stat st;
    if (stat(path,&st)!=0) return;
#ifdef _WIN32
    /* Whole-second mtimes: the size tells two edits within a second apart. */
    if (st.st_mtime==mtime.tv_sec && st.st_size==mtime.tv_nsec) return;
    mtime=(struct timespec){st.st_mtime,(long)st.st_size};
#else
    if (st.st_mtim.tv_sec==mtime.tv_sec && st.st_mtim.tv_nsec==mtime.tv_nsec) return;
    mtime=st.st_mtim;
#endif
    FILE *f=fopen(path,"r");
    if (!f) return;
    static const char *sticks[]={"lx=","ly=","rx=","ry="};
    injected.buttons=0;
    injected.touch_side=-1;
    for (int i=0;i<4;++i) injected.stick[i]=-1;
    char token[64];
    while (fscanf(f,"%63s",token)==1) {
        if (!strcmp(token,"replay") && replay_armed!=1) { replay_armed=1; replay_start=0; } /* GOW3_PAD_REPLAY */
        if (!strcmp(token,"touchpad_left") || !strcmp(token,"touchpad_right")) {
            injected.buttons|=BTN_TOUCHPAD;
            injected.touch_side=!strcmp(token,"touchpad_right");
        }
        for (size_t i=0;i<sizeof(ps_names)/sizeof(*ps_names);++i) if (!strcmp(token,ps_names[i].name)) injected.buttons|=ps_names[i].ps;
        if (!strncmp(token,"mx=",3) || !strncmp(token,"my=",3)) {
            pthread_mutex_lock(&motion_lock);
            *(token[1]=='x' ? &mouse.x : &mouse.y)+=(float)atof(token+3);
            pthread_mutex_unlock(&motion_lock);
        }
        for (int i=0;i<4;++i) if (!strncmp(token,sticks[i],3)) { int v=atoi(token+3); injected.stick[i]=v<0 ? 0 : v>255 ? 255 : v; }
    }
    fclose(f);
    printf("Runtime: pad file: buttons 0x%x sticks %d %d %d %d\n",injected.buttons,
           injected.stick[0],injected.stick[1],injected.stick[2],injected.stick[3]);
}
/* GOW3_PAD_RECORD=<file>: F9 starts and stops recording the pad state (gamepad or keyboard) with
 * the time since F9; GOW3_PAD_REPLAY=<file> plays such a recording back, started by the token
 * "replay" in GOW3_PAD_FILE (scripted tests repeat a route the player ran once). Lines: ms buttons
 * lx ly rx ry l2 r2, written when the state changes. */
typedef struct { uint32_t ms, buttons; uint8_t axes[4], l2, r2; } PadSample;
static FILE *record_file;
static uint64_t record_start;
static PadSample record_last;
static void record_sample(const PadData *d) {
    static const char *path; static int checked, f9_was_down;
    if (!checked) { path=getenv("GOW3_PAD_RECORD"); checked=1; }
    if (!path || !*path || !sdl_ready) return;
    const bool *k=SDL_GetKeyboardState(NULL);
    const int f9=k && k[SDL_SCANCODE_F9];
    if (f9 && !f9_was_down) {
        if (record_file) {
            fclose(record_file); record_file=NULL;
            printf("Runtime: pad recording stopped (%s)\n",path);
        } else if ((record_file=fopen(path,"w"))) {
            record_start=now_us();
            memset(&record_last,0xff,sizeof(record_last));
            printf("Runtime: pad recording started (%s, F9 stops)\n",path);
        }
    }
    f9_was_down=f9;
    if (!record_file) return;
    PadSample s={(uint32_t)((now_us()-record_start)/1000),d->buttons,
                 {d->left_x,d->left_y,d->right_x,d->right_y},d->l2,d->r2};
    if (s.buttons==record_last.buttons && !memcmp(s.axes,record_last.axes,4) &&
        s.l2==record_last.l2 && s.r2==record_last.r2) return;
    record_last=s;
    fprintf(record_file,"%u %u %u %u %u %u %u %u\n",s.ms,s.buttons,s.axes[0],s.axes[1],s.axes[2],
            s.axes[3],s.l2,s.r2);
    fflush(record_file);
}
static PadSample *replay; static size_t replay_count, replay_next;
static void replay_sample(PadData *d) {
    if (!replay_armed) return;
    if (!replay_start) {
        static int loaded;
        if (!loaded) {
            loaded=1;
            const char *path=getenv("GOW3_PAD_REPLAY");
            FILE *f=path ? fopen(path,"r") : NULL;
            PadSample s; unsigned v[8]; size_t cap=0;
            while (f && fscanf(f,"%u %u %u %u %u %u %u %u",&v[0],&v[1],&v[2],&v[3],&v[4],&v[5],&v[6],&v[7])==8) {
                s=(PadSample){v[0],v[1],{(uint8_t)v[2],(uint8_t)v[3],(uint8_t)v[4],(uint8_t)v[5]},(uint8_t)v[6],(uint8_t)v[7]};
                if (replay_count==cap && !(replay=realloc(replay,(cap=cap ? cap*2 : 1024)*sizeof(*replay)))) break;
                replay[replay_count++]=s;
            }
            if (f) fclose(f);
            printf("Runtime: pad replay of %zu samples from %s\n",replay_count,path ? path : "(unset)");
        }
        replay_start=now_us();
        replay_next=0;
    }
    const uint32_t ms=(uint32_t)((now_us()-replay_start)/1000);
    while (replay_next<replay_count && replay[replay_next].ms<=ms) ++replay_next;
    if (!replay_next) return;
    if (replay_next==replay_count && ms>replay[replay_count-1].ms+500) {
        if (replay_armed==1) { puts("Runtime: pad replay finished"); replay_armed=2; }
        return;
    }
    const PadSample *s=&replay[replay_next-1];
    d->buttons=s->buttons;
    d->left_x=s->axes[0]; d->left_y=s->axes[1]; d->right_x=s->axes[2]; d->right_y=s->axes[3];
    d->l2=s->l2; d->r2=s->r2;
}
/* After the menu or the text dialog closes, buttons still held (the Cross that accepted a
 * name) stay hidden until released: the game would take them as a new press. */
static int hold_after_capture;
/* Buttons of the gamepad and keyboard as mapped, even while the overlay holds the game neutral. */
static uint32_t host_buttons(void) {
    uint32_t buttons=0;
    load_button_maps();
    if (current_gamepads()) buttons|=gamepad_buttons();
    const bool *k=SDL_WasInit(SDL_INIT_VIDEO) ? SDL_GetKeyboardState(NULL) : NULL;
    if (k) for (size_t i=0;i<key_map.count;++i) if (k[key_map.entries[i].source]) buttons|=key_map.entries[i].ps;
    return buttons;
}
/* Buttons for the port's save list (sceSaveDataDialog), polled by the overlay every frame while
 * it is open: the game stops reading the pad during the dialog. Gamepad and keyboard as mapped,
 * scripted input, and the left stick as up/down. */
static uint32_t list_buttons(void) {
    pthread_mutex_lock(&lock);
    read_inject();
    uint32_t buttons=host_buttons()|injected.buttons;
    const int pads=current_gamepads();
    for (int p=0;p<pads;++p) {
        const int y=SDL_GetGamepadAxis(gamepads[p],SDL_GAMEPAD_AXIS_LEFTY);
        if (y<-16000) buttons|=BTN_UP;
        else if (y>16000) buttons|=BTN_DOWN;
    }
    if (injected.stick[1]>=0 && injected.stick[1]<64) buttons|=BTN_UP;
    else if (injected.stick[1]>192) buttons|=BTN_DOWN;
    pthread_mutex_unlock(&lock);
    return buttons;
}
static void apply_stick_gyro(PadData *d);
static void sample(PadData *d) {
    sample_host(d);
    if (gow3gpu_overlay_captures_input()) { hold_after_capture=1; return; }
    record_sample(d);
    read_inject();
    replay_sample(d);
    d->buttons|=injected.buttons;
    if (injected.touch_side>=0) touch_click(d,injected.touch_side);
    else if ((d->buttons & BTN_TOUCHPAD) && !d->touch_count) touch_click(d,0);
    if (injected.buttons & BTN_L2) d->l2=255;
    if (injected.buttons & BTN_R2) d->r2=255;
    uint8_t *axes[4]={&d->left_x,&d->left_y,&d->right_x,&d->right_y};
    for (int i=0;i<4;++i) if (injected.stick[i]>=0) *axes[i]=(uint8_t)injected.stick[i];
    if (hold_after_capture) {
        if (d->buttons) d->buttons=0;
        else hold_after_capture=0;
    }
    apply_stick_gyro(d);
}


/* GOW3_PAD_STICK_GYRO: what moves the motion sensor the game reads. auto (Concrete Genie's game
 * profile): the sensor of the pad in use, or the right stick when it has none (Xbox, keyboard);
 * 1: always the right stick; mouse: the mouse, GOW3_MOUSE_SENSITIVITY percent as fast; 0 or unset:
 * only a real sensor.
 * The stick turns a virtual controller. Held, it turns a virtual controller (yaw, pitch, each
 * within +-1 rad) at up to GYRO_RATE rad/s; the state reports that orientation, the turn rate as
 * angular velocity and gravity in the pad's frame (x right, y up, z toward the player).
 * scePadResetOrientation re-centres it (the game's "press triangle to re-center the cursor"). The
 * game's own option (Motion Sensor Function: Right Stick) still reads the stick as a stick. */
#define GYRO_RATE 1.2f
#define GYRO_LIMIT 1.0f
/* The mouse at 100%: about one pixel of a 1080p picture per point. The game's cursor crosses the
 * picture's width and height with the same turn (0.54 rad from the centre to an edge, measured), so
 * up and down turns 16/9 as much; and stops a little past the edge, to come back at once. */
#define MOUSE_RATE 0.00055f
#define MOUSE_LIMIT 0.6f
static struct { float yaw, pitch, yaw_rate, pitch_rate; uint64_t last_us; int on; } stick_gyro={0,0,0,0,0,-1};
static float gyro_axis(uint8_t v) {
    float a=((float)v-128.0f)/127.0f;
    if (a>1.0f) a=1.0f;
    if (a<-1.0f) a=-1.0f;
    const float dead=0.12f;
    if (fabsf(a)<dead) return 0.0f;
    return (a-copysignf(dead,a))/(1.0f-dead);
}
static float gyro_clamp(float v) {
    const float limit=stick_gyro.on==3 ? MOUSE_LIMIT : GYRO_LIMIT;
    return v<-limit ? -limit : v>limit ? limit : v;
}
/* The pad whose sensor the game reads: the one used last (a button or a stick pushed), so a
 * DualShock 4 left on the table does not take over from an Xbox pad. */
static void motion_choose(void) {
    for (int p=0;p<gamepad_count;++p) {
        int used=0;
        for (int b=0;b<SDL_GAMEPAD_BUTTON_COUNT && !used;++b) used=SDL_GetGamepadButton(gamepads[p],(SDL_GamepadButton)b);
        for (int a=0;a<SDL_GAMEPAD_AXIS_COUNT && !used;++a) used=abs(SDL_GetGamepadAxis(gamepads[p],(SDL_GamepadAxis)a))>16000;
        if (used) motion_active=SDL_GetGamepadID(gamepads[p]);
    }
}
/* The pad's own sensor in `d`; 0 when the pad in use has none (`any`: take any other's). */
static int apply_motion(PadData *d, int any) {
    motion_choose();
    pthread_mutex_lock(&motion_lock);
    Motion *m=find_motion(motion_active);
    if (!m && (any || !motion_active))
        for (int i=0;i<MAX_GAMEPADS && !m;++i) if (motions[i].id) m=&motions[i];
    if (m) {
        const Quat r=m->reference, q=quat_mul((Quat){-r.x,-r.y,-r.z,r.w},m->q);
        d->orientation[0]=q.x; d->orientation[1]=q.y; d->orientation[2]=q.z; d->orientation[3]=q.w;
        if (m->turned_s>0.0f) {
            for (int i=0;i<3;++i) { m->rate[i]=m->turned[i]/m->turned_s; m->turned[i]=0.0f; }
            m->turned_s=0.0f;
        }
        for (int i=0;i<3;++i) { d->angular_velocity[i]=m->rate[i]; d->acceleration[i]=m->accel[i]/GRAVITY; }
    }
    pthread_mutex_unlock(&motion_lock);
    return m!=NULL;
}
/* The game takes the controller's pose as the cursor's centre by itself (without
 * scePadResetOrientation) when painting starts (R2 at a wall) and at each triangle. The virtual
 * controller goes back to its own centre in the same sample, so its limits stay around the game's:
 * turned to one side while walking, it could not turn further that way in the painting. R2 also
 * paints: only the first one after circle (which leaves the painting) counts as a start. */
static void centre_stick_gyro(const PadData *d) {
    static uint32_t last; static int painting;
    const uint32_t pressed=d->buttons&~last;
    last=d->buttons;
    const int start=(pressed&BTN_R2) && !painting;
    if (pressed&BTN_R2) painting=1;
    if (pressed&BTN_CIRCLE) painting=0;
    if (start || (pressed&BTN_TRIANGLE)) stick_gyro.yaw=stick_gyro.pitch=0.0f;
}
static void apply_stick_gyro(PadData *d) {
    if (stick_gyro.on<0) {
        const char *env=getenv("GOW3_PAD_STICK_GYRO");
        stick_gyro.on=!env ? 0 : env[0]=='1' ? 1 : !strcmp(env,"auto") ? 2 : mouse_aims() ? 3 : 0;
        printf("Runtime: motion sensor: %s (GOW3_PAD_STICK_GYRO)\n",stick_gyro.on==1 ? "right stick" : stick_gyro.on==3 ? "mouse" :
               stick_gyro.on ? "the pad's own, or the right stick without one" : "the pad's own");
    }
    if ((!stick_gyro.on || stick_gyro.on==2) && apply_motion(d,!stick_gyro.on)) { stick_gyro.last_us=0; return; }
    if (!stick_gyro.on) return;
    centre_stick_gyro(d);
    const uint64_t now=d->timestamp;
    float dt=stick_gyro.last_us ? (float)(now-stick_gyro.last_us)*1e-6f : 0.0f;
    /* The mouse moves in steps: reads closer together than its reports see one movement. */
    const int again=stick_gyro.on==3 && stick_gyro.last_us && dt>=0.0f && dt<0.004f;
    if (!again) stick_gyro.last_us=now;
    if (dt<0.0f || dt>0.1f) dt=0.0f;
    /* Stick right: the front turns right (negative about y); stick up: the front tilts up
     * (positive about x). */
    float yaw_turn=-gyro_axis(d->right_x)*GYRO_RATE*dt, pitch_turn=-gyro_axis(d->right_y)*GYRO_RATE*dt;
    if (stick_gyro.on==3) {
        static float scale;
        if (scale<=0.0f) {
            const char *env=getenv("GOW3_MOUSE_SENSITIVITY");
            const int percent=env ? atoi(env) : 100;
            scale=MOUSE_RATE*(float)(percent<10 ? 10 : percent>500 ? 500 : percent)/100.0f;
        }
        yaw_turn=pitch_turn=0.0f;
        if (!again && !runtime_camera_has_mouse()) { /* while walking it turns the camera */
            pthread_mutex_lock(&motion_lock);
            yaw_turn=-mouse.x*scale; pitch_turn=-mouse.y*scale*(16.0f/9.0f); mouse.x=mouse.y=0.0f;
            pthread_mutex_unlock(&motion_lock);
        }
    }
    static int trace=-1; /* GOW3_PAD_GYRO_TRACE=1: the virtual controller's turns */
    if (trace<0) { const char *env=getenv("GOW3_PAD_GYRO_TRACE"); trace=env && env[0]=='1'; }
    if (trace && (yaw_turn!=0.0f || pitch_turn!=0.0f)) printf("Runtime: motion turn %.3f %.3f from %.3f %.3f\n",yaw_turn,pitch_turn,stick_gyro.yaw,stick_gyro.pitch);
    const float yaw=gyro_clamp(stick_gyro.yaw+yaw_turn), pitch=gyro_clamp(stick_gyro.pitch+pitch_turn);
    if (!again) {
        stick_gyro.yaw_rate=dt>0.0f ? (yaw-stick_gyro.yaw)/dt : 0.0f;
        stick_gyro.pitch_rate=dt>0.0f ? (pitch-stick_gyro.pitch)/dt : 0.0f;
    }
    stick_gyro.yaw=yaw; stick_gyro.pitch=pitch;
    /* q = yaw about y, then pitch about the turned x */
    const float cy=cosf(yaw*0.5f), sy=sinf(yaw*0.5f), cp=cosf(pitch*0.5f), sp=sinf(pitch*0.5f);
    d->orientation[0]=cy*sp; d->orientation[1]=sy*cp; d->orientation[2]=-sy*sp; d->orientation[3]=cy*cp;
    d->angular_velocity[0]=stick_gyro.pitch_rate; d->angular_velocity[1]=stick_gyro.yaw_rate; d->angular_velocity[2]=0.0f;
    /* world up (0,1,0) in the pad's frame: R^T up with R = Ry(yaw) Rx(pitch) */
    d->acceleration[0]=0.0f; d->acceleration[1]=cosf(pitch); d->acceleration[2]=-sinf(pitch);
}
static ABI int32_t pad_reset_orientation(int32_t handle) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    pthread_mutex_lock(&lock);
    stick_gyro.yaw=stick_gyro.pitch=0.0f;
    pthread_mutex_lock(&motion_lock);
    for (int i=0;i<MAX_GAMEPADS;++i) motions[i].reference=motions[i].q;
    pthread_mutex_unlock(&motion_lock);
    pthread_mutex_unlock(&lock);
    return 0;
}

static ABI int32_t pad_init(void) {
    pthread_mutex_lock(&lock); initialized=1; pthread_mutex_unlock(&lock);
    gow3gpu_choice_set_input(list_buttons);
    return 0;
}
static ABI int32_t pad_open(int32_t user, int32_t type, int32_t index, const void *param) {
    (void)param;
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (user!=1) return ERR_INVALID_ARG;
    if (type!=0 && type!=2) return ERR_INVALID_ARG; /* standard / special port */
    if (index) return ERR_INVALID_ARG;
    pthread_mutex_lock(&lock);
    int already=opened; opened=1;
    pthread_mutex_unlock(&lock);
    if (already) return ERR_ALREADY_OPENED;
    puts("Runtime: pad opened for user 1 (SDL gamepad or keyboard)");
    return PAD_HANDLE;
}
static ABI int32_t pad_close(int32_t handle) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    opened=0; return 0;
}
static ABI int32_t pad_read_state(int32_t handle, PadData *data) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    if (!data) return ERR_INVALID_ARG;
    pthread_mutex_lock(&lock);
    sample(data); ++reads;
    pthread_mutex_unlock(&lock);
    runtime_ue4_setres_poll();
    return 0;
}
/* Buffered read: the port samples once per call, so one entry is returned. */
static ABI int32_t pad_read(int32_t handle, PadData *data, int32_t count) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    if (!data || count<1 || count>64) return ERR_INVALID_ARG;
    pad_read_state(handle,data);
    return 1;
}
static ABI int32_t pad_info(int32_t handle, ControllerInfo *info) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    if (!info) return ERR_INVALID_ARG;
    memset(info,0,sizeof(*info));
    info->pixel_density=44.86f; info->resolution_x=1920; info->resolution_y=943;
    info->dead_zone_left=info->dead_zone_right=2;
    info->connection_type=0; info->connected=1; info->device_class=0;
    pthread_mutex_lock(&lock);
    current_gamepads();
    info->connected_count=connected_count ? connected_count : 1;
    pthread_mutex_unlock(&lock);
    return 0;
}
static ABI int32_t pad_vibration(int32_t handle, const uint8_t *param) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    if (!param) return ERR_INVALID_ARG;
    pthread_mutex_lock(&lock);
    const int pads=current_gamepads();
    for (int p=0;p<pads;++p) SDL_RumbleGamepad(gamepads[p],(uint16_t)(param[0]*257),(uint16_t)(param[1]*257),1000);
    pthread_mutex_unlock(&lock);
    return 0;
}
static ABI int32_t pad_ok_handle(int32_t handle) { return handle==PAD_HANDLE && opened ? 0 : ERR_INVALID_HANDLE; }
static ABI int32_t pad_ok_handle_flag(int32_t handle, uint8_t flag) { (void)flag; return pad_ok_handle(handle); }

static ABI int32_t pad_light_bar(int32_t handle, const uint8_t *rgb) {
    if (handle!=PAD_HANDLE || !opened) return ERR_INVALID_HANDLE;
    (void)rgb; return 0;
}
/* scePadGetHandle: the handle scePadOpen returned for this user's standard port. */
static ABI int32_t pad_get_handle(int32_t user, int32_t type, int32_t index) {
    if (!initialized) return ERR_NOT_INITIALIZED;
    if (user!=1 || (type!=0 && type!=2) || index) return ERR_INVALID_ARG;
    return opened ? PAD_HANDLE : (int32_t)0x80920008; /* SCE_PAD_ERROR_NO_HANDLE */
}
static const RuntimeExport exports[]={
    {"scePadGetHandle",pad_get_handle},
    {"scePadSetLightBar",pad_light_bar}, {"scePadResetLightBar",pad_ok_handle},
    {"scePadInit",pad_init}, {"scePadOpen",pad_open}, {"scePadClose",pad_close},
    {"scePadReadState",pad_read_state}, {"scePadRead",pad_read},
    {"scePadGetControllerInformation",pad_info}, {"scePadSetVibration",pad_vibration},
    {"scePadResetOrientation",pad_reset_orientation},
    {"scePadSetAngularVelocityDeadbandState",pad_ok_handle_flag}, {"scePadSetTiltCorrectionState",pad_ok_handle_flag},
    {"scePadSetMotionSensorState",pad_ok_handle_flag},
};
uintptr_t runtime_pad_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
/* The PC buttons as PS4 pad bits (gamepad, keyboard, scripted input), for the PS Move emulation
 * (runtime_vr.c). The overlay's neutral hold does not apply: the Move is read separately. */
uint32_t runtime_pad_buttons(void) {
    pthread_mutex_lock(&lock);
    read_inject();
    const uint32_t buttons=host_buttons()|injected.buttons;
    pthread_mutex_unlock(&lock);
    return buttons;
}
/* The mouse over the game window, -1..1 from its centre (x right, y down); 0 when the mouse is
 * elsewhere. For the VR head (runtime_vr.c). */
int runtime_pad_mouse(float *x, float *y) {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) return 0;
    SDL_Window *window=SDL_GetMouseFocus();
    int w=0,h=0;
    if (!window || !SDL_GetWindowSize(window,&w,&h) || w<=0 || h<=0) return 0;
    float mx=0,my=0;
    SDL_GetMouseState(&mx,&my);
    *x=mx*2.0f/(float)w-1.0f; *y=my*2.0f/(float)h-1.0f;
    return 1;
}
void runtime_pad_report(void) {
    printf("Runtime: pad reads=%zu, gamepads=%d (%s)\n",reads,gamepad_count,gamepad_count ? SDL_GetGamepadName(gamepads[0]) : "none");
}
