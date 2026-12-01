/*
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely.
*/

/* Runs SDL_HIDAPI_DriverSteam, the 2015 Steam Controller's driver, against a
   device that records each feature report and plays back the pad's input
   reports.

   Rumble, for hifihedgehog/SDL#64. The pad has no motors, so rumble plays as
   a pulse train on each touchpad: ID_TRIGGER_HAPTIC_PULSE (0x8F) in the full
   MsgFireHapticPulse form (steam/controller_structs.h), after report ID 0
   {0x8f, 0x0a, which_pad, on_us16, off_us16, count16, dBgain16, priority},
   little-endian. The expected bytes below are written out here, not taken
   from the driver's builder.

   1. Wired and on the receiver, each call writes two 65-byte feature
      reports: the left pad (1) with the low motor on a 15000 us carrier,
      then the right pad (0) with the high motor on a 7500 us one. The on
      time is the intensity times half the period, the off time the rest,
      the count 0x7FFF, the gain +6 dB (06 00), the priority normal (0),
      and the rest of the report zero.
   2. Zero intensity sends the stop form in the same layout: zero
      durations and count, the same length, gain and priority. One motor
      at zero stops only its own pad.
   3. Over Bluetooth the pair goes to the rumble thread as one request,
      and each pad is one 20-byte segment: report 0x03, the header of
      segment 0 marked last (0xC0), the 12 bytes after the report ID, and
      zeros.
   4. A repeated call writes again, so the joystick core's keep-alive
      reaches the pad.

   The D-pad, for hifihedgehog/SDL#66. The pad has no D-pad: the firmware
   sets one of four direction bits while the left trackpad is clicked. Hat 0
   keeps that direction and adds its neighbor when the thumb sits in the
   diagonal's band: Right when x > |y|/2 and Left when x < -|y|/2 with Up or
   Down set, Up when y > |x|/2 and Down when y < -|x|/2 with Left or Right
   set. x and y are measured from the pad's center, with x to the right and
   y up: the driver's stored position less the 1000 it adds to both axes
   while the pad is touched. An added direction stays until its comparison
   fails by more than 256. The pad is added and opened as the joystick core
   would, wired (28DE:1102), on the receiver (28DE:1142) and over Bluetooth
   (28DE:1106), and each press is a state report through the driver's
   update.

   5. The open still sets the left trackpad to TRACKPAD_NONE.
   6. Each direction with the thumb in its own band stays as sent.
   7. Each diagonal comes from both of its directions.
   8. On each of the eight band edges the direction stays alone, and one
      unit past it the neighbor joins. Back on the edge and 256 short of it
      the neighbor stays, 257 short it goes, and it comes back only past the
      edge. Each press checks that the driver stored the position exactly
      there.
   9. When the firmware flips between a band's two directions, a direction
      the last hat held stays within the 256 margin.
   10. A reopened pad starts with no direction held.
   11. With no direction, a thumb in a diagonal band leaves hat 0 centered.
   12. A thumb sliding into and out of the bands while the click holds moves
       hat 0, with no button change.
   13. With no finger on the trackpad the direction stays alone, whatever
       position the driver stored last.
   14. Two direction bits pass through as sent.
   15. Wired and on the receiver, a press keeps its diagonal while the
       firmware interleaves stick and trackpad data. Bluetooth sends the
       stick and the trackpad as separate chunks. */

#define SDL_MAIN_HANDLED
#include "testfirmwarefake.h"

/* The Steam driver writes feature reports, reads input reports and queues
   its Bluetooth pair through these names, so each one names the recorder
   in this file */
static int Steam_hid_send_feature_report(SDL_hid_device *dev, const unsigned char *data, size_t length);
static int Steam_hid_read(SDL_hid_device *dev, unsigned char *data, size_t length);
#undef SDL_hid_send_feature_report
#define SDL_hid_send_feature_report Steam_hid_send_feature_report
#undef SDL_hid_read
#define SDL_hid_read Steam_hid_read
#define SDL_HIDAPI_SendRumbleWithWriteFunc Steam_SendRumbleWithWriteFunc

#include "../src/joystick/hidapi/SDL_hidapi_steam.c"

/* The driver defines printf as SDL_Log, which ends every call with a line
   of its own, and the checks print one line in three calls */
#undef printf

#define STEAM_WIRED_PRODUCT 0x1102 /* the 2015 pad on its cable */
#define STEAM_BLE_PRODUCT 0x1106   /* the 2015 pad over Bluetooth */
#define PULSE_SIZE 13              /* report ID 0 and the 12-byte message */
#define MAX_WRITES 32

