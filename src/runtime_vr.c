/* PlayStation VR as seen by the game, for the PC VR work (GOW3_VR=1; off by default, when
 * runtime_cg.c answers "no headset"). Stage 1: a headset, camera and tracker that are always
 * present, with the head still at the origin, so the game's UE4 Morpheus plugin enters its VR
 * modes; every call is logged (the first calls of each function, then every 600th) to learn the
 * order and the arguments. Structures as shadPS4 documents them (src/core/libraries/hmd,
 * vr_tracker, camera, move). */
#define _GNU_SOURCE
#include "runtime.h"
#include "gpu/gow3gpu.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define HMD_HANDLE 0x0f000000          /* positive and unlike other device handles, as on hardware */
#define CAMERA_HANDLE 0x0e000000
#define VR_TRACKER_NOT_INIT ((int32_t)0x81260801)
#define VR_TRACKER_DEVICE_NOT_REGISTERED ((int32_t)0x81260803)
#define MOVE_NOT_CONNECTED ((int32_t)0x81290007)   /* sceMoveOpen without a controller, as runtime_cg.c */
#define MOVE_NO_CONTROLLER 1                       /* ORBIS_MOVE_ERROR_NO_CONTROLLER_CONNECTED */
#define DIALOG_FINISHED 3

static int vr_log_first = 12;

static int vr_should_log(unsigned *count) {
    const unsigned n = ++*count;
    return n <= (unsigned)vr_log_first || n % 600 == 0;
}
#define VR_LOG(...) do { static unsigned calls_; if (vr_should_log(&calls_)) { \
    printf("VR: " __VA_ARGS__); putchar('\n'); fflush(stdout); } } while (0)

/* First bytes of a parameter block, for structures shadPS4 has not documented. */
static void vr_dump(const char *what, const void *p, size_t n) {
    if (!p || (uintptr_t)p < 0x10000) return;
    const uint8_t *b = p;
    printf("VR:   %s @%p:", what, p);
    for (size_t i = 0; i < n; ++i) printf("%s%02x", i % 16 ? " " : "\n VR:    ", b[i]);
    putchar('\n'); fflush(stdout);
}

/* ---- libSceHmd ---- */
typedef struct {
    uint32_t status;                     /* 0 ready */
    int32_t user_id;
    uint8_t reserve0[4];
    uint32_t panel_width, panel_height;
    uint16_t latency_90hz, latency_120hz;
    uint8_t hmu_mount;
    uint8_t reserve1[7];
} HmdDeviceInformation;
typedef struct { float tan_out, tan_in, tan_top, tan_bottom; } HmdFieldOfView;
typedef struct { float x, y, z; uint8_t reserve[20]; } HmdEyeOffset;

static int32_t hmd_user = 1, hmd_is_open;   /* the signed-in user (the pad's), until sceHmdOpen names one */

static ABI int32_t hmd_initialize(const void *param) { VR_LOG("sceHmdInitialize315(%p)", param); return 0; }
static ABI int32_t hmd_terminate(void) { VR_LOG("sceHmdTerminate"); return 0; }
static ABI int32_t hmd_open(int32_t user, int32_t type, int32_t index, const void *param) {
    VR_LOG("sceHmdOpen(user %d, type %d, index %d, %p)", user, type, index, param);
    hmd_user = user; hmd_is_open = 1;
    return HMD_HANDLE;
}
static ABI int32_t hmd_close(int32_t handle) { VR_LOG("sceHmdClose(0x%x)", handle); hmd_is_open = 0; return 0; }
static void hmd_fill_info(HmdDeviceInformation *info) {
    memset(info, 0, sizeof(*info));
    info->status = 0;
    info->user_id = hmd_user;
    info->panel_width = 1920; info->panel_height = 1080;   /* the PSVR panel, both eyes */
    info->latency_90hz = 11000; info->latency_120hz = 8300;
    info->hmu_mount = 1;
}
/* The start menu's VR Experience also needs the shared save's bVrUnlocked (UE4 GEngine at
 * image+0x6155210 in update 01.07; the shared save object at image+0x5cc8c68, the flag at +0xa8).
 * With the emulation on it is set in memory, as soon as the save is loaded; the game may then keep
 * it in the save. */
