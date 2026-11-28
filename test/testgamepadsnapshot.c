/*
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely.
*/

/* SDL_GetGamepadSnapshot, hifihedgehog/SDL#58 part B. A static SDL with every
   hardware joystick driver off opens virtual gamepads, sets their joysticks'
   states, and compares each snapshot with the single getters it replaces, on
   the same state: SDL_GamepadConnected, SDL_GetGamepadAxis,
   SDL_GetGamepadButton, SDL_GetNumJoystickButtons and SDL_GetJoystickButton.
   test/xinput-paddles builds it beside the paddle tests.

   Each comparison also runs the old code: the loops SDL_GetGamepadAxis and
   SDL_GetGamepadButton ran before they shared their binding reads with the
   snapshot, copied here over the gamepad's public bindings.

   1. A mapping with every binding kind, several bindings for one output, and
      bindings to controls the joystick lacks: the edges of each axis range,
      then 20000 random states.
   2. SDL's own mapping for a virtual gamepad, 5000 random states.
   3. A joystick with 256 buttons, the most SDL can post, fills the snapshot's
      four words. A virtual joystick with 257 buttons or axes is refused: SDL's
      update looped forever on its 8-bit index once a count reached 256.
   4. A detached joystick reads as not connected on both.
   5. Bad arguments.
   6. While another thread updates all of a joystick's buttons at once, every
      snapshot reads them all down or all up. */

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <stdlib.h>

