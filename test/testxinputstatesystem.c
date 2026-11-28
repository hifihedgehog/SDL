/*
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely.
*/

/* The XInput driver update with OpenXInput's one-request state read and the
   battery read at most once a second, hifihedgehog/SDL#58 parts A and C,
   through the real XInput driver update of a static SDL. test/xinput-paddles
   builds it beside the paddle tests, which share SDL_xinputjoystick.c.

   No XInput DLL loads and no device opens. As in testrb3proxinput.c, SDL's
   XInput function pointers point at fakes, and virtual joysticks with the
   XInput layout take what the update posts. Joystick A runs the update
   without OpenXInputGetStateSystemV1, which is the old code: XInputGetStateEx,
   then XInputGetSystemButtons. Joystick B runs it with the export. Each step
   gives both the same replies and compares everything they post: six axes,
   twelve buttons, the hat and the power state.

   The old code read the battery on every update. Joystick A's due time is
   cleared before each of its updates, so it reads the battery on every update
   as the old code did, and joystick B keeps the new once-a-second reading.

   A1. Each reply posts the same on both, and B makes one state request where
       A makes two.
   A2. The Share button follows each reply while the packet number stands.
   A3. Packet number 0 posts no state on either, and the Share button posts.
   A4. While OpenXInput forwards the state to another XInput, the Share button
       posts on neither.
   A5. A read that fails posts nothing on either.
   A6. A controller that left posts nothing, and each path asks once.
   A7. A Rock Band 3 Pro instrument keeps its extended read.
   C1. Over 2.2 s of updates with the battery unchanged, both post the same
       power state. A queries the battery on every update, and B at most once
       a second, its due times at least a second apart.
   C2. A battery change posts on A at its next update, which reads the
       battery, and on B at the first update after its due time, which is at
       most a second away.
   C3. A failed battery query reads as no battery on both.
   C4. A level that changes while the pad sends no input posts on B at the
       first update after its due time, with the packet number standing
       (hifihedgehog/SDL#61). It used to wait for the next packet.
   C5. A pad whose packet number stays 0, so that no input state ever posts,
       still posts its battery reading, also when it equals the reading the
       open kept without posting. */

#define SDL_MAIN_HANDLED
#include "SDL_internal.h"
#include "joystick/SDL_sysjoystick.h"
#include "joystick/SDL_joystick_c.h"
#include "core/windows/SDL_xinput.h"
#include "joystick/windows/SDL_xinputjoystick_hwdata.h"
#include "joystick/SDL_rb3pro_proto.h"

#include <stdio.h>
#include <stdlib.h>