static void vr_unlock(void) {
    static unsigned calls;
    static int done;
    if (done || ++calls % 60) return;
    unsigned char *base = runtime_image_base();
    unsigned char *shared = *(unsigned char **)(base + 0x5cc8c68);
    if (!shared) return;
    if (!shared[0xa8]) { shared[0xa8] = 1; puts("VR: VR Experience unlocked (bVrUnlocked)"); fflush(stdout); }
    done = 1;
}
static ABI int32_t hmd_device_information(HmdDeviceInformation *info) {
    VR_LOG("sceHmdGetDeviceInformation(%p) from image+0x%llx", (void *)info,
           (unsigned long long)((uintptr_t)__builtin_return_address(0) - (uintptr_t)runtime_image_base()));
    if (!info) return (int32_t)0x81110008;
    hmd_fill_info(info);
    return 0;
}
static ABI int32_t hmd_device_information_by_handle(int32_t handle, HmdDeviceInformation *info) {
    VR_LOG("sceHmdGetDeviceInformationByHandle(0x%x, %p)", handle, (void *)info);
    if (!info) return (int32_t)0x81110008;
    hmd_fill_info(info);
    return 0;
}
static ABI int32_t hmd_field_of_view(int32_t handle, HmdFieldOfView *fov) {
    VR_LOG("sceHmdGetFieldOfView(0x%x, %p)", handle, (void *)fov);
    if (!fov) return (int32_t)0x81110008;
    /* What a connected PSVR reports (shadPS4's notes). */
    *fov = (HmdFieldOfView){1.20743f, 1.181346f, 1.262872f, 1.262872f};
    return 0;
}
static ABI int32_t hmd_2d_eye_offset(int32_t handle, HmdEyeOffset *left, HmdEyeOffset *right) {
    VR_LOG("sceHmdGet2DEyeOffset(0x%x)", handle);
    if (!left || !right) return (int32_t)0x81110008;
    memset(left, 0, sizeof(*left)); memset(right, 0, sizeof(*right));
    left->x = -0.0315f; right->x = 0.0315f;
    return 0;
}

/* Reprojection: the game hands over each frame's eye images here. Stage 1 logs the calls. */
static ABI int32_t rp_initialize(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    VR_LOG("sceHmdReprojectionInitialize(0x%llx, 0x%llx, 0x%llx, 0x%llx)", (unsigned long long)a,
           (unsigned long long)b, (unsigned long long)c, (unsigned long long)d);
    return 0;
}
static ABI int32_t rp_garlic_align(void) { return 0x100; }
static ABI int32_t rp_garlic_size(void) { return 0x100000; }
static ABI int32_t rp_onion_align(void) { return 0x100; }
static ABI int32_t rp_onion_size(void) { return 0x810; }
static ABI int32_t rp_set_display_buffers(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    VR_LOG("sceHmdReprojectionSetDisplayBuffers(0x%llx, 0x%llx, 0x%llx, 0x%llx)", (unsigned long long)a,
           (unsigned long long)b, (unsigned long long)c, (unsigned long long)d);
    static int dumped;
    if (dumped++ < 2) { vr_dump("arg2", (void *)c, 128); vr_dump("arg3", (void *)d, 128); }
    return 0;
}
static ABI int32_t rp_unset_display_buffers(void) { VR_LOG("sceHmdReprojectionUnsetDisplayBuffers"); return 0; }
static ABI int32_t rp_set_output_min_color(uint64_t a, uint64_t b) {
    VR_LOG("sceHmdReprojectionSetOutputMinColor(0x%llx, 0x%llx)", (unsigned long long)a, (unsigned long long)b);
    return 0;
}
static ABI int32_t rp_stop(void) { VR_LOG("sceHmdReprojectionStop"); return 0; }
/* Each Start call hands over a frame: arg0 points to a block whose first pointer leads to the eye
 * texture (a Gnm texture descriptor, 32 bytes; both eyes side by side, from a ring of three).
 * Stage 2 shows it in the window. */