/* Each feature report the driver wrote */
static struct
{
    size_t length;
    unsigned char data[65];
} writes[MAX_WRITES];
static int num_writes;
static int queued_requests; /* rumble thread requests */

static int Steam_hid_send_feature_report(SDL_hid_device *dev, const unsigned char *data, size_t length)
{
    if (dev != Fake_Handle()) {
        Fake_Unexpected("feature report handle");
        return -1;
    }
    if (num_writes < MAX_WRITES && length <= sizeof(writes[0].data)) {
        writes[num_writes].length = length;
        SDL_memcpy(writes[num_writes].data, data, length);
    } else {
        Fake_Unexpected("feature report size or count");
    }
    ++num_writes;
    return (int)length;
}

/* The pad's input reports, in the order the test queued them */
static int Steam_hid_read(SDL_hid_device *dev, unsigned char *data, size_t length)
{
    return Fake_hid_read_timeout(dev, data, length, 0);
}

/* As the rumble thread runs a queued request, at once */
int Steam_SendRumbleWithWriteFunc(SDL_HIDAPI_Device *device, const Uint8 *data, int size, SDL_HIDAPI_RumbleWriteFunc write_func)
{
    ++queued_requests;
    if (!write_func) {
        Fake_Unexpected("a queued request without its write function");
        return -1;
    }
    if (write_func(device, data, size) < 0) {
        return -1;
    }
    return size;
}

/* The driver writes every report through the recorder above */
void Firmware_Respond(const Uint8 *data, int size, bool async)
{
    (void)data;
    (void)size;
    (void)async;
    Fake_Unexpected("write");
}

static void StartDevice(bool bluetooth)
{
    Fake_Reset();
    SDL_zero(fake_device);
    SDL_zeroa(writes);
    num_writes = 0;
    queued_requests = 0;
    fake_device.dev = Fake_Handle();
    fake_device.vendor_id = USB_VENDOR_VALVE;
    fake_device.product_id = bluetooth ? STEAM_BLE_PRODUCT : USB_PRODUCT_VALVE_STEAM_CONTROLLER_DONGLE;
    fake_device.is_bluetooth = bluetooth;
    fake_device.driver = &SDL_HIDAPI_DriverSteam;
}

static bool Rumble(Uint16 low, Uint16 high)
{
    bool result;

    SDL_LockJoysticks();
    result = SDL_HIDAPI_DriverSteam.RumbleJoystick(&fake_device, NULL, low, high);
    SDL_UnlockJoysticks();
    return result;
}

/* MsgFireHapticPulse in full for one pad, after report ID 0 */
static void ExpectedPulse(unsigned char out[PULSE_SIZE], Uint8 pad, Uint16 on_us, Uint16 off_us, Uint16 count)
{
    SDL_memset(out, 0, PULSE_SIZE);
    out[1] = 0x8F;              /* ID_TRIGGER_HAPTIC_PULSE */
    out[2] = 0x0A;              /* ten payload bytes */
    out[3] = pad;
    out[4] = (Uint8)(on_us & 0xFF);
    out[5] = (Uint8)(on_us >> 8);
    out[6] = (Uint8)(off_us & 0xFF);
    out[7] = (Uint8)(off_us >> 8);
    out[8] = (Uint8)(count & 0xFF);
    out[9] = (Uint8)(count >> 8);
    out[10] = 0x06;             /* +6 dB */
    out[11] = 0x00;
    out[12] = 0x00;             /* HAPTIC_PULSE_NORMAL */
}

static bool AllZero(const unsigned char *data, size_t from, size_t to)
{
    size_t i;

    for (i = from; i < to; ++i) {
        if (data[i] != 0) {
            return false;
        }
    }
    return true;
}

/* Write w carried this pad's pulse, as a wired 65-byte report or as one
   Bluetooth segment */