static unsigned checks, failures;
static const char *step = "start";
#define CHECK(expr) do { ++checks; if (!(expr)) { ++failures; \
    printf("FAIL line=%d step=%s expression=%s\n", __LINE__, step, #expr); } } while (0)
#define REQUIRE(expr) do { ++checks; if (!(expr)) { ++failures; \
    printf("FAIL line=%d step=%s expression=%s error=%s\n", __LINE__, step, #expr, SDL_GetError()); exit(2); } } while (0)

typedef struct
{
    unsigned state;        // XInputGetStateEx
    unsigned system;       // XInputGetSystemButtons
    unsigned state_system; // OpenXInputGetStateSystemV1
    unsigned extended;     // OpenXInputGetStateExtendedV1
    unsigned battery;      // XInputGetBatteryInformation
} Counts;

static Counts old_counts, new_counts;
static Counts *counts = &old_counts;

/* The reply both paths get */
static XINPUT_STATE fake_state;
static DWORD fake_share;                 // ExtraSystemButtons
static DWORD fake_valid = 1;             // systemButtonsValid, 0 while forwarded
static DWORD fake_result = ERROR_SUCCESS;
static DWORD fake_system_result = ERROR_SUCCESS;
static XINPUT_BATTERY_INFORMATION_EX fake_battery;
static DWORD fake_battery_result = ERROR_SUCCESS;

static DWORD WINAPI FakeGetState(DWORD user, XINPUT_STATE *state)
{
    ++counts->state;
    if (user != 0) {
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    if (fake_result != ERROR_SUCCESS) {
        return fake_result;
    }
    *state = fake_state;
    return ERROR_SUCCESS;
}

static DWORD WINAPI FakeGetSystemButtons(DWORD user, XINPUT_SYSTEM_BUTTONS *buttons, PVOID reserved)
{
    (void)reserved;
    ++counts->system;
    if (user != 0) {
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    if (fake_result != ERROR_SUCCESS) {
        return fake_result;
    }
    if (fake_system_result != ERROR_SUCCESS) {
        return fake_system_result;
    }
    SDL_zerop(buttons);
    buttons->StandardSystemButtons = fake_state.Gamepad.wButtons & XINPUT_GAMEPAD_GUIDE;
    buttons->ExtraSystemButtons = fake_share;
    return ERROR_SUCCESS;
}

static DWORD WINAPI FakeGetStateSystem(DWORD user, SDL_XINPUT_STATE_SYSTEM_V1 *state)
{
    ++counts->state_system;
    if (state->cbSize != sizeof(*state)) {
        return ERROR_INVALID_PARAMETER;
    }
    if (user != 0) {
        return ERROR_DEVICE_NOT_CONNECTED;
    }
    if (fake_result != ERROR_SUCCESS) {
        return fake_result;
    }
    state->state = fake_state;
    state->systemButtonsValid = fake_valid;
    SDL_zero(state->systemButtons);
    if (fake_valid) {
        state->systemButtons.StandardSystemButtons = fake_state.Gamepad.wButtons & XINPUT_GAMEPAD_GUIDE;
        state->systemButtons.ExtraSystemButtons = fake_share;
    }
    return ERROR_SUCCESS;
}

static DWORD WINAPI FakeGetStateExtended(DWORD user, SDL_XINPUT_STATE_EXTENDED_V1 *state)
{
    ++counts->extended;
    if (user != 0 || state->cbSize != sizeof(*state)) {
        return ERROR_BAD_ARGUMENTS;
    }
    state->state = fake_state;
    state->extraByteCount = 6;
    SDL_zeroa(state->extraBytes);
    return ERROR_SUCCESS;
}

static DWORD WINAPI FakeGetBattery(DWORD user, BYTE type, XINPUT_BATTERY_INFORMATION_EX *battery)
{
    ++counts->battery;
    if (user != 0 || type != BATTERY_DEVTYPE_GAMEPAD) {
        return ERROR_BAD_ARGUMENTS;
    }
    if (fake_battery_result != ERROR_SUCCESS) {
        return fake_battery_result;
    }
    *battery = fake_battery;
    return ERROR_SUCCESS;
}

static SDL_Joystick *joystick_a, *joystick_b, *joystick_rb3;
static struct joystick_hwdata hwdata_a, hwdata_b, hwdata_rb3;

/* One XInput driver update with the XInput backend's joystick data in place
   of the virtual joystick's */
static void Update(SDL_Joystick *joystick, struct joystick_hwdata *hwdata)
{
    struct joystick_hwdata *virtual_hwdata;

    SDL_LockJoysticks();
    virtual_hwdata = joystick->hwdata;
    joystick->hwdata = hwdata;
    SDL_XINPUT_JoystickDriver.Update(joystick);
    joystick->hwdata = virtual_hwdata;
    SDL_UnlockJoysticks();
}

/* The old code on A, reading the battery on every update, then the new on B */
static void Step(void)
{
    SDL_XInputGetStateSystem = NULL;
    counts = &old_counts;
    hwdata_a.battery_due = 0;
    Update(joystick_a, &hwdata_a);

    SDL_XInputGetStateSystem = FakeGetStateSystem;
    counts = &new_counts;
    Update(joystick_b, &hwdata_b);
}

static void Compare(void)
{
    SDL_PowerState power_a, power_b;
    int percent_a, percent_b;
    int i;

    for (i = 0; i < 6; ++i) {
        CHECK(SDL_GetJoystickAxis(joystick_a, i) == SDL_GetJoystickAxis(joystick_b, i));
    }
    for (i = 0; i < 12; ++i) {
        CHECK(SDL_GetJoystickButton(joystick_a, i) == SDL_GetJoystickButton(joystick_b, i));
    }
    CHECK(SDL_GetJoystickHat(joystick_a, 0) == SDL_GetJoystickHat(joystick_b, 0));
    power_a = SDL_GetJoystickPowerInfo(joystick_a, &percent_a);
    power_b = SDL_GetJoystickPowerInfo(joystick_b, &percent_b);
    CHECK(power_a == power_b);
    CHECK(percent_a == percent_b);
}

/* A reply with every field set from n */
static void SetReply(DWORD packet, unsigned n)
{
    static const WORD buttons[] = {
        XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, XINPUT_GAMEPAD_BACK,
        XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB,
        XINPUT_GAMEPAD_GUIDE, XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN,
        XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT
    };
    int i;

    SDL_zero(fake_state);
    fake_state.dwPacketNumber = packet;
    for (i = 0; i < (int)SDL_arraysize(buttons); ++i) {
        if ((n * 2654435761u >> (i + 3)) & 1) {
            fake_state.Gamepad.wButtons = (WORD)(fake_state.Gamepad.wButtons | buttons[i]);
        }
    }
    fake_state.Gamepad.bLeftTrigger = (BYTE)(n * 37);
    fake_state.Gamepad.bRightTrigger = (BYTE)(255 - n * 11);
    fake_state.Gamepad.sThumbLX = (SHORT)(n * 4099 - 32768);
    fake_state.Gamepad.sThumbLY = (SHORT)(32767 - n * 1237);
    fake_state.Gamepad.sThumbRX = (SHORT)((n & 1) ? -32768 : 32767);
    fake_state.Gamepad.sThumbRY = (SHORT)(n * 7919);
    fake_share = (n & 2) ? XINPUT_GAMEPAD_EXTRAS_SHARE : 0;
}

static void CountDelta(const Counts *before_old, const Counts *before_new,
                       unsigned old_state, unsigned old_system, unsigned new_state_system)
{
    CHECK(old_counts.state - before_old->state == old_state);
    CHECK(old_counts.system - before_old->system == old_system);
    CHECK(old_counts.state_system == before_old->state_system);
    CHECK(new_counts.state_system - before_new->state_system == new_state_system);
    CHECK(new_counts.state == before_new->state);
    CHECK(new_counts.system == before_new->system);
}

static void TestReplies(void)
{
    Counts old_before, new_before;
    unsigned n;

    step = "A1 each reply";
    fake_battery.BatteryType = BATTERY_TYPE_NIMH;
    fake_battery.BatteryLevel = BATTERY_LEVEL_FULL;
    for (n = 1; n <= 64; ++n) {
        old_before = old_counts;
        new_before = new_counts;
        SetReply(n, n);
        Step();
        Compare();
        CountDelta(&old_before, &new_before, 1, 1, 1);
        CHECK(!!SDL_GetJoystickButton(joystick_b, 11) == (fake_share != 0));
        CHECK(!!SDL_GetJoystickButton(joystick_b, 10) == ((fake_state.Gamepad.wButtons & XINPUT_GAMEPAD_GUIDE) != 0));
        CHECK(SDL_GetJoystickAxis(joystick_b, 0) == fake_state.Gamepad.sThumbLX);
    }

    step = "A2 Share with the packet number standing";
    for (n = 0; n < 6; ++n) {
        fake_share = (n & 1) ? XINPUT_GAMEPAD_EXTRAS_SHARE : 0;
        // The rest of the reply moves, which the standing packet number keeps from posting
        fake_state.Gamepad.wButtons = (WORD)(fake_state.Gamepad.wButtons ^ XINPUT_GAMEPAD_A);
        old_before = old_counts;
        new_before = new_counts;
        Step();
        Compare();
        CountDelta(&old_before, &new_before, 1, 1, 1);
        CHECK(!!SDL_GetJoystickButton(joystick_a, 11) == ((n & 1) != 0));
        CHECK(!!SDL_GetJoystickButton(joystick_b, 11) == ((n & 1) != 0));
    }

    step = "A3 packet number 0";
    SetReply(100, 7);
    Step();
    SetReply(0, 8);
    fake_share = XINPUT_GAMEPAD_EXTRAS_SHARE;
    {
        const Sint16 lx = SDL_GetJoystickAxis(joystick_b, 0);
        Step();
        Compare();
        CHECK(SDL_GetJoystickAxis(joystick_b, 0) == lx);
        CHECK(SDL_GetJoystickButton(joystick_b, 11));
    }

    step = "A4 forwarded";
    SetReply(101, 9);
    fake_share = XINPUT_GAMEPAD_EXTRAS_SHARE;
    Step();
    CHECK(SDL_GetJoystickButton(joystick_b, 11));
    fake_valid = 0;
    fake_system_result = ERROR_ACCESS_DENIED;
    SetReply(102, 10);
    fake_share = 0;
    old_before = old_counts;
    new_before = new_counts;
    Step();
    Compare();
    CountDelta(&old_before, &new_before, 1, 1, 1);
    // The state posts, and the Share button stays as it was on both
    CHECK(SDL_GetJoystickAxis(joystick_b, 0) == fake_state.Gamepad.sThumbLX);
    CHECK(SDL_GetJoystickButton(joystick_a, 11));
    CHECK(SDL_GetJoystickButton(joystick_b, 11));
    fake_valid = 1;
    fake_system_result = ERROR_SUCCESS;
    Step();
    Compare();
    CHECK(!SDL_GetJoystickButton(joystick_b, 11));

    step = "A5 a read that fails";
    {
        const Sint16 lx = SDL_GetJoystickAxis(joystick_b, 0);
        const bool share = SDL_GetJoystickButton(joystick_b, 11);

        SetReply(103, 11);
        fake_share = share ? 0 : XINPUT_GAMEPAD_EXTRAS_SHARE;
        fake_result = ERROR_GEN_FAILURE;
        old_before = old_counts;
        new_before = new_counts;
        Step();
        Compare();
        CountDelta(&old_before, &new_before, 1, 1, 1);
        CHECK(SDL_GetJoystickAxis(joystick_b, 0) == lx);
        CHECK(SDL_GetJoystickButton(joystick_b, 11) == share);
        fake_result = ERROR_SUCCESS;
    }

    step = "A6 a controller that left";
    {
        const Sint16 lx = SDL_GetJoystickAxis(joystick_b, 0);

        SetReply(104, 12);
        fake_result = ERROR_DEVICE_NOT_CONNECTED;
        old_before = old_counts;
        new_before = new_counts;
        Step();
        Compare();
        // The update returns before XInputGetSystemButtons and the battery
        CountDelta(&old_before, &new_before, 1, 0, 1);
        CHECK(new_counts.battery == new_before.battery);
        CHECK(old_counts.battery == old_before.battery);
        CHECK(SDL_GetJoystickAxis(joystick_b, 0) == lx);
        fake_result = ERROR_SUCCESS;
        Step();
        Compare();
        CHECK(SDL_GetJoystickAxis(joystick_b, 0) == fake_state.Gamepad.sThumbLX);
    }

    step = "A7 Rock Band 3 Pro";
    old_before = old_counts;
    SDL_XInputGetStateSystem = FakeGetStateSystem;
    counts = &old_counts;
    SetReply(105, 13);
    Update(joystick_rb3, &hwdata_rb3);
    CHECK(old_counts.extended - old_before.extended == 1);
    CHECK(old_counts.state_system == old_before.state_system);
    CHECK(old_counts.state == old_before.state);
    CHECK(old_counts.system == old_before.system);
}

static void TestBattery(void)
{
    Uint64 start, now, due;
    unsigned updates = 0;
    unsigned old_battery, new_battery;
    Uint64 dues[16];
    unsigned ndues = 0;
    DWORD packet = 1000;
    unsigned i;
    int percent;

    step = "C1 2.2 s with the battery unchanged";
    fake_battery.BatteryType = BATTERY_TYPE_NIMH;
    fake_battery.BatteryLevel = BATTERY_LEVEL_MEDIUM;
    hwdata_b.battery_due = 0;
    old_battery = old_counts.battery;
    new_battery = new_counts.battery = 0;
    start = SDL_GetTicks();
    do {
        ++packet;
        SetReply(packet, packet);
        Step();
        Compare();
        ++updates;
        /* The due time each reading sets, now + 1000 at the driver's own
           tick: a stamp taken in the fake can fall a millisecond later */
        if (new_counts.battery != new_battery) {
            new_battery = new_counts.battery;
            if (ndues < SDL_arraysize(dues)) {
                dues[ndues++] = hwdata_b.battery_due;
            }
        }
        SDL_DelayPrecise(SDL_NS_PER_MS / 2);
    } while (SDL_GetTicks() - start < 2200);
    CHECK(old_counts.battery - old_battery == updates);
    new_battery = new_counts.battery;
    printf("C1: %u updates, battery queries: old code %u, new code %u\n",
           updates, old_counts.battery - old_battery, new_battery);
    CHECK(new_battery >= 2 && new_battery <= 3);
    CHECK(ndues == new_battery);
    for (i = 1; i < ndues; ++i) {
        CHECK(dues[i] - dues[i - 1] >= 1000);
    }
    CHECK(SDL_GetJoystickPowerInfo(joystick_b, &percent) == SDL_POWERSTATE_ON_BATTERY);
    CHECK(percent == 70);

    step = "C2 a battery change";
    fake_battery.BatteryLevel = BATTERY_LEVEL_LOW;
    now = SDL_GetTicks();
    due = hwdata_b.battery_due;
    CHECK(due <= now + 1000);
    ++packet;
    SetReply(packet, packet);
    Step();
    // The old code posts it at once
    SDL_GetJoystickPowerInfo(joystick_a, &percent);
    CHECK(percent == 40);
    for (;;) {
        const Uint64 before = SDL_GetTicks();
        int percent_b;

        ++packet;
        SetReply(packet, packet);
        Step();
        SDL_GetJoystickPowerInfo(joystick_b, &percent_b);
        if (before >= due) {
            // This update ran at or after the due time, so it read the change
            CHECK(percent_b == 40);
            break;
        }
        if (SDL_GetTicks() < due) {
            // Before the due time the last reading stands
            CHECK(percent_b == 70);
        }
        if (percent_b == 40) {
            break;
        }
        if (SDL_GetTicks() - now > 3000) {
            ++failures;
            printf("FAIL step=%s: the new code did not read the change within 3 s\n", step);
            break;
        }
        SDL_DelayPrecise(SDL_NS_PER_MS / 2);
    }
    Compare();

    step = "C3 a failed battery query";
    fake_battery_result = ERROR_DEVICE_NOT_CONNECTED;
    hwdata_b.battery_due = 0;
    ++packet;
    SetReply(packet, packet);
    Step();
    Compare();
    CHECK(SDL_GetJoystickPowerInfo(joystick_b, &percent) == SDL_POWERSTATE_UNKNOWN);
    CHECK(percent == -1);
    fake_battery_result = ERROR_SUCCESS;

    step = "C4 a change while the pad sends no input";
    fake_battery.BatteryType = BATTERY_TYPE_NIMH;
    fake_battery.BatteryLevel = BATTERY_LEVEL_MEDIUM;
    hwdata_b.battery_due = 0;
    ++packet;
    SetReply(packet, packet);
    Step();
    CHECK(SDL_GetJoystickPowerInfo(joystick_b, &percent) == SDL_POWERSTATE_ON_BATTERY);
    CHECK(percent == 70);
    /* From here the packet number stands, so no input state posts. Before
       hifihedgehog/SDL#61 the new level then waited for the next packet. */
    fake_battery.BatteryLevel = BATTERY_LEVEL_LOW;
    now = SDL_GetTicks();
    due = hwdata_b.battery_due;
    CHECK(due <= now + 1000);
    for (;;) {
        const Uint64 before = SDL_GetTicks();
        int percent_b;

        Step();
        SDL_GetJoystickPowerInfo(joystick_b, &percent_b);
        if (before >= due) {
            // This update ran at or after the due time, so it read and posted the change
            CHECK(percent_b == 40);
            break;
        }
        if (SDL_GetTicks() < due) {
            CHECK(percent_b == 70);
        }
        if (percent_b == 40) {
            break;
        }
        if (SDL_GetTicks() - now > 3000) {
            ++failures;
            printf("FAIL step=%s: the change did not post within 3 s\n", step);
            break;
        }
        SDL_DelayPrecise(SDL_NS_PER_MS / 2);
    }
    CHECK(hwdata_b.dwPacketNumber == packet);
    // A reads the battery on every update, so its first update posted the change
    CHECK(SDL_GetJoystickPowerInfo(joystick_a, &percent) == SDL_POWERSTATE_ON_BATTERY);
    CHECK(percent == 40);
    Compare();

    step = "C5 a pad whose packet number never moves";
    {
        const Sint16 lx = SDL_GetJoystickAxis(joystick_b, 0);

        /* Packet number 0 posts no input state at all. The driver's open
           keeps its first reading without posting it, as set here, so the
           update's first reading must post although it equals the kept one. */
        SetReply(0, 77);
        fake_battery.BatteryLevel = BATTERY_LEVEL_FULL;
        hwdata_a.battery_level = BATTERY_LEVEL_FULL;
        hwdata_b.battery_level = BATTERY_LEVEL_FULL;
        hwdata_b.battery_due = 0;
        Step();
        CHECK(SDL_GetJoystickAxis(joystick_b, 0) == lx);
        CHECK(SDL_GetJoystickPowerInfo(joystick_b, &percent) == SDL_POWERSTATE_ON_BATTERY);
        CHECK(percent == 100);
        Compare();
    }
}

static SDL_Joystick *OpenVirtual(int naxes, int nbuttons, Uint16 product, SDL_JoystickID *id)
{
    SDL_VirtualJoystickDesc desc;
    SDL_Joystick *joystick;

    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_UNKNOWN;
    desc.naxes = (Uint16)naxes;
    desc.nbuttons = (Uint16)nbuttons;
    desc.nhats = 1;
    desc.vendor_id = 0xf00d;
    desc.product_id = product;
    desc.name = "XInput layout fixture";
    *id = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(*id != 0);
    joystick = SDL_OpenJoystick(*id);
    REQUIRE(joystick != NULL);
    return joystick;
}

int main(void)
{
    const char *disabled[] = {
        SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_JOYSTICK_DIRECTINPUT,
        SDL_HINT_XINPUT_ENABLED, SDL_HINT_JOYSTICK_GAMEINPUT,
        SDL_HINT_JOYSTICK_GAMEINPUT_RAW, SDL_HINT_JOYSTICK_BLE, SDL_HINT_JOYSTICK_BLE_SWITCH2,
        SDL_HINT_JOYSTICK_SERIAL_AUTO, SDL_HINT_JOYSTICK_RFCOMM,
        SDL_HINT_JOYSTICK_ASYNC, "SDL_JOYSTICK_WINMM", "SDL_JOYSTICK_ROG_CHAKRAM",
        "SDL_JOYSTICK_ICADE"
    };
    /* The serial port and DJI remote hints are lists, so they are set empty */
    const char *emptied[] = { SDL_HINT_JOYSTICK_SERIAL, SDL_HINT_JOYSTICK_DJI_REMOTE_TCP_HOSTS };
    SDL_JoystickID *initial;
    SDL_JoystickID id_a, id_b, id_rb3;
    int initial_count = -1;
    int i;

    setvbuf(stdout, NULL, _IONBF, 0);
    SDL_SetMainReady();
    for (i = 0; i < (int)SDL_arraysize(disabled); ++i) {
        REQUIRE(SDL_SetHintWithPriority(disabled[i], "0", SDL_HINT_OVERRIDE));
    }
    for (i = 0; i < (int)SDL_arraysize(emptied); ++i) {
        REQUIRE(SDL_SetHintWithPriority(emptied[i], "", SDL_HINT_OVERRIDE));
    }
    REQUIRE(SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1", SDL_HINT_OVERRIDE));
    REQUIRE(SDL_SetHintWithPriority(SDL_HINT_AUTO_UPDATE_JOYSTICKS, "0", SDL_HINT_OVERRIDE));
    REQUIRE(SDL_Init(SDL_INIT_JOYSTICK));
    initial = SDL_GetJoysticks(&initial_count);
    REQUIRE(initial != NULL && initial_count == 0);
    SDL_free(initial);
    /* The XInput backend is off, so no DLL filled these */
    REQUIRE(SDL_XInputGetState == NULL && SDL_XInputGetStateSystem == NULL);

    joystick_a = OpenVirtual(6, 12, 0x0058, &id_a);
    joystick_b = OpenVirtual(6, 12, 0x0059, &id_b);
    {
        SDL_VirtualJoystickDesc desc;

        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_UNKNOWN;
        desc.naxes = SDL_RB3PRO_KEYBOARD_AXES;
        desc.nbuttons = SDL_RB3PRO_KEYBOARD_BUTTONS;
        desc.nhats = 1;
        desc.vendor_id = 0xf00d;
        desc.product_id = 0x005a;
        desc.name = "Rock Band 3 keyboard fixture";
        id_rb3 = SDL_AttachVirtualJoystick(&desc);
        REQUIRE(id_rb3 != 0);
        joystick_rb3 = SDL_OpenJoystick(id_rb3);
        REQUIRE(joystick_rb3 != NULL);
    }

    /* The data the XInput driver's open leaves for a pad on user 0, before
       its first battery reading */
    SDL_zero(hwdata_a);
    SDL_zero(hwdata_b);
    SDL_zero(hwdata_rb3);
    hwdata_rb3.rb3pro_variant = SDL_RB3Pro_VariantForXInputSubtype(SDL_RB3PRO_XINPUT_SUBTYPE_KEYBOARD);
    REQUIRE(hwdata_rb3.rb3pro_variant == SDL_RB3PRO_KEYBOARD);
    SDL_XInputGetState = FakeGetState;
    SDL_XInputGetSystemButtons = FakeGetSystemButtons;
    SDL_XInputGetStateExtended = FakeGetStateExtended;
    SDL_XInputGetBatteryInformation = FakeGetBattery;

    TestReplies();
    TestBattery();

    SDL_XInputGetState = NULL;
    SDL_XInputGetSystemButtons = NULL;
    SDL_XInputGetStateExtended = NULL;
    SDL_XInputGetStateSystem = NULL;
    SDL_XInputGetBatteryInformation = NULL;
    SDL_CloseJoystick(joystick_rb3);
    SDL_CloseJoystick(joystick_b);
    SDL_CloseJoystick(joystick_a);
    REQUIRE(SDL_DetachVirtualJoystick(id_rb3));
    REQUIRE(SDL_DetachVirtualJoystick(id_b));
    REQUIRE(SDL_DetachVirtualJoystick(id_a));
    SDL_Quit();

    printf("SUMMARY checks=%u failures=%u\n", checks, failures);
    return failures ? 1 : 0;
}