static void vr_present(uint64_t a) {
    const uint32_t *eyes = a ? *(const uint32_t *const *)a : NULL;
    if (!eyes) return;
    static unsigned shown;
    const int valid = ((eyes[1] >> 20) & 0x3f) && (eyes[3] >> 28) >= 8;
    if (shown < 3) {   /* the frame block: pointers, then the layer rectangles (floats) */
        const uint32_t *blk = (const uint32_t *)a;
        printf("VR: frame block:");
        for (int i = 0; i < 48; ++i) printf(i % 8 ? " %08x" : "\n  %08x", blk[i]);
        printf("\n  as floats:");
        for (int i = 8; i < 48; ++i) printf(" %g", ((const float *)blk)[i]);
        puts("");
    }
    if (shown++ < 3 || !valid) {
        printf("VR: eye texture %p:", (const void *)eyes);
        for (int i = 0; i < 8; ++i) printf(" %08x", eyes[i]);
        puts(valid ? "" : " (skipped)"); fflush(stdout);
    }
    if (valid) gow3gpu_vr_present(eyes, (const float *)(a + 0x28));
}
#define RP_START(fn, label) \
    static ABI int32_t fn(uint64_t a, uint64_t b, uint64_t c, uint64_t d) { \
        VR_LOG(label "(0x%llx, 0x%llx, 0x%llx, 0x%llx)", (unsigned long long)a, (unsigned long long)b, \
               (unsigned long long)c, (unsigned long long)d); \
        vr_present(a); \
        return 0; }
RP_START(rp_start, "sceHmdReprojectionStart")
RP_START(rp_start_2d_vr, "sceHmdReprojectionStart2dVr")
RP_START(rp_start_wide_near, "sceHmdReprojectionStartWideNear")
RP_START(rp_start_wide_near_overlay, "sceHmdReprojectionStartWideNearWithOverlay")
RP_START(rp_start_overlay, "sceHmdReprojectionStartWithOverlay")

/* ---- libSceVrTracker ---- */
typedef struct {
    float px, py, pz; uint32_t r0;
    float ox, oy, oz, ow; uint32_t r1[8];
} TrackerPose;
typedef struct {
    int32_t handle; uint32_t connected; uint32_t r0[2];
    uint64_t timestamp, device_timestamp;
    uint32_t recalibrate_necessity, playarea_brightness_risk; uint32_t r1[2];
    uint32_t led_color, status, position_quality, orientation_quality;
    float velocity[3], acceleration[3], angular_velocity[3], angular_acceleration[3];
    float camera_orientation[4];
    union {
        struct {
            TrackerPose device, left_eye, right_eye, head;
            uint32_t rear_tracking_status; uint32_t r0[3];
            uint64_t sensor_read_system_timestamp; uint32_t r1[10];
        } hmd;
        struct { TrackerPose device; uint32_t r[64]; } other;
    } info;
    uint32_t user_frame_number, led_adjustment_status;
    uint64_t timestamp_of_led_result;
    uint32_t r2[2];
    int32_t number_of_led_result[2];
    uint32_t r3[4];
    float led[2][16][8];
} TrackerResult;
typedef struct {
    uint32_t size; int32_t handle; uint32_t result_type, r0;
    uint64_t prediction_time;
    uint32_t orientation_type, r1, usage_type, user_frame_number, debug_marker_type, r2[2];
} TrackerGetResultParam;
typedef struct {
    uint32_t size, onion_size, onion_align, garlic_size, garlic_align, work_size, work_align, r[9];
} TrackerQueryMemoryResult;
typedef struct { uint32_t size, profile, r[6], calibration[8]; } TrackerQueryMemoryParam;

enum { DEVICE_HMD, DEVICE_PAD, DEVICE_MOVE, DEVICE_GUN };
static int32_t tracker_handles[4] = {-1, -1, -1, -1};
static int tracker_ready;