static void ExpectWrite(const char *what, int w, bool bluetooth, Uint8 pad, Uint16 on_us, Uint16 off_us, Uint16 count)
{
    unsigned char pulse[PULSE_SIZE];
    const unsigned char *got;
    size_t length;

    if (w >= num_writes || w >= MAX_WRITES) {
        CHECK(false, "%s: no write %d", what, w);
        return;
    }
    ExpectedPulse(pulse, pad, on_us, off_us, count);
    got = writes[w].data;
    length = writes[w].length;
    if (bluetooth) {
        CHECK(length == 20, "%s: a %d-byte segment", what, (int)length);
        CHECK(got[0] == 0x03 && got[1] == 0xC0, "%s: segment starts %02x %02x", what, got[0], got[1]);
        CHECK(SDL_memcmp(&got[2], &pulse[1], PULSE_SIZE - 1) == 0 && AllZero(got, 2 + PULSE_SIZE - 1, length),
              "%s: payload %02x %02x %02x ... gain %02x %02x priority %02x", what, got[2], got[3], got[4], got[11], got[12], got[13]);
    } else {
        CHECK(length == 65, "%s: a %d-byte report", what, (int)length);
        CHECK(SDL_memcmp(got, pulse, PULSE_SIZE) == 0 && AllZero(got, PULSE_SIZE, length),
              "%s: report %02x %02x %02x %02x ... gain %02x %02x priority %02x", what, got[0], got[1], got[2], got[3], got[10], got[11], got[12]);
    }
}

/* One call: the left pad first, then the right */
static void ExpectCall(const char *what, bool bluetooth, Uint16 low, Uint16 high,
                       Uint16 left_on, Uint16 left_off, Uint16 left_count, Uint16 right_on, Uint16 right_off, Uint16 right_count)
{
    char name[96];

    SDL_zeroa(writes);
    num_writes = 0;
    queued_requests = 0;
    CHECK(Rumble(low, high), "%s: the rumble failed: %s", what, SDL_GetError());
    CHECK(num_writes == 2, "%s: %d writes", what, num_writes);
    CHECK(queued_requests == (bluetooth ? 1 : 0), "%s: %d rumble thread requests", what, queued_requests);
    (void)SDL_snprintf(name, sizeof(name), "%s, left pad", what);
    ExpectWrite(name, 0, bluetooth, 1, left_on, left_off, left_count);
    (void)SDL_snprintf(name, sizeof(name), "%s, right pad", what);
    ExpectWrite(name, 1, bluetooth, 0, right_on, right_off, right_count);
}

/* 1 to 4, wired or over Bluetooth */
static void TestRumble(bool bluetooth)
{
    fake_scenario = bluetooth ? "Bluetooth" : "wired";
    StartDevice(bluetooth);

    /* Half the low motor and a quarter of the high: 32768 * 7500 / 65535
       and 16384 * 3750 / 65535 us on, the rest of each period off */
    ExpectCall("half and quarter", bluetooth, 0x8000, 0x4000, 3750, 11250, 0x7FFF, 937, 6563, 0x7FFF);
    /* Full: half of each period on */
    ExpectCall("full", bluetooth, 0xFFFF, 0xFFFF, 7500, 7500, 0x7FFF, 3750, 3750, 0x7FFF);
    /* The stop form */
    ExpectCall("stop", bluetooth, 0, 0, 0, 0, 0, 0, 0, 0);
    /* The low motor alone stops the right pad */
    ExpectCall("low alone", bluetooth, 0xFFFF, 0, 7500, 7500, 0x7FFF, 0, 0, 0);
    /* The same values again still reach the pad */
    ExpectCall("low alone, repeated", bluetooth, 0xFFFF, 0, 7500, 7500, 0x7FFF, 0, 0, 0);

    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    SDL_zero(fake_device);
}

/* The D-pad */

typedef enum
{
    PAD_WIRED,
    PAD_RECEIVER,
    PAD_BLUETOOTH
} PadLink;

static PadLink active_link;
static Uint32 packet_number;

/* Button bits, from the state report's table in the 2018 Linux v8 patch:
   9.0 to 9.3 the D-pad, 10.1 the left trackpad clicked, 10.3 a finger on
   it, 10.7 the stick and the trackpad interleaved. Byte 8 holds bits 0 to
   7, so 9.0 is bit 8. */
#define DPAD_UP      0x00000100
#define DPAD_RIGHT   0x00000200
#define DPAD_LEFT    0x00000400
#define DPAD_DOWN    0x00000800
#define PAD_CLICK    0x00020000
#define PAD_FINGER   0x00080000
#define PAD_AND_STICK 0x00800000

#define PRESS (PAD_CLICK | PAD_FINGER)

/* The open's ResetSteamController reads one feature report, the answer to
   GET_ATTRIBUTES_VALUES (0x83), here with no attributes. Wired and on the
   receiver the read takes 65 bytes, report ID 0 first. Over Bluetooth it
   takes one 20-byte segment: report 0x03, header 0xC0, then the message.
   Windows and macOS read it with the report ID twice, 21 bytes. */
