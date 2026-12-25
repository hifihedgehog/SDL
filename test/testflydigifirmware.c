/*
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely.
*/

/* Runs SDL_HIDAPI_DriverFlydigi, the Flydigi driver, against scripted pads,
   for hifihedgehog/SDL#42. The joystick reports the firmware version the
   driver reads at init, as the PS5 driver reports its own
   (SDL_hidapi_ps5.c, HIDAPI_DriverPS5_OpenJoystick).

   The layouts are the driver's own (src/joystick/hidapi/SDL_hidapi_flydigi.c):
   a V1 pad answers command 0xEC with a 32-byte report whose byte 15 is 0xEC,
   with the device ID in byte 3 and the version little-endian in bytes 9 and
   10 (HIDAPI_DriverFlydigi_InitControllerV1). A V2 pad answers each command
   with a 32-byte report, a report ID, then 0x5A 0xA5 and the command. The
   reply to GET_INFO carries the version big-endian in bytes 15 and 16 after
   the report ID (HIDAPI_DriverFlydigi_InitControllerV2), and the reply to
   GET_STATUS makes the pad available with byte 9 set
   (HIDAPI_DriverFlydigi_HandleStatusResponse).

   1. A Vader 5 Pro on V2 with firmware 0x7150 opens with 0x7150.
   2. A V1 pad with firmware 0x6409 opens with 0x6409.

   Motion on V1 pads, hifihedgehog/SDL#63. A V1 input report is report 0x04,
   0xFE, with the accelerometer in bytes 11 to 16, gyro yaw in bytes 18 and
   20, pitch in 26 and 27 and roll in 29 and 30, each int16 little-endian, as
   the driver reads them (HIDAPI_DriverFlydigi_HandleStatePacketV1) and as
   Flydigi's Space Station copies them (DataUtils.FormateDSModeData). Each
   axis gets its own value, so a swapped axis or a wrong sign shows.
   3. A Vader 3, device ID 28, has a gyro and an accelerometer on a cable and
      on the receiver, and posts motion at the Vader 3 Pro's gyro scales and
      4096 per g. It opens as wireless on the receiver, except with firmware
      0x6049 or below, where the driver does not read the connection byte.
   4. A pad that never answers Get Info and calls itself "Flydigi VADER3",
      as an Apex 4's receiver does, is named a Vader 3 and has no sensors.
   5. The Vader 3 Pro, IDs 80, 81 and 88, posts motion at 4096 per g. The
      Vader 4 Pro, ID 85, keeps 256 per g.
   6. Every Apex 4 edition, IDs 84, 86, 87, 92, 93, 102, 103 and 104, is an
      Apex 4 with its scales.
   7. A V1 pad is sent no command but Get Info, so never 0xF5, which with 3
      or 4 after it starts firmware upgrade on a WCH pad.

   A V1 Get Info reply is report 0x04 with 0xEC in byte 15 and anything but
   0xFE in byte 1, which marks a state report, whose byte 15 is
   accelerometer data (Space Station's DInputProtocol.ParseData).
   8. A state report with 0xEC in byte 15, ahead of the reply at the init,
      is not taken for it.
   9. A pad whose ID the init missed is asked again only while state reports
      arrive, on the rumble thread, at once and then after 1 s and 2 s more
      (item 12 has the full schedule). Its first reply
      connects the joystick again as the pad it names, a Vader 3 (28) or an
      Apex 4 (84), with its buttons, sensors, rate and firmware. Nothing is
      asked after that, and a later reply changes nothing. A late ID the
      table lacks keeps the type the init guessed from the name, and sensors
      the app turned on before stay off until it turns them on again.
   10. Before the ID comes, a state report with 0xEC in byte 15 changes
       nothing.
   11. No pad reports a sensor rate, since it varies with the pad, the
       connection and the rumble (SDL b6df554c23). The state reports of an
       update get sensor times spread evenly from the last update to now,
       whatever other replies come between them, and the clock moves on even
       when two updates share a time.
   12. A pad that streams and never answers is asked at once, then after
       waits that double from 1 s to 30 s, since a write can wait 1 s
       (hid_write) and the rumble thread serves every pad.
   13. Init writes that each wait 1 s end the init at 3 s, not after 30
       tries, and the pad is identified once it answers.

   Rumble goes out at most once every 50 ms, since a pad's input stalls while
   it takes a change (SDL 5bd067cf1f).
   14. The first change goes out at once. Changes within 50 ms of it wait: the
       strongest value of each motor goes out next, and the current values
       50 ms later.
   15. A joystick that closes while a change waits sends the current values
       then, and gives them up to 30 ms, since SDL quits its rumble thread
       right after it closes the joysticks. A stop is never lost that way.
   16. The Direwolf 3 and 4, IDs 95 and 132, have one pair of back paddles
       and their own gyro scales. The Direwolf 3 numbers its firmware 0x5315
       and does report the connection. */

#define SDL_MAIN_HANDLED
#include "testfirmwarefake.h"

/* What the driver posts on its sensors */
static void Motion_SendJoystickSensor(Uint64 timestamp, SDL_Joystick *stick, SDL_SensorType type, Uint64 sensor_timestamp, const float *data, int num_values);
#undef SDL_SendJoystickSensor
#define SDL_SendJoystickSensor Motion_SendJoystickSensor

/* The driver measures its sensor clock with SDL_GetTicksNS, so that reads the
   fake clock too */
static Uint64 Motion_GetTicksNS(void);
#undef SDL_GetTicksNS
#define SDL_GetTicksNS Motion_GetTicksNS

#include "../src/joystick/hidapi/SDL_hidapi_flydigi.c"

#undef SDL_SendJoystickSensor

#define V2_REPLY_REPORT_ID 0x04

static Uint16 scripted_version;
static int info_requests;

/* The V1 pad's Get Info reply, and whether it gives one */
static Uint8 v1_id = 0x13;     /* byte 3, the device ID */
static Uint8 v1_connection = 1; /* byte 13: 0 the receiver, 1 a cable */
static bool v1_silent;          /* the pad never answers Get Info */
static bool v1_decoy;           /* a state report with 0xEC in byte 15 comes first */
static int v1_other_writes;     /* commands other than Get Info */
static int v1_info_writes;      /* Get Info requests, answered or not */
static int v1_async_info_writes; /* those queued on the rumble thread */
static Uint64 v1_async_info_times[16]; /* when the first 16 of those went out */
static Uint32 v1_stall_ms;      /* how long each direct write waits, as hid_write can */