static ABI int32_t tracker_query_memory(const TrackerQueryMemoryParam *param, TrackerQueryMemoryResult *result) {
    VR_LOG("sceVrTrackerQueryMemory(size %u, profile %u, move calibration %u)", param ? param->size : 0,
           param ? param->profile : 0, param ? param->calibration[2] : 0);
    if (!param || !result) return (int32_t)0x81260806;
    const uint32_t onion = param->calibration[2] == 1 ? 0x800000 : 0x400000;
    result->onion_size = onion; result->onion_align = 0x10000;
    result->garlic_size = 0x3000000; result->garlic_align = 0x10000;
    result->work_size = 0x1000000; result->work_align = 0x10000;
    return 0;
}
static ABI int32_t tracker_init(const uint32_t *param) {
    VR_LOG("sceVrTrackerInit(size %u, profile %u, mode %u)", param ? param[0] : 0, param ? param[1] : 0,
           param ? param[2] : 0);
    tracker_ready = 1;
    return 0;
}
static ABI int32_t tracker_term(void) { VR_LOG("sceVrTrackerTerm"); tracker_ready = 0; return 0; }
static ABI int32_t tracker_register(uint32_t type, int32_t handle) {
    VR_LOG("sceVrTrackerRegisterDevice(type %u, handle 0x%x)", type, handle);
    if (!tracker_ready) return VR_TRACKER_NOT_INIT;
    if (type < 4) tracker_handles[type] = handle;
    return 0;
}
static ABI int32_t tracker_unregister(int32_t handle) {
    VR_LOG("sceVrTrackerUnregisterDevice(0x%x)", handle);
    for (int i = 0; i < 4; ++i) if (tracker_handles[i] == handle) tracker_handles[i] = -1;
    return 0;
}
static ABI int32_t tracker_get_time(uint64_t *time) {
    if (!time) return (int32_t)0x81260806;
    *time = runtime_process_time_us();
    return 0;
}
/* UMotionControllerComponent::execGetTrackingStatus (update 01.07 image+0x15a9d30), which the start
 * menu's IsHMDReady reads for the Move controllers: UE4 never registers the emulated ones with its
 * tracker, so this answers Tracked (2); GOW3_VR_FORCE_TRACKED=0 gives the engine's own answer. */
#define EXEC_GET_TRACKING_STATUS 0x15a9d30
#define MOTION_TRACKING_STATUS 0x15955e0
static int vr_force_tracked;
static ABI void vr_exec_get_tracking_status(void *context, unsigned char *stack, uint8_t *result) {
    uint64_t *code = (uint64_t *)(stack + 0x20);
    if (*code) *code += 1;                                   /* P_FINISH */
    ABI uint8_t (*status)(void *) = (ABI uint8_t (*)(void *))(runtime_image_base() + MOTION_TRACKING_STATUS);
    uint8_t value = status(context);
    VR_LOG("GetTrackingStatus(%p) = %u%s", context, value, vr_force_tracked ? " -> 2" : "");
    *result = vr_force_tracked ? 2 : value;
}
/* Writes an absolute jump at image+offset to target; with a trampoline (the first `length` bytes,
 * position independent, then a jump back) when `original` is given. */
