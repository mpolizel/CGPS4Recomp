/* Concrete Genie: the mouse turns the camera (GOW3_PAD_STICK_GYRO=mouse), and the painting option the
 * launcher's choice needs is set in the game.
 *
 * The game's camera reads the right stick (axes AimX, AimY) into its input block once a frame and
 * adds stick^2 * speed * time to its yaw and pitch, in one function for walking and another for the
 * fixed views. These places, the same code in 01.00 and 01.07, found by their bytes, get a jump to a
 * stub:
 *   input  after AimY is stored: camera_input(camera, player) takes the mouse's movement;
 *   yaw, pitch (twice)  the stick's turn becomes turn * keep + the mouse's degrees.
 * So the mouse turns the camera by exactly its movement, without the stick's speed limit or curve. */
#include "runtime.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef ABI
#define ABI __attribute__((sysv_abi))
#endif

enum { AIM_X=0x1a38, AIM_Y=0x1a3c,        /* camera: the stick as read, -1..1 */
       PLAYER_PAINTING=0x3698,            /* player: the painting view is open */
       SETTING_INVERT_X=0x44, SETTING_INVERT_Y=0x45, SETTING_MOTION_CONTROL=0x47 };
#define DEGREES_PER_POINT 0.05f           /* the camera's turn at 100% mouse sensitivity */

/* Read by the stubs: {keep, add}; written by them, for the trace: the last turn, how many there were
 * and the camera state turned (pitch at +0xf4, yaw at +0xf8). */
enum { VIEW_YAW, VIEW_PITCH, WALK_YAW, WALK_PITCH, TURNS };
static struct { float keep, add, turned; uint32_t count; const unsigned char *state; } turns[TURNS]={
    {1.0f,0.0f,0.0f,0,NULL},{1.0f,0.0f,0.0f,0,NULL},{1.0f,0.0f,0.0f,0,NULL},{1.0f,0.0f,0.0f,0,NULL}};
static void turn(int axis, float keep, float degrees) {
    /* Walking subtracts the stick's pitch turn from the camera's height, the other views add it negated. */
    turns[axis].keep=turns[axis+2].keep=keep;
    turns[axis].add=axis ? -degrees : degrees; turns[axis+2].add=degrees;
}
static unsigned char *(ABI *game_settings)(void);
static int mouse_on, motion_control, trace;
static float sensitivity=1.0f;
static volatile uint64_t walking_us; /* last frame the camera, not the painting, took the mouse */

static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000000u+(uint64_t)t.tv_nsec/1000u; }

/* The camera has the mouse now: the painting's virtual motion sensor leaves it alone. */
int runtime_camera_has_mouse(void) { return walking_us && now_us()-walking_us<150000u; }

static ABI void camera_input(unsigned char *camera, const unsigned char *player) {
    static uint64_t last;
    unsigned char *settings=game_settings ? game_settings() : NULL;
    if (settings && motion_control && settings[SETTING_MOTION_CONTROL]!=1) {
        printf("Camera: the game's Painting Controls set to Motion Control (was %d)\n",settings[SETTING_MOTION_CONTROL]);
        settings[SETTING_MOTION_CONTROL]=1;
    }
    if (!mouse_on) return;
    const uint64_t now=now_us(), since=last ? now-last : 1000000u;
    if (trace) {
        static int left; static uint64_t shown;
        if (turns[WALK_YAW].add!=0.0f || turns[WALK_PITCH].add!=0.0f) left=6;
        if (left>0 || now-shown>5000000u) {
            const unsigned char *state=turns[WALK_YAW].state;
            printf("Camera: after %llu us, stick %.2f %.2f, turns walking %u/%u last %.3f %.3f, view %u/%u, yaw %.3f pitch %.3f\n",(unsigned long long)since,
                   *(float *)(void *)(camera+AIM_X),*(float *)(void *)(camera+AIM_Y),turns[WALK_YAW].count,turns[WALK_PITCH].count,
                   turns[WALK_YAW].turned,turns[WALK_PITCH].turned,turns[VIEW_YAW].count,turns[VIEW_PITCH].count,
                   state ? *(const float *)(const void *)(state+0xf8) : 0.0f,state ? *(const float *)(const void *)(state+0xf4) : 0.0f);
            shown=now; if (left) --left;
        }
    }
    if (since<1000u) return; /* read again in the same frame: the same turn holds */
    last=now;
    turn(0,1.0f,0.0f); turn(1,1.0f,0.0f);
    if (player && player[PLAYER_PAINTING]) { walking_us=0; return; }
    const int resumed=!runtime_camera_has_mouse();
    walking_us=now;
    float x=0.0f, y=0.0f;
    runtime_pad_mouse_take(&x,&y);
    if (resumed) return; /* moved in a menu, a film or the painting: not the camera's */
    if (x==0.0f && y==0.0f) return;
    /* Signs as the stick's axes: right and down are positive. */
    float yaw=x*DEGREES_PER_POINT*sensitivity, down=y*DEGREES_PER_POINT*sensitivity;
    if (settings && settings[SETTING_INVERT_X]) yaw=-yaw;
    if (settings && settings[SETTING_INVERT_Y]) down=-down;
    /* Where the stick rests, the game sees one pushed as fast as the mouse: it stops the camera's own
     * following, and the views without the yaw and pitch stubs move as with a stick. */
    const float seconds=(since>100000u ? 100000u : since)*1e-6f, degrees[2]={yaw,down};
    for (int i=0;i<2;++i) {
        float aim;
        memcpy(&aim,camera+(i ? AIM_Y : AIM_X),4);
        const int rests=aim==0.0f && degrees[i]!=0.0f;
        turn(i,rests ? 0.0f : 1.0f,degrees[i]);
        if (!rests) continue;
        aim=degrees[i]/(seconds*180.0f);
        const float size=fmaxf(0.06f,fminf(1.0f,fabsf(aim)));
        aim=copysignf(size,aim);
        memcpy(camera+(i ? AIM_Y : AIM_X),&aim,4);
    }
    if (trace) printf("Camera: mouse %.1f %.1f, turn %.3f %.3f\n",x,y,yaw,down);
}