/* The V2 pad's info reply */
static Uint8 v2_id = 0x80;      /* byte 5, the device ID */
static Uint8 v2_connection;     /* byte 6: 0 wired, 1 wireless */

/* The gyro and accelerometer posts: how many, their sensor times, and the
   last one's values */
static struct
{
    int posts;
    Uint64 times[FAKE_MAX_REPORTS];
    float values[3];
} motion[2];

/* The rumble the driver queued, each motor's value, and when */
static struct
{
    Uint64 time;
    Uint8 values[4];
} rumbles[16];
static int num_rumbles;

static Uint64 Motion_GetTicksNS(void)
{
    return SDL_MS_TO_NS(fake_now);
}

static void Motion_SendJoystickSensor(Uint64 timestamp, SDL_Joystick *stick, SDL_SensorType type, Uint64 sensor_timestamp, const float *data, int num_values)
{
    const int i = (type == SDL_SENSOR_GYRO) ? 0 : 1;
    int k;

    (void)timestamp;
    (void)stick;
    if (motion[i].posts < (int)SDL_arraysize(motion[i].times)) {
        motion[i].times[motion[i].posts] = sensor_timestamp;
    }
    ++motion[i].posts;
    for (k = 0; k < 3 && k < num_values; ++k) {
        motion[i].values[k] = data[k];
    }
}

/* A V2 reply, the report ID first: after it, data[i] is reply[i + 1] */
static void QueueV2Reply(Uint8 command)
{
    Uint8 reply[32];

    SDL_zeroa(reply);
    reply[0] = V2_REPLY_REPORT_ID;
    reply[1] = FLYDIGI_V2_MAGIC1;
    reply[2] = FLYDIGI_V2_MAGIC2;
    reply[3] = command;
    switch (command) {
    case FLYDIGI_V2_CHECK_ARCHITECTURE_COMMAND:
        reply[1 + 3] = 1; /* the new architecture */
        reply[1 + 4] = 0;
        break;
    case FLYDIGI_V2_GET_INFO_COMMAND:
        ++info_requests;
        reply[1 + 5] = v2_id;
        reply[1 + 6] = v2_connection;
        reply[1 + 11] = 0x05; /* on battery, level 5 */
        reply[1 + 15] = (Uint8)(scripted_version >> 8);
        reply[1 + 16] = (Uint8)(scripted_version & 0xFF);
        break;
    case FLYDIGI_V2_GET_STATUS_COMMAND:
        reply[1 + 9] = 1; /* third-party apps may take the pad */
        break;
    default:
        return;
    }
    Fake_Queue(reply, sizeof(reply));
}

static void QueueV1Info(void)
{
    Uint8 reply[32];

    SDL_zeroa(reply);
    reply[0] = 0x04;
    reply[3] = v1_id;
    reply[5] = 0x12;  /* serial */
    reply[6] = 0x34;
    reply[7] = 0x56;
    reply[8] = 0x78;
    reply[9] = (Uint8)(scripted_version & 0xFF);
    reply[10] = (Uint8)(scripted_version >> 8);
    reply[13] = v1_connection;
    reply[15] = FLYDIGI_V1_GET_INFO_COMMAND;
    ++info_requests;
    Fake_Queue(reply, sizeof(reply));
}

/* A V1 state report, sticks centered, with these bytes 3 and 15 */
static void QueueV1State(Uint8 byte3, Uint8 byte15)
{
    Uint8 report[32];

    SDL_zeroa(report);
    report[0] = 0x04;
    report[1] = 0xFE;
    report[3] = byte3;
    report[15] = byte15;
    report[17] = 0x7F;
    report[19] = 0x7F;
    report[21] = 0x7F;
    report[22] = 0x7F;
    Fake_Queue(report, sizeof(report));
}

static void RecordRumble(const Uint8 *values, bool async)
{
    CHECK(async, "a rumble write on the update thread");
    if (num_rumbles < (int)SDL_arraysize(rumbles)) {
        rumbles[num_rumbles].time = fake_now;
        SDL_memcpy(rumbles[num_rumbles].values, values, sizeof(rumbles[num_rumbles].values));
    }
    ++num_rumbles;
}

void Firmware_Respond(const Uint8 *data, int size, bool async)
{
    if (fake_device.vendor_id == USB_VENDOR_FLYDIGI_V1) {
        if (size >= 2 && data[0] == FLYDIGI_V1_CMD_REPORT_ID && data[1] == FLYDIGI_V1_GET_INFO_COMMAND) {
            ++v1_info_writes;
            if (async) {
                if (v1_async_info_writes < (int)SDL_arraysize(v1_async_info_times)) {
                    v1_async_info_times[v1_async_info_writes] = fake_now;
                }
                ++v1_async_info_writes;
            } else {
                fake_now += v1_stall_ms;
            }
            if (v1_decoy) {
                /* 85 is the Vader 4 Pro, so a state report taken for the
                   reply shows */
                QueueV1State(85, FLYDIGI_V1_GET_INFO_COMMAND);
            }
            if (!v1_silent) {
                QueueV1Info();
            }
        } else if (size == 6 && data[0] == FLYDIGI_V1_CMD_REPORT_ID && data[1] == FLYDIGI_V1_HAPTIC_COMMAND) {
            RecordRumble(&data[2], async);
        } else {
            ++v1_other_writes;
        }
        return;
    }
    /* The Vader sends commands as unnumbered reports, with byte 0 zeroed
       (HIDAPI_DriverFlydigi_WritePacket) */
    if (size >= 4 && data[1] == FLYDIGI_V2_MAGIC1 && data[2] == FLYDIGI_V2_MAGIC2) {
        if (size == 10 && data[3] == FLYDIGI_V2_HAPTIC_COMMAND) {
            RecordRumble(&data[5], async);
        } else {
            QueueV2Reply(data[3]);
        }
    }
}