static int AnswerAttributes(unsigned char *data, size_t length)
{
    size_t at;

    if (length == 65) {
        SDL_memset(data, 0, length);
        data[1] = 0x83;
        return 65;
    }
    if (length != 20 && length != 21) {
        Fake_Unexpected("feature report length");
        return -1;
    }
    at = length - 20;
    SDL_memset(data, 0, length);
    data[0] = 0x03;
    data[at] = 0x03;
    data[at + 1] = 0xC0;
    data[at + 2] = 0x83;
    return (int)length;
}

static SDL_DriverSteam_Context *Context(void)
{
    return (SDL_DriverSteam_Context *)fake_device.context;
}

/* The message after the report ID, or after the segment header over
   Bluetooth, of write w */
static const unsigned char *Message(int w)
{
    if (w >= num_writes || w >= MAX_WRITES) {
        return NULL;
    }
    return fake_device.is_bluetooth ? &writes[w].data[2] : &writes[w].data[1];
}

/* 5: the open's ID_SET_SETTINGS_VALUES (0x87) holds the left trackpad mode,
   SETTING_LEFT_TRACKPAD_MODE (7), at TRACKPAD_NONE (7), steam/controller_constants.h */
static void ExpectTrackpadNone(void)
{
    int w, i, found = 0;

    for (w = 0; w < num_writes && w < MAX_WRITES; ++w) {
        const unsigned char *m = Message(w);

        if (m[0] != 0x87) {
            continue;
        }
        for (i = 0; i + 2 < m[1] && 2 + i + 2 < 18; i += 3) {
            if (m[2 + i] == 7) {
                ++found;
                CHECK(m[2 + i + 1] == 7 && m[2 + i + 2] == 0, "the left trackpad mode is %02x %02x, not 07 00",
                      m[2 + i + 1], m[2 + i + 2]);
            }
        }
    }
    CHECK(found == 1, "the open set the left trackpad mode %d times", found);
}

/* Adds and opens the pad, as the HIDAPI layer and SDL_OpenJoystick do */
static bool StartPad(PadLink pad_link)
{
    static const char *names[] = { "wired", "receiver", "Bluetooth" };

    fake_scenario = names[pad_link];
    active_link = pad_link;
    packet_number = 0;
    Fake_Reset();
    SDL_zero(fake_device);
    SDL_zeroa(writes);
    num_writes = 0;
    queued_requests = 0;
    fake_device.dev = Fake_Handle();
    fake_device.vendor_id = USB_VENDOR_VALVE;
    fake_device.product_id = (pad_link == PAD_WIRED) ? STEAM_WIRED_PRODUCT : (pad_link == PAD_RECEIVER) ? USB_PRODUCT_VALVE_STEAM_CONTROLLER_DONGLE : STEAM_BLE_PRODUCT;
    fake_device.is_bluetooth = (pad_link == PAD_BLUETOOTH);
    fake_device.driver = &SDL_HIDAPI_DriverSteam;
    /* As the HIDAPI layer names a device before its driver's InitDevice */
    fake_device.name = SDL_strdup("Valve Software Steam Controller");
    fake_device.path = SDL_strdup("fake");
    fake_device.guid = SDL_CreateJoystickGUID(fake_device.is_bluetooth ? SDL_HARDWARE_BUS_BLUETOOTH : SDL_HARDWARE_BUS_USB,
                                              fake_device.vendor_id, fake_device.product_id, 0, NULL, fake_device.name, 'h', 0);
    fake_feature_report = AnswerAttributes;

    if (pad_link == PAD_RECEIVER) {
        /* The receiver answers the driver's wireless state request: version
           1, ID_CONTROLLER_WIRELESS (3), length 1, a pad linked (2) */
        Uint8 linked[64];

        SDL_zeroa(linked);
        linked[0] = 0x01;
        linked[2] = 0x03;
        linked[3] = 0x01;
        linked[4] = 0x02;
        Fake_Queue(linked, (int)sizeof(linked));
    }
    if (!Fake_InitDevice() || fake_device.num_joysticks != 1) {
        CHECK(false, "the pad was not added: %d joysticks", fake_device.num_joysticks);
        return false;
    }
    CHECK(fake_device.name && SDL_strcmp(fake_device.name, "Steam Controller") == 0, "named %s",
          fake_device.name ? fake_device.name : "(none)");
    if (!Fake_OpenRecord() || !fake_joystick || fake_joystick->nhats != 1) {
        CHECK(false, "the pad did not open with one hat: %s", SDL_GetError());
        return false;
    }
    ExpectTrackpadNone();
    return true;
}