static const unsigned char input_code[]={0xc5,0xfa,0x11,0x83,0x3c,0x1a,0x00,0x00,0xe8}; /* vmovss [rbx+AIM_Y],xmm0; call */
static const unsigned char yaw_code[]={0xc5,0xf2,0x58,0xc0,0xc4,0xc1,0x7a,0x11,0x86,0xf8,0x00,0x00,0x00}; /* vaddss xmm0,xmm1,xmm0; vmovss [r14+0xf8],xmm0 */
static const unsigned char pitch_code[]={0xc5,0xfa,0x58,0xc1,0xc4,0xc1,0x7a,0x11,0x45,0x00}; /* vaddss xmm0,xmm0,xmm1; vmovss [r13],xmm0 */

static const unsigned char walk_yaw_code[]={0xc5,0xda,0x59,0xdb,0xc5,0xe2,0x58,0xd2,0x0f,0x84}; /* vmulss xmm3,xmm4,xmm3; vaddss xmm2,xmm3,xmm2; je */
static const unsigned char walk_pitch_code[]={0xc5,0xe2,0x59,0xd2,0xc5,0xf2,0x5c,0xca,0x0f,0x84}; /* vmulss xmm2,xmm3,xmm2; vsubss xmm1,xmm1,xmm2; je */

/* The one place in [from, to) holding `code`, or 0. */
static size_t find_once(const unsigned char *image, size_t from, size_t to, const unsigned char *code, size_t size) {
    size_t found=0;
    for (size_t at=from; at+size<=to; ++at) {
        const unsigned char *hit=memchr(image+at,code[0],to-size+1-at);
        if (!hit) break;
        at=(size_t)(hit-image);
        if (memcmp(hit,code,size)) continue;
        if (found) return 0;
        found=at;
    }
    return found;
}
static unsigned char *put(unsigned char *at, const void *bytes, size_t size) { memcpy(at,bytes,size); return at+size; }
static unsigned char *put_address(unsigned char *at, const void *address) { return put(at,&address,8); }
static unsigned char *put_back_jump(unsigned char *at, const unsigned char *target) {
    at=put(at,"\xff\x25\x00\x00\x00\x00",6); /* jmp [rip] */
    return put_address(at,target);
}
static int jump(unsigned char *image, size_t at, size_t length, const unsigned char *stub) {
    const int64_t delta=(int64_t)(uintptr_t)stub-(int64_t)(uintptr_t)(image+at+5);
    if (delta<INT32_MIN || delta>INT32_MAX) return 0;
    const int32_t relative=(int32_t)delta;
    image[at]=0xe9; memcpy(image+at+1,&relative,4); memset(image+at+5,0x90,length-5);
    return 1;
}
/* The stick's turn is in xmm`reg` after the first `before` bytes of `code`. Flags are kept: the walking
 * camera tests them right after. `state`: the last two bytes of mov [rax+16],r14 or r15. */
