/* Concrete Genie: system libraries the game imports that the earlier UE4 title did not, answered the way a
 * PS4 with no PlayStation VR, camera, Move controllers or PSN connection would answer them.
 * Hardware: initialization succeeds, opening a device fails (nothing attached). PSN: every
 * request fails (offline). System dialogs initialize, never open, and report "initialized". */
#define _GNU_SOURCE
#include "runtime.h"
#include <stdio.h>
#include <string.h>

#define CG_NOT_CONNECTED ((int32_t)0x81290007)   /* HMD, camera, Move, tracker: no device */
#define CG_NOT_SUPPORTED ((int32_t)0x80020016)   /* generic "invalid" from the kernel */
#define CG_OFFLINE       ((int32_t)0x80550003)   /* NP: not signed in */
#define DIALOG_STATUS_INITIALIZED 1

static ABI int32_t cg_ok(void) { return 0; }
static ABI int32_t cg_false(void) { return 0; }
static ABI int32_t cg_no_device(void) { return CG_NOT_CONNECTED; }
static ABI int32_t cg_unsupported(void) { return CG_NOT_SUPPORTED; }
static ABI int32_t cg_offline(void) { return CG_OFFLINE; }
static ABI int32_t cg_dialog_status(void) { return DIALOG_STATUS_INITIALIZED; }
static ABI const char *cg_str_error(int32_t code) { (void)code; return "unknown error"; }

/* inet_pton for AF_INET (2): dotted IPv4 into 4 network-order bytes; 1 ok, 0 malformed. */
static ABI int32_t cg_inet_pton(int32_t family, const char *text, void *out) {
    if (family!=2 || !text || !out) return -1;
    unsigned parts[4]; char tail;
    if (sscanf(text,"%u.%u.%u.%u%c",&parts[0],&parts[1],&parts[2],&parts[3],&tail)!=4) return 0;
    unsigned char *b=out;
    for (int i=0;i<4;++i) { if (parts[i]>255) return 0; b[i]=(unsigned char)parts[i]; }
    return 1;
}