static bool StartPadNamed(Uint16 vendor, Uint16 product, Uint16 version, const char *name)
{
    Fake_Reset();
    scripted_version = version;
    info_requests = 0;
    v1_other_writes = 0;
    v1_info_writes = 0;
    v1_async_info_writes = 0;
    SDL_zeroa(v1_async_info_times);
    SDL_zeroa(rumbles);
    num_rumbles = 0;
    fake_now = 1000;
    SDL_zero(fake_device);
    fake_device.dev = Fake_Handle();
    fake_device.name = SDL_strdup(name);
    fake_device.path = SDL_strdup("fake");
    fake_device.vendor_id = vendor;
    fake_device.product_id = product;
    fake_device.interface_number = (vendor == USB_VENDOR_FLYDIGI_V1) ? 2 : 1;
    fake_device.guid = SDL_CreateJoystickGUID(SDL_HARDWARE_BUS_USB, vendor, product, 0, NULL, fake_device.name, 'h', 0);
    fake_device.driver = &SDL_HIDAPI_DriverFlydigi;
    return Fake_InitDevice();
}

static bool StartPad(Uint16 vendor, Uint16 product, Uint16 version)
{
    v1_id = 0x13;
    v1_connection = 1;
    v1_silent = false;
    v1_decoy = false;
    v1_stall_ms = 0;
    v2_id = 0x80;
    v2_connection = 0;
    return StartPadNamed(vendor, product, version, "Flydigi Controller");
}

/* A V1 pad that reports device ID id, on the receiver (connection 0) or a
   cable (1), or with silent never answers Get Info */
static bool StartV1(Uint8 id, Uint8 connection, Uint16 version, const char *name, bool silent)
{
    v1_id = id;
    v1_connection = connection;
    v1_silent = silent;
    v1_decoy = false;
    v1_stall_ms = 0;
    return StartPadNamed(USB_VENDOR_FLYDIGI_V1, USB_PRODUCT_FLYDIGI_V1_GAMEPAD, version, name);
}

static Uint16 Reported(void)
{
    return SDL_GetJoystickFirmwareVersion(fake_joystick);
}