static void turn_stub(unsigned char *stub, const void *turned, int reg, const char *state, const unsigned char *code, size_t before, size_t size, const unsigned char *back) {
    const unsigned char vvvv=(unsigned char)(0x80|((~reg&15)<<3)|2), field=(unsigned char)(reg<<3);
    stub=put(stub,code,before);
    stub=put(stub,"\x9c\x50\x48\xb8",4); stub=put_address(stub,turned); /* pushfq; push rax; mov rax,turned */
    stub=put(stub,(const unsigned char[]){0xc5,vvvv,0x59,field},4);      /* vmulss xmmR,xmmR,[rax] */
    stub=put(stub,(const unsigned char[]){0xc5,vvvv,0x58,(unsigned char)(0x40|field),4},5); /* vaddss xmmR,xmmR,[rax+4] */
    stub=put(stub,(const unsigned char[]){0xc5,0xfa,0x11,(unsigned char)(0x40|field),8},5); /* vmovss [rax+8],xmmR */
    stub=put(stub,"\x4c\x89",2); stub=put(stub,state,2);
    stub=put(stub,"\xff\x40\x0c\x58\x9d",5);                            /* inc dword [rax+12]; pop rax; popfq */
    put_back_jump(put(stub,code+before,size-before),back);
}

/* Ultrawide (an output wider than 16:9): the game's cameras keep their own 16:9, with black sides.
 * Unreal's CalculateProjectionMatrixGivenView(view, axis constraint, viewport, projection data) gets
 * the view with the picture's real shape and a horizontal field of view widened to match: the height
 * seen stays the same, the sides show more. */
enum { VIEW_FOV=0x18, VIEW_ASPECT=0x28, VIEW_FLAGS=0x2c /* bit 0: keeps its aspect */, VIEW_ORTHOGRAPHIC=0x2d, DATA_RECT=0x90 };
typedef void (ABI *ProjectionFn)(unsigned char *view, const unsigned char *axis, void *viewport, unsigned char *data);
static ProjectionFn game_projection;
static int wide_trace;
static ABI void wide_projection(unsigned char *view, const unsigned char *axis, void *viewport, unsigned char *data) {
    int32_t rect[4];
    float fov, aspect;
    memcpy(rect,data+DATA_RECT,sizeof(rect)); memcpy(&fov,view+VIEW_FOV,4); memcpy(&aspect,view+VIEW_ASPECT,4);
    const int keeps=view[VIEW_FLAGS]&1, width=rect[2]-rect[0], height=rect[3]-rect[1];
    const float shape=width>0 && height>0 ? (float)width/(float)height : 0.0f, designed=keeps ? aspect : 16.0f/9.0f;
    const int widen=view[VIEW_ORTHOGRAPHIC]!=1 && designed>1.0f && shape>designed*1.01f && fov>1.0f && fov<170.0f;
    if (wide_trace) {
        static float last_fov, last_aspect; static int last_keeps=-1;
        if (fabsf(fov-last_fov)>2.0f || aspect!=last_aspect || keeps!=last_keeps) {
            printf("Camera: %dx%d, fov %.2f aspect %.4f, keeps it %d, axis %d, widened %d\n",width,height,fov,aspect,keeps,*axis,widen);
            last_fov=fov; last_aspect=aspect; last_keeps=keeps;
        }
    }
    if (!widen) { game_projection(view,axis,viewport,data); return; }
    const float half=3.14159265f/360.0f, wide=atanf(tanf(fov*half)*shape/designed)/half;
    memcpy(view+VIEW_FOV,&wide,4); memcpy(view+VIEW_ASPECT,&shape,4);
    game_projection(view,axis,viewport,data);
    memcpy(view+VIEW_FOV,&fov,4); memcpy(view+VIEW_ASPECT,&aspect,4);
}
static const unsigned char projection_code[]={0x55,0x48,0x89,0xe5,0x41,0x56,0x53,0x48,0x83,0xec,0x10,0x49,0x89,0xfe,
                                              0x48,0x89,0xcb,0x41,0xf6,0x46,0x2c,0x01};