static int vr_hook(uintptr_t offset, unsigned length, const void *target, void **original) {
    unsigned char *at = runtime_image_base() + offset;
    if (original) {
        unsigned char *t = VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!t) return 0;
        memcpy(t, at, length);
        uintptr_t back = (uintptr_t)(at + length);
        t[length] = 0xff; t[length + 1] = 0x25; memset(t + length + 2, 0, 4); memcpy(t + length + 6, &back, 8);
        *original = t;
    }
    DWORD old;
    if (!VirtualProtect(at, 14, PAGE_EXECUTE_READWRITE, &old)) return 0;
    uintptr_t to = (uintptr_t)target;
    at[0] = 0xff; at[1] = 0x25; memset(at + 2, 0, 4); memcpy(at + 6, &to, 8);
    VirtualProtect(at, 14, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 14);
    return 1;
}
static void vr_install_hooks(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *force = getenv("GOW3_VR_FORCE_TRACKED");
    vr_force_tracked = !force || strcmp(force, "0") != 0;
    static const unsigned char expect[] = {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x8b, 0x46, 0x20};
    if (memcmp(runtime_image_base() + EXEC_GET_TRACKING_STATUS, expect, sizeof(expect))) {
        puts("VR: hooks skipped (code differs)"); return;
    }
    vr_hook(EXEC_GET_TRACKING_STATUS, 0, (const void *)vr_exec_get_tracking_status, NULL);
    puts("VR: hooks installed"); fflush(stdout);
}
static ABI int32_t tracker_gpu_submit(const void *param) {
    VR_LOG("sceVrTrackerGpuSubmit(%p)", param);
    vr_install_hooks();
    vr_unlock();
    return 0;
}
static ABI int32_t tracker_gpu_wait_and_cpu_process(void) { VR_LOG("sceVrTrackerGpuWaitAndCpuProcess"); return 0; }
static ABI int32_t tracker_recalibrate(const uint32_t *param) {
    VR_LOG("sceVrTrackerRecalibrate(device %u, type %u)", param ? param[1] : 0, param ? param[2] : 0);
    return 0;
}
static ABI int32_t tracker_update_motion(const uint32_t *param) {
    VR_LOG("sceVrTrackerUpdateMotionSensorData(device %u, mode %u, handle 0x%x)", param ? param[1] : 0,
           param ? param[2] : 0, param ? param[3] : 0);
    return 0;
}
static void pose_at(TrackerPose *p, float x, float y, float z) {
    memset(p, 0, sizeof(*p));
    p->px = x; p->py = y; p->pz = z; p->ow = 1.0f;
}
/* The head without a headset: the mouse over the window turns it (x: yaw up to 90 degrees each way,
 * y: pitch up to 45), or GOW3_VR_HEAD="yaw,pitch" in degrees holds it (tests; "@file" reads
 * it from a file, again and again). Quaternion x,y,z,w;
 * y up, looking down -z, so a positive yaw turns left. */
static void head_orientation(float q[4]) {
    float yaw = 0, pitch = 0, mx, my;
    static int fixed = -1;
    static float fixed_yaw, fixed_pitch;
    static unsigned calls;
    const char *env = getenv("GOW3_VR_HEAD");
    if (env && *env == '@') {                 /* "@file": the file holds "yaw,pitch", re-read */
        if (calls++ % 64 == 0) {
            FILE *f = fopen(env + 1, "r");
            fixed = f && fscanf(f, "%f,%f", &fixed_yaw, &fixed_pitch) == 2;
            if (f) fclose(f);
        }
    } else if (fixed < 0) {
        fixed = env && sscanf(env, "%f,%f", &fixed_yaw, &fixed_pitch) == 2;
    }
    if (fixed) { yaw = fixed_yaw; pitch = fixed_pitch; }
    else if (runtime_pad_mouse(&mx, &my)) { yaw = -mx * 90.0f; pitch = -my * 45.0f; }
    const float hy = yaw * 3.14159265f / 360.0f, hp = pitch * 3.14159265f / 360.0f;
    const float cy = cosf(hy), sy = sinf(hy), cp = cosf(hp), sp = sinf(hp);
    q[0] = cy * sp; q[1] = sy * cp; q[2] = -sy * sp; q[3] = cy * cp;   /* yaw(y) * pitch(x) */
}
static ABI int32_t tracker_get_result(const TrackerGetResultParam *param, TrackerResult *result) {
    VR_LOG("sceVrTrackerGetResult(size %u, handle 0x%x, type %u, prediction %llu, orientation %u, usage %u)",
           param ? param->size : 0, param ? param->handle : 0, param ? param->result_type : 0,
           param ? (unsigned long long)param->prediction_time : 0ull, param ? param->orientation_type : 0,
           param ? param->usage_type : 0);
    if (!param || !result) return (int32_t)0x81260806;
    int device = -1;
    for (int i = 0; i < 4; ++i) if (tracker_handles[i] == param->handle) device = i;
    if (device < 0) return VR_TRACKER_DEVICE_NOT_REGISTERED;
    memset(result, 0, sizeof(*result));
    result->handle = param->handle;
    result->connected = 1;
    result->timestamp = result->device_timestamp = runtime_process_time_us();
    result->status = 1;                                   /* tracking */
    result->position_quality = result->orientation_quality = 9;   /* full */
    result->camera_orientation[3] = 1.0f;
    result->user_frame_number = param->user_frame_number;
    if (device == DEVICE_HMD) {
        float q[4];
        head_orientation(q);
        const float right[3] = {1 - 2 * (q[1] * q[1] + q[2] * q[2]), 2 * (q[0] * q[1] + q[3] * q[2]),
                                2 * (q[0] * q[2] - q[3] * q[1])};   /* the head's +x axis */
        pose_at(&result->info.hmd.device, 0, 0, 0);
        pose_at(&result->info.hmd.head, 0, 0, 0);
        pose_at(&result->info.hmd.left_eye, -0.0315f * right[0], -0.0315f * right[1], -0.0315f * right[2]);
        pose_at(&result->info.hmd.right_eye, 0.0315f * right[0], 0.0315f * right[1], 0.0315f * right[2]);
        TrackerPose *poses[] = {&result->info.hmd.device, &result->info.hmd.head, &result->info.hmd.left_eye,
                                &result->info.hmd.right_eye};
        for (int i = 0; i < 4; ++i) {
            poses[i]->ox = q[0]; poses[i]->oy = q[1]; poses[i]->oz = q[2]; poses[i]->ow = q[3];
        }
        result->info.hmd.rear_tracking_status = 1;
        result->info.hmd.sensor_read_system_timestamp = result->timestamp;
    } else {
        pose_at(&result->info.other.device, 0.15f, -0.35f, -0.35f);   /* held in front, below the eyes */
    }
    return 0;
}

