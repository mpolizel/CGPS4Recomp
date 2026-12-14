/* The gamepads' motion sensors (src/runtime_pad.c): a virtual pad with a gyroscope and an
 * accelerometer, read as the game reads it. */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include "../src/runtime_pad.c"

int runtime_camera_has_mouse(void) { return 0; }
int gow3gpu_overlay_captures_input(void) { return 0; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    (void)table; (void)count; (void)name; return 0;
}
void gow3gpu_choice_set_input(uint32_t (*read)(void)) { (void)read; }
void runtime_ue4_setres_poll(void) {}
static uint64_t clock_ns=1000000000u;
static SDL_JoystickID attach(int sensors, SDL_Joystick **joystick) {
    SDL_VirtualJoystickSensorDesc sensor[2]={{SDL_SENSOR_ACCEL,250.0f},{SDL_SENSOR_GYRO,250.0f}};
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes=SDL_GAMEPAD_AXIS_COUNT; desc.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
    desc.button_mask=(1u<<SDL_GAMEPAD_BUTTON_COUNT)-1; desc.axis_mask=(1u<<SDL_GAMEPAD_AXIS_COUNT)-1;
    desc.name=sensors ? "motion pad" : "plain pad"; desc.vendor_id=0x1d50; desc.product_id=(Uint16)(0x6190+sensors);
    if (sensors) { desc.nsensors=2; desc.sensors=sensor; }
    const SDL_JoystickID id=SDL_AttachVirtualJoystick(&desc);
    assert(id && (*joystick=SDL_OpenJoystick(id)));
    return id;
}
/* `seconds` of samples, 250 a second; the accelerometer shows `up` (the pad's frame). */
static void feed(SDL_Joystick *j, float seconds, float gx, float gy, float gz, const float up[3]) {
    const float gyro[3]={gx,gy,gz}, accel[3]={up[0]*GRAVITY,up[1]*GRAVITY,up[2]*GRAVITY};
    for (int i=0;i<(int)(seconds*250.0f+0.5f);++i) {
        clock_ns+=4000000u;
        assert(SDL_SendJoystickVirtualSensorData(j,SDL_SENSOR_ACCEL,clock_ns,accel,3));
        assert(SDL_SendJoystickVirtualSensorData(j,SDL_SENSOR_GYRO,clock_ns,gyro,3));
        SDL_UpdateJoysticks();
        SDL_FlushEvents(SDL_EVENT_FIRST,SDL_EVENT_LAST);
    }
}
static int near(float a, float b, float e) { return fabsf(a-b)<=e; }

int main(void) {
#ifdef _WIN32
    _putenv_s("GOW3_PAD_STICK_GYRO","auto");
#else
    setenv("GOW3_PAD_STICK_GYRO","auto",1);
#endif
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI,"0"); /* the pads of this PC stay out of it */
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT,"0"); SDL_SetHint(SDL_HINT_XINPUT_ENABLED,"0"); SDL_SetHint("SDL_JOYSTICK_WGI","0"); SDL_SetHint("SDL_JOYSTICK_DIRECTINPUT","0");
    assert(SDL_Init(SDL_INIT_GAMEPAD|SDL_INIT_EVENTS));
    const float level[3]={0,1,0};
    SDL_Joystick *motion, *plain;
    attach(1,&motion);
    PadData d;
    assert(pad_init()==0 && pad_open(1,0,0,NULL)==PAD_HANDLE);
    assert(pad_read_state(1,&d)==0);

    /* Level and still: identity, 1 g up. */
    feed(motion,0.2f,0,0,0,level);
    pad_read_state(1,&d);
    assert(near(d.orientation[3],1,1e-3f) && near(d.acceleration[1],1,1e-3f) && near(d.acceleration[2],0,1e-3f));

    /* Turned left 1 rad/s for half a second: yaw about y, as the stick version reports it. */
    feed(motion,0.5f,0,1,0,level);
    pad_read_state(1,&d);
    assert(near(d.orientation[1],sinf(0.25f),5e-3f) && near(d.orientation[3],cosf(0.25f),5e-3f));
    assert(near(d.angular_velocity[1],1,1e-3f) && near(d.angular_velocity[0],0,1e-3f));

    /* Re-centred: identity again. */
    assert(pad_reset_orientation(PAD_HANDLE)==0);
    pad_read_state(1,&d);
    assert(near(d.orientation[1],0,1e-4f) && near(d.orientation[3],1,1e-4f));

    /* Front up 0.4 rad, gravity agrees (the stick version's signs): pitch about x, and it stays. */
    const float up[3]={0,cosf(0.4f),-sinf(0.4f)};
    for (int i=1;i<=100;++i) { const float a=0.004f*(float)i, u[3]={0,cosf(a),-sinf(a)}; feed(motion,0.004f,1,0,0,u); }
    feed(motion,5.0f,0,0,0,up);
    pad_read_state(1,&d);
    assert(near(d.orientation[0],sinf(0.2f),0.01f) && near(d.orientation[1],0,0.01f));

    /* A gyroscope with a bias, pad at rest: the yaw stops drifting. */
    feed(motion,2.5f,0,0.03f,0,up);
    pad_reset_orientation(PAD_HANDLE);
    feed(motion,20.0f,0,0.03f,0,up);
    pad_read_state(1,&d);
    assert(near(d.orientation[1],0,5e-3f) && near(d.angular_velocity[1],0,2e-3f));

    /* Another pad without a sensor takes over once used: its right stick aims. */
    attach(0,&plain);
    gamepad_scan_us=0;
    pad_read_state(1,&d);
    assert(gamepad_count==2);
    assert(SDL_SetJoystickVirtualAxis(plain,SDL_GAMEPAD_AXIS_RIGHTX,32767));
    SDL_UpdateJoysticks();
    for (int i=0;i<5;++i) { pad_read_state(1,&d); SDL_Delay(10); }
    assert(d.angular_velocity[1]<-1.0f && d.orientation[1]<0);
    SDL_SetJoystickVirtualAxis(plain,SDL_GAMEPAD_AXIS_RIGHTX,0);

    /* Back to the first pad with a button. */
    assert(SDL_SetJoystickVirtualButton(motion,SDL_GAMEPAD_BUTTON_SOUTH,true));
    feed(motion,0.1f,0.5f,0,0,up);
    pad_read_state(1,&d);
    assert(near(d.angular_velocity[0],0.5f,0.01f));
    SDL_Quit();
    puts("PASS: pad motion sensor: turn, tilt, re-centre, bias, pad in use");
}