static Uint64 checks, failures;
static const char *step = "start";
/* Prints each step as it starts, with the time since the start */
#define STEP(name) do { step = (name); printf("%6llu ms %s\n", (unsigned long long)SDL_GetTicks(), step); } while (0)
#define CHECK(expr) do { ++checks; if (!(expr)) { ++failures; if (failures < 50) \
    printf("FAIL line=%d step=%s expression=%s\n", __LINE__, step, #expr); } } while (0)
#define REQUIRE(expr) do { ++checks; if (!(expr)) { ++failures; \
    printf("FAIL line=%d step=%s expression=%s error=%s\n", __LINE__, step, #expr, SDL_GetError()); exit(2); } } while (0)

static Uint32 seed = 0x5eed58u;

static Uint32 Random(void)
{
    seed = seed * 1664525u + 1013904223u;
    return seed >> 8;
}

static Sint16 RandomAxis(void)
{
    static const Sint16 edges[] = {
        -32768, -32767, -16385, -16384, -16383, -2, -1, 0, 1, 2,
        16383, 16384, 16385, 32766, 32767
    };
    if (Random() % 3 == 0) {
        return edges[Random() % SDL_arraysize(edges)];
    }
    return (Sint16)(Random() & 0xffff);
}

static Uint8 RandomHat(void)
{
    static const Uint8 hats[] = {
        SDL_HAT_CENTERED, SDL_HAT_UP, SDL_HAT_RIGHT, SDL_HAT_DOWN, SDL_HAT_LEFT,
        SDL_HAT_RIGHTUP, SDL_HAT_RIGHTDOWN, SDL_HAT_LEFTUP, SDL_HAT_LEFTDOWN
    };
    return hats[Random() % SDL_arraysize(hats)];
}

/* The old code: the loops of SDL_GetGamepadAxis and SDL_GetGamepadButton at
   b4c5c2bd66, before they shared their binding reads with the snapshot, here
   over the gamepad's public bindings and joystick getters */
static Sint16 OldGamepadAxis(SDL_Joystick *joystick, SDL_GamepadBinding **bindings, int num_bindings, SDL_GamepadAxis axis)
{
    Sint16 result = 0;
    int i;

    for (i = 0; i < num_bindings; ++i) {
        const SDL_GamepadBinding *binding = bindings[i];
        if (binding->output_type == SDL_GAMEPAD_BINDTYPE_AXIS && binding->output.axis.axis == axis) {
            int value = 0;
            bool valid_input_range;
            bool valid_output_range;

            if (binding->input_type == SDL_GAMEPAD_BINDTYPE_AXIS) {
                const int input_axis = binding->input.axis.axis;
                /* Missing axes return zero, which would normalize to a half-pressed trigger. */
                if (input_axis < 0 || input_axis >= SDL_GetNumJoystickAxes(joystick)) {
                    continue;
                }
                value = SDL_GetJoystickAxis(joystick, input_axis);
                if (binding->input.axis.axis_min < binding->input.axis.axis_max) {
                    valid_input_range = (value >= binding->input.axis.axis_min && value <= binding->input.axis.axis_max);
                } else {
                    valid_input_range = (value >= binding->input.axis.axis_max && value <= binding->input.axis.axis_min);
                }
                if (valid_input_range) {
                    if (binding->input.axis.axis_min != binding->output.axis.axis_min || binding->input.axis.axis_max != binding->output.axis.axis_max) {
                        float normalized_value = (float)(value - binding->input.axis.axis_min) / (binding->input.axis.axis_max - binding->input.axis.axis_min);
                        value = binding->output.axis.axis_min + (int)(normalized_value * (binding->output.axis.axis_max - binding->output.axis.axis_min));
                    }
                } else {
                    value = 0;
                }
            } else if (binding->input_type == SDL_GAMEPAD_BINDTYPE_BUTTON) {
                if (SDL_GetJoystickButton(joystick, binding->input.button)) {
                    value = binding->output.axis.axis_max;
                }
            } else if (binding->input_type == SDL_GAMEPAD_BINDTYPE_HAT) {
                int hat_mask = SDL_GetJoystickHat(joystick, binding->input.hat.hat);
                if (hat_mask & binding->input.hat.hat_mask) {
                    value = binding->output.axis.axis_max;
                }
            }

            if (binding->output.axis.axis_min < binding->output.axis.axis_max) {
                valid_output_range = (value >= binding->output.axis.axis_min && value <= binding->output.axis.axis_max);
            } else {
                valid_output_range = (value >= binding->output.axis.axis_max && value <= binding->output.axis.axis_min);
            }
            // If the value is zero, there might be another binding that makes it non-zero
            if (value != 0 && valid_output_range) {
                result = (Sint16)value;
                break;
            }
        }
    }
    return result;
}

static bool OldGamepadButton(SDL_Joystick *joystick, SDL_GamepadBinding **bindings, int num_bindings, SDL_GamepadButton button)
{
    bool result = false;
    int i;

    for (i = 0; i < num_bindings; ++i) {
        const SDL_GamepadBinding *binding = bindings[i];
        if (binding->output_type == SDL_GAMEPAD_BINDTYPE_BUTTON && binding->output.button == button) {
            if (binding->input_type == SDL_GAMEPAD_BINDTYPE_AXIS) {
                bool valid_input_range;

                int value = SDL_GetJoystickAxis(joystick, binding->input.axis.axis);
                int threshold = binding->input.axis.axis_min + (binding->input.axis.axis_max - binding->input.axis.axis_min) / 2;
                if (binding->input.axis.axis_min < binding->input.axis.axis_max) {
                    valid_input_range = (value >= binding->input.axis.axis_min && value <= binding->input.axis.axis_max);
                    if (valid_input_range) {
                        result |= (value >= threshold);
                    }
                } else {
                    valid_input_range = (value >= binding->input.axis.axis_max && value <= binding->input.axis.axis_min);
                    if (valid_input_range) {
                        result |= (value <= threshold);
                    }
                }
            } else if (binding->input_type == SDL_GAMEPAD_BINDTYPE_BUTTON) {
                result |= SDL_GetJoystickButton(joystick, binding->input.button);
            } else if (binding->input_type == SDL_GAMEPAD_BINDTYPE_HAT) {
                int hat_mask = SDL_GetJoystickHat(joystick, binding->input.hat.hat);
                result |= ((hat_mask & binding->input.hat.hat_mask) != 0);
            }
        }
    }
    return result;
}

/* The snapshot against the single getters and the old code, on the state the
   joystick holds */
static void Compare(SDL_Gamepad *gamepad)
{
    SDL_Joystick *joystick = SDL_GetGamepadJoystick(gamepad);
    SDL_GamepadSnapshot snapshot;
    SDL_GamepadBinding **bindings;
    int num_bindings = 0;
    int count;
    int i;

    bindings = SDL_GetGamepadBindings(gamepad, &num_bindings);
    REQUIRE(bindings != NULL);
    SDL_memset(&snapshot, 0xa5, sizeof(snapshot));
    REQUIRE(SDL_GetGamepadSnapshot(gamepad, &snapshot));
    CHECK(snapshot.connected == SDL_GamepadConnected(gamepad));
    for (i = 0; i < SDL_GAMEPAD_AXIS_COUNT; ++i) {
        const Sint16 value = SDL_GetGamepadAxis(gamepad, (SDL_GamepadAxis)i);
        CHECK(snapshot.axes[i] == value);
        CHECK(value == OldGamepadAxis(joystick, bindings, num_bindings, (SDL_GamepadAxis)i));
    }
    for (i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i) {
        const bool down = ((snapshot.buttons >> i) & 1) != 0;
        const bool single = SDL_GetGamepadButton(gamepad, (SDL_GamepadButton)i);
        CHECK(down == single);
        CHECK(single == OldGamepadButton(joystick, bindings, num_bindings, (SDL_GamepadButton)i));
    }
    SDL_free(bindings);
    CHECK((snapshot.buttons >> SDL_GAMEPAD_BUTTON_COUNT) == 0);
    count = SDL_GetNumJoystickButtons(joystick);
    CHECK(snapshot.num_joystick_buttons == count);
    for (i = 0; i < SDL_GAMEPAD_SNAPSHOT_JOYSTICK_BUTTONS; ++i) {
        const bool down = ((snapshot.joystick_buttons[i / 64] >> (i % 64)) & 1) != 0;
        const bool expected = (i < count) && SDL_GetJoystickButton(joystick, i);
        CHECK(down == expected);
    }
}

static void SetRandomState(SDL_Joystick *joystick, int naxes, int nbuttons, int nhats)
{
    int i;

    for (i = 0; i < naxes; ++i) {
        REQUIRE(SDL_SetJoystickVirtualAxis(joystick, i, RandomAxis()));
    }
    for (i = 0; i < nbuttons; ++i) {
        REQUIRE(SDL_SetJoystickVirtualButton(joystick, i, (Random() & 1) != 0));
    }
    for (i = 0; i < nhats; ++i) {
        REQUIRE(SDL_SetJoystickVirtualHat(joystick, i, RandomHat()));
    }
    SDL_UpdateJoysticks();
}

static SDL_JoystickID Attach(SDL_JoystickType type, int naxes, int nbuttons, int nhats, Uint16 product, const char *name)
{
    SDL_VirtualJoystickDesc desc;
    SDL_JoystickID id;

    SDL_INIT_INTERFACE(&desc);
    desc.type = (Uint16)type;
    desc.naxes = (Uint16)naxes;
    desc.nbuttons = (Uint16)nbuttons;
    desc.nhats = (Uint16)nhats;
    desc.vendor_id = 0xf00d;
    desc.product_id = product;
    desc.name = name;
    id = SDL_AttachVirtualJoystick(&desc);
    REQUIRE(id != 0);
    return id;
}

static SDL_Gamepad *OpenMapped(SDL_JoystickID id, const char *name, const char *bindings)
{
    char guid[64];
    char *mapping = NULL;
    SDL_Gamepad *gamepad;

    SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), guid, (int)sizeof(guid));
    REQUIRE(SDL_asprintf(&mapping, "%s,%s,%s", guid, name, bindings) > 0);
    REQUIRE(SDL_AddGamepadMapping(mapping) >= 0);
    SDL_free(mapping);
    REQUIRE(SDL_IsGamepad(id));
    gamepad = SDL_OpenGamepad(id);
    REQUIRE(gamepad != NULL);
    return gamepad;
}