/* ---- libSceCamera: attached and streaming (the tracker above needs no real images) ---- */
static ABI int32_t camera_is_attached(int32_t index) {
    VR_LOG("sceCameraIsAttached(%d) from image+0x%llx", index,
           (unsigned long long)((uintptr_t)__builtin_return_address(0) - (uintptr_t)runtime_image_base()));
    return 1;
}
static ABI int32_t camera_open(int32_t user, int32_t type, int32_t index, const void *param) {
    VR_LOG("sceCameraOpen(user %d, type %d, index %d, %p)", user, type, index, param);
    return CAMERA_HANDLE;
}
static ABI int32_t camera_ok(int32_t handle) { VR_LOG("sceCamera call (0x%x)", handle); return 0; }
static ABI int32_t camera_get_frame_data(int32_t handle, void *frame) {
    VR_LOG("sceCameraGetFrameData(0x%x, %p)", handle, frame);
    return 0;
}

/* ---- libSceMove: two Move controllers, connected and idle (the VR Experience menu entry
 * needs both, a DualShock 4 is not enough) ---- */
#define MOVE_HANDLE 0x0d000000
typedef struct {
    float accelerometer[3], gyro[3];
    uint16_t buttons, trigger;
    uint16_t ext_status, ext_digital0, ext_digital1, ext_analog[4]; uint8_t ext_custom[5];
    uint8_t pad_;
    int64_t timestamp;
    int32_t count;
    float temperature;
} MoveData;
typedef struct { float sphere_radius, accelerometer_offset[3]; } MoveDeviceInfo;
_Static_assert(sizeof(MoveData) == 64, "OrbisMoveData layout");
static ABI int32_t move_ok(void) { return 0; }
static ABI int32_t move_open(int32_t user, int32_t type, int32_t index) {
    VR_LOG("sceMoveOpen(user %d, type %d, index %d)", user, type, index);
    if (index < 0 || index > 1) return MOVE_NOT_CONNECTED;
    return MOVE_HANDLE + index;
}
static int move_index(int32_t handle) {
    return handle == MOVE_HANDLE || handle == MOVE_HANDLE + 1 ? handle - MOVE_HANDLE : -1;
}
/* PS Move buttons from the PC pad (PS4 pad bits). Face buttons and Options reach both controllers;
 * R1/R2 are controller 0's Move button and T (trigger), L1/L2 controller 1's. Move bits as the game
 * decodes them: square 7, cross 6, circle 5, triangle 4, start 3, move 2, T 1, select 0. */