static void install_wide(unsigned char *image, size_t image_size, unsigned char *stub) {
    const char *w=getenv("GOW3_INTERNAL_WIDTH"), *h=getenv("GOW3_INTERNAL_HEIGHT"), *on=getenv("GOW3_ULTRAWIDE"), *log=getenv("GOW3_ULTRAWIDE_TRACE");
    if (!w || !h || atoi(h)<=0 || (float)atoi(w)/(float)atoi(h)<1.8f || (on && on[0]=='0')) return;
    wide_trace=log && log[0]=='1';
    const size_t at=find_once(image,0,image_size,projection_code,sizeof(projection_code));
    if (!at) { printf("Camera: ultrawide unavailable (this build's code is not known)\n"); return; }
    put_back_jump(put(stub+32,projection_code,7),image+at+7); /* the first three pushes, then the rest */
    game_projection=(ProjectionFn)(void *)(stub+32);
    put_address(put(stub,"\xff\x25\x00\x00\x00\x00",6),(const void *)wide_projection);
    printf("Camera: ultrawide %s (%#zx)\n",jump(image,at,7,stub) ? "picture" : "unavailable, out of jump range",at);
}

/* `stubs`: one writable page, made executable by the caller afterwards. */
void runtime_camera_install(unsigned char *image, size_t image_size, unsigned char *stubs) {
    install_wide(image,image_size,stubs+1024);
    const char *aim=getenv("GOW3_PAD_STICK_GYRO"), *percent=getenv("GOW3_MOUSE_SENSITIVITY"), *log=getenv("GOW3_CAMERA_MOUSE_TRACE");
    mouse_on=aim && !strcmp(aim,"mouse");
    motion_control=mouse_on || (aim && !strcmp(aim,"0")); /* the controller's motion sensor */
    if (!motion_control) return;
    trace=log && log[0]=='1';
    if (percent && atoi(percent)>0) sensitivity=fminf(5.0f,fmaxf(0.1f,(float)atoi(percent)/100.0f));
    const size_t end=image_size<0x1000000 ? image_size : 0x1000000; /* the game's own code comes first */
    const size_t input=find_once(image,0,end,input_code,sizeof(input_code)), yaw=find_once(image,0,end,yaw_code,sizeof(yaw_code));
    const size_t pitch=yaw ? find_once(image,yaw,yaw+0x1000,pitch_code,sizeof(pitch_code)) : 0;
    const size_t walk_yaw=find_once(image,0,end,walk_yaw_code,sizeof(walk_yaw_code));
    const size_t walk_pitch=walk_yaw ? find_once(image,walk_yaw,walk_yaw+0x1000,walk_pitch_code,sizeof(walk_pitch_code)) : 0;
    /* The settings' getter is called just before AimY's inversion. */
    const size_t getter_call=input>0x23 ? input-0x23 : 0;
    if (!input || !yaw || !pitch || !walk_yaw || !walk_pitch || image[getter_call]!=0xe8) {
        printf("Camera: mouse unavailable (this build's code is not known)\n");
        mouse_on=0; return;
    }
    int32_t relative; memcpy(&relative,image+getter_call+1,4);
    game_settings=(unsigned char *(ABI *)(void))(void *)(image+getter_call+5+relative);
    unsigned char *at=put(stubs,input_code,8);
    at=put(at,"\x48\x89\xdf\x4c\x89\xf6\x48\xb8",8);               /* mov rdi,rbx; mov rsi,r14; mov rax,handler */
    at=put_address(at,(const void *)camera_input);
    put_back_jump(put(at,"\xff\xd0",2),image+input+8);             /* call rax */
    turn_stub(stubs+256,&turns[VIEW_YAW],1,"\x70\x10",yaw_code,0,sizeof(yaw_code),image+yaw+sizeof(yaw_code));
    turn_stub(stubs+384,&turns[VIEW_PITCH],1,"\x70\x10",pitch_code,0,sizeof(pitch_code),image+pitch+sizeof(pitch_code));
    turn_stub(stubs+512,&turns[WALK_YAW],3,"\x78\x10",walk_yaw_code,4,8,image+walk_yaw+8);
    turn_stub(stubs+640,&turns[WALK_PITCH],2,"\x78\x10",walk_pitch_code,4,8,image+walk_pitch+8);
    const int ok=jump(image,input,8,stubs) && jump(image,yaw,sizeof(yaw_code),stubs+256) && jump(image,pitch,sizeof(pitch_code),stubs+384) &&
                 jump(image,walk_yaw,8,stubs+512) && jump(image,walk_pitch,8,stubs+640);
    if (!ok) mouse_on=0;
    printf("Camera: %s (input %#zx, views %#zx %#zx, walking %#zx %#zx)\n",!ok ? "mouse unavailable (out of jump range)" :
           mouse_on ? "turned by the mouse" : "Painting Controls follow the launcher",input,yaw,pitch,walk_yaw,walk_pitch);
}