/* Every binding kind: buttons, hats and axes into buttons and axes, full and
   half axes on both sides, inverted axes, several bindings for one output in
   an order that decides the axis, and bindings to an axis and a button the
   joystick does not have */
static const char *kinds_mapping =
    "a:b0,b:b1,x:b2,y:b3,back:b4,guide:b5,start:b6,leftstick:b7,rightstick:b8,"
    "leftshoulder:b9,rightshoulder:b10,"
    "dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,dpup:b11,"
    "leftx:a0,+leftx:b13,-leftx:b14,lefty:a1,rightx:a2~,righty:a3,"
    "lefttrigger:a4,lefttrigger:b12,lefttrigger:h1.4,righttrigger:+a5,righttrigger:a8,"
    "misc1:+a6,paddle1:-a6,paddle2:a7,paddle3:b39,paddle4:h1.1,misc2:b45,"
    "touchpad:a9,misc3:a7~,misc4:-a5,misc5:b20,misc6:h1.8,";

typedef struct
{
    SDL_Joystick *joystick;
    int nbuttons;
    int flips;
    SDL_AtomicInt done;
} Writer;

static int SDLCALL WriterThread(void *data)
{
    Writer *writer = (Writer *)data;
    int flip, i;

    for (flip = 0; flip < writer->flips; ++flip) {
        for (i = 0; i < writer->nbuttons; ++i) {
            SDL_SetJoystickVirtualButton(writer->joystick, i, (flip & 1) == 0);
        }
        SDL_UpdateJoysticks();
    }
    SDL_SetAtomicInt(&writer->done, 1);
    return 0;
}