static uint16_t move_buttons(int index, uint16_t *trigger) {
    const uint32_t pad = runtime_pad_buttons();
    uint16_t b = 0;
    if (pad & 0x8000) b |= 1u << 7;      /* square */
    if (pad & 0x4000) b |= 1u << 6;      /* cross */
    if (pad & 0x2000) b |= 1u << 5;      /* circle */
    if (pad & 0x1000) b |= 1u << 4;      /* triangle */
    if (pad & 0x0008) b |= 1u << 3;      /* options -> start */
    const uint32_t move = index ? 0x0400 : 0x0800, t = index ? 0x0100 : 0x0200;   /* L1/L2, R1/R2 */
    if (pad & move) b |= 1u << 2;
    if (pad & t) b |= 1u << 1;
    *trigger = pad & t ? 255 : 0;
    return b;
}
static ABI int32_t move_read_state(int32_t handle, MoveData *data) {
    VR_LOG("sceMoveReadStateLatest(0x%x)", handle);
    if (move_index(handle) < 0) return MOVE_NO_CONTROLLER;
    if (!data) return (int32_t)0x80EE0003;
    static int32_t count[2];
    memset(data, 0, sizeof(*data));
    data->accelerometer[1] = 1.0f;          /* at rest: 1 g */
    data->timestamp = (int64_t)runtime_process_time_us();
    data->count = ++count[move_index(handle)];
    data->temperature = 30.0f;
    data->buttons = move_buttons(move_index(handle), &data->trigger);
    return 0;
}
static ABI int32_t move_device_info(int32_t handle, MoveDeviceInfo *info) {
    VR_LOG("sceMoveGetDeviceInfo(0x%x)", handle);
    if (move_index(handle) < 0) return MOVE_NO_CONTROLLER;
    if (!info) return (int32_t)0x80EE0003;
    memset(info, 0, sizeof(*info));
    info->sphere_radius = 0.0225f;
    return 0;
}
static ABI int32_t move_set_vibration(int32_t handle, const void *param) {
    VR_LOG("sceMoveSetVibration(0x%x, %p)", handle, param);
    return move_index(handle) < 0 ? MOVE_NO_CONTROLLER : 0;
}

/* ---- Dialogs and the social screen ---- */
static ABI int32_t setup_dialog_open(const void *param) { VR_LOG("sceHmdSetupDialogOpen(%p)", param); return 0; }
static ABI int32_t dialog_finished(void) { return DIALOG_FINISHED; }
static ABI int32_t setup_dialog_result(int32_t *result) {
    VR_LOG("sceHmdSetupDialogGetResult");
    if (result) memset(result, 0, 36);    /* OK: the headset is set up */
    return 0;
}
static ABI int32_t vr_service_dialog_open(const void *param) { VR_LOG("sceVrServiceDialogOpen(%p)", param); return 0; }
static ABI int32_t social_ok(uint64_t a, uint64_t b) {
    VR_LOG("sceSocialScreen call (0x%llx, 0x%llx)", (unsigned long long)a, (unsigned long long)b);
    return 0;
}
static ABI int32_t vr_ok(void) { return 0; }