/* One state from the pad: its buttons and its left axes, which are the
   trackpad while a finger is down and the stick otherwise. Wired and on the
   receiver it is a 64-byte report: version 1, ID_CONTROLLER_STATE (1),
   length 60, the packet number at 4, the buttons from 8 and the axes at 16
   and 18. Over Bluetooth it is one 20-byte segment holding a state (4) with
   the first buttons chunk (0x10) and, with has_axes, the left trackpad
   chunk (0x100), steam/controller_structs.h. */
static void SendState(Uint32 buttons, int x, int y, bool has_axes)
{
    if (active_link == PAD_BLUETOOTH) {
        Uint8 segment[20];
        int n = 4;

        SDL_zeroa(segment);
        segment[0] = 0x03;
        segment[1] = 0xC0;
        segment[2] = 0x14;
        segment[3] = has_axes ? 0x01 : 0x00;
        segment[n++] = (Uint8)(buttons & 0xFF);
        segment[n++] = (Uint8)((buttons >> 8) & 0xFF);
        segment[n++] = (Uint8)((buttons >> 16) & 0xFF);
        if (has_axes) {
            segment[n++] = (Uint8)(x & 0xFF);
            segment[n++] = (Uint8)((x >> 8) & 0xFF);
            segment[n++] = (Uint8)(y & 0xFF);
            segment[n++] = (Uint8)((y >> 8) & 0xFF);
        }
        Fake_Queue(segment, (int)sizeof(segment));
    } else {
        Uint8 report[64];

        ++packet_number;
        SDL_zeroa(report);
        report[0] = 0x01;
        report[2] = 0x01;
        report[3] = 60;
        report[4] = (Uint8)(packet_number & 0xFF);
        report[5] = (Uint8)((packet_number >> 8) & 0xFF);
        report[6] = (Uint8)((packet_number >> 16) & 0xFF);
        report[7] = (Uint8)((packet_number >> 24) & 0xFF);
        report[8] = (Uint8)(buttons & 0xFF);
        report[9] = (Uint8)((buttons >> 8) & 0xFF);
        report[10] = (Uint8)((buttons >> 16) & 0xFF);
        report[16] = (Uint8)(x & 0xFF);
        report[17] = (Uint8)((x >> 8) & 0xFF);
        report[18] = (Uint8)(y & 0xFF);
        report[19] = (Uint8)((y >> 8) & 0xFF);
        Fake_Queue(report, (int)sizeof(report));
    }
    Fake_UpdateDevice();
}

static void ExpectHat(const char *what, Uint8 expected)
{
    const Uint8 got = (Uint8)(fake_joystick ? fake_joystick->hats[0] : 0xFF);

    CHECK(got == expected, "%s: hat 0 is 0x%02x, not 0x%02x", what, got, expected);
}

/* The position the driver stores for raw trackpad axes with a finger down:
   rotated by 15 degrees, then 1000 added to each axis
   (FormatStatePacketUntilGyro, UpdateBLESteamControllerState) */
static void Stored(int raw_x, int raw_y, int *x, int *y)
{
    const float angle = -0.261799f;
    const int rx = (int)(SDL_cosf(angle) * raw_x - SDL_sinf(angle) * raw_y);
    const int ry = (int)(SDL_sinf(angle) * raw_x + SDL_cosf(angle) * raw_y);

    *x = SDL_clamp(rx + 1000, SDL_MIN_SINT16, SDL_MAX_SINT16);
    *y = SDL_clamp(ry + 1000, SDL_MIN_SINT16, SDL_MAX_SINT16);
}

/* Raw axes the driver stores as exactly (x, y), searched around the inverse
   rotation. Some stored points have none, since each axis is cut to an
   integer after the rotation. */
static bool RawFor(int x, int y, int *raw_x, int *raw_y)
{
    const float angle = 0.261799f;
    const float ux = (float)(x - 1000);
    const float uy = (float)(y - 1000);
    const int cx = (int)SDL_roundf(SDL_cosf(angle) * ux - SDL_sinf(angle) * uy);
    const int cy = (int)SDL_roundf(SDL_sinf(angle) * ux + SDL_cosf(angle) * uy);
    int dx, dy;

    for (dx = -3; dx <= 3; ++dx) {
        for (dy = -3; dy <= 3; ++dy) {
            int sx, sy;

            Stored(cx + dx, cy + dy, &sx, &sy);
            if (sx == x && sy == y) {
                *raw_x = cx + dx;
                *raw_y = cy + dy;
                return true;
            }
        }
    }
    return false;
}