/* Test 6: all buttons change in one update, so each snapshot reads them all
   down or all up, and the single getters can read a mix */
static void TestAtomic(SDL_Gamepad *gamepad, int nbuttons)
{
    Writer writer;
    SDL_Thread *thread;
    unsigned snapshots = 0, all_down = 0, all_up = 0, mixed_getters = 0;
    int i;

    STEP("6 atomic");
    writer.joystick = SDL_GetGamepadJoystick(gamepad);
    writer.nbuttons = nbuttons;
    writer.flips = 4000;
    SDL_SetAtomicInt(&writer.done, 0);
    // From all buttons up: the last random state of step 1 is a mix
    for (i = 0; i < nbuttons; ++i) {
        REQUIRE(SDL_SetJoystickVirtualButton(writer.joystick, i, false));
    }
    SDL_UpdateJoysticks();
    thread = SDL_CreateThread(WriterThread, "snapshot writer", &writer);
    REQUIRE(thread != NULL);
    while (!SDL_GetAtomicInt(&writer.done)) {
        SDL_GamepadSnapshot snapshot;
        int down = 0;

        REQUIRE(SDL_GetGamepadSnapshot(gamepad, &snapshot));
        ++snapshots;
        for (i = 0; i < nbuttons; ++i) {
            down += (int)((snapshot.joystick_buttons[i / 64] >> (i % 64)) & 1);
        }
        CHECK(down == 0 || down == nbuttons);
        // The gamepad's face buttons ride joystick buttons 0 to 3
        CHECK(((snapshot.buttons >> SDL_GAMEPAD_BUTTON_SOUTH) & 1) == ((snapshot.buttons >> SDL_GAMEPAD_BUTTON_NORTH) & 1));
        if (down == nbuttons) {
            ++all_down;
        } else if (down == 0) {
            ++all_up;
        }

        // The single getters, for the record: a read that spans an update mixes
        down = 0;
        for (i = 0; i < nbuttons; ++i) {
            down += SDL_GetJoystickButton(writer.joystick, i) ? 1 : 0;
        }
        if (down != 0 && down != nbuttons) {
            ++mixed_getters;
        }
    }
    SDL_WaitThread(thread, NULL);
    printf("6: %u snapshots, %u all down, %u all up; the single getters read a mix %u times\n",
           snapshots, all_down, all_up, mixed_getters);
    // Positive controls: the reads ran while the writer did, and saw both states
    CHECK(snapshots > 0);
    CHECK(all_down > 0);
    CHECK(all_up > 0);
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
    SDL_GamepadSnapshot snapshot;
    SDL_JoystickID *initial;
    SDL_JoystickID id_kinds, id_standard, id_wide;
    SDL_Gamepad *kinds, *standard, *wide;
    int initial_count = -1;
    int n, i;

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
    REQUIRE(SDL_Init(SDL_INIT_GAMEPAD));
    initial = SDL_GetJoysticks(&initial_count);
    REQUIRE(initial != NULL && initial_count == 0);
    SDL_free(initial);

    STEP("1 every binding kind");
    id_kinds = Attach(SDL_JOYSTICK_TYPE_UNKNOWN, 8, 40, 2, 0x5801, "Snapshot binding kinds");
    kinds = OpenMapped(id_kinds, "Snapshot binding kinds", kinds_mapping);
    {
        SDL_Joystick *joystick = SDL_GetGamepadJoystick(kinds);
        static const Sint16 edges[] = { -32768, -16384, -1, 0, 1, 16383, 16384, 32767 };
        int axis, e;

        Compare(kinds);
        // Each axis through the edges of its ranges, the others at rest
        for (axis = 0; axis < 8; ++axis) {
            for (e = 0; e < (int)SDL_arraysize(edges); ++e) {
                REQUIRE(SDL_SetJoystickVirtualAxis(joystick, axis, edges[e]));
                SDL_UpdateJoysticks();
                Compare(kinds);
            }
            REQUIRE(SDL_SetJoystickVirtualAxis(joystick, axis, 0));
        }
        for (n = 0; n < 20000; ++n) {
            SetRandomState(joystick, 8, 40, 2);
            Compare(kinds);
        }
    }

    STEP("2 SDL's mapping for a virtual gamepad");
    id_standard = Attach(SDL_JOYSTICK_TYPE_GAMEPAD, SDL_GAMEPAD_AXIS_COUNT, SDL_GAMEPAD_BUTTON_COUNT, 0, 0x5802, "Snapshot standard");
    REQUIRE(SDL_IsGamepad(id_standard));
    standard = SDL_OpenGamepad(id_standard);
    REQUIRE(standard != NULL);
    for (n = 0; n < 5000; ++n) {
        SetRandomState(SDL_GetGamepadJoystick(standard), SDL_GAMEPAD_AXIS_COUNT, SDL_GAMEPAD_BUTTON_COUNT, 0);
        Compare(standard);
    }

    STEP("3 256 buttons");
    {
        SDL_VirtualJoystickDesc desc;

        // SDL posts 8-bit button indices, so a virtual joystick with 257 is refused
        SDL_INIT_INTERFACE(&desc);
        desc.nbuttons = 257;
        CHECK(SDL_AttachVirtualJoystick(&desc) == 0);
        desc.nbuttons = 0;
        desc.naxes = 257;
        CHECK(SDL_AttachVirtualJoystick(&desc) == 0);
    }
    id_wide = Attach(SDL_JOYSTICK_TYPE_UNKNOWN, 2, 256, 0, 0x5803, "Snapshot 256 buttons");
    wide = OpenMapped(id_wide, "Snapshot 256 buttons", "a:b0,b:b255,x:b64,y:b191,leftx:a0,lefty:a1,");
    {
        SDL_Joystick *joystick = SDL_GetGamepadJoystick(wide);
        static const int pressed[] = { 0, 63, 64, 127, 128, 191, 192, 255 };

        for (i = 0; i < (int)SDL_arraysize(pressed); ++i) {
            REQUIRE(SDL_SetJoystickVirtualButton(joystick, pressed[i], true));
        }
        SDL_UpdateJoysticks();
        REQUIRE(SDL_GetGamepadSnapshot(wide, &snapshot));
        CHECK(snapshot.num_joystick_buttons == 256);
        CHECK(snapshot.joystick_buttons[0] == (((Uint64)1 << 63) | 1));
        CHECK(snapshot.joystick_buttons[1] == (((Uint64)1 << 63) | 1));
        CHECK(snapshot.joystick_buttons[2] == (((Uint64)1 << 63) | 1));
        CHECK(snapshot.joystick_buttons[3] == (((Uint64)1 << 63) | 1));
        // Button 255 reaches the gamepad's B through the mapping
        CHECK(((snapshot.buttons >> SDL_GAMEPAD_BUTTON_EAST) & 1) != 0);
        Compare(wide);
        for (n = 0; n < 2000; ++n) {
            SetRandomState(joystick, 2, 256, 0);
            Compare(wide);
        }
    }

    STEP("4 detached");
    REQUIRE(SDL_DetachVirtualJoystick(id_standard));
    SDL_UpdateJoysticks();
    REQUIRE(SDL_GetGamepadSnapshot(standard, &snapshot));
    CHECK(!snapshot.connected);
    CHECK(!SDL_GamepadConnected(standard));
    Compare(standard);
    SDL_CloseGamepad(standard);

    STEP("5 bad arguments");
    CHECK(!SDL_GetGamepadSnapshot(NULL, &snapshot));
    CHECK(!SDL_GetGamepadSnapshot(kinds, NULL));
    CHECK(!SDL_GetGamepadSnapshot(standard, &snapshot));
    {
        // A negative index reads nothing, where the getters read before the array
        SDL_Joystick *joystick = SDL_GetGamepadJoystick(kinds);

        REQUIRE(SDL_SetJoystickVirtualButton(joystick, 0, true));
        SDL_UpdateJoysticks();
        CHECK(SDL_GetJoystickAxis(joystick, -1) == 0);
        CHECK(SDL_GetJoystickHat(joystick, -1) == 0);
        CHECK(!SDL_GetJoystickButton(joystick, -1));
        CHECK(SDL_GetJoystickAxis(joystick, SDL_MIN_SINT32) == 0);
        CHECK(!SDL_GetJoystickButton(joystick, SDL_MIN_SINT32));
    }

    TestAtomic(kinds, 40);

    /* 7. For the record, not a check: PadForge's per-pass read of one gamepad
       through the single getters, against one snapshot. Connected, six axes,
       every gamepad button, and the raw buttons past position 21. */
    STEP("7 timing");
    {
        SDL_Joystick *joystick = SDL_GetGamepadJoystick(kinds);
        const int reads = 200000;
        Uint64 start, singles, snapshots;
        int sink = 0;

        start = SDL_GetPerformanceCounter();
        for (n = 0; n < reads; ++n) {
            sink += SDL_JoystickConnected(joystick) ? 1 : 0;
            for (i = 0; i < SDL_GAMEPAD_AXIS_COUNT; ++i) {
                sink += SDL_GetGamepadAxis(kinds, (SDL_GamepadAxis)i);
            }
            for (i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i) {
                sink += SDL_GetGamepadButton(kinds, (SDL_GamepadButton)i) ? 1 : 0;
            }
            for (i = 22; i < 40; ++i) {
                sink += SDL_GetJoystickButton(joystick, i) ? 1 : 0;
            }
        }
        singles = SDL_GetPerformanceCounter() - start;
        start = SDL_GetPerformanceCounter();
        for (n = 0; n < reads; ++n) {
            REQUIRE(SDL_GetGamepadSnapshot(kinds, &snapshot));
            sink += snapshot.connected ? 1 : 0;
            sink += (int)(snapshot.buttons & 1) + snapshot.axes[0];
        }
        snapshots = SDL_GetPerformanceCounter() - start;
        printf("7: one gamepad read, %d reads each: single getters %.0f ns, snapshot %.0f ns (%d)\n", reads,
               (double)singles * 1e9 / (double)SDL_GetPerformanceFrequency() / reads,
               (double)snapshots * 1e9 / (double)SDL_GetPerformanceFrequency() / reads, sink & 1);
    }

    SDL_CloseGamepad(wide);
    SDL_CloseGamepad(kinds);
    REQUIRE(SDL_DetachVirtualJoystick(id_wide));
    REQUIRE(SDL_DetachVirtualJoystick(id_kinds));
    SDL_Quit();

    printf("SUMMARY checks=%llu failures=%llu\n", (unsigned long long)checks, (unsigned long long)failures);
    return failures ? 1 : 0;
}