static const RuntimeExport exports[]={
    /* PlayStation VR headset: the library loads, no headset is ever found. */
    {"sceHmdInitialize315",cg_ok}, {"sceHmdTerminate",cg_ok}, {"sceHmdClose",cg_ok},
    {"sceHmdOpen",cg_no_device}, {"sceHmdGetDeviceInformation",cg_no_device},
    {"sceHmdGetDeviceInformationByHandle",cg_no_device}, {"sceHmdGetFieldOfView",cg_no_device},
    {"sceHmdGet2DEyeOffset",cg_no_device},
    {"sceHmdReprojectionInitialize",cg_no_device}, {"sceHmdReprojectionQueryGarlicBuffAlign",cg_no_device},
    {"sceHmdReprojectionQueryGarlicBuffSize",cg_no_device}, {"sceHmdReprojectionQueryOnionBuffAlign",cg_no_device},
    {"sceHmdReprojectionQueryOnionBuffSize",cg_no_device}, {"sceHmdReprojectionSetDisplayBuffers",cg_no_device},
    {"sceHmdReprojectionStart",cg_no_device}, {"sceHmdReprojectionStart2dVr",cg_no_device},
    {"sceHmdReprojectionStartWideNear",cg_no_device}, {"sceHmdReprojectionStartWideNearWithOverlay",cg_no_device},
    {"sceHmdReprojectionStartWithOverlay",cg_no_device}, {"sceHmdReprojectionStop",cg_ok},
    {"sceHmdReprojectionUnsetDisplayBuffers",cg_ok}, {"sceHmdReprojectionSetOutputMinColor",cg_ok},
    {"sceVrTrackerInit",cg_no_device}, {"sceVrTrackerTerm",cg_ok}, {"sceVrTrackerQueryMemory",cg_no_device},
    {"sceVrTrackerRegisterDevice",cg_no_device}, {"sceVrTrackerUnregisterDevice",cg_ok},
    {"sceVrTrackerGetResult",cg_no_device}, {"sceVrTrackerGetTime",cg_no_device},
    {"sceVrTrackerGpuSubmit",cg_no_device}, {"sceVrTrackerGpuWaitAndCpuProcess",cg_no_device},
    {"sceVrTrackerRecalibrate",cg_no_device}, {"sceVrTrackerUpdateMotionSensorData",cg_no_device},
    /* PlayStation Camera and Move controllers. */
    {"sceCameraIsAttached",cg_false}, {"sceCameraOpen",cg_no_device}, {"sceCameraStart",cg_no_device},
    {"sceCameraStop",cg_ok}, {"sceCameraSetConfig",cg_no_device}, {"sceCameraSetVideoSync",cg_no_device},
    {"sceCameraGetFrameData",cg_no_device},
    {"sceMoveInit",cg_ok}, {"sceMoveTerm",cg_ok}, {"sceMoveOpen",cg_no_device}, {"sceMoveClose",cg_ok},
    {"sceMoveReadStateLatest",cg_no_device},
    {"sceAudioOutSetMixLevelPadSpk",cg_ok},
    /* System dialogs and the social screen (second-screen output). */
    {"sceHmdSetupDialogInitialize",cg_ok}, {"sceHmdSetupDialogTerminate",cg_ok},
    {"sceHmdSetupDialogOpen",cg_unsupported}, {"sceHmdSetupDialogClose",cg_ok},
    {"sceHmdSetupDialogUpdateStatus",cg_dialog_status}, {"sceHmdSetupDialogGetResult",cg_unsupported},
    {"sceVrServiceDialogInitialize",cg_ok}, {"sceVrServiceDialogTerminate",cg_ok},
    {"sceVrServiceDialogOpen",cg_unsupported}, {"sceVrServiceDialogClose",cg_ok},
    {"sceVrServiceDialogUpdateStatus",cg_dialog_status},
    {"sceSocialScreenDialogTerminate",cg_ok}, {"sceCommonDialogIsUsed",cg_false},
    {"sceSocialScreenInitialize",cg_ok}, {"sceSocialScreenTerminate",cg_ok},
    {"sceSocialScreenInitializeSeparateModeParameter",cg_ok}, {"sceSocialScreenSetMode",cg_unsupported},
    {"sceSocialScreenConfigureSeparateMode",cg_unsupported}, {"sceSocialScreenOpenSeparateMode",cg_unsupported},
    {"sceSocialScreenCloseSeparateMode",cg_ok},
    {"sceContentExportStart",cg_unsupported}, {"sceContentExportFromFile",cg_unsupported},
    {"sceContentExportFinish",cg_ok},
    /* Network odds and ends. */
    {"sceNetCtlInit",cg_ok}, {"sceNetGetpeername",cg_unsupported}, {"inet_pton",cg_inet_pton},
    {"sceNetGetMemoryPoolStats",cg_unsupported}, {"sceSslGetMemoryPoolStats",cg_unsupported},
    {"sceNpInGameMessageGetMemoryPoolStatistics",cg_unsupported}, {"sceNpBandwidthTestGetStatus",cg_offline},
    {"sceAjmMemoryUnregister",cg_ok}, {"sceAjmStrError",cg_str_error},
    {"sceRtcParseDateTime",cg_unsupported},
    /* PSN online services (title storage, rooms, rankings, web API): offline. */
    {"sceNpWebApiAddMultipartPart",cg_offline}, {"sceNpWebApiCreateMultipartRequest",cg_offline},
    {"sceNpWebApiGetMemoryPoolStats",cg_offline}, {"sceNpWebApiRegisterExtdPushEventCallbackA",cg_offline},
    {"sceNpWebApiSendMultipartRequest2",cg_offline}, {"sceNpWebApiUnregisterExtdPushEventCallback",cg_ok},
};

/* Every libSceNpTus / libSceNpMatching2 / libSceNpScore function the runtime does not already
 * answer: by name prefix, all offline. */
static const char *const offline_prefixes[]={"sceNpTus","sceNpMatching2","sceNpScore"};

uintptr_t runtime_cg_resolve(const char *name) {
    uintptr_t found=runtime_vr_resolve(name);   /* GOW3_VR=1 only */
    if (found) return found;
    found=runtime_audio3d_resolve(name);
    if (found) return found;
    found=RUNTIME_LOOKUP(exports,name);
    if (found) return found;
    const char *symbol=runtime_symbol(name);
    if (!symbol) return 0;
    for (size_t i=0;i<sizeof(offline_prefixes)/sizeof(*offline_prefixes);++i)
        if (!strncmp(symbol,offline_prefixes[i],strlen(offline_prefixes[i]))) return (uintptr_t)cg_offline;
    return 0;
}