/* The 1000 the driver adds to both stored axes while the pad is touched, and
   the margin an added direction keeps */
#define TOUCH_OFFSET 1000
#define HYSTERESIS 256

/* A press with the thumb at (x, y) from the pad's center, stored exactly,
   checked */
static void PressAt(const char *what, Uint32 buttons, int x, int y, Uint8 expected)
{
    int raw_x, raw_y;

    if (!RawFor(x + TOUCH_OFFSET, y + TOUCH_OFFSET, &raw_x, &raw_y)) {
        CHECK(false, "%s: no raw axes put the thumb at (%d, %d)", what, x, y);
        return;
    }
    SendState(buttons, raw_x, raw_y, true);
    CHECK(Context() && Context()->m_state.sLeftPadX == x + TOUCH_OFFSET && Context()->m_state.sLeftPadY == y + TOUCH_OFFSET,
          "%s: the driver stored (%d, %d), not (%d, %d)", what, Context() ? Context()->m_state.sLeftPadX : 0,
          Context() ? Context()->m_state.sLeftPadY : 0, x + TOUCH_OFFSET, y + TOUCH_OFFSET);
    ExpectHat(what, expected);
}

/* Whether the driver can store the thumb at exactly (x, y) from the center */
static bool CanPlace(int x, int y)
{
    int raw_x, raw_y;

    return RawFor(x + TOUCH_OFFSET, y + TOUCH_OFFSET, &raw_x, &raw_y);
}

/* A press near (x, y), where the exact position does not matter: the first
   point around it the driver can store exactly */
static void PressNear(const char *what, Uint32 buttons, int x, int y, Uint8 expected)
{
    int i;

    for (i = 0; i < 8; ++i) {
        if (CanPlace(x + i, y + i)) {
            PressAt(what, buttons, x + i, y + i, expected);
            return;
        }
    }
    CHECK(false, "%s: no raw axes near (%d, %d)", what, x, y);
}

/* Thumb positions well inside each band, from the pad's center */
#define BAND 20000
#define DIAG 14000

/* A point by its direction's own axis and the other one. For Up and Down
   the other axis is x. */
static void EdgePoint(bool up_down, int own, int other, int *x, int *y)
{
    *x = up_down ? other : own;
    *y = up_down ? own : other;
}

/* 8: one band edge. The direction's own axis sits at the magnitude m, and
   the other axis steps across the edge at half of m. up_down is true for an
   Up or Down direction, whose edges move x. own_sign and other_sign put the
   press in its quadrant. */
static void TestEdge(const char *what, Uint32 direction, bool up_down, int own_sign, int other_sign, Uint8 alone, Uint8 joined)
{
    static const struct
    {
        const char *name;
        int past; /* how far past the edge, into the diagonal band */
        bool joined;
    } steps[] = {
        { "on the edge", 0, false },
        { "one past the edge", 1, true },
        { "back on the edge", 0, true },
        { "256 short of the edge", -HYSTERESIS, true },
        { "257 short of the edge", -HYSTERESIS - 1, false },
        { "on the edge again", 0, false },
        { "one past the edge again", 1, true },
    };
    char name[128];
    int m, i;

    for (m = 20000; m <= 20400; m += 2) {
        bool placed = true;
        int x, y;

        for (i = 0; i < (int)SDL_arraysize(steps) && placed; ++i) {
            EdgePoint(up_down, own_sign * m, other_sign * (m / 2 + steps[i].past), &x, &y);
            placed = CanPlace(x, y);
        }
        if (!placed) {
            continue;
        }
        /* The direction alone first, so no neighbor is held */
        EdgePoint(up_down, own_sign * m, 0, &x, &y);
        (void)SDL_snprintf(name, sizeof(name), "%s, in its band", what);
        PressNear(name, PRESS | direction, x, y, alone);
        for (i = 0; i < (int)SDL_arraysize(steps); ++i) {
            EdgePoint(up_down, own_sign * m, other_sign * (m / 2 + steps[i].past), &x, &y);
            (void)SDL_snprintf(name, sizeof(name), "%s, %s", what, steps[i].name);
            PressAt(name, PRESS | direction, x, y, steps[i].joined ? joined : alone);
        }
        return;
    }
    CHECK(false, "%s: no edge the driver can store exactly", what);
}