static const RuntimeExport exports[] = {
    {"sceHmdInitialize315", hmd_initialize}, {"sceHmdTerminate", hmd_terminate}, {"sceHmdOpen", hmd_open},
    {"sceHmdClose", hmd_close}, {"sceHmdGetDeviceInformation", hmd_device_information},
    {"sceHmdGetDeviceInformationByHandle", hmd_device_information_by_handle},
    {"sceHmdGetFieldOfView", hmd_field_of_view}, {"sceHmdGet2DEyeOffset", hmd_2d_eye_offset},
    {"sceHmdReprojectionInitialize", rp_initialize}, {"sceHmdReprojectionQueryGarlicBuffAlign", rp_garlic_align},
    {"sceHmdReprojectionQueryGarlicBuffSize", rp_garlic_size}, {"sceHmdReprojectionQueryOnionBuffAlign", rp_onion_align},
    {"sceHmdReprojectionQueryOnionBuffSize", rp_onion_size}, {"sceHmdReprojectionSetDisplayBuffers", rp_set_display_buffers},
    {"sceHmdReprojectionUnsetDisplayBuffers", rp_unset_display_buffers},
    {"sceHmdReprojectionSetOutputMinColor", rp_set_output_min_color}, {"sceHmdReprojectionStop", rp_stop},
    {"sceHmdReprojectionStart", rp_start}, {"sceHmdReprojectionStart2dVr", rp_start_2d_vr},
    {"sceHmdReprojectionStartWideNear", rp_start_wide_near},
    {"sceHmdReprojectionStartWideNearWithOverlay", rp_start_wide_near_overlay},
    {"sceHmdReprojectionStartWithOverlay", rp_start_overlay},
    {"sceVrTrackerQueryMemory", tracker_query_memory}, {"sceVrTrackerInit", tracker_init},
    {"sceVrTrackerTerm", tracker_term}, {"sceVrTrackerRegisterDevice", tracker_register},
    {"sceVrTrackerUnregisterDevice", tracker_unregister}, {"sceVrTrackerGetTime", tracker_get_time},
    {"sceVrTrackerGetResult", tracker_get_result}, {"sceVrTrackerGpuSubmit", tracker_gpu_submit},
    {"sceVrTrackerGpuWaitAndCpuProcess", tracker_gpu_wait_and_cpu_process},
    {"sceVrTrackerRecalibrate", tracker_recalibrate}, {"sceVrTrackerUpdateMotionSensorData", tracker_update_motion},
    {"sceCameraIsAttached", camera_is_attached}, {"sceCameraOpen", camera_open}, {"sceCameraStart", camera_ok},
    {"sceCameraStop", camera_ok}, {"sceCameraSetConfig", camera_ok}, {"sceCameraSetVideoSync", camera_ok},
    {"sceCameraGetFrameData", camera_get_frame_data},
    {"sceMoveInit", move_ok}, {"sceMoveTerm", move_ok}, {"sceMoveOpen", move_open}, {"sceMoveClose", move_ok},
    {"sceMoveReadStateLatest", move_read_state}, {"sceMoveGetDeviceInfo", move_device_info},
    {"sceMoveSetVibration", move_set_vibration},
    {"sceHmdSetupDialogInitialize", vr_ok}, {"sceHmdSetupDialogTerminate", vr_ok},
    {"sceHmdSetupDialogOpen", setup_dialog_open}, {"sceHmdSetupDialogClose", vr_ok},
    {"sceHmdSetupDialogUpdateStatus", dialog_finished}, {"sceHmdSetupDialogGetResult", setup_dialog_result},
    {"sceVrServiceDialogInitialize", vr_ok}, {"sceVrServiceDialogTerminate", vr_ok},
    {"sceVrServiceDialogOpen", vr_service_dialog_open}, {"sceVrServiceDialogClose", vr_ok},
    {"sceVrServiceDialogUpdateStatus", dialog_finished},
    {"sceSocialScreenInitialize", social_ok}, {"sceSocialScreenTerminate", vr_ok},
    {"sceSocialScreenInitializeSeparateModeParameter", social_ok}, {"sceSocialScreenSetMode", social_ok},
    {"sceSocialScreenConfigureSeparateMode", social_ok}, {"sceSocialScreenOpenSeparateMode", social_ok},
    {"sceSocialScreenCloseSeparateMode", vr_ok},
};

int runtime_vr_enabled(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *env = getenv("GOW3_VR");
        enabled = env && *env && strcmp(env, "0") != 0;
        const char *first = getenv("GOW3_VR_LOG_FIRST");
        if (first && *first) vr_log_first = atoi(first);
        if (enabled) { puts("VR: PlayStation VR emulation on (GOW3_VR)"); fflush(stdout); }
    }
    return enabled;
}

uintptr_t runtime_vr_resolve(const char *name) {
    return runtime_vr_enabled() ? RUNTIME_LOOKUP(exports, name) : 0;
}