static void TestV2(void)
{
    fake_scenario = "Vader 5 Pro, V2";
    if (!StartPad(USB_VENDOR_FLYDIGI_V2, USB_PRODUCT_FLYDIGI_V2_VADER, 0x7150)) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    CHECK(info_requests == 1, "%d info requests at init", info_requests);
    /* The status reply arrives with the next update and makes the pad
       available */
    Fake_UpdateDevice();
    CHECK(fake_device.num_joysticks == 1, "%d joysticks", fake_device.num_joysticks);
    CHECK(Fake_OpenRecord(), "the open failed: %s", SDL_GetError());
    CHECK(Reported() == 0x7150, "the open reported 0x%04x", Reported());

    /* The heartbeat's info reply after the open leaves the version */
    fake_now += 1000;
    Fake_UpdateDevice();
    Fake_UpdateDevice();
    CHECK(info_requests >= 2, "%d info requests after the open", info_requests);
    CHECK(Reported() == 0x7150, "the heartbeat changed the version to 0x%04x", Reported());

    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

static void TestV1(void)
{
    fake_scenario = "V1";
    if (!StartPad(USB_VENDOR_FLYDIGI_V1, USB_PRODUCT_FLYDIGI_V1_GAMEPAD, 0x6409)) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    CHECK(info_requests == 1, "%d info requests at init", info_requests);
    CHECK(fake_device.num_joysticks == 1, "%d joysticks", fake_device.num_joysticks);
    CHECK(Fake_OpenRecord(), "the open failed: %s", SDL_GetError());
    CHECK(Reported() == 0x6409, "the open reported 0x%04x", Reported());
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* The scripted motion, each axis its own value. No low byte is 0xEC, the
   Get Info echo in byte 15. */
#define MOTION_AX    4096
#define MOTION_AY    (-2048)
#define MOTION_AZ    1024
#define MOTION_YAW   (-200)
#define MOTION_PITCH 300
#define MOTION_ROLL  12000

static void QueueV1Motion(void)
{
    static const Sint16 ax = MOTION_AX, ay = MOTION_AY, az = MOTION_AZ;
    static const Sint16 yaw = MOTION_YAW, pitch = MOTION_PITCH, roll = MOTION_ROLL;
    Uint8 report[32];

    SDL_zeroa(report);
    report[0] = 0x04;
    report[1] = 0xFE;
    report[11] = (Uint8)(ax & 0xFF);
    report[12] = (Uint8)((ax >> 8) & 0xFF);
    report[13] = (Uint8)(ay & 0xFF);
    report[14] = (Uint8)((ay >> 8) & 0xFF);
    report[15] = (Uint8)(az & 0xFF);
    report[16] = (Uint8)((az >> 8) & 0xFF);
    report[17] = 0x7F; /* left stick X, centered */
    report[18] = (Uint8)(yaw & 0xFF);
    report[19] = 0x7F; /* left stick Y */
    report[20] = (Uint8)((yaw >> 8) & 0xFF);
    report[21] = 0x7F; /* right stick */
    report[22] = 0x7F;
    report[26] = (Uint8)(pitch & 0xFF);
    report[27] = (Uint8)((pitch >> 8) & 0xFF);
    report[29] = (Uint8)(roll & 0xFF);
    report[30] = (Uint8)((roll >> 8) & 0xFF);
    Fake_Queue(report, sizeof(report));
}

static bool Near(float a, float b)
{
    return SDL_fabsf(a - b) <= 1e-4f * SDL_max(1.0f, SDL_fabsf(b));
}

static bool EnableSensors(bool enabled)
{
    bool result;

    SDL_LockJoysticks();
    result = SDL_HIDAPI_DriverFlydigi.SetJoystickSensorsEnabled(&fake_device, fake_joystick, enabled);
    SDL_UnlockJoysticks();
    return result;
}

/* One report of the scripted motion, and what the driver posted for it at
   these scales: LSB per g, and the degrees per second INT16_MAX stands for
   on each gyro axis, negative for an inverted axis */
static void ExpectMotion(const char *what, float accel_lsb_per_g, float pitch_dps, float yaw_dps, float roll_dps)
{
    const float g = SDL_STANDARD_GRAVITY;
    const float pitch = MOTION_PITCH * DEG2RAD(pitch_dps) / 32767.0f;
    const float yaw = MOTION_YAW * DEG2RAD(yaw_dps) / 32767.0f;
    const float roll = MOTION_ROLL * DEG2RAD(roll_dps) / 32767.0f;

    SDL_zeroa(motion);
    QueueV1Motion();
    Fake_UpdateDevice();
    CHECK(motion[0].posts == 1 && motion[1].posts == 1, "%s: %d gyro and %d accelerometer posts", what, motion[0].posts, motion[1].posts);
    CHECK(Near(motion[0].values[0], pitch) && Near(motion[0].values[1], yaw) && Near(motion[0].values[2], roll),
          "%s: gyro %f %f %f, not %f %f %f", what, motion[0].values[0], motion[0].values[1], motion[0].values[2], pitch, yaw, roll);
    CHECK(Near(motion[1].values[0], -MOTION_AX * g / accel_lsb_per_g) && Near(motion[1].values[1], MOTION_AZ * g / accel_lsb_per_g) &&
              Near(motion[1].values[2], MOTION_AY * g / accel_lsb_per_g),
          "%s: accelerometer %f %f %f, not %f %f %f", what, motion[1].values[0], motion[1].values[1], motion[1].values[2],
          -MOTION_AX * g / accel_lsb_per_g, MOTION_AZ * g / accel_lsb_per_g, MOTION_AY * g / accel_lsb_per_g);
}

/* A V2 state report, the report ID first. At 32 bytes it has no checksum. */
static void QueueV2State(void)
{
    Uint8 report[32];

    SDL_zeroa(report);
    report[0] = V2_REPLY_REPORT_ID;
    report[1] = FLYDIGI_V2_MAGIC1;
    report[2] = FLYDIGI_V2_MAGIC2;
    report[3] = FLYDIGI_V2_INPUT_REPORT;
    Fake_Queue(report, sizeof(report));
}

/* An update with count state reports, elapsed_ms after the last update: their
   sensor times are spread evenly over that time and end at now */
static void ExpectSpread(const char *what, int count, Uint32 elapsed_ms, void (*queue_state)(void))
{
    const Uint64 last = SDL_MS_TO_NS(fake_now);
    const Uint64 step = SDL_MS_TO_NS(elapsed_ms) / (Uint64)count;
    int i;

    SDL_zeroa(motion);
    fake_now += elapsed_ms;
    for (i = 0; i < count; ++i) {
        queue_state();
    }
    Fake_UpdateDevice();
    CHECK(motion[0].posts == count && motion[1].posts == count, "%s: %d gyro and %d accelerometer posts", what, motion[0].posts,
          motion[1].posts);
    for (i = 0; i < count; ++i) {
        CHECK(motion[0].times[i] == last + step * (Uint64)(i + 1) && motion[1].times[i] == motion[0].times[i],
              "%s: report %d's sensor time is %lld ns after the last update, not %lld", what, i + 1,
              (long long)(motion[0].times[i] - last), (long long)(step * (Uint64)(i + 1)));
    }
}

/* The open's two sensors, gyro then accelerometer, with no rate */
static void ExpectSensors(const char *what)
{
    CHECK(fake_joystick->nsensors == 2 && fake_joystick->sensors[0].type == SDL_SENSOR_GYRO &&
              fake_joystick->sensors[1].type == SDL_SENSOR_ACCEL,
          "%s: %d sensors", what, fake_joystick->nsensors);
    if (fake_joystick->nsensors == 2) {
        CHECK(fake_joystick->sensors[0].rate == 0.0f && fake_joystick->sensors[1].rate == 0.0f, "%s: sensor rates %f and %f",
              what, fake_joystick->sensors[0].rate, fake_joystick->sensors[1].rate);
    }
}

/* 3: the Vader 3 */
static void TestVader3(Uint8 connection, Uint16 version, bool wireless, const char *name)
{
    fake_scenario = name;
    if (!StartV1(28, connection, version, "Flydigi Controller", false)) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    CHECK(fake_device.guid.data[15] == SDL_FLYDIGI_VADER3, "type %d", fake_device.guid.data[15]);
    CHECK(SDL_strcmp(fake_device.name, "Flydigi Vader 3") == 0, "named %s", fake_device.name);
    if (Fake_OpenRecord()) {
        ExpectSensors("the open");
        CHECK((fake_joystick->connection_state == SDL_JOYSTICK_CONNECTION_WIRELESS) == wireless, "connection state %d",
              (int)fake_joystick->connection_state);
        CHECK(EnableSensors(true), "the sensors did not turn on: %s", SDL_GetError());
        ExpectMotion("the first report", 4096.0f, -72000.0f, -72000.0f, -1200.0f);
        CHECK(motion[0].times[0] == SDL_MS_TO_NS(fake_now) && motion[1].times[0] == motion[0].times[0],
              "the first report's sensor time %llu", (unsigned long long)motion[0].times[0]);
        ExpectMotion("a second update at the same time", 4096.0f, -72000.0f, -72000.0f, -1200.0f);
        CHECK(motion[0].times[0] > SDL_MS_TO_NS(fake_now), "the sensor clock stood still at %llu",
              (unsigned long long)motion[0].times[0]);
        ExpectSpread("four reports in 4 ms", 4, 4, QueueV1Motion);
        ExpectSpread("three reports in 10 ms", 3, 10, QueueV1Motion);
        /* Another program's Get Info reply between them is no state report */
        QueueV1Info();
        ExpectSpread("two reports in 2 ms and a reply", 2, 2, QueueV1Motion);
        CHECK(EnableSensors(false), "the sensors did not turn off");
        SDL_zeroa(motion);
        QueueV1Motion();
        Fake_UpdateDevice();
        CHECK(motion[0].posts == 0 && motion[1].posts == 0, "posts with the sensors off");
    } else {
        CHECK(false, "the open failed: %s", SDL_GetError());
    }
    CHECK(v1_other_writes == 0, "%d commands other than Get Info", v1_other_writes);
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* 4: a name with no device ID */
static void TestNameOnly(void)
{
    fake_scenario = "no Get Info reply, Flydigi VADER3";
    if (!StartV1(28, 0, 0x6409, "Flydigi VADER3", true)) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    CHECK(info_requests == 0, "%d Get Info replies", info_requests);
    CHECK(fake_device.guid.data[15] == SDL_FLYDIGI_VADER3, "type %d", fake_device.guid.data[15]);
    if (Fake_OpenRecord()) {
        CHECK(fake_joystick->nsensors == 0, "%d sensors", fake_joystick->nsensors);
        CHECK(!EnableSensors(true), "the sensors turned on");
        SDL_zeroa(motion);
        QueueV1Motion();
        Fake_UpdateDevice();
        CHECK(motion[0].posts == 0 && motion[1].posts == 0, "%d motion posts", motion[0].posts + motion[1].posts);
    } else {
        CHECK(false, "the open failed: %s", SDL_GetError());
    }
    CHECK(v1_other_writes == 0, "%d commands other than Get Info", v1_other_writes);
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* A V1 pad with device ID id: its type, its name, its buttons, and its motion
   at these scales */
static void TestModel(Uint8 id, Uint8 type, const char *model, int nbuttons, float accel_lsb_per_g, float pitch_dps, float yaw_dps, float roll_dps)
{
    char name[64];

    (void)SDL_snprintf(name, sizeof(name), "device ID %d, %s", id, model);
    fake_scenario = name;
    if (!StartV1(id, 1, 0x6409, "Flydigi Controller", false)) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    CHECK(fake_device.guid.data[15] == type, "type %d, not %d", fake_device.guid.data[15], type);
    CHECK(SDL_strcmp(fake_device.name, model) == 0, "named %s", fake_device.name);
    if (Fake_OpenRecord()) {
        ExpectSensors("the open");
        CHECK(fake_joystick->nbuttons == nbuttons, "%d buttons, not %d", fake_joystick->nbuttons, nbuttons);
        CHECK(EnableSensors(true), "the sensors did not turn on: %s", SDL_GetError());
        ExpectMotion("a report", accel_lsb_per_g, pitch_dps, yaw_dps, roll_dps);
    } else {
        CHECK(false, "the open failed: %s", SDL_GetError());
    }
    CHECK(v1_other_writes == 0, "%d commands other than Get Info", v1_other_writes);
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* 5, 6 and 16: the Vader 3 Pro, the Vader 4 Pro, the Apex 4 editions and the
   Direwolf 3 and 4 */
static void TestModels(void)
{
    static const Uint8 vader3_pro[] = { 80, 81, 88 };
    static const Uint8 apex4[] = { 84, 86, 87, 92, 93, 102, 103, 104 };
    const int vader_buttons = SDL_GAMEPAD_NUM_BASE_FLYDIGI_BUTTONS + 2; /* C and Z */
    size_t i;

    for (i = 0; i < SDL_arraysize(vader3_pro); ++i) {
        TestModel(vader3_pro[i], (Uint8)SDL_FLYDIGI_VADER3_PRO, "Flydigi Vader 3 Pro", vader_buttons, 4096.0f, -72000.0f, -72000.0f, -1200.0f);
    }
    TestModel(85, (Uint8)SDL_FLYDIGI_VADER4_PRO, "Flydigi Vader 4 Pro", vader_buttons, 256.0f, -72000.0f, -72000.0f, -1200.0f);
    for (i = 0; i < SDL_arraysize(apex4); ++i) {
        TestModel(apex4[i], (Uint8)SDL_FLYDIGI_APEX4, "Flydigi Apex 4", SDL_GAMEPAD_NUM_BASE_FLYDIGI_BUTTONS, 800.0f, 12750.0f, 12750.0f, -3500.0f);
    }
    TestModel(95, (Uint8)SDL_FLYDIGI_DIREWOLF_3, "Flydigi Direwolf 3", SDL_GAMEPAD_NUM_SINGLE_PADDLE_BUTTONS, 256.0f, -132000.0f, -130000.0f, -2000.0f);
    TestModel(132, (Uint8)SDL_FLYDIGI_DIREWOLF_4, "Flydigi Direwolf 4", SDL_GAMEPAD_NUM_SINGLE_PADDLE_BUTTONS, 256.0f, -132000.0f, -130000.0f, -2000.0f);
}

/* 16: the Direwolf 3 on the receiver, with its own firmware numbers */
static void TestDirewolf3Receiver(void)
{
    fake_scenario = "Direwolf 3 on the receiver, firmware 0x5315";
    if (!StartV1(95, 0, 0x5315, "Flydigi Controller", false)) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    if (Fake_OpenRecord()) {
        CHECK(Reported() == 0x5315, "the open reported 0x%04x", Reported());
        CHECK(fake_joystick->connection_state == SDL_JOYSTICK_CONNECTION_WIRELESS, "connection state %d", (int)fake_joystick->connection_state);
    } else {
        CHECK(false, "the open failed: %s", SDL_GetError());
    }
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* 8: a state report with 0xEC in byte 15 ahead of the reply at the init */
static void TestDecoyAtInit(void)
{
    fake_scenario = "0xEC in a state report ahead of the reply";
    v1_id = 28;
    v1_connection = 1;
    v1_silent = false;
    v1_decoy = true;
    v1_stall_ms = 0;
    if (!StartPadNamed(USB_VENDOR_FLYDIGI_V1, USB_PRODUCT_FLYDIGI_V1_GAMEPAD, 0x6409, "Flydigi Controller")) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    CHECK(fake_device.guid.data[15] == SDL_FLYDIGI_VADER3, "type %d", fake_device.guid.data[15]);
    CHECK(SDL_strcmp(fake_device.name, "Flydigi Vader 3") == 0, "named %s", fake_device.name);
    CHECK(v1_info_writes == 1, "%d Get Info requests", v1_info_writes);
    if (Fake_OpenRecord()) {
        CHECK(Reported() == 0x6409, "the open reported 0x%04x", Reported());
        ExpectSensors("the open");
    } else {
        CHECK(false, "the open failed: %s", SDL_GetError());
    }
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* 9: a device ID that comes only after the init, then the pad it names */
static void TestLateIdentity(Uint8 id, Uint8 type, const char *model, int nbuttons, float accel_lsb_per_g, float pitch_dps, float yaw_dps, float roll_dps)
{
    char name[64];
    SDL_JoystickID first, second;
    int i, before;

    (void)SDL_snprintf(name, sizeof(name), "late device ID %d", id);
    fake_scenario = name;
    if (!StartV1(id, 0, 0x6409, "Flydigi VADER3", true)) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    CHECK(fake_device.guid.data[15] == SDL_FLYDIGI_VADER3, "type %d at the init", fake_device.guid.data[15]);
    CHECK(v1_info_writes == 30 && v1_async_info_writes == 0, "%d Get Info requests at the init, %d queued", v1_info_writes, v1_async_info_writes);
    if (!Fake_OpenRecord()) {
        CHECK(false, "the open failed: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    first = fake_joystick->instance_id;
    CHECK(fake_joystick->nsensors == 0, "%d sensors at the first open", fake_joystick->nsensors);

    /* No state report, as with the pad off: nothing is asked */
    for (i = 0; i < 30; ++i) {
        fake_now += 100;
        Fake_UpdateDevice();
    }
    CHECK(v1_info_writes == 30, "%d Get Info requests with no state report", v1_info_writes - 30);

    /* State reports and no answer: a request at once, then 1 s and 2 s
       later, each queued */
    for (i = 0; i <= 30; ++i) {
        QueueV1Motion();
        Fake_UpdateDevice();
        fake_now += 100;
    }
    CHECK(v1_info_writes == 33 && v1_async_info_writes == 3, "%d Get Info requests in 3 s of state reports, %d queued",
          v1_info_writes - 30, v1_async_info_writes);
    CHECK(fake_device.num_joysticks == 1 && fake_device.joysticks[0] == first, "the joystick changed with no reply");

    /* The pad answers the next request, 4 s after the third, and its reply
       comes with the next read */
    v1_silent = false;
    fake_now += 4000;
    QueueV1Motion();
    Fake_UpdateDevice();
    CHECK(v1_info_writes == 34 && info_requests == 1, "%d Get Info requests, %d replies", v1_info_writes, info_requests);
    Fake_UpdateDevice();
    CHECK(fake_device.num_joysticks == 1 && fake_device.joysticks[0] != first, "the joystick did not connect again");
    CHECK(Fake_GetJoystickFromID(first) == NULL, "the first joystick is still open");
    CHECK(fake_device.guid.data[15] == type, "type %d, not %d", fake_device.guid.data[15], type);
    CHECK(SDL_strcmp(fake_device.name, model) == 0, "named %s", fake_device.name);
    second = (fake_device.num_joysticks == 1) ? fake_device.joysticks[0] : 0;

    Fake_CloseRecord();
    if (Fake_OpenRecord()) {
        CHECK(fake_joystick->nbuttons == nbuttons, "%d buttons, not %d", fake_joystick->nbuttons, nbuttons);
        CHECK(Reported() == 0x6409, "the second open reported 0x%04x", Reported());
        ExpectSensors("the second open");
        CHECK(fake_joystick->connection_state == SDL_JOYSTICK_CONNECTION_WIRELESS, "connection state %d", (int)fake_joystick->connection_state);
        CHECK(EnableSensors(true), "the sensors did not turn on: %s", SDL_GetError());
        ExpectMotion("a report", accel_lsb_per_g, pitch_dps, yaw_dps, roll_dps);

        /* With the ID known nothing is asked, and a reply naming another pad,
           to another program's request, changes nothing */
        before = v1_info_writes;
        for (i = 0; i < 30; ++i) {
            QueueV1Motion();
            Fake_UpdateDevice();
            fake_now += 100;
        }
        v1_id = (id == 28) ? 84 : 28;
        QueueV1Info();
        Fake_UpdateDevice();
        CHECK(v1_info_writes == before, "%d Get Info requests with the ID known", v1_info_writes - before);
        CHECK(fake_device.num_joysticks == 1 && fake_device.joysticks[0] == second && fake_device.guid.data[15] == type,
              "a later reply changed the joystick to type %d", fake_device.guid.data[15]);
    } else {
        CHECK(false, "the second open failed: %s", SDL_GetError());
    }
    CHECK(v1_other_writes == 0, "%d commands other than Get Info", v1_other_writes);
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* Starts a V1 pad that is silent at the init, opens it, and has it answer
   from then on: it connects again with its ID after two updates */
static bool StartLate(Uint8 id, const char *name)
{
    if (!StartV1(id, 0, 0x6409, name, true)) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        return false;
    }
    if (!Fake_OpenRecord()) {
        CHECK(false, "the open failed: %s", SDL_GetError());
        return false;
    }
    return true;
}

static void AnswerLate(void)
{
    v1_silent = false;
    fake_now += 1000;
    QueueV1Motion();
    Fake_UpdateDevice();
    Fake_UpdateDevice();
}

/* 9: a late ID the table lacks keeps the type the init guessed from the
   name, since the first pass renamed the device */
static void TestLateUnknownID(void)
{
    SDL_JoystickID first;

    fake_scenario = "late device ID 96, not in the table";
    if (StartLate(96, "Flydigi VADER3")) {
        first = fake_joystick->instance_id;
        AnswerLate();
        CHECK(fake_device.num_joysticks == 1 && fake_device.joysticks[0] != first, "the joystick did not connect again");
        CHECK(fake_device.guid.data[15] == SDL_FLYDIGI_VADER3, "type %d", fake_device.guid.data[15]);
        CHECK(SDL_strcmp(fake_device.name, "Flydigi Vader 3") == 0, "named %s", fake_device.name);
        Fake_CloseRecord();
        if (Fake_OpenRecord()) {
            CHECK(Reported() == 0x6409, "the open reported 0x%04x", Reported());
            CHECK(fake_joystick->nsensors == 0, "%d sensors", fake_joystick->nsensors);
            CHECK(fake_joystick->nbuttons == SDL_GAMEPAD_NUM_BASE_FLYDIGI_BUTTONS + 2, "%d buttons", fake_joystick->nbuttons);
        } else {
            CHECK(false, "the second open failed: %s", SDL_GetError());
        }
    }
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* 9: sensors the app turned on before the ID came stay off on the joystick
   that connects with it, until the app turns them on there */
static void TestLateSensorsOff(void)
{
    fake_scenario = "late device ID 28 after a Vader 4 Pro guess";
    if (StartLate(28, "Flydigi VADER4")) {
        CHECK(fake_device.guid.data[15] == SDL_FLYDIGI_VADER4_PRO, "type %d at the init", fake_device.guid.data[15]);
        CHECK(EnableSensors(true), "the sensors did not turn on: %s", SDL_GetError());
        AnswerLate();
        CHECK(fake_device.guid.data[15] == SDL_FLYDIGI_VADER3, "type %d", fake_device.guid.data[15]);
        Fake_CloseRecord();
        if (Fake_OpenRecord()) {
            SDL_zeroa(motion);
            QueueV1Motion();
            Fake_UpdateDevice();
            CHECK(motion[0].posts == 0 && motion[1].posts == 0, "%d motion posts before the app turned the sensors on",
                  motion[0].posts + motion[1].posts);
            CHECK(EnableSensors(true), "the sensors did not turn on: %s", SDL_GetError());
            ExpectMotion("a report", 4096.0f, -72000.0f, -72000.0f, -1200.0f);
        } else {
            CHECK(false, "the second open failed: %s", SDL_GetError());
        }
    }
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* 10: before the ID comes, a state report with 0xEC in byte 15 */
static void TestDecoyLate(void)
{
    SDL_JoystickID first;

    fake_scenario = "0xEC in a state report before the ID";
    if (!StartV1(28, 0, 0x6409, "Flydigi VADER3", true)) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    if (Fake_OpenRecord()) {
        first = fake_joystick->instance_id;
        QueueV1State(28, FLYDIGI_V1_GET_INFO_COMMAND);
        Fake_UpdateDevice();
        Fake_UpdateDevice();
        CHECK(fake_device.num_joysticks == 1 && fake_device.joysticks[0] == first, "the joystick connected again");
        CHECK(Fake_GetJoystickFromID(first) == fake_joystick, "the joystick closed");
        CHECK(fake_device.guid.data[15] == SDL_FLYDIGI_VADER3 && fake_joystick->nsensors == 0, "type %d, %d sensors",
              fake_device.guid.data[15], fake_joystick->nsensors);
    } else {
        CHECK(false, "the open failed: %s", SDL_GetError());
    }
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* 12: a pad that streams and never answers is asked at once, then after
   waits that double from 1 s to 30 s */
static void TestRetryBackoff(void)
{
    static const Uint32 waits[] = { 1000, 2000, 4000, 8000, 16000, 30000, 30000, 30000 };
    Uint64 start;
    size_t i;

    fake_scenario = "a pad that never answers";
    if (StartLate(28, "Flydigi VADER3")) {
        start = fake_now;
        while (fake_now < start + 125000) {
            QueueV1Motion();
            Fake_UpdateDevice();
            fake_now += 100;
        }
        CHECK(v1_async_info_writes == (int)SDL_arraysize(waits) + 1, "%d requests in 125 s", v1_async_info_writes);
        CHECK(v1_async_info_times[0] == start, "the first request %llu ms in", (unsigned long long)(v1_async_info_times[0] - start));
        for (i = 0; i < SDL_arraysize(waits) && i + 1 < SDL_arraysize(v1_async_info_times); ++i) {
            CHECK(v1_async_info_times[i + 1] - v1_async_info_times[i] == waits[i], "wait %d was %llu ms, not %u", (int)i + 1,
                  (unsigned long long)(v1_async_info_times[i + 1] - v1_async_info_times[i]), (unsigned)waits[i]);
        }
    }
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* 13: writes that each wait 1 s, as hid_write can, end the init at 3 s,
   and the pad is identified once it answers */
static void TestInitStall(void)
{
    Uint64 start;

    fake_scenario = "init writes that wait 1 s";
    v1_id = 28;
    v1_connection = 0;
    v1_silent = true;
    v1_decoy = false;
    v1_stall_ms = 1000;
    start = 1000; /* StartPadNamed's clock */
    if (!StartPadNamed(USB_VENDOR_FLYDIGI_V1, USB_PRODUCT_FLYDIGI_V1_GAMEPAD, 0x6409, "Flydigi VADER3")) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    CHECK(v1_info_writes == 3, "%d Get Info requests at the init", v1_info_writes);
    CHECK(fake_now - start <= 4000, "the init took %llu ms", (unsigned long long)(fake_now - start));
    CHECK(fake_device.num_joysticks == 1 && fake_device.guid.data[15] == SDL_FLYDIGI_VADER3, "%d joysticks, type %d",
          fake_device.num_joysticks, fake_device.guid.data[15]);
    if (Fake_OpenRecord()) {
        v1_stall_ms = 0;
        AnswerLate();
        CHECK(fake_device.guid.data[15] == SDL_FLYDIGI_VADER3, "type %d", fake_device.guid.data[15]);
        Fake_CloseRecord();
        if (Fake_OpenRecord()) {
            ExpectSensors("the open after the reply");
        } else {
            CHECK(false, "the second open failed: %s", SDL_GetError());
        }
    } else {
        CHECK(false, "the open failed: %s", SDL_GetError());
    }
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

/* 11: a V2 pad's sensors. Its first update after the open also reads the
   replies to the heartbeat's requests. */
static void TestV2Sensors(Uint16 product, Uint8 id, Uint8 connection, const char *name)
{
    fake_scenario = name;
    v1_decoy = false;
    v2_id = id;
    v2_connection = connection;
    if (!StartPadNamed(USB_VENDOR_FLYDIGI_V2, product, 0x7150, "Flydigi Controller")) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    /* The status reply arrives with the next update */
    Fake_UpdateDevice();
    if (Fake_OpenRecord()) {
        ExpectSensors("the open");
        CHECK((fake_joystick->connection_state == SDL_JOYSTICK_CONNECTION_WIRELESS) == (connection == 1), "connection state %d",
              (int)fake_joystick->connection_state);
        CHECK(EnableSensors(true), "the sensors did not turn on: %s", SDL_GetError());
        ExpectSpread("four reports in 8 ms with the heartbeat", 4, 8, QueueV2State);
        ExpectSpread("five reports in 5 ms", 5, 5, QueueV2State);
    } else {
        CHECK(false, "the open failed: %s", SDL_GetError());
    }
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

static bool Rumble(Uint16 low, Uint16 high)
{
    bool result;

    SDL_LockJoysticks();
    result = SDL_HIDAPI_DriverFlydigi.RumbleJoystick(&fake_device, fake_joystick, low, high);
    SDL_UnlockJoysticks();
    return result;
}

/* The number of rumble writes so far, and the last one's time and values */
static void ExpectRumble(const char *what, int count, Uint64 when, Uint8 low, Uint8 high)
{
    CHECK(num_rumbles == count, "%s: %d rumble writes, not %d", what, num_rumbles, count);
    if (count > 0 && num_rumbles == count) {
        CHECK(rumbles[count - 1].time == when && rumbles[count - 1].values[0] == low && rumbles[count - 1].values[1] == high &&
                  rumbles[count - 1].values[2] == 0 && rumbles[count - 1].values[3] == 0,
              "%s: %d %d %d %d at %llu, not %d %d 0 0 at %llu", what, rumbles[count - 1].values[0], rumbles[count - 1].values[1],
              rumbles[count - 1].values[2], rumbles[count - 1].values[3], (unsigned long long)rumbles[count - 1].time, low, high,
              (unsigned long long)when);
    }
}

/* 14 and 15 */
static void TestRumble(Uint16 vendor, Uint16 product, const char *name)
{
    Uint64 start;

    fake_scenario = name;
    if (!StartPad(vendor, product, 0x7150)) {
        CHECK(false, "the pad did not start: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }
    Fake_UpdateDevice();
    if (!Fake_OpenRecord()) {
        CHECK(false, "the open failed: %s", SDL_GetError());
        Fake_FreeDevice();
        return;
    }

    start = fake_now;
    CHECK(Rumble(0x1000, 0x2000), "the rumble failed: %s", SDL_GetError());
    ExpectRumble("the first change", 1, start, 0x10, 0x20);
    fake_now = start + 10;
    CHECK(Rumble(0x8000, 0x0100), "the rumble failed: %s", SDL_GetError());
    fake_now = start + 20;
    CHECK(Rumble(0x3000, 0x4000), "the rumble failed: %s", SDL_GetError());
    fake_now = start + 49;
    Fake_UpdateDevice();
    ExpectRumble("two more within 50 ms", 1, start, 0x10, 0x20);
    fake_now = start + 50;
    Fake_UpdateDevice();
    ExpectRumble("50 ms after the first", 2, start + 50, 0x80, 0x40);
    fake_now = start + 99;
    Fake_UpdateDevice();
    ExpectRumble("99 ms after the first", 2, start + 50, 0x80, 0x40);
    fake_now = start + 100;
    Fake_UpdateDevice();
    ExpectRumble("100 ms after the first", 3, start + 100, 0x30, 0x40);
    fake_now = start + 200;
    Fake_UpdateDevice();
    ExpectRumble("with nothing left to send", 3, start + 100, 0x30, 0x40);

    /* A stop, 10 ms after a change and 5 ms after another that waits, and the
       close right after it. The close sends the stop, not the stronger change
       that waited. The write is still on its way when the driver looks. */
    start = fake_now;
    CHECK(Rumble(0xFFFF, 0xFFFF), "the rumble failed: %s", SDL_GetError());
    fake_now = start + 5;
    CHECK(Rumble(0x6000, 0x7000), "the rumble failed: %s", SDL_GetError());
    fake_now = start + 10;
    CHECK(Rumble(0, 0), "the rumble failed: %s", SDL_GetError());
    ExpectRumble("a stop within 50 ms", 4, start, 0xFF, 0xFF);
    SDL_SetAtomicInt(&fake_device.rumble_pending, 1);
    Fake_CloseRecord();
    ExpectRumble("the close", 5, start + 10, 0, 0);
    CHECK(fake_now == start + 40, "the close gave the stop %d ms, not 30", (int)(fake_now - start - 10));

    /* A close with nothing waiting sends nothing and does not wait */
    SDL_SetAtomicInt(&fake_device.rumble_pending, 0);
    if (Fake_OpenRecord()) {
        start = fake_now;
        CHECK(Rumble(0x5000, 0), "the rumble failed: %s", SDL_GetError());
        ExpectRumble("a change after the second open", 6, start, 0x50, 0);
        fake_now = start + 50;
        Fake_UpdateDevice();
        SDL_SetAtomicInt(&fake_device.rumble_pending, 1);
        Fake_CloseRecord();
        SDL_SetAtomicInt(&fake_device.rumble_pending, 0);
        ExpectRumble("the second close", 6, start, 0x50, 0);
        CHECK(fake_now == start + 50, "the second close waited %d ms", (int)(fake_now - start - 50));
    } else {
        CHECK(false, "the second open failed: %s", SDL_GetError());
    }
    CHECK(v1_other_writes == 0, "%d commands other than Get Info and rumble", v1_other_writes);
    CHECK(fake_unexpected == 0, "%d unexpected requests", fake_unexpected);
    Fake_FreeDevice();
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    if (!SDL_Init(0)) {
        printf("SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    TestV2();
    TestV1();
    TestVader3(1, 0x6409, false, "Vader 3 on a cable");
    TestVader3(0, 0x6409, true, "Vader 3 on the receiver");
    TestVader3(0, 0x6050, true, "Vader 3 on the receiver, firmware 0x6050");
    TestVader3(0, 0x6049, false, "Vader 3 on the receiver, firmware 0x6049");
    TestNameOnly();
    TestModels();
    TestDirewolf3Receiver();
    TestDecoyAtInit();
    TestLateIdentity(28, (Uint8)SDL_FLYDIGI_VADER3, "Flydigi Vader 3", SDL_GAMEPAD_NUM_BASE_FLYDIGI_BUTTONS + 2,
                     4096.0f, -72000.0f, -72000.0f, -1200.0f);
    TestLateIdentity(84, (Uint8)SDL_FLYDIGI_APEX4, "Flydigi Apex 4", SDL_GAMEPAD_NUM_BASE_FLYDIGI_BUTTONS,
                     800.0f, 12750.0f, 12750.0f, -3500.0f);
    TestLateUnknownID();
    TestLateSensorsOff();
    TestDecoyLate();
    TestRetryBackoff();
    TestInitStall();
    TestV2Sensors(USB_PRODUCT_FLYDIGI_V2_APEX, 128, 0, "Apex 5 wired");
    TestV2Sensors(USB_PRODUCT_FLYDIGI_V2_APEX, 128, 1, "Apex 5 wireless");
    TestV2Sensors(USB_PRODUCT_FLYDIGI_V2_APEX6, 149, 0, "Apex 6 wired");
    TestV2Sensors(USB_PRODUCT_FLYDIGI_V2_VADER, 130, 1, "Vader 5 Pro wireless");
    TestRumble(USB_VENDOR_FLYDIGI_V1, USB_PRODUCT_FLYDIGI_V1_GAMEPAD, "rumble on a V1 pad");
    TestRumble(USB_VENDOR_FLYDIGI_V2, USB_PRODUCT_FLYDIGI_V2_VADER, "rumble on a V2 pad");

    SDL_Quit();
    return Fake_Finish("testflydigifirmware");
}