/* 9: the firmware flips from Up to Right with the thumb 100 short of Up's
   edge. Up was in the last hat, so it stays, and it goes 257 short. */
static void TestFlip(void)
{
    int m;

    for (m = 20000; m <= 20400; m += 2) {
        if (!CanPlace(m, m / 2 - 100) || !CanPlace(m, m / 2 - HYSTERESIS - 1)) {
            continue;
        }
        PressNear("flip, Up in the up-right band", PRESS | DPAD_UP, DIAG, DIAG, SDL_HAT_RIGHTUP);
        PressAt("flip to Right, 100 short of Up's edge", PRESS | DPAD_RIGHT, m, m / 2 - 100, SDL_HAT_RIGHTUP);
        PressAt("Right, 257 short of Up's edge", PRESS | DPAD_RIGHT, m, m / 2 - HYSTERESIS - 1, SDL_HAT_RIGHT);
        return;
    }
    CHECK(false, "flip: no edge the driver can store exactly");
}

/* 10: one past Up's right edge, then a close and an open, then a press on
   the edge, which a held Right would keep */
static void TestReopen(void)
{
    int m;

    for (m = 20000; m <= 20400; m += 2) {
        if (!CanPlace(m / 2 + 1, m) || !CanPlace(m / 2, m)) {
            continue;
        }
        PressAt("before the reopen, one past Up's right edge", PRESS | DPAD_UP, m / 2 + 1, m, SDL_HAT_RIGHTUP);
        Fake_CloseRecord();
        if (!Fake_OpenRecord()) {
            CHECK(false, "the pad did not open again: %s", SDL_GetError());
            return;
        }
        PressAt("after the reopen, on Up's right edge", PRESS | DPAD_UP, m / 2, m, SDL_HAT_UP);
        return;
    }
    CHECK(false, "reopen: no edge the driver can store exactly");
}

