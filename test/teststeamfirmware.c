/*
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely.
*/

/* Runs the rumble of SDL_HIDAPI_DriverSteam, the 2015 Steam Controller's
   driver, against a device that records each feature report, for
   hifihedgehog/SDL#64. The pad has no motors, so rumble plays as a pulse
   train on each touchpad: ID_TRIGGER_HAPTIC_PULSE (0x8F) in the full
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
      reaches the pad. */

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

#define STEAM_BLE_PRODUCT 0x1106 /* the 2015 pad over Bluetooth */
#define PULSE_SIZE 13            /* report ID 0 and the 12-byte message */
#define MAX_WRITES 8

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

static int Steam_hid_read(SDL_hid_device *dev, unsigned char *data, size_t length)
{
    (void)dev;
    (void)data;
    (void)length;
    Fake_Unexpected("input read");
    return -1;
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

    SDL_Quit();
    return Fake_Finish("teststeamfirmware");
}