/* 5 to 15 on one link */
static void TestDPad(PadLink pad_link)
{
    if (!StartPad(pad_link)) {
        /* The driver's FreeDevice needs the context InitDevice makes */
        if (!Context()) {
            fake_device.driver = NULL;
        }
        Fake_FreeDevice();
        fake_feature_report = NULL;
        return;
    }

    /* 6 */
    PressNear("Up in its band", PRESS | DPAD_UP, 0, BAND, SDL_HAT_UP);
    PressNear("Down in its band", PRESS | DPAD_DOWN, 0, -BAND, SDL_HAT_DOWN);
    PressNear("Left in its band", PRESS | DPAD_LEFT, -BAND, 0, SDL_HAT_LEFT);
    PressNear("Right in its band", PRESS | DPAD_RIGHT, BAND, 0, SDL_HAT_RIGHT);
    PressNear("Up off its axis", PRESS | DPAD_UP, 5000, BAND, SDL_HAT_UP);
    PressNear("Right off its axis", PRESS | DPAD_RIGHT, BAND, -5000, SDL_HAT_RIGHT);

    /* 7 */
    PressNear("up-right from Up", PRESS | DPAD_UP, DIAG, DIAG, SDL_HAT_RIGHTUP);
    PressNear("up-right from Right", PRESS | DPAD_RIGHT, DIAG, DIAG, SDL_HAT_RIGHTUP);
    PressNear("up-left from Up", PRESS | DPAD_UP, -DIAG, DIAG, SDL_HAT_LEFTUP);
    PressNear("up-left from Left", PRESS | DPAD_LEFT, -DIAG, DIAG, SDL_HAT_LEFTUP);
    PressNear("down-right from Down", PRESS | DPAD_DOWN, DIAG, -DIAG, SDL_HAT_RIGHTDOWN);
    PressNear("down-right from Right", PRESS | DPAD_RIGHT, DIAG, -DIAG, SDL_HAT_RIGHTDOWN);
    PressNear("down-left from Down", PRESS | DPAD_DOWN, -DIAG, -DIAG, SDL_HAT_LEFTDOWN);
    PressNear("down-left from Left", PRESS | DPAD_LEFT, -DIAG, -DIAG, SDL_HAT_LEFTDOWN);

    /* 8 */
    TestEdge("Up, right edge", DPAD_UP, true, 1, 1, SDL_HAT_UP, SDL_HAT_RIGHTUP);
    TestEdge("Up, left edge", DPAD_UP, true, 1, -1, SDL_HAT_UP, SDL_HAT_LEFTUP);
    TestEdge("Down, right edge", DPAD_DOWN, true, -1, 1, SDL_HAT_DOWN, SDL_HAT_RIGHTDOWN);
    TestEdge("Down, left edge", DPAD_DOWN, true, -1, -1, SDL_HAT_DOWN, SDL_HAT_LEFTDOWN);
    TestEdge("Right, top edge", DPAD_RIGHT, false, 1, 1, SDL_HAT_RIGHT, SDL_HAT_RIGHTUP);
    TestEdge("Right, bottom edge", DPAD_RIGHT, false, 1, -1, SDL_HAT_RIGHT, SDL_HAT_RIGHTDOWN);
    TestEdge("Left, top edge", DPAD_LEFT, false, -1, 1, SDL_HAT_LEFT, SDL_HAT_LEFTUP);
    TestEdge("Left, bottom edge", DPAD_LEFT, false, -1, -1, SDL_HAT_LEFT, SDL_HAT_LEFTDOWN);

    /* 9 and 10 */
    TestFlip();
    TestReopen();

    /* 11 */
    PressNear("clicked with no direction", PRESS, DIAG, DIAG, SDL_HAT_CENTERED);
    PressNear("touched, not clicked", PAD_FINGER, -DIAG, -DIAG, SDL_HAT_CENTERED);

    /* 12: the same buttons in every report, only the thumb moves */
    PressNear("slide, Up", PRESS | DPAD_UP, 0, BAND, SDL_HAT_UP);
    PressNear("slide, into up-right", PRESS | DPAD_UP, DIAG, DIAG, SDL_HAT_RIGHTUP);
    PressNear("slide, back to Up", PRESS | DPAD_UP, 0, BAND, SDL_HAT_UP);
    PressNear("slide, into up-left", PRESS | DPAD_UP, -DIAG, DIAG, SDL_HAT_LEFTUP);
    PressNear("slide, released", PAD_FINGER, -DIAG, DIAG, SDL_HAT_CENTERED);

    /* 13: a touch in a diagonal band, then Up with no finger. The wired and
       receiver report carries the stick then, here centered, and the
       Bluetooth state carries no trackpad chunk, so the driver keeps the
       last touch. */
    PressNear("a touch up-right", PAD_FINGER, DIAG, DIAG, SDL_HAT_CENTERED);
    SendState(DPAD_UP, 0, 0, false);
    ExpectHat("Up with no finger", SDL_HAT_UP);
    SendState(0, 0, 0, false);
    ExpectHat("released", SDL_HAT_CENTERED);

    /* 14 */
    PressNear("Up and Right, thumb up-left", PRESS | DPAD_UP | DPAD_RIGHT, -DIAG, DIAG, SDL_HAT_RIGHTUP);
    PressNear("Down and Left, thumb up-right", PRESS | DPAD_DOWN | DPAD_LEFT, DIAG, DIAG, SDL_HAT_LEFTDOWN);

    /* 15: a trackpad report, then a stick report with the stick held
       elsewhere, both with the interleave bit and the click */
    if (pad_link != PAD_BLUETOOTH) {
        PressNear("interleaved, trackpad up-right", PRESS | PAD_AND_STICK | DPAD_UP, DIAG, DIAG, SDL_HAT_RIGHTUP);
        SendState(PAD_CLICK | PAD_AND_STICK | DPAD_UP, -BAND, -BAND, true);
        ExpectHat("interleaved, stick report", SDL_HAT_RIGHTUP);
        PressNear("interleaved, trackpad up", PRESS | PAD_AND_STICK | DPAD_UP, 0, BAND, SDL_HAT_UP);
        SendState(PAD_CLICK | PAD_AND_STICK | DPAD_UP, BAND, 0, true);
        ExpectHat("interleaved, stick report after up", SDL_HAT_UP);
    }

    SendState(0, 0, 0, active_link != PAD_BLUETOOTH);
    ExpectHat("all released", SDL_HAT_CENTERED);

    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
    fake_feature_report = NULL;
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    if (!SDL_Init(0)) {
        printf("SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    TestRumble(false);
    TestRumble(true);
    TestDPad(PAD_WIRED);
    TestDPad(PAD_RECEIVER);
    TestDPad(PAD_BLUETOOTH);

    SDL_Quit();
    return Fake_Finish("teststeamfirmware");
}
