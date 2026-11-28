/*
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely.
*/

/* Runs SDL_BLEGATT_JoystickDriver, the Bluetooth LE GATT joystick driver of
   hifihedgehog/SDL#33 Part 12, inside a static SDL against a fake transport.
   No radio is used. The fake answers every transport call the driver makes,
   hands advertisements to the driver's listener and delivers values through
   the callbacks the driver subscribed. Each scenario starts SDL, reaches the
   device through SDL's joystick and gamepad API, and quits SDL.

   The driver in this file calls the fake, not SDL's transport. Every
   function of SDL_ble_gatt.h is renamed (testblegattfake.h) before the
   driver source is included, so the driver here calls Fake_BLEGATT_*, and
   so does the Switch 2 driver, which testblegattswitch2.c compiles the same
   way into the test. This object defines SDL_BLEGATT_JoystickDriver, and
   that one SDL_BLE_JoystickDriver. The linker takes every object on its
   command line and searches a library only for a symbol still undefined,
   so the driver table in SDL_joystick.c binds to these copies, and the
   library's copies of both drivers, and with them SDL_ble_gatt.c, are never
   linked. Were a library copy pulled in for some other symbol, its driver
   would collide with the test's and the link would fail with LNK2005, so a
   test that links runs the test's copies only. Before the link,
   test/ble-driver/CheckTransport.cmake reads both objects' symbols and
   fails the build when anything in them still calls an SDL_BLEGATT_
   function, a WinRT entry point or a function that resolves one at run
   time.

   Arguments: the gearvr-controller clone, whose tests_fixtures.json holds
   the Gear VR packets, then optionally the letters of the scenarios to run. */

#define SDL_MAIN_HANDLED
#include "SDL_internal.h"

/* Every transport function, renamed to the fake below */
#include "testblegattfake.h"

/* The Zwift keys' destruction, renamed to a fake that can hold a session
   thread between the end it gave the host and its last log line, and then
   calls SDL's (scenario B) */
#define SDL_ZwiftCrypto_Destroy Fake_ZwiftCrypto_Destroy

/* Always the tree's driver, by its path from this file */
#include "../src/joystick/windows/SDL_blegattjoystick.c"

#undef SDL_ZwiftCrypto_Destroy
extern void SDL_ZwiftCrypto_Destroy(SDL_ZwiftKeys *keys);

#include "core/windows/SDL_windows.h"
#include "joystick/SDL_joystick_c.h"
#include "joystick/SDL_sysjoystick.h"
#include "joystick/usb_ids.h"
#include "joystick/windows/SDL_ble_gatt.h"
#include "joystick/ble/SDL_ble_devices.h"
#include "joystick/ble/SDL_ble_pokeball_proto.h"
#include "joystick/ble/SDL_ble_daydream_proto.h"
#include "joystick/ble/SDL_ble_gearvr_proto.h"
#include "joystick/ble/SDL_ble_oculusgo_proto.h"
#include "joystick/ble/SDL_ble_ghlios_proto.h"
#include "joystick/ble/SDL_ble_zwift_proto.h"
#include "joystick/ble/SDL_ble_myo_proto.h"

/* The scripted Switch 2, in testblegattswitch2.c */
#include "testblegattswitch2.h"

#include <process.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#define DT_WAIT_MS           3000  /* Longest wait for anything the driver does */
#define DT_QUIET_MS          300   /* How long nothing must happen */
#define DT_QUIT_LIMIT_MS     5000  /* SDL_Quit in any scenario */
#define DT_CANCEL_LIMIT_MS   2000  /* SDL_Quit while an Open or a closing write blocks, whose own ceilings are 20 s and 3 s */
#define DT_SCENARIO_LIMIT_MS 45000 /* The watchdog ends a scenario that hangs */
#define DT_BATTERY           64    /* The Battery Level a read returns unless a scenario sets another */
#define DT_TICK_SLACK_MS     10    /* SDL_GetTicks counts whole milliseconds */

#define DT_HINT_BLE     "SDL_JOYSTICK_BLE"
#define DT_HINT_PAIRING "SDL_JOYSTICK_BLE_PAIRING"

#define DT_COUNT(array) ((int)SDL_arraysize(array))

/* Each family's hint, in the order of SDL_BLE_Families */
static const char *const dt_family_hints[SDL_BLE_FAMILY_COUNT] = {
    "SDL_JOYSTICK_BLE_POKEBALL",
    "SDL_JOYSTICK_BLE_DAYDREAM",
    "SDL_JOYSTICK_BLE_GEARVR",
    "SDL_JOYSTICK_BLE_OCULUSGO",
    "SDL_JOYSTICK_BLE_GHLIVE",
    "SDL_JOYSTICK_BLE_ZWIFT",
    "SDL_JOYSTICK_BLE_MYO"
};

/* Every other joystick driver off, so only the driver under test adds a
   joystick, whatever the environment holds */
static const char *const dt_other_drivers[][2] = {
    { "SDL_JOYSTICK_HIDAPI", "0" },
    { "SDL_JOYSTICK_DIRECTINPUT", "0" },
    { "SDL_XINPUT_ENABLED", "0" },
    { "SDL_JOYSTICK_GAMEINPUT", "0" },
    { "SDL_JOYSTICK_GAMEINPUT_RAW", "0" },
    { "SDL_JOYSTICK_BLE_SWITCH2", "0" },
    { "SDL_JOYSTICK_SERIAL", "" },
    { "SDL_JOYSTICK_SERIAL_AUTO", "0" },
    { "SDL_JOYSTICK_DJI_REMOTE_TCP_HOSTS", "" },
    { "SDL_JOYSTICK_RFCOMM", "0" },
    { "SDL_JOYSTICK_ICADE", "0" },
    { "SDL_JOYSTICK_WINMM", "0" },
    { "SDL_JOYSTICK_ASYNC", "0" },
    { "SDL_JOYSTICK_ROG_CHAKRAM", "0" },
    { SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1" }
};

/* Checks */

static int dt_checks;
static int dt_failures;
static const char *volatile dt_scenario = "-";

static bool DT_Check(bool condition, int line, const char *format, ...)
{
    va_list args;

    ++dt_checks;
    if (condition) {
        return true;
    }
    ++dt_failures;
    printf("FAIL (%s) line %d: ", dt_scenario, line);
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    printf("\n");
    return false;
}

#define DT_CHECK(condition, ...) DT_Check((condition) ? true : false, __LINE__, __VA_ARGS__)

static int DT_HexDigit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* Parses hex such as "5B EB FF" or "5bebff", skipping other characters.
   Returns the byte count. */
static size_t DT_Hex(const char *text, Uint8 *out, size_t max)
{
    size_t count = 0;
    int high = -1;

    for (; *text; ++text) {
        const int value = DT_HexDigit(*text);

        if (value < 0) {
            continue;
        }
        if (high < 0) {
            high = value;
            continue;
        }
        if (count < max) {
            out[count] = (Uint8)((high << 4) | value);
        }
        ++count;
        high = -1;
    }
    return count;
}

/* A UUID in the order it is written, as SDL_BLEUUID holds it */
static SDL_BLEUUID DT_UUID(const char *text)
{
    SDL_BLEUUID uuid;

    SDL_zero(uuid);
    (void)DT_Hex(text, uuid.bytes, sizeof(uuid.bytes));
    return uuid;
}

static void DT_HexText(const Uint8 *data, size_t length, char *out, size_t size)
{
    size_t i, used = 0;

    out[0] = '\0';
    for (i = 0; i < length && used + 4 < size; ++i) {
        used += (size_t)SDL_snprintf(&out[used], size - used, i ? " %02X" : "%02X", data[i]);
    }
}

/* The fake transport */

#define FAKE_MAX_LINKS        32
#define FAKE_MAX_CALLS        2048
#define FAKE_OPEN_CEILING_MS  20000 /* SDL_BLEGATT_Open's own ceiling */
#define FAKE_PAIR_CEILING_MS  20000 /* SDL_BLEGATT_Pair's own ceiling */
#define FAKE_WRITE_CEILING_MS 3000  /* SDL_BLEGATT_Write's own ceiling */
#define FAKE_CLOSE_CEILING_MS 15000 /* A hanging Close ends by itself after this, so no run of the test hangs */
#define FAKE_HOLD_CEILING_MS  15000 /* The same for a held write or subscription */

typedef enum FakeKind
{
    FAKE_INIT,
    FAKE_QUIT,
    FAKE_ADD_LISTENER,
    FAKE_REMOVE_LISTENER,
    FAKE_OPEN,
    FAKE_PAIR,
    FAKE_REMOVE_BOND,
    FAKE_DISCOVER,
    FAKE_SUBSCRIBE,
    FAKE_READ,
    FAKE_WRITE,
    FAKE_CLOSE,
    FAKE_CHECK_WATCHER,
    FAKE_UPDATE_LISTENER /* The listener added again with new filter branches */
} FakeKind;

static const char *const fake_kind_names[] = {
    "init", "quit", "add listener", "remove listener", "open", "pair", "remove bond",
    "discover", "subscribe", "read", "write", "close", "check watcher", "update listener"
};

typedef struct FakeCall
{
    int kind;           /* FakeKind */
    int link;           /* The link's index, -1 for none */
    Uint64 address;     /* Open */
    int characteristic; /* Subscribe, read and write, else -1 */
    int cccd;           /* Subscribe, else -1 */
    int status;         /* Subscribe: the SDL_BLEStatus returned */
    bool response;      /* Write */
    size_t length;      /* Write */
    Uint8 data[SDL_BLE_MAX_WRITE];
    bool result;        /* Open: a link came back. Otherwise the call succeeded. */
    Uint64 time_ns;     /* SDL_GetTicksNS when the call was recorded */
} FakeCall;

struct SDL_BLEGATTLink
{
    int index;
    Uint64 address;
    SDL_AtomicInt *lost;
    const SDL_BLEFamily *family;
    int closes;
    SDL_BLEGATT_ValueCallback callbacks[SDL_BLE_MAX_CHARS];
    void *userdata[SDL_BLE_MAX_CHARS];
};

typedef struct FakeConfig
{
    bool open_blocks;        /* Open waits until the driver cancels it */
    bool open_fails;         /* Open fails at once, as when Windows cannot open the device */
    bool bonded;             /* Open reports a Windows bond */
    int subscribe_fail;      /* The characteristic whose next subscriptions fail, -1 for none */
    int subscribe_failures;  /* How many of them fail */
    SDL_BLEStatus subscribe_status;
    Uint8 subscribe_error;   /* The ATT error of a ProtocolError status */
    Uint8 battery;           /* The Battery Level a read returns */
    bool write_blocks;       /* A write, as to a dying link, fails at its flag or its ceiling */
    int write_delay_ms;      /* A write takes this long, then succeeds unless its flag ended it */
    bool close_blocks;       /* Close hangs until the scenario releases it */
    bool pair_blocks;        /* Pair runs until the driver cancels it */
    bool write_holds;        /* A write is held until the scenario releases it, whatever its flag says */
    bool subscribe_holds;    /* The same for a subscription */
    bool pair_then_lose;     /* Pair succeeds, and sets the lost flag before it returns */
} FakeConfig;

typedef struct FakeTransport
{
    SDL_Mutex *mutex;
    FakeConfig config;
    int inits;
    int quits;
    SDL_ThreadID init_thread;  /* Where the last Init ran */
    SDL_ThreadID quit_thread;  /* Where the last Quit ran */
    int thread_inits;          /* Executors that joined the MTA */
    int thread_quits;          /* Executors that left it */
    int listeners_added;
    int listeners_removed;
    SDL_BLEGATT_Listener listener;
    void *listener_userdata;
    /* The filter branches the listener brought last (hifihedgehog/SDL#55) */
    int nbranches;
    SDL_BLEFilterBranch branches[SDL_BLE_MAX_FILTER_BRANCHES];
    int bad_branches; /* A count outside 0 to SDL_BLE_MAX_FILTER_BRANCHES, or NULL branches */
    bool watcher_aborted;         /* The next check finds the watcher stopped */
    int watcher_restarts;
    int checks_without_listener;  /* A watcher check with no listener added */
    int opens_entered;
    int opens_left;
    int pairs_entered;
    int nlinks;
    SDL_BLEGATTLink *links[FAKE_MAX_LINKS];
    int ncalls;
    FakeCall calls[FAKE_MAX_CALLS];
    int bad_calls;        /* Calls on a link the fake never opened or already closed */
    int null_closes;      /* Close with no link */
    int early_quits;      /* SDL_BLEGATT_Quit while a link was open or an Open ran */
    bool quit_returned;   /* SDL_Quit has returned, and the driver must stay silent */
    int calls_after_quit;
    int closes_hanging;   /* Close calls that hang now */
    SDL_AtomicInt close_release; /* Ends every hanging Close */
    int calls_held;       /* Writes and subscriptions held now */
    SDL_AtomicInt hold_release; /* Ends every hold */
    SDL_AtomicInt hold_destroy;    /* Fake_ZwiftCrypto_Destroy waits while set */
    SDL_AtomicInt destroys_entered;
    SDL_AtomicInt destroys_left;
} FakeTransport;

static FakeTransport fake;

/* Characteristic properties as the devices report them, from the transport
   rows of the part's device sections. Discover finds a characteristic only
   when its UUID is listed here. */
static const struct
{
    const char *uuid;
    Uint8 properties;
} fake_characteristic_table[] = {
    /* Poke Ball Plus input */
    { "6675e16c-f36d-4567-bb55-6b51e27a23e6", SDL_BLE_PROPERTY_NOTIFY },
    /* Battery Level */
    { "00002a19-0000-1000-8000-00805f9b34fb", SDL_BLE_PROPERTY_READ | SDL_BLE_PROPERTY_NOTIFY },
    /* Daydream pose */
    { "00000001-1000-1000-8000-00805f9b34fb", SDL_BLE_PROPERTY_NOTIFY },
    /* Gear VR data and command */
    { "c8c51726-81bc-483b-a052-f7a14ea3d281", SDL_BLE_PROPERTY_READ | SDL_BLE_PROPERTY_NOTIFY },
    { "c8c51726-81bc-483b-a052-f7a14ea3d282", SDL_BLE_PROPERTY_READ | SDL_BLE_PROPERTY_WRITE },
    /* Oculus Go 8126FACE and 8126BEEF */
    { "8126face-3692-ae93-e711-270f223c83b3", SDL_BLE_PROPERTY_NOTIFY },
    { "8126beef-3692-ae93-e711-270f223c83b3", SDL_BLE_PROPERTY_NOTIFY },
    /* Guitar Hero Live iOS input */
    { "533e1524-3abe-f33f-cd00-594e8b0a8ea3", SDL_BLE_PROPERTY_NOTIFY },
    /* Zwift ASYNC, SYNC_TX and SYNC_RX */
    { "00000002-19ca-4651-86e5-fa29dcdd09d1", SDL_BLE_PROPERTY_NOTIFY },
    { "00000004-19ca-4651-86e5-fa29dcdd09d1", SDL_BLE_PROPERTY_INDICATE | SDL_BLE_PROPERTY_READ },
    { "00000003-19ca-4651-86e5-fa29dcdd09d1", SDL_BLE_PROPERTY_WRITE | SDL_BLE_PROPERTY_WRITE_WITHOUT_RESPONSE },
    /* Myo IMU data, classifier event, motion event and command */
    { "d5060402-a904-deb9-4748-2c7f4a124842", SDL_BLE_PROPERTY_NOTIFY },
    { "d5060103-a904-deb9-4748-2c7f4a124842", SDL_BLE_PROPERTY_INDICATE },
    { "d5060502-a904-deb9-4748-2c7f4a124842", SDL_BLE_PROPERTY_INDICATE },
    { "d5060401-a904-deb9-4748-2c7f4a124842", SDL_BLE_PROPERTY_WRITE },
};

static SDL_BLEUUID fake_characteristic_uuids[SDL_arraysize(fake_characteristic_table)];
static SDL_BLEUUID fake_battery_uuid;

static void Fake_Setup(void)
{
    size_t i;

    for (i = 0; i < SDL_arraysize(fake_characteristic_table); ++i) {
        fake_characteristic_uuids[i] = DT_UUID(fake_characteristic_table[i].uuid);
    }
    fake_battery_uuid = DT_UUID("00002a19-0000-1000-8000-00805f9b34fb");
    fake.mutex = SDL_CreateMutex();
}

/* Frees the links and clears every record. SDL is not running. */
static void Fake_Reset(void)
{
    SDL_Mutex *mutex = fake.mutex;
    int i;

    SDL_LockMutex(mutex);
    for (i = 0; i < fake.nlinks; ++i) {
        SDL_free(fake.links[i]);
    }
    SDL_zero(fake);
    fake.mutex = mutex;
    fake.config.subscribe_fail = -1;
    fake.config.battery = DT_BATTERY;
    SDL_UnlockMutex(mutex);
    SW2_ResetHelperCalls();
}

static Uint8 Fake_Properties(const SDL_BLEUUID *uuid)
{
    size_t i;

    for (i = 0; i < SDL_arraysize(fake_characteristic_table); ++i) {
        if (SDL_memcmp(fake_characteristic_uuids[i].bytes, uuid->bytes, sizeof(uuid->bytes)) == 0) {
            return fake_characteristic_table[i].properties;
        }
    }
    return 0;
}

/* The caller holds the mutex from here to Fake_Record */
static int Fake_Index(const SDL_BLEGATTLink *link)
{
    int i;

    for (i = 0; link && i < fake.nlinks; ++i) {
        if (fake.links[i] == link) {
            return i;
        }
    }
    return -1;
}

/* True when the fake opened the link and has not closed it. Counts a call
   on any other link as bad. */
static bool Fake_Live(const SDL_BLEGATTLink *link)
{
    const int index = Fake_Index(link);

    if (index < 0 || fake.links[index]->closes != 0) {
        ++fake.bad_calls;
        return false;
    }
    return true;
}

static bool Fake_Canceled(SDL_AtomicInt *cancel)
{
    return cancel && SDL_GetAtomicInt(cancel) != 0;
}

/* Holds a write or a subscription, as a GATT call whose answer has not come
   back, until the scenario releases it. The call's flag does not end the
   hold, so the answer can come after the session has ended. */
static void Fake_Hold(void)
{
    const ULONGLONG start = GetTickCount64();

    SDL_LockMutex(fake.mutex);
    ++fake.calls_held;
    SDL_UnlockMutex(fake.mutex);
    while (!SDL_GetAtomicInt(&fake.hold_release) && GetTickCount64() - start < FAKE_HOLD_CEILING_MS) {
        SDL_Delay(1);
    }
    SDL_LockMutex(fake.mutex);
    --fake.calls_held;
    SDL_UnlockMutex(fake.mutex);
}

static void Fake_Call(FakeCall *call, int kind, int link)
{
    SDL_zerop(call);
    call->kind = kind;
    call->link = link;
    call->characteristic = -1;
    call->cccd = -1;
}

static void Fake_Record(const FakeCall *call)
{
    if (fake.quit_returned) {
        ++fake.calls_after_quit;
    }
    if (fake.ncalls < FAKE_MAX_CALLS) {
        fake.calls[fake.ncalls] = *call;
        fake.calls[fake.ncalls].time_ns = SDL_GetTicksNS();
        ++fake.ncalls;
    }
}

bool Fake_BLEGATT_Init(void)
{
    FakeCall call;

    SDL_LockMutex(fake.mutex);
    ++fake.inits;
    fake.init_thread = SDL_GetCurrentThreadID();
    Fake_Call(&call, FAKE_INIT, -1);
    call.result = true;
    Fake_Record(&call);
    SDL_UnlockMutex(fake.mutex);
    return true;
}

void Fake_BLEGATT_Quit(void)
{
    FakeCall call;
    int i;

    SDL_LockMutex(fake.mutex);
    ++fake.quits;
    fake.quit_thread = SDL_GetCurrentThreadID();
    /* The transport's runtime must outlive every link and every Open, so
       the driver quits it only after its threads have ended */
    for (i = 0; i < fake.nlinks; ++i) {
        if (fake.links[i]->closes == 0) {
            ++fake.early_quits;
        }
    }
    if (fake.opens_entered != fake.opens_left) {
        ++fake.early_quits;
    }
    Fake_Call(&call, FAKE_QUIT, -1);
    call.result = true;
    Fake_Record(&call);
    SDL_UnlockMutex(fake.mutex);
}

/* An executor joins and leaves the MTA through these. They are not recorded
   as calls, since no link is involved. */
bool Fake_BLEGATT_InitThread(void)
{
    SDL_LockMutex(fake.mutex);
    ++fake.thread_inits;
    SDL_UnlockMutex(fake.mutex);
    return true;
}

void Fake_BLEGATT_QuitThread(void)
{
    SDL_LockMutex(fake.mutex);
    ++fake.thread_quits;
    SDL_UnlockMutex(fake.mutex);
}

/* Starts a new watcher in place of one a scenario marked as stopped */
bool Fake_BLEGATT_CheckWatcher(void)
{
    FakeCall call;

    SDL_LockMutex(fake.mutex);
    if (!fake.listener) {
        ++fake.checks_without_listener;
    }
    Fake_Call(&call, FAKE_CHECK_WATCHER, -1);
    call.result = fake.watcher_aborted;
    if (fake.watcher_aborted) {
        fake.watcher_aborted = false;
        ++fake.watcher_restarts;
    }
    Fake_Record(&call);
    SDL_UnlockMutex(fake.mutex);
    return call.result;
}

/* The listener added again with the same userdata takes its new branches,
   as the transport keeps its place (SDL_ble_gatt.h) */
bool Fake_BLEGATT_AddListener(SDL_BLEGATT_Listener listener, void *userdata, const SDL_BLEFilterBranch *branches,
                              int nbranches)
{
    FakeCall call;
    bool update;

    SDL_LockMutex(fake.mutex);
    update = (fake.listener && fake.listener == listener && fake.listener_userdata == userdata);
    if (!update) {
        ++fake.listeners_added;
        if (fake.listener) {
            ++fake.bad_calls; /* A second listener while one is in place */
        }
    }
    fake.listener = listener;
    fake.listener_userdata = userdata;
    if (nbranches < 0 || nbranches > SDL_BLE_MAX_FILTER_BRANCHES || (nbranches > 0 && !branches)) {
        ++fake.bad_branches;
        fake.nbranches = 0;
    } else {
        fake.nbranches = nbranches;
        if (nbranches > 0) {
            SDL_memcpy(fake.branches, branches, sizeof(branches[0]) * (size_t)nbranches);
        }
    }
    Fake_Call(&call, update ? FAKE_UPDATE_LISTENER : FAKE_ADD_LISTENER, -1);
    call.result = true;
    Fake_Record(&call);
    SDL_UnlockMutex(fake.mutex);
    return true;
}

void Fake_BLEGATT_RemoveListener(SDL_BLEGATT_Listener listener, void *userdata)
{
    FakeCall call;

    SDL_LockMutex(fake.mutex);
    ++fake.listeners_removed;
    Fake_Call(&call, FAKE_REMOVE_LISTENER, -1);
    call.result = (fake.listener == listener && fake.listener_userdata == userdata);
    if (call.result) {
        fake.listener = NULL;
        fake.listener_userdata = NULL;
    } else {
        ++fake.bad_calls;
    }
    Fake_Record(&call);
    SDL_UnlockMutex(fake.mutex);
}

/* The fake keeps lost only in a link it returns, so *retained is whether
   one came back */
SDL_BLEGATTLink *Fake_BLEGATT_Open(Uint64 address, SDL_AtomicInt *lost, SDL_AtomicInt *cancel, bool *bonded,
                                   bool *retained)
{
    SDL_BLEGATTLink *link = NULL;
    FakeConfig config;
    FakeCall call;

    SDL_LockMutex(fake.mutex);
    ++fake.opens_entered;
    config = fake.config;
    SDL_UnlockMutex(fake.mutex);

    if (config.open_blocks) {
        /* A connect that never completes, as with a device out of range,
           until the driver cancels it or the ceiling passes */
        const Uint64 start = SDL_GetTicks();

        while (!Fake_Canceled(cancel) && SDL_GetTicks() - start < FAKE_OPEN_CEILING_MS) {
            SDL_Delay(1);
        }
    } else if (!config.open_fails && !Fake_Canceled(cancel)) {
        link = (SDL_BLEGATTLink *)SDL_calloc(1, sizeof(*link));
    }

    SDL_LockMutex(fake.mutex);
    if (link) {
        if (fake.nlinks < FAKE_MAX_LINKS) {
            link->index = fake.nlinks;
            link->address = address;
            link->lost = lost;
            fake.links[fake.nlinks++] = link;
        } else {
            SDL_free(link);
            link = NULL;
        }
    }
    Fake_Call(&call, FAKE_OPEN, link ? link->index : -1);
    call.address = address;
    call.result = (link != NULL);
    Fake_Record(&call);
    ++fake.opens_left;
    SDL_UnlockMutex(fake.mutex);

    if (bonded) {
        *bonded = link ? config.bonded : false;
    }
    if (retained) {
        *retained = (link != NULL);
    }
    return link;
}

bool Fake_BLEGATT_Pair(SDL_BLEGATTLink *link, SDL_AtomicInt *cancel)
{
    FakeConfig config;
    FakeCall call;

    SDL_LockMutex(fake.mutex);
    ++fake.pairs_entered;
    config = fake.config;
    SDL_UnlockMutex(fake.mutex);
    if (config.pair_blocks) {
        /* A pairing that runs, as one waiting on the user can, until the
           driver cancels it or the transport's ceiling passes */
        const Uint64 start = SDL_GetTicks();

        while (!Fake_Canceled(cancel) && SDL_GetTicks() - start < FAKE_PAIR_CEILING_MS) {
            SDL_Delay(1);
        }
    }

    SDL_LockMutex(fake.mutex);
    Fake_Call(&call, FAKE_PAIR, Fake_Index(link));
    call.result = Fake_Live(link) && !Fake_Canceled(cancel);
    Fake_Record(&call);
    if (call.result && config.pair_then_lose && link->lost) {
        /* The link drops as the pairing completes */
        SDL_SetAtomicInt(link->lost, 1);
    }
    SDL_UnlockMutex(fake.mutex);
    return call.result;
}

bool Fake_BLEGATT_RemoveBond(SDL_BLEGATTLink *link, SDL_AtomicInt *cancel)
{
    FakeCall call;

    SDL_LockMutex(fake.mutex);
    Fake_Call(&call, FAKE_REMOVE_BOND, Fake_Index(link));
    call.result = Fake_Live(link) && !Fake_Canceled(cancel);
    Fake_Record(&call);
    SDL_UnlockMutex(fake.mutex);
    return call.result;
}

bool Fake_BLEGATT_Discover(SDL_BLEGATTLink *link, const SDL_BLEFamily *family, bool *found, Uint8 *properties,
                           SDL_AtomicInt *cancel)
{
    FakeCall call;
    int i;

    SDL_LockMutex(fake.mutex);
    Fake_Call(&call, FAKE_DISCOVER, Fake_Index(link));
    call.result = Fake_Live(link) && family && found && properties && !Fake_Canceled(cancel);
    if (call.result) {
        link->family = family;
        for (i = 0; i < family->ncharacteristics && i < SDL_BLE_MAX_CHARS; ++i) {
            properties[i] = Fake_Properties(&family->characteristics[i].uuid);
            found[i] = (properties[i] != 0);
        }
    }
    Fake_Record(&call);
    SDL_UnlockMutex(fake.mutex);
    return call.result;
}

SDL_BLEStatus Fake_BLEGATT_Subscribe(SDL_BLEGATTLink *link, int characteristic, Uint8 cccd, Uint8 *protocol_error,
                                     SDL_BLEGATT_ValueCallback callback, void *userdata, SDL_AtomicInt *cancel)
{
    SDL_BLEStatus status = SDL_BLE_STATUS_SUCCESS;
    FakeCall call;
    bool hold;

    SDL_LockMutex(fake.mutex);
    hold = fake.config.subscribe_holds;
    SDL_UnlockMutex(fake.mutex);
    if (hold) {
        Fake_Hold();
    }

    SDL_LockMutex(fake.mutex);
    Fake_Call(&call, FAKE_SUBSCRIBE, Fake_Index(link));
    call.characteristic = characteristic;
    call.cccd = cccd;
    if (!Fake_Live(link) || characteristic < 0 || characteristic >= SDL_BLE_MAX_CHARS || !callback) {
        status = SDL_BLE_STATUS_FAILED;
    } else if (Fake_Canceled(cancel)) {
        status = SDL_BLE_STATUS_FAILED;
    } else {
        /* The callback is registered before the descriptor write, so it
           stays in place when the write fails */
        link->callbacks[characteristic] = callback;
        link->userdata[characteristic] = userdata;
        if (characteristic == fake.config.subscribe_fail && fake.config.subscribe_failures > 0) {
            --fake.config.subscribe_failures;
            status = fake.config.subscribe_status;
            if (protocol_error && status == SDL_BLE_STATUS_PROTOCOL_ERROR) {
                *protocol_error = fake.config.subscribe_error;
            }
        }
    }
    call.status = status;
    call.result = (status == SDL_BLE_STATUS_SUCCESS);
    Fake_Record(&call);
    SDL_UnlockMutex(fake.mutex);
    return status;
}

bool Fake_BLEGATT_Read(SDL_BLEGATTLink *link, int characteristic, Uint8 *data, size_t *length, SDL_AtomicInt *cancel)
{
    FakeCall call;

    SDL_LockMutex(fake.mutex);
    Fake_Call(&call, FAKE_READ, Fake_Index(link));
    call.characteristic = characteristic;
    call.result = Fake_Live(link) && link->family && characteristic >= 0 &&
                  characteristic < link->family->ncharacteristics &&
                  SDL_memcmp(link->family->characteristics[characteristic].uuid.bytes, fake_battery_uuid.bytes,
                             sizeof(fake_battery_uuid.bytes)) == 0 &&
                  data && length && *length >= 1 && !Fake_Canceled(cancel);
    if (call.result) {
        data[0] = fake.config.battery;
        *length = 1;
    }
    Fake_Record(&call);
    SDL_UnlockMutex(fake.mutex);
    return call.result;
}

bool Fake_BLEGATT_Write(SDL_BLEGATTLink *link, int characteristic, const Uint8 *data, size_t length, bool response,
                        SDL_AtomicInt *cancel)
{
    FakeConfig config;
    FakeCall call;
    bool completed = true;

    SDL_LockMutex(fake.mutex);
    config = fake.config;
    SDL_UnlockMutex(fake.mutex);
    if (config.write_holds) {
        Fake_Hold();
    }
    if (config.write_blocks || config.write_delay_ms > 0) {
        /* A write to a dying link runs until its flag ends it or the
           transport's ceiling passes, and then fails. A slow write
           completes after its delay unless its flag ends it first. */
        const Uint64 start = SDL_GetTicks();
        const Uint64 limit = config.write_blocks ? FAKE_WRITE_CEILING_MS : (Uint64)config.write_delay_ms;

        while (!Fake_Canceled(cancel) && SDL_GetTicks() - start < limit) {
            SDL_Delay(1);
        }
        completed = !config.write_blocks;
    }

    SDL_LockMutex(fake.mutex);
    Fake_Call(&call, FAKE_WRITE, Fake_Index(link));
    call.characteristic = characteristic;
    call.response = response;
    call.length = length;
    if (data && length) {
        SDL_memcpy(call.data, data, SDL_min(length, sizeof(call.data)));
    }
    call.result = Fake_Live(link) && completed && (data || length == 0) && !Fake_Canceled(cancel);
    Fake_Record(&call);
    SDL_UnlockMutex(fake.mutex);
    return call.result;
}

void Fake_BLEGATT_Close(SDL_BLEGATTLink *link)
{
    FakeCall call;
    bool hang;
    int index;

    SDL_LockMutex(fake.mutex);
    index = Fake_Index(link);
    Fake_Call(&call, FAKE_CLOSE, index);
    if (!link) {
        ++fake.null_closes;
    } else if (index < 0) {
        ++fake.bad_calls;
    } else {
        ++fake.links[index]->closes;
    }
    call.result = (index >= 0);
    Fake_Record(&call);
    hang = fake.config.close_blocks && index >= 0;
    if (hang) {
        ++fake.closes_hanging;
    }
    SDL_UnlockMutex(fake.mutex);

    if (hang) {
        /* A Close that hangs, as GattDeviceService.Close sometimes does
           (bleak backends/winrt/client.py:488-491), until the scenario
           releases it. The hang outlasts SDL_Quit, which starts SDL's ticks
           over, so its ceiling runs on GetTickCount64. */
        const ULONGLONG start = GetTickCount64();

        while (!SDL_GetAtomicInt(&fake.close_release) && GetTickCount64() - start < FAKE_CLOSE_CEILING_MS) {
            SDL_Delay(1);
        }
        SDL_LockMutex(fake.mutex);
        --fake.closes_hanging;
        SDL_UnlockMutex(fake.mutex);
    }
}

/* The Switch 2 driver's own helpers answer for the scripted Switch 2 of
   testblegattswitch2.c, which counts them and answers only the device a
   scenario arms (testblegattswitch2.h). */

/* The Zwift keys of a session thread that ends. While hold_destroy is set,
   this waits, as a slow destruction would, until the scenario clears it or
   DT_DESTROY_CEILING_MS pass. The ceiling runs on GetTickCount64, since the
   wait can outlast SDL_Quit, which starts SDL's ticks over. */
#define DT_DESTROY_CEILING_MS (BLEGATT_QUIT_WAIT_MS + 1000)

void Fake_ZwiftCrypto_Destroy(SDL_ZwiftKeys *keys)
{
    const ULONGLONG start = GetTickCount64();

    SDL_AddAtomicInt(&fake.destroys_entered, 1);
    while (SDL_GetAtomicInt(&fake.hold_destroy) && GetTickCount64() - start < DT_DESTROY_CEILING_MS) {
        Sleep(1);
    }
    SDL_ZwiftCrypto_Destroy(keys);
    SDL_AddAtomicInt(&fake.destroys_left, 1);
}

/* What the test reads from the fake */

static int DT_Count(int kind, int link)
{
    int i, count = 0;

    SDL_LockMutex(fake.mutex);
    for (i = 0; i < fake.ncalls; ++i) {
        if (fake.calls[i].kind == kind && (link < 0 || fake.calls[i].link == link)) {
            ++count;
        }
    }
    SDL_UnlockMutex(fake.mutex);
    return count;
}

/* The position in the record of the nth call of that kind on the link, or -1 */
static int DT_Position(int kind, int link, int nth, FakeCall *out)
{
    int i, position = -1;

    SDL_LockMutex(fake.mutex);
    for (i = 0; i < fake.ncalls; ++i) {
        if (fake.calls[i].kind == kind && (link < 0 || fake.calls[i].link == link) && nth-- == 0) {
            position = i;
            if (out) {
                *out = fake.calls[i];
            }
            break;
        }
    }
    SDL_UnlockMutex(fake.mutex);
    return position;
}

/* The newest link to the address, or -1 */
static int DT_Link(Uint64 address)
{
    int i, index = -1;

    SDL_LockMutex(fake.mutex);
    for (i = 0; i < fake.nlinks; ++i) {
        if (fake.links[i]->address == address) {
            index = i;
        }
    }
    SDL_UnlockMutex(fake.mutex);
    return index;
}

/* Whether two filter branches ask for the same packets, field by field */
static bool DT_SameBranch(const SDL_BLEFilterBranch *a, const SDL_BLEFilterBranch *b)
{
    if (a->kind != b->kind) {
        return false;
    }
    if (a->kind == SDL_BLE_FILTER_SERVICE) {
        return SDL_memcmp(a->service.bytes, b->service.bytes, sizeof(a->service.bytes)) == 0;
    }
    return a->ad_type == b->ad_type && a->offset == b->offset && a->length == b->length &&
           a->length <= SDL_BLE_FILTER_PATTERN_MAX && SDL_memcmp(a->bytes, b->bytes, a->length) == 0;
}

/* Whether the listener's last branches are the builder's for these families
   (hifihedgehog/SDL#55). *count gets how many the listener brought. */
static bool DT_BranchesAre(const bool *enabled, int *count)
{
    SDL_BLEFilterBranch expected[SDL_BLE_MAX_FILTER_BRANCHES];
    const int nexpected = SDL_BLE_BuildFilterBranches(SDL_BLE_Families, SDL_BLE_FAMILY_COUNT, enabled, expected,
                                                      SDL_BLE_MAX_FILTER_BRANCHES);
    bool same;
    int i;

    SDL_LockMutex(fake.mutex);
    *count = fake.nbranches;
    same = (nexpected > 0 && fake.nbranches == nexpected);
    for (i = 0; same && i < nexpected; ++i) {
        same = DT_SameBranch(&fake.branches[i], &expected[i]);
    }
    SDL_UnlockMutex(fake.mutex);
    return same;
}

static bool DT_ListenerPresent(void)
{
    bool present;

    SDL_LockMutex(fake.mutex);
    present = (fake.listener != NULL);
    SDL_UnlockMutex(fake.mutex);
    return present;
}

static void DT_SetConfig(const FakeConfig *config)
{
    SDL_LockMutex(fake.mutex);
    fake.config = *config;
    SDL_UnlockMutex(fake.mutex);
}

static void DT_GetConfig(FakeConfig *config)
{
    SDL_LockMutex(fake.mutex);
    *config = fake.config;
    SDL_UnlockMutex(fake.mutex);
}

/* One expected call on a link. characteristic and cccd of -1 match any. */
typedef struct DT_Step
{
    int kind;
    int characteristic;
    int cccd;
} DT_Step;

#define DT_OPEN      { FAKE_OPEN, -1, -1 }
#define DT_PAIR      { FAKE_PAIR, -1, -1 }
#define DT_DISCOVER  { FAKE_DISCOVER, -1, -1 }
#define DT_SUB(c, v) { FAKE_SUBSCRIBE, (c), (v) }
#define DT_READ(c)   { FAKE_READ, (c), -1 }
#define DT_WRITE(c)  { FAKE_WRITE, (c), -1 }
#define DT_CLOSE     { FAKE_CLOSE, -1, -1 }

static void DT_DescribeCall(const FakeCall *call, char *out, size_t size)
{
    static const char *const cccd_names[] = { "none", "notify", "indicate" };
    char hex[3 * SDL_BLE_MAX_WRITE + 1];

    switch (call->kind) {
    case FAKE_SUBSCRIBE:
        (void)SDL_snprintf(out, size, "subscribe %d %s%s", call->characteristic,
                           (call->cccd >= 0 && call->cccd <= 2) ? cccd_names[call->cccd] : "?",
                           call->result ? "" : " (failed)");
        break;
    case FAKE_READ:
        (void)SDL_snprintf(out, size, "read %d", call->characteristic);
        break;
    case FAKE_WRITE:
        DT_HexText(call->data, SDL_min(call->length, sizeof(call->data)), hex, sizeof(hex));
        (void)SDL_snprintf(out, size, "write %d [%s]%s", call->characteristic, hex, call->response ? " with response" : "");
        break;
    default:
        (void)SDL_snprintf(out, size, "%s", fake_kind_names[call->kind]);
        break;
    }
}

/* Checks the calls on the link against steps. With exact, the link has no
   other call. */
static bool DT_CheckSteps(int line, int link, const DT_Step *steps, int nsteps, bool exact)
{
    char actual[1024], text[160];
    bool ok = true;
    int i, n = 0;

    actual[0] = '\0';
    SDL_LockMutex(fake.mutex);
    for (i = 0; i < fake.ncalls; ++i) {
        const FakeCall *call = &fake.calls[i];

        if (call->link != link) {
            continue;
        }
        if (n < nsteps) {
            const DT_Step *step = &steps[n];

            if (call->kind != step->kind || (step->characteristic >= 0 && call->characteristic != step->characteristic) ||
                (step->cccd >= 0 && call->cccd != step->cccd)) {
                ok = false;
            }
        } else if (exact) {
            ok = false;
        }
        ++n;
        DT_DescribeCall(call, text, sizeof(text));
        if (SDL_strlen(actual) + SDL_strlen(text) + 3 < sizeof(actual)) {
            if (actual[0]) {
                SDL_strlcat(actual, ", ", sizeof(actual));
            }
            SDL_strlcat(actual, text, sizeof(actual));
        }
    }
    SDL_UnlockMutex(fake.mutex);
    if (n < nsteps) {
        ok = false;
    }
    return DT_Check(ok, line, "link %d made the calls: %s", link, actual[0] ? actual : "none");
}

/* The nth write on the link went to that characteristic with these bytes and
   that response flag, and the fake delivered it */
static bool DT_CheckWrite(int line, int link, int nth, int characteristic, const Uint8 *data, size_t length, bool response)
{
    char want[3 * SDL_BLE_MAX_WRITE + 1], got[3 * SDL_BLE_MAX_WRITE + 1];
    FakeCall call;

    if (DT_Position(FAKE_WRITE, link, nth, &call) < 0) {
        return DT_Check(false, line, "write %d on link %d never came", nth, link);
    }
    DT_HexText(data, length, want, sizeof(want));
    DT_HexText(call.data, SDL_min(call.length, sizeof(call.data)), got, sizeof(got));
    return DT_Check(call.characteristic == characteristic && call.length == length &&
                        SDL_memcmp(call.data, data, length) == 0 && call.response == response && call.result,
                    line, "write %d on link %d: characteristic %d [%s] response %d delivered %d, expected characteristic %d [%s] response %d",
                    nth, link, call.characteristic, got, call.response ? 1 : 0, call.result ? 1 : 0, characteristic, want,
                    response ? 1 : 0);
}

/* Advertisements and values */

typedef struct DT_AdCall
{
    SDL_BLEGATT_Listener listener;
    void *userdata;
    SDL_BLEAdvertisement ad;
} DT_AdCall;

static int SDLCALL DT_AdThread(void *data)
{
    DT_AdCall *call = (DT_AdCall *)data;

    call->listener(&call->ad, call->userdata);
    return 0;
}

/* Hands an advertisement to the driver's listener on a thread of its own, as
   the watcher does from the thread pool. False without a listener. */
static bool DT_Advertise(const SDL_BLEAdvertisement *ad)
{
    SDL_Thread *thread;
    DT_AdCall call;

    SDL_LockMutex(fake.mutex);
    call.listener = fake.listener;
    call.userdata = fake.listener_userdata;
    SDL_UnlockMutex(fake.mutex);
    if (!call.listener) {
        return false;
    }
    call.ad = *ad;
    thread = SDL_CreateThread(DT_AdThread, "FakeBLEWatcher", &call);
    if (!thread) {
        return false;
    }
    SDL_WaitThread(thread, NULL);
    return true;
}

static void DT_Ad(SDL_BLEAdvertisement *ad, Uint64 address, SDL_BLEAdvertisementKind kind, const char *name)
{
    SDL_zerop(ad);
    ad->address = address;
    ad->kind = (Uint8)kind;
    if (name) {
        ad->has_name = true;
        SDL_strlcpy(ad->name, name, sizeof(ad->name));
    }
}

static void DT_AdService(SDL_BLEAdvertisement *ad, const char *uuid)
{
    if (ad->nservices < SDL_BLE_AD_SERVICES) {
        ad->services[ad->nservices++] = DT_UUID(uuid);
    }
}

static void DT_AdManufacturer(SDL_BLEAdvertisement *ad, Uint16 company, const Uint8 *data, Uint8 length)
{
    SDL_BLEManufacturerData *entry;

    if (ad->nmanufacturer >= SDL_BLE_AD_MANUFACTURER || length > SDL_BLE_AD_MANUFACTURER_DATA) {
        return;
    }
    entry = &ad->manufacturer[ad->nmanufacturer++];
    entry->company = company;
    entry->length = length;
    SDL_memcpy(entry->data, data, length);
}

/* A value on a characteristic, as the transport delivers one: through the
   callback the driver subscribed, as an exact-size heap copy so
   AddressSanitizer sees a read past it. The copy comes from the C runtime,
   since SDL_malloc allocates 1 byte for 0 (SDL_malloc.c:6566-6568).
   MSVC's malloc(0) returns a block,
   so an empty value arrives as a zero-byte block, and a read of its first
   byte is past the end. False when the link is closed or the characteristic
   has no callback. */
static bool DT_Push(int link, int characteristic, const Uint8 *data, size_t length)
{
    SDL_BLEGATT_ValueCallback callback = NULL;
    void *userdata = NULL;
    Uint8 *copy;

    SDL_LockMutex(fake.mutex);
    if (link >= 0 && link < fake.nlinks && fake.links[link]->closes == 0 && characteristic >= 0 &&
        characteristic < SDL_BLE_MAX_CHARS) {
        callback = fake.links[link]->callbacks[characteristic];
        userdata = fake.links[link]->userdata[characteristic];
    }
    SDL_UnlockMutex(fake.mutex);
    if (!callback) {
        return false;
    }
    copy = (Uint8 *)malloc(length);
    if (!copy) {
        return false;
    }
    if (length) {
        SDL_memcpy(copy, data, length);
    }
    callback(userdata, characteristic, copy, length);
    free(copy);
    return true;
}

/* The writes and subscriptions the fake holds now */
static int DT_Held(void)
{
    int held;

    SDL_LockMutex(fake.mutex);
    held = fake.calls_held;
    SDL_UnlockMutex(fake.mutex);
    return held;
}

/* Sets the atomic Open received, as ConnectionStatusChanged does */
static bool DT_LoseLink(int link)
{
    bool lost = false;

    SDL_LockMutex(fake.mutex);
    if (link >= 0 && link < fake.nlinks && fake.links[link]->closes == 0 && fake.links[link]->lost) {
        SDL_SetAtomicInt(fake.links[link]->lost, 1);
        lost = true;
    }
    SDL_UnlockMutex(fake.mutex);
    return lost;
}

/* SDL */

static bool DT_Expired(Uint64 start, int timeout_ms)
{
    return SDL_GetTicks() - start >= (Uint64)timeout_ms;
}

/* What the driver's connection to an address holds for Update */
typedef struct DT_Queues
{
    bool found;
    Uint64 sequence; /* The last change or sample queued */
    int changes;
    int samples;
    Uint32 changes_dropped;
    Uint32 samples_dropped;
    Uint32 empty; /* Empty values the value queue ignored */
    bool sensors;
} DT_Queues;

/* The joystick thread owns the connection list, so this runs under the
   joystick lock, and reads the queues under the connection's mutex */
static DT_Queues DT_GetQueues(Uint64 address)
{
    BLEGATT_Connection *connection;
    DT_Queues queues;

    SDL_zero(queues);
    SDL_LockJoysticks();
    for (connection = blegatt_connections; connection; connection = connection->next) {
        if (connection->address == address) {
            SDL_LockMutex(connection->mutex);
            queues.found = true;
            queues.sequence = connection->sequence;
            queues.changes = connection->change_count;
            queues.samples = connection->sample_count;
            queues.changes_dropped = connection->changes_dropped;
            queues.samples_dropped = connection->samples_dropped;
            queues.empty = connection->values.empty;
            queues.sensors = connection->sensors;
            SDL_UnlockMutex(connection->mutex);
        }
    }
    SDL_UnlockJoysticks();
    return queues;
}

/* Waits with no SDL update, so nothing leaves the queues, until the
   connection to the address has queued count changes and samples after the
   sequence number from. True when exactly count came, after a pause that
   lets any more arrive. */
static bool DT_WaitQueued(Uint64 address, Uint64 from, Uint64 count, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        DT_Queues queues = DT_GetQueues(address);

        if (queues.found && queues.sequence - from >= count) {
            SDL_Delay(50);
            queues = DT_GetQueues(address);
            return queues.sequence - from == count;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        SDL_Delay(1);
    }
}

/* The driver's connection to the address, NULL when it has none */
static BLEGATT_Connection *DT_FindConnection(Uint64 address)
{
    BLEGATT_Connection *connection, *found = NULL;

    SDL_LockJoysticks();
    for (connection = blegatt_connections; connection; connection = connection->next) {
        if (connection->address == address) {
            found = connection;
        }
    }
    SDL_UnlockJoysticks();
    return found;
}

/* A streaming device keeps streaming while a scenario waits. With a value
   set, DT_Pump sends it again once DT_KEEPALIVE_MS has passed since it last
   went out, so a module's silence timeout cannot fire however slowly the
   scenario runs. */
#define DT_KEEPALIVE_MS (SDL_GEARVR_SILENCE_MS / 3)

static struct
{
    bool on;
    int link;
    int characteristic;
    Uint8 data[SDL_BLE_MAX_VALUE];
    size_t length;
    Uint64 sent;
} dt_keepalive;

static void DT_KeepAlive(int link, int characteristic, const Uint8 *data, size_t length)
{
    dt_keepalive.on = true;
    dt_keepalive.link = link;
    dt_keepalive.characteristic = characteristic;
    dt_keepalive.length = SDL_min(length, sizeof(dt_keepalive.data));
    SDL_memcpy(dt_keepalive.data, data, dt_keepalive.length);
    dt_keepalive.sent = SDL_GetTicks();
}

static void DT_StopKeepAlive(void)
{
    dt_keepalive.on = false;
}

/* One pass of SDL's joystick update, which runs every driver's Detect and
   the opened joysticks' Update, then a short sleep */
static void DT_Pump(void)
{
    if (dt_keepalive.on && SDL_GetTicks() - dt_keepalive.sent >= DT_KEEPALIVE_MS) {
        dt_keepalive.sent = SDL_GetTicks();
        (void)DT_Push(dt_keepalive.link, dt_keepalive.characteristic, dt_keepalive.data, dt_keepalive.length);
    }
    SDL_UpdateJoysticks();
    SDL_Delay(1);
}

static void DT_PumpFor(int ms)
{
    const Uint64 start = SDL_GetTicks();

    while (!DT_Expired(start, ms)) {
        DT_Pump();
    }
}

static bool DT_WaitCalls(int kind, int link, int count, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (DT_Count(kind, link) >= count) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

/* Waits, with SDL's updates, until the fake holds count calls */
static bool DT_WaitHeld(int count, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (DT_Held() >= count) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

static bool DT_WaitListener(bool present, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (DT_ListenerPresent() == present) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

typedef struct DT_ListenerWait
{
    bool present;
    int timeout_ms;
    bool reached;
} DT_ListenerWait;

static int SDLCALL DT_ListenerWaitThread(void *data)
{
    DT_ListenerWait *wait = (DT_ListenerWait *)data;

    wait->reached = DT_WaitListener(wait->present, wait->timeout_ms);
    return 0;
}

/* As DT_WaitListener, with SDL's joystick update, and so Detect, on a thread
   other than the one that ran SDL_Init */
static bool DT_WaitListenerElsewhere(bool present, int timeout_ms)
{
    DT_ListenerWait wait;
    SDL_Thread *thread;

    wait.present = present;
    wait.timeout_ms = timeout_ms;
    wait.reached = false;
    thread = SDL_CreateThread(DT_ListenerWaitThread, "FakeJoystickUpdate", &wait);
    if (!thread) {
        return false;
    }
    SDL_WaitThread(thread, NULL);
    return wait.reached;
}

/* The joystick count, and the first joystick in first */
static int DT_Joysticks(SDL_JoystickID *first)
{
    SDL_JoystickID *ids;
    int count = 0;

    ids = SDL_GetJoysticks(&count);
    if (first) {
        *first = (ids && count > 0) ? ids[0] : 0;
    }
    SDL_free(ids);
    return count;
}

/* The timestamp of the queued SDL_EVENT_JOYSTICK_REMOVED for the joystick,
   0 when none is queued */
static Uint64 DT_RemovedTime(SDL_JoystickID id)
{
    SDL_Event events[16];
    int count, i;

    count = SDL_PeepEvents(events, DT_COUNT(events), SDL_PEEKEVENT, SDL_EVENT_JOYSTICK_REMOVED, SDL_EVENT_JOYSTICK_REMOVED);
    for (i = 0; i < count; ++i) {
        if (events[i].jdevice.which == id) {
            return events[i].common.timestamp;
        }
    }
    return 0;
}

static bool DT_WaitNoJoystick(int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (DT_Joysticks(NULL) == 0) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

/* Sends the value every 20 ms, as a streaming device does, until one
   joystick is present. Returns it, or 0. */
static SDL_JoystickID DT_StreamUntilJoystick(int link, int characteristic, const Uint8 *data, size_t length)
{
    const Uint64 start = SDL_GetTicks();
    Uint64 sent = 0;
    bool pushed = false;
    SDL_JoystickID id = 0;

    for (;;) {
        if (DT_Joysticks(&id) == 1) {
            return id;
        }
        if (DT_Expired(start, DT_WAIT_MS)) {
            return 0;
        }
        if (!pushed || SDL_GetTicks() - sent >= 20) {
            DT_Push(link, characteristic, data, length);
            sent = SDL_GetTicks();
            pushed = true;
        }
        DT_Pump();
    }
}

/* As DT_StreamUntilJoystick, until count joysticks are present. Returns the
   one that is not other, or 0. */
static SDL_JoystickID DT_StreamUntilJoysticks(int link, int characteristic, const Uint8 *data, size_t length, int count,
                                              SDL_JoystickID other)
{
    const Uint64 start = SDL_GetTicks();
    Uint64 sent = 0;
    bool pushed = false;

    for (;;) {
        SDL_JoystickID *ids;
        int n = 0, i;
        SDL_JoystickID found = 0;

        ids = SDL_GetJoysticks(&n);
        if (ids && n == count) {
            for (i = 0; i < n; ++i) {
                if (ids[i] != other) {
                    found = ids[i];
                }
            }
        }
        SDL_free(ids);
        if (found) {
            return found;
        }
        if (DT_Expired(start, DT_WAIT_MS)) {
            return 0;
        }
        if (!pushed || SDL_GetTicks() - sent >= 20) {
            DT_Push(link, characteristic, data, length);
            sent = SDL_GetTicks();
            pushed = true;
        }
        DT_Pump();
    }
}

static bool DT_WaitJoystickAxis(SDL_Joystick *joystick, int axis, Sint16 value, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (SDL_GetJoystickAxis(joystick, axis) == value) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

static bool DT_WaitButton(SDL_Gamepad *gamepad, SDL_GamepadButton button, bool down, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (SDL_GetGamepadButton(gamepad, button) == down) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

static bool DT_WaitAxis(SDL_Gamepad *gamepad, SDL_GamepadAxis axis, Sint16 value, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (SDL_GetGamepadAxis(gamepad, axis) == value) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

static bool DT_WaitJoystickButton(SDL_Joystick *joystick, int button, bool down, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (SDL_GetJoystickButton(joystick, button) == down) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

static bool DT_Near(float value, float expected)
{
    return SDL_fabsf(value - expected) <= 1e-3f + 1e-4f * SDL_fabsf(expected);
}

static bool DT_WaitSensor(SDL_Gamepad *gamepad, SDL_SensorType type, const float *expected, float *data, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (SDL_GetGamepadSensorData(gamepad, type, data, 3) && DT_Near(data[0], expected[0]) &&
            DT_Near(data[1], expected[1]) && DT_Near(data[2], expected[2])) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

/* Finger 0 of touchpad 0 reaches that state and position */
static bool DT_WaitFinger(SDL_Gamepad *gamepad, bool down, float x, float y, float *pressure, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();
    bool is_down = false;
    float fx = 0.0f, fy = 0.0f;

    for (;;) {
        if (SDL_GetGamepadTouchpadFinger(gamepad, 0, 0, &is_down, &fx, &fy, pressure) && is_down == down &&
            (!down || (DT_Near(fx, x) && DT_Near(fy, y)))) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

/* The gamepad reports that power state and percentage */
static bool DT_CheckPower(int line, SDL_Gamepad *gamepad, SDL_PowerState state, int percent, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();
    SDL_PowerState got_state;
    int got_percent = -1;

    for (;;) {
        got_state = SDL_GetGamepadPowerInfo(gamepad, &got_percent);
        if (got_state == state && got_percent == percent) {
            return DT_Check(true, line, "power");
        }
        if (DT_Expired(start, timeout_ms)) {
            return DT_Check(false, line, "power state %d at %d percent, expected state %d at %d percent", (int)got_state, got_percent,
                            (int)state, percent);
        }
        DT_Pump();
    }
}

/* The GUID is SDL_CreateJoystickGUID(Bluetooth, vendor, product, 0, NULL,
   key, 'l', type), with 'l' and the type in bytes 14 and 15. The key is the
   family's code, the variant as two hex digits and the name. Each scenario
   writes its key out, so a change to a shipped GUID fails the test. */
static void DT_CheckGUID(int line, SDL_JoystickID id, Uint16 vendor, Uint16 product, const char *key, SDL_JoystickType type)
{
    const SDL_GUID guid = SDL_GetJoystickGUIDForID(id);
    const SDL_GUID expected = SDL_CreateJoystickGUID(SDL_HARDWARE_BUS_BLUETOOTH, vendor, product, 0, NULL, key, 'l', (Uint8)type);
    char got_text[33], want_text[33];

    SDL_GUIDToString(guid, got_text, sizeof(got_text));
    SDL_GUIDToString(expected, want_text, sizeof(want_text));
    DT_Check(guid.data[0] == SDL_HARDWARE_BUS_BLUETOOTH && guid.data[1] == 0, line, "GUID %s is not on the Bluetooth bus", got_text);
    DT_Check(guid.data[14] == 'l', line, "GUID %s has signature 0x%02X, not 'l'", got_text, guid.data[14]);
    DT_Check(guid.data[15] == (Uint8)type, line, "GUID %s carries type %d, not %d", got_text, guid.data[15], (int)type);
    DT_Check(SDL_memcmp(guid.data, expected.data, sizeof(guid.data)) == 0, line, "GUID %s, expected %s", got_text, want_text);
}

static void DT_CheckIdentity(int line, SDL_JoystickID id, const char *name, SDL_JoystickType type, bool gamepad)
{
    const char *got = SDL_GetJoystickNameForID(id);

    DT_Check(got && SDL_strcmp(got, name) == 0, line, "name \"%s\", expected \"%s\"", got ? got : "(null)", name);
    DT_Check(SDL_GetJoystickTypeForID(id) == type, line, "joystick type %d, expected %d", (int)SDL_GetJoystickTypeForID(id), (int)type);
    DT_Check(SDL_IsGamepad(id) == gamepad, line, "SDL_IsGamepad is %d, expected %d", SDL_IsGamepad(id) ? 1 : 0, gamepad ? 1 : 0);
}

static bool DT_IsMappingMetaField(const char *field)
{
    static const char *const prefixes[] = { "platform:", "crc:", "type:", "face:", "hint:", "sdk>=:", "sdk<=:" };
    size_t i;

    for (i = 0; i < SDL_arraysize(prefixes); ++i) {
        if (SDL_strncmp(field, prefixes[i], SDL_strlen(prefixes[i])) == 0) {
            return true;
        }
    }
    return false;
}

/* The gamepad's mapping binds exactly these entries, in any order, past the
   GUID and the name. Fields that describe the mapping itself are skipped. */
static void DT_CheckMapping(int line, SDL_Gamepad *gamepad, const char *const *expected, int nexpected)
{
    char *mapping = SDL_GetGamepadMapping(gamepad);
    char *copy, *field, *next;
    bool matched[32];
    int index = 0, i;

    if (!DT_Check(mapping != NULL, line, "the gamepad has no mapping: %s", SDL_GetError())) {
        return;
    }
    if (!DT_Check(nexpected <= DT_COUNT(matched), line, "%d mapping entries, at most %d", nexpected, DT_COUNT(matched))) {
        SDL_free(mapping);
        return;
    }
    copy = SDL_strdup(mapping);
    SDL_zeroa(matched);
    for (field = copy; field; field = next, ++index) {
        next = SDL_strchr(field, ',');
        if (next) {
            *next++ = '\0';
        }
        if (index < 2 || !*field || DT_IsMappingMetaField(field)) {
            continue;
        }
        for (i = 0; i < nexpected && SDL_strcmp(field, expected[i]) != 0; ++i) {
        }
        if (i == nexpected || matched[i]) {
            DT_Check(false, line, "mapping entry %s is not expected in %s", field, mapping);
        } else {
            matched[i] = true;
        }
    }
    for (i = 0; i < nexpected; ++i) {
        DT_Check(matched[i], line, "mapping lacks %s: %s", expected[i], mapping);
    }
    SDL_free(copy);
    SDL_free(mapping);
}

/* The driver's log. Every line still reaches SDL's default output. The line
   the driver writes when it stops watching is kept for scenario (j), the
   one it writes when SDL_Quit leaves a connection to end on its own for
   scenario (s), and the one it writes when it gives up waiting for a close
   for scenario (v). SDL_Quit's report of a thread still joinable is
   counted, and so are the lines of an ended session and of a device SDL's
   lists ignore. The Switch 2 driver's lines are kept for its scenarios,
   (E) to (Z) and (1) to (3). */

static SDL_Mutex *dt_log_lock;
static char dt_log_watch[256];
static int dt_log_watch_lines;
static char dt_log_abandon[256];
static int dt_log_abandon_lines;
static int dt_log_leaked_threads;
static int dt_log_ended_lines;
static char dt_log_close_wait[256];
static int dt_log_close_wait_lines;
static int dt_log_ignored_lines;
#define DT_SW2_LOG_LINES 512
static char dt_sw2_log[DT_SW2_LOG_LINES][160];
static int dt_sw2_log_count;
static int dt_sw2_log_dropped;

static void SDLCALL DT_LogOutput(void *userdata, int category, SDL_LogPriority priority, const char *message)
{
    SDL_LogOutputFunction output = SDL_GetDefaultLogOutputFunction();

    (void)userdata;
    if (message) {
        SDL_LockMutex(dt_log_lock);
        if (SDL_strstr(message, "stopped watching advertisements")) {
            SDL_strlcpy(dt_log_watch, message, sizeof(dt_log_watch));
            ++dt_log_watch_lines;
        }
        if (SDL_strstr(message, "left to end on its own")) {
            SDL_strlcpy(dt_log_abandon, message, sizeof(dt_log_abandon));
            ++dt_log_abandon_lines;
        }
        if (SDL_strncmp(message, "Leaked thread", 13) == 0) {
            ++dt_log_leaked_threads;
        }
        if (SDL_strstr(message, "): ended, ")) {
            ++dt_log_ended_lines;
        }
        if (SDL_strstr(message, "the address is free for a new connection")) {
            SDL_strlcpy(dt_log_close_wait, message, sizeof(dt_log_close_wait));
            ++dt_log_close_wait_lines;
        }
        if (SDL_strstr(message, "ignored by SDL's device lists")) {
            ++dt_log_ignored_lines;
        }
        if (SDL_strncmp(message, "BLE Switch2 ", 12) == 0) {
            if (dt_sw2_log_count < DT_SW2_LOG_LINES) {
                SDL_strlcpy(dt_sw2_log[dt_sw2_log_count++], message, sizeof(dt_sw2_log[0]));
            } else {
                ++dt_sw2_log_dropped;
            }
        }
        SDL_UnlockMutex(dt_log_lock);
    }
    if (output) {
        output(NULL, category, priority, message);
    }
}

/* The number of stop lines so far, and the last one in line */
static int DT_WatchLog(char *line, size_t size)
{
    int count;

    SDL_LockMutex(dt_log_lock);
    count = dt_log_watch_lines;
    if (line) {
        SDL_strlcpy(line, dt_log_watch, size);
    }
    SDL_UnlockMutex(dt_log_lock);
    return count;
}

/* The number of lines for a connection left to end on its own, and the last
   one in line */
static int DT_AbandonLog(char *line, size_t size)
{
    int count;

    SDL_LockMutex(dt_log_lock);
    count = dt_log_abandon_lines;
    if (line) {
        SDL_strlcpy(line, dt_log_abandon, size);
    }
    SDL_UnlockMutex(dt_log_lock);
    return count;
}

/* The threads SDL_Quit found still joinable, as SDL_SetObjectsInvalid
   logs them (SDL_utils.c:243-270) */
static int DT_LeakedThreads(void)
{
    int count;

    SDL_LockMutex(dt_log_lock);
    count = dt_log_leaked_threads;
    SDL_UnlockMutex(dt_log_lock);
    return count;
}

/* The lines session threads wrote as they ended */
static int DT_EndedLines(void)
{
    int count;

    SDL_LockMutex(dt_log_lock);
    count = dt_log_ended_lines;
    SDL_UnlockMutex(dt_log_lock);
    return count;
}

/* The number of lines for a session that stopped waiting for its close,
   and the last one in line */
static int DT_CloseWaitLog(char *line, size_t size)
{
    int count;

    SDL_LockMutex(dt_log_lock);
    count = dt_log_close_wait_lines;
    if (line) {
        SDL_strlcpy(line, dt_log_close_wait, size);
    }
    SDL_UnlockMutex(dt_log_lock);
    return count;
}

/* The lines for a device SDL's lists ignore */
static int DT_IgnoredLines(void)
{
    int count;

    SDL_LockMutex(dt_log_lock);
    count = dt_log_ignored_lines;
    SDL_UnlockMutex(dt_log_lock);
    return count;
}

/* Starting and stopping SDL */

static void DT_SetHint(const char *name, const char *value)
{
    SDL_SetHintWithPriority(name, value, SDL_HINT_OVERRIDE);
}

/* The Switch 2 driver is on in the SDL_Init of DT_Start while this is set
   (scenario D) */
static bool dt_switch2;

/* SDL_Init with every other driver off. ble and pairing are the values of
   SDL_JOYSTICK_BLE and SDL_JOYSTICK_BLE_PAIRING, NULL to leave one unset. */
static bool DT_Start(const char *ble, const char *pairing)
{
    size_t i;

    for (i = 0; i < SDL_arraysize(dt_other_drivers); ++i) {
        DT_SetHint(dt_other_drivers[i][0], dt_other_drivers[i][1]);
    }
    if (dt_switch2) {
        DT_SetHint("SDL_JOYSTICK_BLE_SWITCH2", "1");
    }
    if (ble) {
        DT_SetHint(DT_HINT_BLE, ble);
    }
    if (pairing) {
        DT_SetHint(DT_HINT_PAIRING, pairing);
    }
    SDL_SetLogPriority(SDL_LOG_CATEGORY_INPUT, SDL_LOG_PRIORITY_DEBUG);
    /* For SDL_Quit's report of threads still joinable */
    SDL_SetLogPriority(SDL_LOG_CATEGORY_SYSTEM, SDL_LOG_PRIORITY_DEBUG);
    SDL_SetLogOutputFunction(DT_LogOutput, NULL);
    return DT_CHECK(SDL_Init(SDL_INIT_GAMEPAD), "SDL_Init failed: %s", SDL_GetError());
}

/* SDL with the driver on, once its listener is in place */
static bool DT_StartListening(const char *pairing)
{
    if (!DT_Start("1", pairing)) {
        return false;
    }
    return DT_CHECK(DT_WaitListener(true, DT_WAIT_MS),
                    "no listener with SDL_JOYSTICK_BLE on: SDL_BLEGATT_JoystickDriver is not in SDL's driver table, or it did not start");
}

/* The thread that runs main, and with it SDL_Init and SDL_Quit */
static SDL_ThreadID dt_main_thread;

/* The performance counter when the last SDL_Quit returned */
static Uint64 dt_quit_end;

/* SDL_Quit, then what every scenario must leave behind: the transport quit
   as often as it started, on the thread that started it, every executor
   out of the MTA it joined, no listener, every link closed once, no Open
   still running and no call afterwards. Every connection's threads ended
   inside SDL_Quit, so none was left to end on its own and no thread was
   left joinable. Returns how long SDL_Quit took, in ms. */
static int DT_Stop(void)
{
    Uint64 start, end;
    int i, elapsed, abandoned, leaked;

    abandoned = DT_AbandonLog(NULL, 0);
    leaked = DT_LeakedThreads();
    start = SDL_GetPerformanceCounter();
    SDL_Quit();
    end = SDL_GetPerformanceCounter();
    dt_quit_end = end;
    SW2_NoteQuit();
    elapsed = (int)((end - start) * 1000 / SDL_GetPerformanceFrequency());
    DT_CHECK(DT_AbandonLog(NULL, 0) == abandoned, "SDL_Quit left %d connections to end on their own",
             DT_AbandonLog(NULL, 0) - abandoned);
    DT_CHECK(DT_LeakedThreads() == leaked, "SDL_Quit found %d threads still joinable", DT_LeakedThreads() - leaked);

    SDL_LockMutex(fake.mutex);
    fake.quit_returned = true;
    DT_CHECK(fake.inits == fake.quits, "SDL_BLEGATT_Init ran %d times and SDL_BLEGATT_Quit %d", fake.inits, fake.quits);
    if (fake.inits > 0) {
        DT_CHECK(fake.init_thread == dt_main_thread && fake.quit_thread == dt_main_thread,
                 "SDL_BLEGATT_Init ran on thread %" SDL_PRIu64 " and SDL_BLEGATT_Quit on %" SDL_PRIu64
                 ", not on %" SDL_PRIu64 ", which ran SDL_Init and SDL_Quit",
                 (Uint64)fake.init_thread, (Uint64)fake.quit_thread, (Uint64)dt_main_thread);
    }
    /* Every Open runs on an executor that joined the MTA first */
    DT_CHECK(fake.thread_inits == fake.thread_quits && fake.thread_inits >= fake.opens_entered,
             "executors joined the MTA %d times and left it %d times for %d Open calls", fake.thread_inits, fake.thread_quits,
             fake.opens_entered);
    DT_CHECK(fake.checks_without_listener == 0, "the watcher was checked %d times with no listener", fake.checks_without_listener);
    DT_CHECK(!fake.listener && fake.listeners_added == fake.listeners_removed,
             "the listener was added %d times and removed %d times", fake.listeners_added, fake.listeners_removed);
    DT_CHECK(fake.opens_entered == fake.opens_left, "%d Open calls still ran after SDL_Quit", fake.opens_entered - fake.opens_left);
    for (i = 0; i < fake.nlinks; ++i) {
        DT_CHECK(fake.links[i]->closes == 1, "link %d was closed %d times", i, fake.links[i]->closes);
    }
    DT_CHECK(fake.bad_calls == 0, "%d calls used a link the fake never opened or had closed", fake.bad_calls);
    DT_CHECK(fake.bad_branches == 0, "the listener brought %d branch lists the transport cannot take", fake.bad_branches);
    DT_CHECK(fake.null_closes == 0, "SDL_BLEGATT_Close ran %d times with no link", fake.null_closes);
    DT_CHECK(fake.early_quits == 0, "SDL_BLEGATT_Quit ran while %d links were open or opening", fake.early_quits);
    SDL_UnlockMutex(fake.mutex);

    DT_CHECK(elapsed < DT_QUIT_LIMIT_MS, "SDL_Quit took %d ms", elapsed);
    SDL_Delay(100);
    SDL_LockMutex(fake.mutex);
    DT_CHECK(fake.calls_after_quit == 0, "the driver made %d transport calls after SDL_Quit returned", fake.calls_after_quit);
    SDL_UnlockMutex(fake.mutex);
    return elapsed;
}

/* The watchdog ends a scenario that hangs, so the log names it */

static volatile LONG64 dt_deadline;

static unsigned __stdcall DT_Watchdog(void *unused)
{
    (void)unused;
    for (;;) {
        const LONG64 deadline = InterlockedCompareExchange64(&dt_deadline, 0, 0);

        if (deadline && (LONG64)GetTickCount64() > deadline) {
            printf("FAIL (%s): the scenario did not finish within %d s\n", dt_scenario, DT_SCENARIO_LIMIT_MS / 1000);
            fflush(stdout);
            _Exit(1);
        }
        Sleep(100);
    }
}

static int dt_scenario_failures;

static void DT_Begin(const char *id, const char *title)
{
    dt_scenario = id;
    dt_scenario_failures = dt_failures;
    printf("scenario (%s) %s\n", id, title);
    DT_StopKeepAlive();
    Fake_Reset();
    InterlockedExchange64(&dt_deadline, (LONG64)GetTickCount64() + DT_SCENARIO_LIMIT_MS);
}

static void DT_End(void)
{
    InterlockedExchange64(&dt_deadline, 0);
    printf("scenario (%s) %s\n", dt_scenario, (dt_failures == dt_scenario_failures) ? "passed" : "FAILED");
}

/* Recorded packets and their values */

/* Captures from the part's Daydream section: 3 lying flat, 4 touching,
   6 rotating and 7 with volume up held */
static const char dt_daydream_flat[] = "0B 83 FD FC B1 FE BF FE 44 16 00 A0 00 00 00 00 00 00 00 01";
static const char dt_daydream_touch[] = "E5 80 03 BC 71 FE A7 F6 44 16 00 70 00 00 00 00 11 09 60 01";
static const char dt_daydream_rotating[] = "FC 80 00 DB 3B FF 67 FA C4 16 00 D0 02 7D E3 FC 80 00 00 01";
static const char dt_daydream_volume[] = "26 F8 03 61 C2 00 20 02 C4 0F FE 40 00 00 00 00 00 00 10 11";

/* Accelerometer (11, 519, -28) of capture 7 and gyroscope (4, -136, -28)
   of capture 6, at 8 g and 2048 degrees per second per 4095 */
static const float dt_daydream_accel[3] = {
    (float)(11.0 / 4095.0 * 8.0 * 9.80665), (float)(519.0 / 4095.0 * 8.0 * 9.80665), (float)(-28.0 / 4095.0 * 8.0 * 9.80665)
};
static const float dt_daydream_gyro[3] = {
    (float)(4.0 / 4095.0 * 2048.0 * 3.14159265358979323846 / 180.0),
    (float)(-136.0 / 4095.0 * 2048.0 * 3.14159265358979323846 / 180.0),
    (float)(-28.0 / 4095.0 * 2048.0 * 3.14159265358979323846 / 180.0)
};

/* Makinolo's captures from a right Zwift Play half: A pressed, the lever at
   95 and a full pull */
static const char dt_zwift_a[] = "07 08 00 10 01 18 01 20 00 28 01 30 01 38 01 40 00 48 00";
static const char dt_zwift_lever[] = "07 08 00 10 01 18 01 20 01 28 01 30 01 38 01 40 BE 01 48 00";
static const char dt_zwift_pull[] = "07 08 00 10 01 18 01 20 01 28 01 30 01 38 01 40 00 48 C8 01";

typedef struct DT_GearVRFixtures
{
    bool loaded;
    Uint8 idle[SDL_GEARVR_PACKET_SIZE];
    Uint8 trigger[SDL_GEARVR_PACKET_SIZE];
    Uint8 touch_center[SDL_GEARVR_PACKET_SIZE];
} DT_GearVRFixtures;

static DT_GearVRFixtures dt_gearvr;

/* One packet of tests_fixtures.json, a flat object of hex strings */
static bool DT_FixtureValue(const char *json, const char *key, Uint8 *out)
{
    char pattern[64];
    const char *value, *end;
    char hex[2 * SDL_GEARVR_PACKET_SIZE + 1];

    (void)SDL_snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    value = SDL_strstr(json, pattern);
    if (!value) {
        return false;
    }
    value = SDL_strchr(value + SDL_strlen(pattern), '"');
    if (!value) {
        return false;
    }
    ++value;
    end = SDL_strchr(value, '"');
    if (!end || end - value != 2 * SDL_GEARVR_PACKET_SIZE) {
        return false;
    }
    SDL_memcpy(hex, value, 2 * SDL_GEARVR_PACKET_SIZE);
    hex[2 * SDL_GEARVR_PACKET_SIZE] = '\0';
    return DT_Hex(hex, out, SDL_GEARVR_PACKET_SIZE) == SDL_GEARVR_PACKET_SIZE;
}

static void DT_LoadGearVRFixtures(const char *folder)
{
    char path[1024];
    size_t size = 0;
    char *json;

    if (!folder) {
        return;
    }
    (void)SDL_snprintf(path, sizeof(path), "%s/tests_fixtures.json", folder);
    json = (char *)SDL_LoadFile(path, &size);
    if (!json) {
        return;
    }
    dt_gearvr.loaded = DT_FixtureValue(json, "idle", dt_gearvr.idle) &&
                       DT_FixtureValue(json, "trigger", dt_gearvr.trigger) &&
                       DT_FixtureValue(json, "touch_center", dt_gearvr.touch_center);
    SDL_free(json);
}

static Uint32 DT_Uint32(const Uint8 *data)
{
    return (Uint32)data[0] | ((Uint32)data[1] << 8) | ((Uint32)data[2] << 16) | ((Uint32)data[3] << 24);
}

static float DT_Int16(const Uint8 *data)
{
    return (float)(Sint16)(Uint16)(data[0] | (data[1] << 8));
}

/* Scenario (a): the Poke Ball Plus from its advertisement to the gamepad
   API */
static void ScenarioPokeBall(void)
{
    static const Uint64 address = 0xA4C138F1E2D3;
    static const DT_Step startup[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_POKEBALL_INPUT, SDL_BLE_CCCD_NOTIFY),
        DT_SUB(SDL_POKEBALL_BATTERY, SDL_BLE_CCCD_NOTIFY), DT_READ(SDL_POKEBALL_BATTERY)
    };
    static const char *const mapping[] = { "a:b0", "b:b1", "leftx:a0", "lefty:a1" };
    /* X 112 and Y 108, the centers */
    static const Uint8 rest[SDL_POKEBALL_REPORT_SIZE] = { 0x00, 0x00, 0x00, 0x07, 0x6C };
    Uint8 report[SDL_POKEBALL_REPORT_SIZE];
    SDL_BLEAdvertisement ad;
    SDL_Gamepad *gamepad = NULL;
    SDL_JoystickID id;
    DT_Queues before, after;
    const char *text;
    int link;

    DT_Begin("a", "Poke Ball Plus");
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "no battery read followed the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    DT_CheckSteps(__LINE__, link, startup, DT_COUNT(startup), true);
    DT_PumpFor(50);
    DT_CHECK(DT_Joysticks(NULL) == 0, "the joystick appeared before any input");

    id = DT_StreamUntilJoystick(link, SDL_POKEBALL_INPUT, rest, sizeof(rest));
    if (!DT_CHECK(id != 0, "no joystick after the first report")) {
        goto done;
    }
    DT_CheckIdentity(__LINE__, id, "Poke Ball Plus", SDL_JOYSTICK_TYPE_GAMEPAD, true);
    DT_CheckGUID(__LINE__, id, 0, 0, "PBP00 Poke Ball Plus", SDL_JOYSTICK_TYPE_GAMEPAD);
    text = SDL_GetJoystickPathForID(id);
    DT_CHECK(text && SDL_strcmp(text, "A4:C1:38:F1:E2:D3") == 0, "path \"%s\"", text ? text : "(null)");

    gamepad = SDL_OpenGamepad(id);
    if (!DT_CHECK(gamepad != NULL, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    DT_CheckMapping(__LINE__, gamepad, mapping, DT_COUNT(mapping));
    text = SDL_GetGamepadSerial(gamepad);
    DT_CHECK(text && SDL_strcmp(text, "a4c138f1e2d3") == 0, "serial \"%s\"", text ? text : "(null)");
    DT_CheckPower(__LINE__, gamepad, SDL_POWERSTATE_ON_BATTERY, DT_BATTERY, DT_WAIT_MS);

    /* Both buttons, X 192 and Y 36, the ends of the Windows tool's ranges */
    SDL_memcpy(report, rest, sizeof(report));
    report[1] = 0x03;
    report[2] = 0x00;
    report[3] = 0x0C;
    report[4] = 0x24;
    DT_CHECK(DT_Push(link, SDL_POKEBALL_INPUT, report, sizeof(report)), "the input characteristic has no callback");
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_SOUTH, true, DT_WAIT_MS), "the stick press did not reach South");
    DT_CHECK(SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_EAST), "the top button did not reach East");
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX, 32767, DT_WAIT_MS), "left X %d", SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX));
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY, -32767, DT_WAIT_MS), "left Y %d", SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY));

    DT_CHECK(DT_Push(link, SDL_POKEBALL_INPUT, rest, sizeof(rest)), "the input characteristic has no callback");
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_SOUTH, false, DT_WAIT_MS), "South stayed down at rest");
    DT_CHECK(!SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_EAST), "East stayed down at rest");
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX, 0, DT_WAIT_MS), "left X %d at rest", SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX));

    /* An empty value, which DT_Push hands over as a zero-byte block, is
       counted and goes no further */
    before = DT_GetQueues(address);
    DT_CHECK(DT_Push(link, SDL_POKEBALL_INPUT, NULL, 0), "the input characteristic has no callback");
    after = DT_GetQueues(address);
    DT_CHECK(after.found && after.empty == before.empty + 1 && after.sequence == before.sequence,
             "an empty value was counted %u times and queued %d changes and samples", after.empty - before.empty,
             (int)(after.sequence - before.sequence));
    DT_CheckSteps(__LINE__, link, startup, DT_COUNT(startup), true);

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (b): the Daydream pairs first with the pairing hint on, is never
   published with it off, and skips pairing with a bond. Then its touchpad,
   sensors and battery. */
static void ScenarioDaydream(void)
{
    static const DT_Step paired[] = {
        DT_OPEN, DT_PAIR, DT_DISCOVER,
        DT_SUB(SDL_DAYDREAM_POSE, SDL_BLE_CCCD_NONE), DT_SUB(SDL_DAYDREAM_POSE, SDL_BLE_CCCD_NOTIFY),
        DT_SUB(SDL_DAYDREAM_BATTERY, SDL_BLE_CCCD_NONE), DT_SUB(SDL_DAYDREAM_BATTERY, SDL_BLE_CCCD_NOTIFY),
        DT_READ(SDL_DAYDREAM_BATTERY)
    };
    static const DT_Step bonded[] = {
        DT_OPEN, DT_DISCOVER,
        DT_SUB(SDL_DAYDREAM_POSE, SDL_BLE_CCCD_NONE), DT_SUB(SDL_DAYDREAM_POSE, SDL_BLE_CCCD_NOTIFY),
        DT_SUB(SDL_DAYDREAM_BATTERY, SDL_BLE_CCCD_NONE), DT_SUB(SDL_DAYDREAM_BATTERY, SDL_BLE_CCCD_NOTIFY),
        DT_READ(SDL_DAYDREAM_BATTERY)
    };
    static const DT_Step refused[] = { DT_OPEN, DT_CLOSE };
    static const char *const mapping[] = {
        "a:b0", "guide:b5", "start:b6", "leftshoulder:b9", "rightshoulder:b10", "leftx:a0", "lefty:a1"
    };
    const char *name = "Google Daydream Controller";
    Uint8 flat[20], touch[20], rotating[20], volume[20];
    SDL_BLEAdvertisement ad;
    SDL_Gamepad *gamepad = NULL;
    SDL_JoystickID id;
    FakeConfig config;
    float data[3], pressure = 0.0f;
    int link;

    DT_Begin("b", "Daydream pairing, touchpad, sensors and battery");
    (void)DT_Hex(dt_daydream_flat, flat, sizeof(flat));
    (void)DT_Hex(dt_daydream_touch, touch, sizeof(touch));
    (void)DT_Hex(dt_daydream_rotating, rotating, sizeof(rotating));
    (void)DT_Hex(dt_daydream_volume, volume, sizeof(volume));

    /* The pairing hint on and no Windows bond: pair, then discover */
    DT_GetConfig(&config);
    config.battery = 77;
    DT_SetConfig(&config);
    if (!DT_StartListening("1")) {
        goto done;
    }
    DT_Ad(&ad, 0xD0B5C27A4E11, SDL_BLE_AD_ADVERTISEMENT, "Daydream controller");
    DT_AdService(&ad, "0000fe55-0000-1000-8000-00805f9b34fb");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "no battery read followed the advertisement")) {
        goto done;
    }
    link = DT_Link(0xD0B5C27A4E11);
    DT_CheckSteps(__LINE__, link, paired, DT_COUNT(paired), true);

    id = DT_StreamUntilJoystick(link, SDL_DAYDREAM_POSE, volume, sizeof(volume));
    if (!DT_CHECK(id != 0, "no joystick after the first record")) {
        goto done;
    }
    DT_CheckIdentity(__LINE__, id, name, SDL_JOYSTICK_TYPE_GAMEPAD, true);
    DT_CheckGUID(__LINE__, id, SDL_DAYDREAM_VENDOR, SDL_DAYDREAM_PRODUCT, "DAY00 Google Daydream Controller", SDL_JOYSTICK_TYPE_GAMEPAD);
    gamepad = SDL_OpenGamepad(id);
    if (!DT_CHECK(gamepad != NULL, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    DT_CheckMapping(__LINE__, gamepad, mapping, DT_COUNT(mapping));
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true, DT_WAIT_MS), "volume up did not reach the right shoulder");
    DT_CheckPower(__LINE__, gamepad, SDL_POWERSTATE_ON_BATTERY, 77, DT_WAIT_MS);

    /* The touchpad, and the left stick it moves */
    DT_CHECK(SDL_GetNumGamepadTouchpads(gamepad) == 1 && SDL_GetNumGamepadTouchpadFingers(gamepad, 0) == 1,
             "%d touchpads, %d fingers", SDL_GetNumGamepadTouchpads(gamepad), SDL_GetNumGamepadTouchpadFingers(gamepad, 0));
    DT_CHECK(DT_Push(link, SDL_DAYDREAM_POSE, touch, sizeof(touch)), "the pose characteristic has no callback");
    DT_CHECK(DT_WaitFinger(gamepad, true, 136.0f / 255.0f, 75.0f / 255.0f, &pressure, DT_WAIT_MS), "no finger down at (136, 75)");
    DT_CHECK(pressure == 1.0f, "finger pressure %f", pressure);
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX, 2064, DT_WAIT_MS), "left X %d", SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX));
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY, -13674, DT_WAIT_MS), "left Y %d", SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY));
    DT_CHECK(!SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER), "the right shoulder stayed down");

    /* The sensors, once enabled */
    DT_CHECK(SDL_GamepadHasSensor(gamepad, SDL_SENSOR_ACCEL) && SDL_GamepadHasSensor(gamepad, SDL_SENSOR_GYRO),
             "the accelerometer or the gyroscope is missing");
    DT_CHECK(SDL_GetGamepadSensorDataRate(gamepad, SDL_SENSOR_ACCEL) == 40.0f && SDL_GetGamepadSensorDataRate(gamepad, SDL_SENSOR_GYRO) == 40.0f,
             "sensor rates %f and %f", SDL_GetGamepadSensorDataRate(gamepad, SDL_SENSOR_ACCEL),
             SDL_GetGamepadSensorDataRate(gamepad, SDL_SENSOR_GYRO));
    DT_CHECK(SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, true) && SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_GYRO, true),
             "the sensors could not be enabled: %s", SDL_GetError());
    DT_PumpFor(20);
    DT_CHECK(DT_Push(link, SDL_DAYDREAM_POSE, volume, sizeof(volume)), "the pose characteristic has no callback");
    DT_CHECK(DT_WaitSensor(gamepad, SDL_SENSOR_ACCEL, dt_daydream_accel, data, DT_WAIT_MS), "accelerometer (%f, %f, %f)",
             data[0], data[1], data[2]);
    DT_CHECK(DT_WaitFinger(gamepad, false, 0.0f, 0.0f, &pressure, DT_WAIT_MS), "the finger stayed down");
    DT_CHECK(DT_Push(link, SDL_DAYDREAM_POSE, rotating, sizeof(rotating)), "the pose characteristic has no callback");
    DT_CHECK(DT_WaitSensor(gamepad, SDL_SENSOR_GYRO, dt_daydream_gyro, data, DT_WAIT_MS), "gyroscope (%f, %f, %f)",
             data[0], data[1], data[2]);
    SDL_CloseGamepad(gamepad);
    gamepad = NULL;
    DT_Stop();

    /* The pairing hint off and no bond: never published, then backing off */
    Fake_Reset();
    if (!DT_StartListening("0")) {
        goto done;
    }
    DT_Ad(&ad, 0xD0B5C27A4E12, SDL_BLE_AD_ADVERTISEMENT, "Daydream controller");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (DT_CHECK(DT_WaitCalls(FAKE_CLOSE, -1, 1, DT_WAIT_MS), "the unbonded Daydream stayed connected with pairing off")) {
        link = DT_Link(0xD0B5C27A4E12);
        DT_CheckSteps(__LINE__, link, refused, DT_COUNT(refused), true);
    }
    /* The session has ended by the second advertisement, so only the
       backoff holds the address then */
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Count(FAKE_OPEN, -1) == 1, "%d connects, expected the backoff to hold the address", DT_Count(FAKE_OPEN, -1));
    DT_CHECK(DT_Joysticks(NULL) == 0, "an unbonded Daydream was published with pairing off");
    DT_Stop();

    /* A Windows bond: no pairing, and each subscription writes None first */
    Fake_Reset();
    DT_GetConfig(&config);
    config.bonded = true;
    DT_SetConfig(&config);
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    /* The name matches. FE55 only corroborates, since other Google devices
       advertise it. */
    DT_Ad(&ad, 0xD0B5C27A4E13, SDL_BLE_AD_SCAN_RESPONSE, "Daydream controller");
    DT_AdService(&ad, "0000fe55-0000-1000-8000-00805f9b34fb");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "no battery read followed the advertisement")) {
        link = DT_Link(0xD0B5C27A4E13);
        DT_CheckSteps(__LINE__, link, bonded, DT_COUNT(bonded), true);
        DT_CHECK(DT_StreamUntilJoystick(link, SDL_DAYDREAM_POSE, flat, sizeof(flat)) != 0, "no joystick for the bonded Daydream");
    }

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (c): the Gear VR start-up, a recorded packet, its trigger and
   sensors, and the closing write when its family hint turns off */
static void ScenarioGearVR(void)
{
    static const Uint64 address = 0x2C6B7D1E9F40;
    static const Uint8 vr_mode[2] = { 0x08, 0x00 };
    static const Uint8 sensor[2] = { 0x01, 0x00 };
    static const Uint8 off[2] = { 0x00, 0x00 };
    static const DT_Step startup[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_GEARVR_DATA, SDL_BLE_CCCD_NOTIFY), DT_WRITE(SDL_GEARVR_COMMAND)
    };
    static const char *const mapping[] = {
        "a:b0", "back:b4", "guide:b5", "leftshoulder:b9", "rightshoulder:b10", "leftx:a0", "lefty:a1", "righttrigger:a5"
    };
    SDL_Event events[64];
    Uint64 stamps[3], removed_ns;
    Uint32 times[3];
    float expected[3], data[3], pressure = 0.0f;
    SDL_BLEAdvertisement ad;
    SDL_Gamepad *gamepad = NULL;
    SDL_JoystickID id;
    FakeCall write, close;
    int link, writes, nevents, naccel, i, write_position, close_position;

    DT_Begin("c", "Gear VR start-up, trigger, sensors and closing write");
    if (!DT_CHECK(dt_gearvr.loaded, "tests_fixtures.json of the gearvr-controller clone could not be read")) {
        goto done;
    }
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Gear VR Controller(9F40)");
    DT_AdService(&ad, "4f63756c-7573-2054-6872-65656d6f7465");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_WRITE, -1, 1, DT_WAIT_MS), "no start-up write followed the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    DT_CheckWrite(__LINE__, link, 0, SDL_GEARVR_COMMAND, vr_mode, sizeof(vr_mode), true);
    DT_PumpFor(DT_QUIET_MS);
    DT_CheckSteps(__LINE__, link, startup, DT_COUNT(startup), true);

    /* The echo of 08 00 moves the start-up on to 01 00 */
    DT_CHECK(DT_Push(link, SDL_GEARVR_DATA, vr_mode, sizeof(vr_mode)), "the data characteristic has no callback");
    DT_CHECK(DT_WaitCalls(FAKE_WRITE, link, 2, DT_WAIT_MS), "01 00 did not follow the echo");
    DT_CheckWrite(__LINE__, link, 1, SDL_GEARVR_COMMAND, sensor, sizeof(sensor), true);

    id = DT_StreamUntilJoystick(link, SDL_GEARVR_DATA, dt_gearvr.idle, sizeof(dt_gearvr.idle));
    if (!DT_CHECK(id != 0, "no joystick after the idle packet")) {
        goto done;
    }
    /* The stream goes on, so the module's silence timeout never restarts
       the start-up while the scenario waits */
    DT_KeepAlive(link, SDL_GEARVR_DATA, dt_gearvr.idle, sizeof(dt_gearvr.idle));
    DT_CheckIdentity(__LINE__, id, "Samsung Gear VR Controller", SDL_JOYSTICK_TYPE_GAMEPAD, true);
    DT_CheckGUID(__LINE__, id, 0, 0, "GVR00 Samsung Gear VR Controller", SDL_JOYSTICK_TYPE_GAMEPAD);
    gamepad = SDL_OpenGamepad(id);
    if (!DT_CHECK(gamepad != NULL, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    DT_CheckMapping(__LINE__, gamepad, mapping, DT_COUNT(mapping));
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0, DT_WAIT_MS), "the right trigger reads %d at rest",
             SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    DT_CHECK(SDL_GetJoystickAxis(SDL_GetGamepadJoystick(gamepad), SDL_BLE_AXIS_RIGHT_TRIGGER) == -32768,
             "the trigger's joystick axis rests at %d", SDL_GetJoystickAxis(SDL_GetGamepadJoystick(gamepad), SDL_BLE_AXIS_RIGHT_TRIGGER));
    DT_CheckPower(__LINE__, gamepad, SDL_POWERSTATE_ON_BATTERY, 100, DT_WAIT_MS);

    /* The trigger packet: the trigger pressed, and three samples */
    DT_CHECK(SDL_GetGamepadSensorDataRate(gamepad, SDL_SENSOR_ACCEL) == 206.0f, "accelerometer rate %f",
             SDL_GetGamepadSensorDataRate(gamepad, SDL_SENSOR_ACCEL));
    DT_CHECK(SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, true), "the accelerometer could not be enabled: %s", SDL_GetError());
    /* Only the trigger packet goes out until its samples are counted, and
       the pause lets any earlier one arrive before the flush */
    DT_StopKeepAlive();
    DT_PumpFor(50);
    SDL_FlushEvents(SDL_EVENT_GAMEPAD_SENSOR_UPDATE, SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
    DT_CHECK(DT_Push(link, SDL_GEARVR_DATA, dt_gearvr.trigger, sizeof(dt_gearvr.trigger)), "the data characteristic has no callback");
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767, DT_WAIT_MS), "the right trigger reads %d pressed",
             SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    DT_PumpFor(50);
    nevents = SDL_PeepEvents(events, DT_COUNT(events), SDL_GETEVENT, SDL_EVENT_GAMEPAD_SENSOR_UPDATE, SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
    naccel = 0;
    for (i = 0; i < nevents; ++i) {
        if (events[i].gsensor.sensor == SDL_SENSOR_ACCEL && events[i].gsensor.which == id) {
            if (naccel < 3) {
                stamps[naccel] = events[i].gsensor.sensor_timestamp;
            }
            ++naccel;
        }
    }
    DT_CHECK(naccel == 3, "%d accelerometer samples from one packet, expected 3", naccel);
    if (naccel == 3) {
        /* The sensor time is the device's microsecond counter accumulated
           across its wraps, times 1000. The idle packet can have gone out
           more than once, so only the low 32 bits of the microseconds equal
           the counter. */
        for (i = 0; i < 3; ++i) {
            times[i] = DT_Uint32(&dt_gearvr.trigger[16 * i]);
            DT_CHECK(stamps[i] % 1000 == 0 && (Uint32)(stamps[i] / 1000) == times[i],
                     "sample %d has sensor time %" SDL_PRIu64 " ns, whose microseconds do not end in the counter %" SDL_PRIu32,
                     i + 1, stamps[i], times[i]);
        }
        DT_CHECK(stamps[1] - stamps[0] == (Uint64)(times[1] - times[0]) * 1000 &&
                     stamps[2] - stamps[1] == (Uint64)(times[2] - times[1]) * 1000,
                 "sample times %" SDL_PRIu64 ", %" SDL_PRIu64 " and %" SDL_PRIu64 " ns are not the counter's steps",
                 stamps[0], stamps[1], stamps[2]);
    }
    DT_KeepAlive(link, SDL_GEARVR_DATA, dt_gearvr.trigger, sizeof(dt_gearvr.trigger));
    /* Sample 3: SDL X is device X, SDL Y device Z and SDL Z minus device Y */
    expected[0] = DT_Int16(&dt_gearvr.trigger[36]) * 9.80665f / 2048.0f;
    expected[1] = DT_Int16(&dt_gearvr.trigger[40]) * 9.80665f / 2048.0f;
    expected[2] = -DT_Int16(&dt_gearvr.trigger[38]) * 9.80665f / 2048.0f;
    DT_CHECK(DT_WaitSensor(gamepad, SDL_SENSOR_ACCEL, expected, data, DT_WAIT_MS), "accelerometer (%f, %f, %f), expected (%f, %f, %f)",
             data[0], data[1], data[2], expected[0], expected[1], expected[2]);

    /* The touchpad at its center, and the trigger released */
    DT_CHECK(DT_Push(link, SDL_GEARVR_DATA, dt_gearvr.touch_center, sizeof(dt_gearvr.touch_center)), "the data characteristic has no callback");
    DT_KeepAlive(link, SDL_GEARVR_DATA, dt_gearvr.touch_center, sizeof(dt_gearvr.touch_center));
    DT_CHECK(DT_WaitFinger(gamepad, true, 140.0f / 320.0f, 179.0f / 320.0f, &pressure, DT_WAIT_MS), "no finger down at (140, 179)");
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX, -4095, DT_WAIT_MS), "left X %d", SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTX));
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY, 3891, DT_WAIT_MS), "left Y %d", SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY));
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0, DT_WAIT_MS), "the right trigger reads %d released",
             SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));

    /* The family hint off: the joystick goes at once, then 00 00 goes out,
       then the link closes */
    writes = DT_Count(FAKE_WRITE, link);
    SDL_FlushEvent(SDL_EVENT_JOYSTICK_REMOVED);
    DT_SetHint("SDL_JOYSTICK_BLE_GEARVR", "0");
    DT_CHECK(DT_WaitNoJoystick(DT_WAIT_MS), "the Gear VR joystick stayed after its hint turned off");
    removed_ns = DT_RemovedTime(id);
    DT_CHECK(removed_ns != 0, "no SDL_EVENT_JOYSTICK_REMOVED for the Gear VR joystick");
    if (DT_CHECK(DT_WaitCalls(FAKE_WRITE, link, writes + 1, DT_WAIT_MS), "no closing write after the hint turned off")) {
        DT_CheckWrite(__LINE__, link, writes, SDL_GEARVR_COMMAND, off, sizeof(off), true);
    }
    if (DT_CHECK(DT_WaitCalls(FAKE_CLOSE, link, 1, DT_WAIT_MS), "the Gear VR link stayed open")) {
        DT_CHECK(DT_Count(FAKE_WRITE, link) == writes + 1, "%d writes after the hint turned off, expected 00 00 alone",
                 DT_Count(FAKE_WRITE, link) - writes);
        write_position = DT_Position(FAKE_WRITE, link, writes, &write);
        close_position = DT_Position(FAKE_CLOSE, link, 0, &close);
        if (write_position >= 0 && removed_ns != 0) {
            DT_CHECK(removed_ns <= write.time_ns, "00 00 went out %" SDL_PRIu64 " ns before the removal event",
                     removed_ns - write.time_ns);
            DT_CHECK(write_position < close_position && write.time_ns <= close.time_ns, "the link closed before 00 00");
        }
    }
    DT_CHECK(DT_ListenerPresent(), "the listener went although six families stay on");

done:
    DT_StopKeepAlive();
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (d): the Oculus Go pairs when its first subscription fails for
   want of encryption, with the pairing hint on, and backs off with it off */
static void ScenarioOculusGo(void)
{
    static const DT_Step paired[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_OCULUSGO_FACE, SDL_BLE_CCCD_NOTIFY), DT_PAIR,
        DT_SUB(SDL_OCULUSGO_FACE, SDL_BLE_CCCD_NONE), DT_SUB(SDL_OCULUSGO_FACE, SDL_BLE_CCCD_NOTIFY),
        DT_SUB(SDL_OCULUSGO_BEEF, SDL_BLE_CCCD_NONE), DT_SUB(SDL_OCULUSGO_BEEF, SDL_BLE_CCCD_NOTIFY)
    };
    static const DT_Step refused[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_OCULUSGO_FACE, SDL_BLE_CCCD_NOTIFY), DT_CLOSE
    };
    static const char *const mapping[] = { "a:b0", "back:b4", "guide:b5", "leftx:a0", "lefty:a1", "righttrigger:a5" };
    Uint8 report[SDL_OCULUSGO_REPORT_SIZE];
    SDL_BLEAdvertisement ad;
    SDL_Gamepad *gamepad = NULL;
    SDL_JoystickID id;
    FakeConfig config;
    FakeCall call;
    int link;

    DT_Begin("d", "Oculus Go pairing on an encryption error");
    SDL_zeroa(report);
    report[19] = 0x01; /* The Oculus button */

    DT_GetConfig(&config);
    config.subscribe_fail = SDL_OCULUSGO_FACE;
    config.subscribe_failures = 1;
    config.subscribe_status = SDL_BLE_STATUS_PROTOCOL_ERROR;
    config.subscribe_error = SDL_BLE_ATT_INSUFFICIENT_ENCRYPTION;
    DT_SetConfig(&config);
    if (!DT_StartListening("1")) {
        goto done;
    }
    DT_Ad(&ad, 0x2CD0AB16E7F8, SDL_BLE_AD_ADVERTISEMENT, "OMVR-V190");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_SUBSCRIBE, -1, 5, DT_WAIT_MS), "the subscriptions did not run again after the error")) {
        goto done;
    }
    link = DT_Link(0x2CD0AB16E7F8);
    DT_CheckSteps(__LINE__, link, paired, DT_COUNT(paired), false);
    if (DT_Position(FAKE_SUBSCRIBE, link, 0, &call) >= 0) {
        DT_CHECK(call.status == SDL_BLE_STATUS_PROTOCOL_ERROR, "the first subscription returned %d", call.status);
    }
    id = DT_StreamUntilJoystick(link, SDL_OCULUSGO_FACE, report, sizeof(report));
    if (!DT_CHECK(id != 0, "no joystick after pairing")) {
        goto done;
    }
    DT_CheckIdentity(__LINE__, id, "Oculus Go Controller", SDL_JOYSTICK_TYPE_GAMEPAD, true);
    DT_CheckGUID(__LINE__, id, 0, 0, "OGO00 Oculus Go Controller", SDL_JOYSTICK_TYPE_GAMEPAD);
    gamepad = SDL_OpenGamepad(id);
    if (!DT_CHECK(gamepad != NULL, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    DT_CheckMapping(__LINE__, gamepad, mapping, DT_COUNT(mapping));
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_GUIDE, true, DT_WAIT_MS), "the Oculus button did not reach Guide");
    DT_CHECK(DT_Count(FAKE_PAIR, link) == 1, "%d pairings", DT_Count(FAKE_PAIR, link));
    SDL_CloseGamepad(gamepad);
    gamepad = NULL;
    DT_Stop();

    /* With the pairing hint off the error ends the connection */
    Fake_Reset();
    DT_SetConfig(&config);
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, 0x2CD0AB16E7F9, SDL_BLE_AD_SCAN_RESPONSE, NULL);
    DT_AdService(&ad, "81265652-3692-ae93-e711-270f223c83b3");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (DT_CHECK(DT_WaitCalls(FAKE_CLOSE, -1, 1, DT_WAIT_MS), "the Oculus Go stayed connected with pairing off")) {
        link = DT_Link(0x2CD0AB16E7F9);
        DT_CheckSteps(__LINE__, link, refused, DT_COUNT(refused), true);
    }
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Joysticks(NULL) == 0, "an Oculus Go was published without its subscription");

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (e): the guitar's joystick type, its mapping with the D-pad as
   buttons 11 to 14, and a strum */
static void ScenarioGuitar(void)
{
    static const Uint64 address = 0xE8B1FC0A3D5C;
    static const char *const mapping[] = {
        "a:b0", "b:b1", "x:b2", "y:b3", "back:b4", "guide:b5", "start:b6", "leftstick:b7",
        "leftshoulder:b9", "rightshoulder:b10", "dpup:b11", "dpdown:b12", "dpleft:b13", "dpright:b14",
        "lefty:a1", "rightx:a2", "righty:a3"
    };
    /* Hat centered, strum and whammy at 80, tilt level */
    static const Uint8 rest[SDL_GHLIOS_REPORT_SIZE] = {
        0x00, 0x00, 0x0F, 0x00, 0x80, 0x00, 0x80, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80
    };
    Uint8 report[SDL_GHLIOS_REPORT_SIZE];
    SDL_BLEAdvertisement ad;
    SDL_Gamepad *gamepad = NULL;
    SDL_JoystickID id;
    int link;

    DT_Begin("e", "Guitar Hero Live guitar type");
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Ble Guitar");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_SUBSCRIBE, -1, 1, DT_WAIT_MS), "no subscription followed the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    id = DT_StreamUntilJoystick(link, SDL_GHLIOS_INPUT, rest, sizeof(rest));
    if (!DT_CHECK(id != 0, "no joystick after the first report")) {
        goto done;
    }
    DT_CHECK(SDL_GetJoystickTypeForID(id) == SDL_JOYSTICK_TYPE_GUITAR, "SDL_GetJoystickTypeForID is %d, expected the guitar's %d",
             (int)SDL_GetJoystickTypeForID(id), (int)SDL_JOYSTICK_TYPE_GUITAR);
    DT_CheckIdentity(__LINE__, id, "Guitar Hero Live Guitar (iOS)", SDL_JOYSTICK_TYPE_GUITAR, true);
    DT_CheckGUID(__LINE__, id, 0, 0, "GHL00 Guitar Hero Live Guitar (iOS)", SDL_JOYSTICK_TYPE_GUITAR);
    gamepad = SDL_OpenGamepad(id);
    if (!DT_CHECK(gamepad != NULL, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    DT_CheckMapping(__LINE__, gamepad, mapping, DT_COUNT(mapping));
    SDL_memcpy(report, rest, sizeof(report));
    report[4] = 0xFF; /* Strum down */
    DT_CHECK(DT_Push(link, SDL_GHLIOS_INPUT, report, sizeof(report)), "the input characteristic has no callback");
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_DPAD_DOWN, true, DT_WAIT_MS), "strum down did not reach the D-pad");
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY, 32767, DT_WAIT_MS), "left Y %d on strum down", SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFTY));

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (f): the right half of a Zwift Play on the plain handshake */
static void ScenarioZwift(void)
{
    static const Uint64 address = 0xF1D7329A4C60;
    static const Uint8 ride_on[6] = { 0x52, 0x69, 0x64, 0x65, 0x4F, 0x6E };
    static const Uint8 ride_on_play[8] = { 0x52, 0x69, 0x64, 0x65, 0x4F, 0x6E, 0x01, 0x04 };
    static const Uint8 type[3] = { SDL_ZWIFT_PLAY_RIGHT, 0x4C, 0x60 };
    static const DT_Step startup[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_ZWIFT_ASYNC, SDL_BLE_CCCD_NOTIFY), DT_SUB(SDL_ZWIFT_SYNC_TX, SDL_BLE_CCCD_INDICATE),
        DT_WRITE(SDL_ZWIFT_SYNC_RX)
    };
    static const char *const mapping[] = {
        "a:b0", "b:b1", "x:b2", "y:b3", "start:b6", "rightshoulder:b10", "rightx:a2", "righttrigger:a5"
    };
    Uint8 a[32], lever[32], pull[32];
    size_t a_length, lever_length, pull_length;
    SDL_BLEAdvertisement ad;
    SDL_Gamepad *gamepad = NULL;
    SDL_JoystickID id;
    int link;

    DT_Begin("f", "Zwift Play right half, plain handshake");
    a_length = DT_Hex(dt_zwift_a, a, sizeof(a));
    lever_length = DT_Hex(dt_zwift_lever, lever, sizeof(lever));
    pull_length = DT_Hex(dt_zwift_pull, pull, sizeof(pull));
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Zwift Play");
    DT_AdService(&ad, "00000001-19ca-4651-86e5-fa29dcdd09d1");
    DT_AdManufacturer(&ad, 0x094A, type, (Uint8)sizeof(type));
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_WRITE, -1, 1, DT_WAIT_MS), "no RideOn followed the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    DT_CheckSteps(__LINE__, link, startup, DT_COUNT(startup), true);
    DT_CheckWrite(__LINE__, link, 0, SDL_ZWIFT_SYNC_RX, ride_on, sizeof(ride_on), false);

    DT_CHECK(DT_Push(link, SDL_ZWIFT_SYNC_TX, ride_on_play, sizeof(ride_on_play)), "SYNC_TX has no callback");
    id = DT_StreamUntilJoystick(link, SDL_ZWIFT_ASYNC, a, a_length);
    if (!DT_CHECK(id != 0, "no joystick after the first key pad message")) {
        goto done;
    }
    DT_CheckIdentity(__LINE__, id, "Zwift Play (R)", SDL_JOYSTICK_TYPE_GAMEPAD, true);
    DT_CheckGUID(__LINE__, id, 0, 0, "ZWF02 Zwift Play (R)", SDL_JOYSTICK_TYPE_GAMEPAD);
    gamepad = SDL_OpenGamepad(id);
    if (!DT_CHECK(gamepad != NULL, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    DT_CheckMapping(__LINE__, gamepad, mapping, DT_COUNT(mapping));
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_EAST, true, DT_WAIT_MS), "A did not reach East");
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 0, DT_WAIT_MS), "the right trigger reads %d at rest",
             SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    DT_CHECK(DT_Push(link, SDL_ZWIFT_ASYNC, pull, pull_length), "ASYNC has no callback");
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767, DT_WAIT_MS), "the right trigger reads %d on a full pull",
             SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    DT_CHECK(!SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_EAST), "East stayed down");
    DT_CHECK(DT_Push(link, SDL_ZWIFT_ASYNC, lever, lever_length), "ASYNC has no callback");
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTX, 31128, DT_WAIT_MS), "right X %d with the lever at 95",
             SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTX));
    DT_CHECK(DT_Count(FAKE_WRITE, link) == 1, "%d writes, expected RideOn alone", DT_Count(FAKE_WRITE, link));

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (g): the Myo as a plain joystick, and its closing writes when
   SDL quits */
static void ScenarioMyo(void)
{
    static const Uint64 address = 0xC8E2F47B1A09;
    static const Uint8 set_mode[5] = { 0x01, 0x03, 0x00, 0x03, 0x01 };
    static const Uint8 never_sleep[3] = { 0x09, 0x01, 0x01 };
    static const Uint8 unlock_hold[3] = { 0x0A, 0x01, 0x02 };
    static const Uint8 normal_sleep[3] = { 0x09, 0x01, 0x00 };
    static const Uint8 lock[3] = { 0x0A, 0x01, 0x00 };
    /* Orientation W 1, the accelerometer at 1 g on Y */
    static const Uint8 imu[SDL_MYO_IMU_SIZE] = { 0x00, 0x40, 0, 0, 0, 0, 0, 0, 0x00, 0x00, 0x00, 0x08 };
    static const Uint8 fist[SDL_MYO_CLASSIFIER_SIZE] = { 0x03, 0x01, 0x00 };
    static const DT_Step startup[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_MYO_IMU, SDL_BLE_CCCD_NOTIFY), DT_SUB(SDL_MYO_CLASSIFIER, SDL_BLE_CCCD_INDICATE),
        DT_SUB(SDL_MYO_MOTION, SDL_BLE_CCCD_INDICATE), DT_SUB(SDL_MYO_BATTERY, SDL_BLE_CCCD_NOTIFY), DT_READ(SDL_MYO_BATTERY),
        DT_WRITE(SDL_MYO_COMMAND), DT_WRITE(SDL_MYO_COMMAND), DT_WRITE(SDL_MYO_COMMAND)
    };
    SDL_BLEAdvertisement ad;
    SDL_Joystick *joystick = NULL;
    SDL_JoystickID id;
    char *mapping;
    int link = -1, writes = 0;

    DT_Begin("g", "Myo as a plain joystick, closing writes on SDL_Quit");
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    /* The name is writable, so any name will do */
    DT_Ad(&ad, address, SDL_BLE_AD_SCAN_RESPONSE, "Lab Armband 7");
    DT_AdService(&ad, "d5060001-a904-deb9-4748-2c7f4a124842");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_WRITE, -1, 3, DT_WAIT_MS), "the three start-up writes did not follow the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    DT_CheckSteps(__LINE__, link, startup, DT_COUNT(startup), true);
    DT_CheckWrite(__LINE__, link, 0, SDL_MYO_COMMAND, set_mode, sizeof(set_mode), true);
    DT_CheckWrite(__LINE__, link, 1, SDL_MYO_COMMAND, never_sleep, sizeof(never_sleep), true);
    DT_CheckWrite(__LINE__, link, 2, SDL_MYO_COMMAND, unlock_hold, sizeof(unlock_hold), true);

    id = DT_StreamUntilJoystick(link, SDL_MYO_IMU, imu, sizeof(imu));
    if (!DT_CHECK(id != 0, "no joystick after the first IMU value")) {
        goto done;
    }
    DT_CheckIdentity(__LINE__, id, "Thalmic Myo Armband", SDL_JOYSTICK_TYPE_UNKNOWN, false);
    DT_CheckGUID(__LINE__, id, 0, 0, "MYO00 Thalmic Myo Armband", SDL_JOYSTICK_TYPE_UNKNOWN);
    mapping = SDL_GetGamepadMappingForID(id);
    DT_CHECK(mapping == NULL, "the Myo has the mapping %s", mapping ? mapping : "");
    SDL_free(mapping);
    joystick = SDL_OpenJoystick(id);
    if (!DT_CHECK(joystick != NULL, "SDL_OpenJoystick failed: %s", SDL_GetError())) {
        goto done;
    }
    DT_CHECK(SDL_GetNumJoystickButtons(joystick) == 5 && SDL_GetNumJoystickAxes(joystick) == 3 && SDL_GetNumJoystickHats(joystick) == 0,
             "%d buttons, %d axes, %d hats", SDL_GetNumJoystickButtons(joystick), SDL_GetNumJoystickAxes(joystick),
             SDL_GetNumJoystickHats(joystick));
    DT_CHECK(DT_Push(link, SDL_MYO_CLASSIFIER, fist, sizeof(fist)), "the classifier has no callback");
    DT_CHECK(DT_WaitJoystickButton(joystick, SDL_MYO_BUTTON_FIST, true, DT_WAIT_MS), "the fist did not reach button 0");
    writes = DT_Count(FAKE_WRITE, link);

done:
    if (joystick) {
        SDL_CloseJoystick(joystick);
    }
    DT_Stop();
    if (link >= 0 && writes > 0) {
        DT_CheckWrite(__LINE__, link, writes, SDL_MYO_COMMAND, normal_sleep, sizeof(normal_sleep), true);
        DT_CheckWrite(__LINE__, link, writes + 1, SDL_MYO_COMMAND, lock, sizeof(lock), true);
        DT_CHECK(DT_Count(FAKE_WRITE, link) == writes + 2, "%d writes on SDL_Quit, expected 2", DT_Count(FAKE_WRITE, link) - writes);
        DT_CHECK(DT_Position(FAKE_CLOSE, link, 0, NULL) >= 0 &&
                     DT_Position(FAKE_WRITE, link, writes + 1, NULL) < DT_Position(FAKE_CLOSE, link, 0, NULL),
                 "the link closed before the closing writes, or never");
    }
    DT_End();
}

/* Scenario (h): link loss removes the joystick, and the next advertisement
   brings it back with a new instance ID and the same serial */
static void ScenarioLinkLoss(void)
{
    static const Uint64 address = 0x5EA107C3B299;
    static const DT_Step startup[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_POKEBALL_INPUT, SDL_BLE_CCCD_NOTIFY),
        DT_SUB(SDL_POKEBALL_BATTERY, SDL_BLE_CCCD_NOTIFY), DT_READ(SDL_POKEBALL_BATTERY)
    };
    static const Uint8 rest[SDL_POKEBALL_REPORT_SIZE] = { 0x00, 0x00, 0x00, 0x07, 0x6C };
    Uint8 press[SDL_POKEBALL_REPORT_SIZE];
    char serial[32];
    const char *text;
    SDL_BLEAdvertisement ad;
    SDL_Gamepad *gamepad = NULL;
    SDL_JoystickID first, second;
    Uint64 start;
    int link, relink;

    DT_Begin("h", "link loss and reconnect");
    SDL_memcpy(press, rest, sizeof(press));
    press[1] = 0x02; /* The stick press */
    serial[0] = '\0';
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "no battery read followed the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    first = DT_StreamUntilJoystick(link, SDL_POKEBALL_INPUT, rest, sizeof(rest));
    if (!DT_CHECK(first != 0, "no joystick after the first report")) {
        goto done;
    }
    gamepad = SDL_OpenGamepad(first);
    if (!DT_CHECK(gamepad != NULL, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    text = SDL_GetGamepadSerial(gamepad);
    SDL_strlcpy(serial, text ? text : "", sizeof(serial));
    DT_CHECK(SDL_strcmp(serial, "5ea107c3b299") == 0, "serial \"%s\"", serial);
    DT_CHECK(DT_Push(link, SDL_POKEBALL_INPUT, press, sizeof(press)), "the input characteristic has no callback");
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_SOUTH, true, DT_WAIT_MS), "the stick press did not reach South");

    /* The link drops */
    DT_CHECK(DT_LoseLink(link), "Open received no atomic for link loss");
    DT_CHECK(DT_WaitNoJoystick(DT_WAIT_MS), "the joystick stayed after the link dropped");
    DT_CHECK(!SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_SOUTH), "South stayed down after the link dropped");
    DT_CHECK(DT_WaitCalls(FAKE_CLOSE, link, 1, DT_WAIT_MS), "the lost link was not closed");
    SDL_CloseGamepad(gamepad);
    gamepad = NULL;

    /* The device advertises again, as the watcher reports it repeatedly */
    start = SDL_GetTicks();
    while (DT_Count(FAKE_OPEN, -1) < 2 && !DT_Expired(start, DT_WAIT_MS)) {
        DT_Advertise(&ad);
        DT_PumpFor(20);
    }
    if (!DT_CHECK(DT_Count(FAKE_OPEN, -1) == 2, "%d connects, expected a reconnect", DT_Count(FAKE_OPEN, -1))) {
        goto done;
    }
    relink = DT_Link(address);
    DT_CHECK(relink != link, "the reconnect reused link %d", link);
    DT_CHECK(DT_WaitCalls(FAKE_READ, relink, 1, DT_WAIT_MS), "the start-up did not run again");
    DT_CheckSteps(__LINE__, relink, startup, DT_COUNT(startup), true);
    second = DT_StreamUntilJoystick(relink, SDL_POKEBALL_INPUT, rest, sizeof(rest));
    if (!DT_CHECK(second != 0, "no joystick after the reconnect")) {
        goto done;
    }
    DT_CHECK(second != first, "the reconnect kept instance ID %" SDL_PRIu32, first);
    gamepad = SDL_OpenGamepad(second);
    if (!DT_CHECK(gamepad != NULL, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    text = SDL_GetGamepadSerial(gamepad);
    DT_CHECK(text && SDL_strcmp(text, serial) == 0, "serial \"%s\" after the reconnect, \"%s\" before", text ? text : "(null)", serial);

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (i): SDL_Quit returns promptly while an Open blocks */
static void ScenarioQuitWhileOpening(void)
{
    SDL_BLEAdvertisement ad;
    FakeConfig config;
    Uint64 start;
    int elapsed, entered = 0, links;

    DT_Begin("i", "SDL_Quit while an Open blocks");
    DT_GetConfig(&config);
    config.open_blocks = true;
    DT_SetConfig(&config);
    if (DT_StartListening(NULL)) {
        DT_Ad(&ad, 0x7FA3B2C1D0E9, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
        DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
        start = SDL_GetTicks();
        while (!DT_Expired(start, DT_WAIT_MS)) {
            SDL_LockMutex(fake.mutex);
            entered = fake.opens_entered;
            SDL_UnlockMutex(fake.mutex);
            if (entered) {
                break;
            }
            DT_Pump();
        }
        DT_CHECK(entered == 1, "%d Open calls began", entered);
        DT_PumpFor(50);
    }
    elapsed = DT_Stop();
    DT_CHECK(elapsed < DT_CANCEL_LIMIT_MS, "SDL_Quit took %d ms while an Open blocked", elapsed);
    SDL_LockMutex(fake.mutex);
    links = fake.nlinks;
    SDL_UnlockMutex(fake.mutex);
    DT_CHECK(links == 0, "a canceled Open left %d links", links);
    DT_End();
}

/* Scenario (j): the hints apply at any time. The transport's runtime starts
   in SDL_Init whatever the hints say, on the thread that runs SDL_Init, and
   quits in SDL_Quit on the same thread. With SDL_JOYSTICK_BLE unset the
   listener does not start. Turning the hint or one family's hint on later
   adds it at the next joystick update, from whatever thread runs that,
   turning every family off removes the listener and logs what it heard, as
   counts, and SDL_Quit leaves every start balanced. */
static void DT_SW2Ad(SDL_BLEAdvertisement *ad, Uint64 address, Uint16 product);

static void ScenarioHintOff(void)
{
    static const Uint8 samsung[2] = { 0x01, 0x00 };
    char line[256], expected[256];
    SDL_BLEAdvertisement ad;
    const char *value;
    size_t i;
    int lines;
    int nbranches = 0;

    DT_Begin("j", "hints at any time, the listener, its filter branches and its counts");
    value = SDL_GetHint(DT_HINT_BLE);
    DT_CHECK(value == NULL, "SDL_JOYSTICK_BLE is \"%s\" before the test sets it, from the environment", value ? value : "");
    if (DT_Start(NULL, NULL)) {
        DT_CHECK(DT_Count(FAKE_INIT, -1) == 1, "SDL_BLEGATT_Init ran %d times in SDL_Init with SDL_JOYSTICK_BLE unset",
                 DT_Count(FAKE_INIT, -1));
        DT_PumpFor(DT_QUIET_MS);
        DT_CHECK(DT_Count(FAKE_ADD_LISTENER, -1) == 0, "the listener was added with SDL_JOYSTICK_BLE unset");

        /* On after SDL_Init, with SDL's joystick update on another thread:
           the listener starts on the transport SDL_Init started, and DT_Stop
           checks where that ran */
        DT_SetHint(DT_HINT_BLE, "1");
        DT_CHECK(DT_WaitListenerElsewhere(true, DT_WAIT_MS), "no listener after SDL_JOYSTICK_BLE turned on after SDL_Init");
        DT_CHECK(DT_Count(FAKE_INIT, -1) == 1, "SDL_BLEGATT_Init ran %d times", DT_Count(FAKE_INIT, -1));
        /* The listener brings the branches of every family's deciding keys */
        DT_CHECK(DT_BranchesAre(NULL, &nbranches), "the listener brought %d filter branches, not the builder's for every family",
                 nbranches);

        /* Two advertisements that match no family, a name and Samsung's
           company alone, then a Poke Ball that connects */
        DT_Ad(&ad, 0x0A1B2C3D4E5F, SDL_BLE_AD_ADVERTISEMENT, "Office Mouse");
        DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
        DT_Ad(&ad, 0x0A1B2C3D4E60, SDL_BLE_AD_ADVERTISEMENT, NULL);
        DT_AdManufacturer(&ad, 0x0075, samsung, (Uint8)sizeof(samsung));
        DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
        DT_Ad(&ad, 0x0A1B2C3D4E61, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
        DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
        DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "the Poke Ball did not connect");
        DT_CHECK(DT_Count(FAKE_OPEN, -1) == 1, "%d connects from one matching advertisement", DT_Count(FAKE_OPEN, -1));

        /* Off: the connection stops, the listener goes and the log counts
           the three advertisements and the one connection */
        lines = DT_WatchLog(NULL, 0);
        DT_SetHint(DT_HINT_BLE, "0");
        DT_CHECK(DT_WaitListener(false, DT_WAIT_MS), "the listener stayed after SDL_JOYSTICK_BLE turned off");
        DT_CHECK(DT_WaitCalls(FAKE_CLOSE, -1, 1, DT_WAIT_MS), "the Poke Ball stayed connected with its family off");
        SDL_strlcpy(expected, "BLE GATT: stopped watching advertisements after 3 advertisements, 1 connections", sizeof(expected));
        if (DT_CHECK(DT_WatchLog(line, sizeof(line)) == lines + 1, "no line when the driver stopped watching")) {
            DT_CHECK(SDL_strcmp(line, expected) == 0, "the driver logged \"%s\", expected \"%s\"", line, expected);
        }

        /* On again: the listener comes back on the running transport */
        DT_SetHint(DT_HINT_BLE, "1");
        DT_CHECK(DT_WaitListener(true, DT_WAIT_MS), "no listener after SDL_JOYSTICK_BLE turned on again");
        DT_CHECK(DT_Count(FAKE_INIT, -1) == 1, "SDL_BLEGATT_Init ran %d times", DT_Count(FAKE_INIT, -1));
        DT_CHECK(DT_Count(FAKE_ADD_LISTENER, -1) == 2, "the listener was added %d times", DT_Count(FAKE_ADD_LISTENER, -1));
    }
    /* SDL_Quit with the hint on: one Init, one Quit, two listeners removed */
    DT_Stop();

    /* One family's hint on after SDL_Init is enough, and the listener stays
       until every family is off */
    Fake_Reset();
    if (DT_Start(NULL, NULL)) {
        bool families[SDL_BLE_FAMILY_COUNT];

        DT_SetHint(dt_family_hints[SDL_BLE_FAMILY_MYO], "1");
        DT_CHECK(DT_WaitListener(true, DT_WAIT_MS), "no listener after the Myo's hint turned on");
        /* The Myo's branches alone (hifihedgehog/SDL#55) */
        SDL_zeroa(families);
        families[SDL_BLE_FAMILY_MYO] = true;
        DT_CHECK(DT_BranchesAre(families, &nbranches), "the listener brought %d filter branches, not the Myo's", nbranches);
        DT_SetHint(DT_HINT_BLE, "1");
        DT_CHECK(DT_WaitCalls(FAKE_UPDATE_LISTENER, -1, 1, DT_WAIT_MS), "the listener kept the Myo's branches with every family on");
        DT_SetHint(dt_family_hints[SDL_BLE_FAMILY_MYO], "0");
        DT_CHECK(DT_WaitCalls(FAKE_UPDATE_LISTENER, -1, 2, DT_WAIT_MS), "the listener kept the Myo's branches with the Myo off");
        DT_PumpFor(DT_QUIET_MS);
        DT_CHECK(DT_ListenerPresent(), "the listener went although six families stay on");
        DT_CHECK(DT_Count(FAKE_ADD_LISTENER, -1) == 1, "the listener was added %d times", DT_Count(FAKE_ADD_LISTENER, -1));
        DT_CHECK(DT_Count(FAKE_UPDATE_LISTENER, -1) == 2, "the listener took new branches %d times for two changes",
                 DT_Count(FAKE_UPDATE_LISTENER, -1));
        /* Every family but the Myo: a new set, without the Myo's branches */
        SDL_memset(families, 1, sizeof(families));
        families[SDL_BLE_FAMILY_MYO] = false;
        DT_CHECK(DT_BranchesAre(families, &nbranches), "the listener brought %d filter branches, not those of every family but the Myo",
                 nbranches);
        DT_SetHint(DT_HINT_BLE, "0");
        DT_CHECK(DT_WaitListener(false, DT_WAIT_MS), "the listener stayed with every family off");
    }
    DT_Stop();

    /* The driver on with every family off: the runtime alone, no listener */
    Fake_Reset();
    for (i = 0; i < SDL_arraysize(dt_family_hints); ++i) {
        DT_SetHint(dt_family_hints[i], "0");
    }
    if (DT_Start("1", NULL)) {
        DT_PumpFor(DT_QUIET_MS);
        DT_CHECK(DT_Count(FAKE_INIT, -1) == 1, "SDL_BLEGATT_Init ran %d times with every family off", DT_Count(FAKE_INIT, -1));
        DT_CHECK(DT_Count(FAKE_ADD_LISTENER, -1) == 0, "the listener was added with every family off");
    }
    DT_Stop();
    DT_End();
}

/* Connects a Zwift Play half of that type byte: the advertisement, the
   RideOn write, the reply and idle messages until count joysticks are
   present. Returns the new joystick, 0 on failure, and the link in *link. */
static SDL_JoystickID DT_ConnectZwiftHalf(Uint64 address, Uint8 type, const Uint8 *idle, size_t idle_length, int count,
                                          SDL_JoystickID other, int *link)
{
    static const Uint8 ride_on_play[8] = { 0x52, 0x69, 0x64, 0x65, 0x4F, 0x6E, 0x01, 0x04 };
    const Uint8 data[3] = { type, (Uint8)(address >> 8), (Uint8)address };
    const int writes = DT_Count(FAKE_WRITE, -1);
    SDL_BLEAdvertisement ad;

    *link = -1;
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Zwift Play");
    DT_AdService(&ad, "00000001-19ca-4651-86e5-fa29dcdd09d1");
    DT_AdManufacturer(&ad, 0x094A, data, (Uint8)sizeof(data));
    if (!DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement of type %02X", type) ||
        !DT_CHECK(DT_WaitCalls(FAKE_WRITE, -1, writes + 1, DT_WAIT_MS), "no RideOn followed the advertisement of type %02X", type)) {
        return 0;
    }
    *link = DT_Link(address);
    DT_CHECK(DT_Push(*link, SDL_ZWIFT_SYNC_TX, ride_on_play, sizeof(ride_on_play)), "SYNC_TX has no callback");
    return DT_StreamUntilJoysticks(*link, SDL_ZWIFT_ASYNC, idle, idle_length, count, other);
}

/* Scenario (k): both halves of a Zwift Play in one session. By name alone
   their GUIDs shared all but the CRC, and the half connected second took the
   first half's mapping and name. Each half keeps its own here, the right
   half's South reaches its gamepad, and a first trigger reading near the
   middle does not become the trigger's rest. */
static void ScenarioZwiftHalves(void)
{
    static const Uint64 left_address = 0xF1D7329A4C61;
    static const Uint64 right_address = 0xF1D7329A4C62;
    static const char left_idle[] = "07 08 01 10 01 18 01 20 01 28 01 30 01 38 01 40 00 48 00";
    static const char right_idle[] = "07 08 00 10 01 18 01 20 01 28 01 30 01 38 01 40 00 48 00";
    static const char right_south[] = "07 08 00 10 01 18 01 20 01 28 00 30 01 38 01 40 00 48 00";
    /* A pull of 50, zigzag 100: the trigger axis at -1, 16383 on the gamepad */
    static const char right_half_pull[] = "07 08 00 10 01 18 01 20 01 28 01 30 01 38 01 40 00 48 64";
    static const char *const left_mapping[] = {
        "back:b4", "leftshoulder:b9", "dpup:b11", "dpdown:b12", "dpleft:b13", "dpright:b14", "leftx:a0", "lefttrigger:a4"
    };
    static const char *const right_mapping[] = {
        "a:b0", "b:b1", "x:b2", "y:b3", "start:b6", "rightshoulder:b10", "rightx:a2", "righttrigger:a5"
    };
    Uint8 message[32];
    size_t length;
    SDL_Gamepad *left = NULL, *right = NULL;
    SDL_JoystickID left_id, right_id;
    SDL_GUID left_guid, right_guid;
    const char *name;
    Sint16 rest = 0;
    int left_link, right_link;

    DT_Begin("k", "both Zwift Play halves, their GUIDs, names and mappings, and a trigger's rest");
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    length = DT_Hex(left_idle, message, sizeof(message));
    left_id = DT_ConnectZwiftHalf(left_address, SDL_ZWIFT_PLAY_LEFT, message, length, 1, 0, &left_link);
    if (!DT_CHECK(left_id != 0, "no joystick for the left half")) {
        goto done;
    }
    length = DT_Hex(right_idle, message, sizeof(message));
    right_id = DT_ConnectZwiftHalf(right_address, SDL_ZWIFT_PLAY_RIGHT, message, length, 2, left_id, &right_link);
    if (!DT_CHECK(right_id != 0, "no second joystick for the right half")) {
        goto done;
    }
    DT_CheckIdentity(__LINE__, left_id, "Zwift Play (L)", SDL_JOYSTICK_TYPE_GAMEPAD, true);
    DT_CheckIdentity(__LINE__, right_id, "Zwift Play (R)", SDL_JOYSTICK_TYPE_GAMEPAD, true);
    DT_CheckGUID(__LINE__, left_id, 0, 0, "ZWF03 Zwift Play (L)", SDL_JOYSTICK_TYPE_GAMEPAD);
    DT_CheckGUID(__LINE__, right_id, 0, 0, "ZWF02 Zwift Play (R)", SDL_JOYSTICK_TYPE_GAMEPAD);
    left_guid = SDL_GetJoystickGUIDForID(left_id);
    right_guid = SDL_GetJoystickGUIDForID(right_id);
    SDL_SetJoystickGUIDCRC(&left_guid, 0);
    SDL_SetJoystickGUIDCRC(&right_guid, 0);
    DT_CHECK(SDL_memcmp(left_guid.data, right_guid.data, sizeof(left_guid.data)) != 0,
             "the halves share one GUID once the CRC is cleared");

    left = SDL_OpenGamepad(left_id);
    right = SDL_OpenGamepad(right_id);
    if (!DT_CHECK(left && right, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    name = SDL_GetGamepadName(left);
    DT_CHECK(name && SDL_strcmp(name, "Zwift Play (L)") == 0, "the left gamepad is named \"%s\"", name ? name : "(null)");
    name = SDL_GetGamepadName(right);
    DT_CHECK(name && SDL_strcmp(name, "Zwift Play (R)") == 0, "the right gamepad is named \"%s\"", name ? name : "(null)");
    DT_CheckMapping(__LINE__, left, left_mapping, DT_COUNT(left_mapping));
    DT_CheckMapping(__LINE__, right, right_mapping, DT_COUNT(right_mapping));

    length = DT_Hex(right_south, message, sizeof(message));
    DT_CHECK(DT_Push(right_link, SDL_ZWIFT_ASYNC, message, length), "ASYNC has no callback");
    DT_CHECK(DT_WaitButton(right, SDL_GAMEPAD_BUTTON_SOUTH, true, DT_WAIT_MS), "the right half's South did not reach its gamepad");
    DT_CHECK(!SDL_GetGamepadButton(left, SDL_GAMEPAD_BUTTON_SOUTH), "the right half's South reached the left gamepad");

    /* The trigger's first reading off its rest is near the middle. The rest
       stays -32768, and the reading arrives whole. */
    length = DT_Hex(right_half_pull, message, sizeof(message));
    DT_CHECK(DT_Push(right_link, SDL_ZWIFT_ASYNC, message, length), "ASYNC has no callback");
    DT_CHECK(DT_WaitJoystickAxis(SDL_GetGamepadJoystick(right), SDL_BLE_AXIS_RIGHT_TRIGGER, -1, DT_WAIT_MS),
             "the trigger axis reads %d, expected -1", SDL_GetJoystickAxis(SDL_GetGamepadJoystick(right), SDL_BLE_AXIS_RIGHT_TRIGGER));
    DT_CHECK(SDL_GetJoystickAxisInitialState(SDL_GetGamepadJoystick(right), SDL_BLE_AXIS_RIGHT_TRIGGER, &rest) && rest == -32768,
             "the trigger's rest is %d, expected -32768", rest);
    DT_CHECK(SDL_GetGamepadAxis(right, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) == 16383, "the right trigger reads %d, expected 16383",
             SDL_GetGamepadAxis(right, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));

done:
    if (left) {
        SDL_CloseGamepad(left);
    }
    if (right) {
        SDL_CloseGamepad(right);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (l): every family and variant the tables allow gets its own GUID
   once the CRC is cleared, as SDL's mapping lookup compares them, and each
   GUID is the one its key names, the family's code, the variant as two hex
   digits and the name. A manufacturer key with types allows each type, one
   without types any first data byte, and every other key variant 0.
   Corroborating keys never match alone. */
static void ScenarioGUIDs(void)
{
    /* The codes, in the order of SDL_BLE_Families, written out here so a
       change to a shipped GUID fails the test */
    static const char *const codes[SDL_BLE_FAMILY_COUNT] = { "PBP", "DAY", "GVR", "OGO", "GHL", "ZWF", "MYO" };
    static SDL_GUID guids[SDL_BLE_FAMILY_COUNT * 256];
    static int owners[SDL_BLE_FAMILY_COUNT * 256];
    char text[33], other[33], key[80];
    int nguids = 0, family, variant, k, t, g;

    DT_Begin("l", "a distinct GUID for every family and variant");
    for (family = 0; family < SDL_BLE_FAMILY_COUNT; ++family) {
        const SDL_BLEFamily *table = SDL_BLE_Families[family];
        bool allowed[256];

        SDL_zeroa(allowed);
        for (k = 0; k < table->nkeys && k < SDL_BLE_MAX_KEYS; ++k) {
            const SDL_BLEMatchKey *match = &table->keys[k];

            if (match->corroborating) {
                continue;
            }
            if (match->kind != SDL_BLE_KEY_MANUFACTURER) {
                allowed[0] = true;
            } else if (match->ntypes == 0) {
                for (variant = 0; variant < 256; ++variant) {
                    allowed[variant] = true;
                }
            } else {
                for (t = 0; t < match->ntypes && t < (int)SDL_arraysize(match->types); ++t) {
                    allowed[match->types[t]] = true;
                }
            }
        }
        for (variant = 0; variant < 256; ++variant) {
            SDL_BLEModuleContext context;
            SDL_BLESink sink;
            SDL_GUID guid;
            void *state;

            if (!allowed[variant]) {
                continue;
            }
            state = SDL_calloc(1, table->module->state_size);
            if (!DT_CHECK(state != NULL, "no memory for the %s module", table->name)) {
                continue;
            }
            SDL_zero(context);
            SDL_zero(sink);
            context.variant = (Uint8)variant;
            table->module->Reset(state, &sink, &context);
            {
                const SDL_BLEIdentity *identity = &((const SDL_BLEBase *)state)->identity;
                SDL_GUID expected;

                guid = BLEGATT_CreateGUID(family, (Uint8)variant, identity);
                (void)SDL_snprintf(key, sizeof(key), "%s%02X %s", codes[family], (unsigned int)variant, identity->name);
                expected = SDL_CreateJoystickGUID(SDL_HARDWARE_BUS_BLUETOOTH, identity->vendor, identity->product, 0, NULL, key,
                                                  'l', identity->type);
                SDL_GUIDToString(guid, text, sizeof(text));
                DT_CHECK(SDL_memcmp(guid.data, expected.data, sizeof(guid.data)) == 0, "%s variant %02X has GUID %s, not the one of \"%s\"",
                         table->name, variant, text, key);
                DT_CHECK(guid.data[14] == 'l' && guid.data[15] == identity->type, "%s variant %02X: signature 0x%02X and type %d",
                         table->name, variant, guid.data[14], guid.data[15]);
            }
            SDL_free(state);
            SDL_SetJoystickGUIDCRC(&guid, 0);
            for (g = 0; g < nguids; ++g) {
                if (SDL_memcmp(guid.data, guids[g].data, sizeof(guid.data)) == 0) {
                    SDL_GUIDToString(guid, text, sizeof(text));
                    SDL_GUIDToString(guids[g], other, sizeof(other));
                    DT_Check(false, __LINE__, "%s variant %02X has GUID %s, as %s variant %02X has %s", table->name, variant, text,
                             SDL_BLE_Families[owners[g] >> 8]->name, owners[g] & 0xFF, other);
                }
            }
            guids[nguids] = guid;
            owners[nguids] = (family << 8) | variant;
            ++nguids;
        }
    }
    /* Seven families, and the Zwift family's four types */
    DT_CHECK(nguids >= SDL_BLE_FAMILY_COUNT + 3, "%d family and variant pairs checked", nguids);
    DT_End();
}

/* Connects a Myo at the address and streams its IMU until its joystick
   appears. Returns the joystick, 0 on failure, and the link in *link. */
static SDL_JoystickID DT_ConnectMyo(Uint64 address, int *link)
{
    static const Uint8 imu[SDL_MYO_IMU_SIZE] = { 0x00, 0x40, 0, 0, 0, 0, 0, 0, 0x00, 0x00, 0x00, 0x08 };
    const int writes = DT_Count(FAKE_WRITE, -1);
    SDL_BLEAdvertisement ad;

    *link = -1;
    DT_Ad(&ad, address, SDL_BLE_AD_SCAN_RESPONSE, "Lab Armband 7");
    DT_AdService(&ad, "d5060001-a904-deb9-4748-2c7f4a124842");
    if (!DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement") ||
        !DT_CHECK(DT_WaitCalls(FAKE_WRITE, -1, writes + 3, DT_WAIT_MS), "the three start-up writes did not follow the advertisement")) {
        return 0;
    }
    *link = DT_Link(address);
    return DT_StreamUntilJoystick(*link, SDL_MYO_IMU, imu, sizeof(imu));
}

/* Scenario (m): the Myo's closing writes. SDL_Quit on a link that dies
   without a report abandons them once the grace has passed, a hint change
   lets slow ones finish, and a lost link gets none even when SDL_Quit comes
   right after the loss. */
static void ScenarioClosingWrites(void)
{
    static const Uint8 normal_sleep[3] = { 0x09, 0x01, 0x00 };
    static const Uint8 lock[3] = { 0x0A, 0x01, 0x00 };
    const int slow_ms = BLEGATT_CLOSE_GRACE_MS + 500;
    FakeConfig config;
    FakeCall call;
    Uint64 start;
    int link = -1, writes = 0, elapsed, i;

    DT_Begin("m", "closing writes: SDL_Quit bounds them, a hint change waits for them, a lost link gets none");

    /* SDL_Quit while every write hangs, as on a link that died unreported */
    if (DT_StartListening(NULL)) {
        if (DT_CHECK(DT_ConnectMyo(0xC8E2F47B1A10, &link) != 0, "no Myo joystick")) {
            writes = DT_Count(FAKE_WRITE, link);
            DT_GetConfig(&config);
            config.write_blocks = true;
            DT_SetConfig(&config);
        }
    }
    elapsed = DT_Stop();
    if (writes > 0) {
        DT_CHECK(elapsed >= BLEGATT_CLOSE_GRACE_MS - DT_TICK_SLACK_MS && elapsed < DT_CANCEL_LIMIT_MS,
                 "SDL_Quit took %d ms while the closing writes hung, expected the %d ms grace and little more", elapsed,
                 BLEGATT_CLOSE_GRACE_MS);
        DT_CHECK(DT_Count(FAKE_WRITE, link) == writes + 2, "%d closing writes, expected 2", DT_Count(FAKE_WRITE, link) - writes);
        for (i = 0; i < 2; ++i) {
            if (DT_Position(FAKE_WRITE, link, writes + i, &call) >= 0) {
                DT_CHECK(!call.result, "closing write %d was delivered to the dead link", i);
            }
        }
    }

    /* A hint change: the closing writes take longer than the grace and
       still finish */
    Fake_Reset();
    writes = 0;
    if (DT_StartListening(NULL)) {
        if (DT_CHECK(DT_ConnectMyo(0xC8E2F47B1A11, &link) != 0, "no Myo joystick")) {
            writes = DT_Count(FAKE_WRITE, link);
            DT_GetConfig(&config);
            config.write_delay_ms = slow_ms;
            DT_SetConfig(&config);
            start = SDL_GetTicks();
            DT_SetHint(dt_family_hints[SDL_BLE_FAMILY_MYO], "0");
            if (DT_CHECK(DT_WaitCalls(FAKE_CLOSE, link, 1, 2 * slow_ms + DT_WAIT_MS), "the Myo link stayed open after its hint turned off")) {
                DT_CheckWrite(__LINE__, link, writes, SDL_MYO_COMMAND, normal_sleep, sizeof(normal_sleep), true);
                DT_CheckWrite(__LINE__, link, writes + 1, SDL_MYO_COMMAND, lock, sizeof(lock), true);
                DT_CHECK(SDL_GetTicks() - start >= (Uint64)(2 * slow_ms - DT_TICK_SLACK_MS), "the closing writes ended after %d ms",
                         (int)(SDL_GetTicks() - start));
            }
        }
    }
    DT_Stop();

    /* SDL_Quit right after a loss: the lost link gets no closing write */
    Fake_Reset();
    writes = 0;
    if (DT_StartListening(NULL)) {
        if (DT_CHECK(DT_ConnectMyo(0xC8E2F47B1A12, &link) != 0, "no Myo joystick")) {
            writes = DT_Count(FAKE_WRITE, link);
            DT_CHECK(DT_LoseLink(link), "Open received no atomic for link loss");
        }
    }
    DT_Stop();
    if (writes > 0) {
        DT_CHECK(DT_Count(FAKE_WRITE, link) == writes, "%d closing writes went to the lost link", DT_Count(FAKE_WRITE, link) - writes);
    }
    DT_End();
}

/* Scenario (n): while the listener is in place, Detect has the transport
   check the watcher every BLEGATT_WATCHER_CHECK_MS, never sooner, and a
   stopped watcher starts again at the next check. Without a listener there
   is no check. */
static void ScenarioWatcherCheck(void)
{
    FakeCall added, previous, call;
    Uint64 start;
    int count, restarts = 0, i;

    DT_Begin("n", "the watcher check while listening");
    if (!DT_Start(NULL, NULL)) {
        goto done;
    }
    DT_PumpFor(BLEGATT_WATCHER_CHECK_MS + DT_QUIET_MS);
    DT_CHECK(DT_Count(FAKE_CHECK_WATCHER, -1) == 0, "%d watcher checks without a listener", DT_Count(FAKE_CHECK_WATCHER, -1));

    DT_SetHint(DT_HINT_BLE, "1");
    if (!DT_CHECK(DT_WaitListener(true, DT_WAIT_MS), "no listener after SDL_JOYSTICK_BLE turned on")) {
        goto done;
    }
    DT_PumpFor(2 * BLEGATT_WATCHER_CHECK_MS + DT_QUIET_MS);
    count = DT_Count(FAKE_CHECK_WATCHER, -1);
    DT_CHECK(count >= 2, "%d watcher checks in %d ms of listening", count, 2 * BLEGATT_WATCHER_CHECK_MS + DT_QUIET_MS);
    if (DT_Position(FAKE_ADD_LISTENER, -1, 0, &added) >= 0) {
        previous = added;
        for (i = 0; i < count; ++i) {
            if (DT_Position(FAKE_CHECK_WATCHER, -1, i, &call) < 0) {
                break;
            }
            DT_CHECK(call.time_ns - previous.time_ns >= SDL_MS_TO_NS(BLEGATT_WATCHER_CHECK_MS - DT_TICK_SLACK_MS),
                     "watcher check %d came %" SDL_PRIu64 " ms after the one before", i,
                     SDL_NS_TO_MS(call.time_ns - previous.time_ns));
            previous = call;
        }
    }

    /* A stopped watcher starts again at the next check */
    SDL_LockMutex(fake.mutex);
    fake.watcher_aborted = true;
    SDL_UnlockMutex(fake.mutex);
    start = SDL_GetTicks();
    for (;;) {
        SDL_LockMutex(fake.mutex);
        restarts = fake.watcher_restarts;
        SDL_UnlockMutex(fake.mutex);
        if (restarts != 0 || DT_Expired(start, BLEGATT_WATCHER_CHECK_MS + DT_WAIT_MS)) {
            break;
        }
        DT_Pump();
    }
    DT_CHECK(restarts == 1, "%d watcher restarts after the watcher stopped", restarts);

    /* No check once the listener is gone */
    DT_SetHint(DT_HINT_BLE, "0");
    DT_CHECK(DT_WaitListener(false, DT_WAIT_MS), "the listener stayed after SDL_JOYSTICK_BLE turned off");
    count = DT_Count(FAKE_CHECK_WATCHER, -1);
    DT_PumpFor(BLEGATT_WATCHER_CHECK_MS + DT_QUIET_MS);
    DT_CHECK(DT_Count(FAKE_CHECK_WATCHER, -1) == count, "%d watcher checks without a listener",
             DT_Count(FAKE_CHECK_WATCHER, -1) - count);

done:
    DT_Stop();
    DT_End();
}

static int dt_assertions;

static SDL_AssertState SDLCALL DT_CountAssertion(const SDL_AssertData *data, void *userdata)
{
    (void)data;
    (void)userdata;
    ++dt_assertions;
    return SDL_ASSERTION_IGNORE;
}

/* Scenario (o): the executor's queue keeps its last slot for the
   disconnect. The session never fills it, so this fills it directly: one
   action too many is dropped, and the disconnect after it still fits. A
   debug build also reports the drop through SDL_assert, which is counted
   here and ignored. */
static void ScenarioExecutorQueue(void)
{
    BLEGATT_Connection *connection;
    SDL_BLEAction action, last;
    int i;

    DT_Begin("o", "the executor's last slot is the disconnect's");
    connection = (BLEGATT_Connection *)SDL_calloc(1, sizeof(*connection));
    if (!DT_CHECK(connection != NULL, "no memory")) {
        DT_End();
        return;
    }
    connection->mutex = SDL_CreateMutex();
    connection->exec_event = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (DT_CHECK(connection->mutex && connection->exec_event, "no mutex or event")) {
        dt_assertions = 0;
        SDL_SetAssertionHandler(DT_CountAssertion, NULL);
        SDL_zero(action);
        action.kind = SDL_BLE_ACTION_WRITE;
        for (i = 0; i < BLEGATT_EXEC_CAPACITY; ++i) {
            action.characteristic = (Uint8)i;
            BLEGATT_PostAction(connection, &action);
        }
        DT_CHECK(connection->exec_count == BLEGATT_EXEC_CAPACITY - 1, "%d actions queued, expected %d with the last slot kept",
                 connection->exec_count, BLEGATT_EXEC_CAPACITY - 1);
        SDL_zero(action);
        action.kind = SDL_BLE_ACTION_DISCONNECT;
        BLEGATT_PostAction(connection, &action);
        DT_CHECK(connection->exec_count == BLEGATT_EXEC_CAPACITY, "%d actions queued after the disconnect", connection->exec_count);
        last = connection->exec_actions[(connection->exec_head + connection->exec_count - 1) % BLEGATT_EXEC_CAPACITY];
        DT_CHECK(last.kind == SDL_BLE_ACTION_DISCONNECT, "the last queued action is %s, not the disconnect", SDL_BLE_ActionName(last.kind));
        SDL_SetAssertionHandler(NULL, NULL);
        printf("scenario (o): %d assertions reported the dropped action\n", dt_assertions);
    }
    if (connection->exec_event) {
        CloseHandle(connection->exec_event);
    }
    SDL_DestroyMutex(connection->mutex);
    SDL_free(connection);
    DT_End();
}

/* SDL's allocator, with one calloc size that can be made to fail and two
   blocks whose frees are counted. It is in place before SDL allocates
   anything and passes every call on to the functions SDL had, so every
   block keeps one allocator. */
static SDL_malloc_func dt_real_malloc;
static SDL_calloc_func dt_real_calloc;
static SDL_realloc_func dt_real_realloc;
static SDL_free_func dt_real_free;
static SDL_AtomicInt dt_failing_calloc; /* The byte count whose calloc fails, 0 for none */

static void *SDLCALL DT_Calloc(size_t count, size_t size)
{
    const int failing = SDL_GetAtomicInt(&dt_failing_calloc);

    if (failing > 0 && count * size == (size_t)failing) {
        return NULL;
    }
    return dt_real_calloc(count, size);
}

/* Two blocks whose frees are counted, for scenario (x) */
static void *dt_watch_inbox;
static void *dt_watch_state;
static SDL_AtomicInt dt_inbox_frees;
static SDL_AtomicInt dt_state_frees;

static void SDLCALL DT_Free(void *mem)
{
    if (mem) {
        if (mem == SDL_GetAtomicPointer(&dt_watch_inbox)) {
            SDL_AddAtomicInt(&dt_inbox_frees, 1);
        }
        if (mem == SDL_GetAtomicPointer(&dt_watch_state)) {
            SDL_AddAtomicInt(&dt_state_frees, 1);
        }
    }
    dt_real_free(mem);
}

static void DT_InstallAllocator(void)
{
    SDL_GetMemoryFunctions(&dt_real_malloc, &dt_real_calloc, &dt_real_realloc, &dt_real_free);
    SDL_SetMemoryFunctions(dt_real_malloc, DT_Calloc, dt_real_realloc, DT_Free);
}

/* The time before which the driver's host starts no session for the
   address. False when it holds no entry for it. */
static bool DT_HostUntil(Uint64 address, Uint64 *until)
{
    bool found = false;
    int i;

    SDL_LockMutex(blegatt_lock);
    for (i = 0; i < blegatt_host.count; ++i) {
        if (blegatt_host.entries[i].address == address) {
            *until = blegatt_host.entries[i].until;
            found = true;
        }
    }
    SDL_UnlockMutex(blegatt_lock);
    return found;
}

/* True while the driver's host holds a session for the address */
static bool DT_HostActive(Uint64 address)
{
    bool active;

    SDL_LockMutex(blegatt_lock);
    active = SDL_BLEHost_IsActive(&blegatt_host, address);
    SDL_UnlockMutex(blegatt_lock);
    return active;
}

/* Waits until the driver's host holds no session for the address, so the
   session's outcome has reached the host */
static bool DT_WaitHostIdle(Uint64 address, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (!DT_HostActive(address)) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

/* Scenario (p): how long an address waits. A change of the pairing hint
   lets an address that backed off under the old setting connect at its
   next advertisement, and a change of another hint does not. A failed
   connect holds the address SDL_BLE_CONNECT_RETRY_MS, however many
   advertisements come, and then it connects again. A connection the driver
   cannot create holds its address the same way. */
static void ScenarioRetries(void)
{
    static const Uint64 daydream = 0xD0B5C27A4E21, pokeball = 0xA4C138F1E2E4, starved = 0xA4C138F1E2E5;
    static const DT_Step refused[] = { DT_OPEN, DT_CLOSE };
    static const DT_Step paired[] = { DT_OPEN, DT_PAIR, DT_DISCOVER };
    static const DT_Step startup[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_POKEBALL_INPUT, SDL_BLE_CCCD_NOTIFY),
        DT_SUB(SDL_POKEBALL_BATTERY, SDL_BLE_CCCD_NOTIFY), DT_READ(SDL_POKEBALL_BATTERY)
    };
    SDL_BLEAdvertisement ad;
    FakeCall first, second;
    FakeConfig config;
    Uint64 failed, before, until = 0;
    bool switched = false;

    DT_Begin("p", "a pairing hint change ends a backoff, and a failed connect waits 5 s");

    /* An unbonded Daydream with pairing off backs off for 15 s */
    if (!DT_StartListening("0")) {
        goto done;
    }
    DT_Ad(&ad, daydream, SDL_BLE_AD_ADVERTISEMENT, "Daydream controller");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_CLOSE, -1, 1, DT_WAIT_MS), "the unbonded Daydream stayed connected with pairing off") ||
        !DT_CHECK(DT_WaitHostIdle(daydream, DT_WAIT_MS), "the Daydream's session did not end")) {
        goto done;
    }
    DT_CheckSteps(__LINE__, DT_Link(daydream), refused, DT_COUNT(refused), true);
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Count(FAKE_OPEN, -1) == 1, "%d connects, expected the backoff to hold the address", DT_Count(FAKE_OPEN, -1));

    /* Another hint's change leaves the backoff in place */
    DT_SetHint(dt_family_hints[SDL_BLE_FAMILY_MYO], "1");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Count(FAKE_OPEN, -1) == 1, "%d connects after the Myo's hint changed, expected the backoff to hold",
             DT_Count(FAKE_OPEN, -1));

    /* The pairing hint on: the next advertisement connects and pairs, well
       inside the 15 s backoff */
    DT_SetHint(DT_HINT_PAIRING, "1");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (DT_CHECK(DT_WaitCalls(FAKE_PAIR, -1, 1, DT_WAIT_MS), "the Daydream did not connect and pair after the pairing hint turned on")) {
        DT_CHECK(DT_Count(FAKE_OPEN, -1) == 2, "%d connects", DT_Count(FAKE_OPEN, -1));
        DT_CheckSteps(__LINE__, DT_Link(daydream), paired, DT_COUNT(paired), false);
        if (DT_Position(FAKE_OPEN, -1, 0, &first) >= 0 && DT_Position(FAKE_OPEN, -1, 1, &second) >= 0) {
            DT_CHECK(second.time_ns - first.time_ns < (Uint64)SDL_BLE_BACKOFF_MS * SDL_NS_PER_MS,
                     "the second connect came %" SDL_PRIu64 " ms after the first", (second.time_ns - first.time_ns) / SDL_NS_PER_MS);
        }
    }
    DT_Stop();

    /* A failed connect: no other for SDL_BLE_CONNECT_RETRY_MS while an
       advertisement comes every 20 ms, then the next one connects. The fake
       opens again from shortly before the wait ends. */
    Fake_Reset();
    DT_GetConfig(&config);
    config.open_fails = true;
    DT_SetConfig(&config);
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, pokeball, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_OPEN, -1, 1, DT_WAIT_MS), "the Poke Ball's advertisement made no connect")) {
        goto done;
    }
    failed = SDL_GetTicks();
    DT_CHECK(DT_Position(FAKE_OPEN, -1, 0, &first) >= 0 && !first.result, "the first connect did not fail");
    while (DT_Count(FAKE_OPEN, -1) < 2 && !DT_Expired(failed, SDL_BLE_CONNECT_RETRY_MS + DT_WAIT_MS)) {
        if (!switched && SDL_GetTicks() - failed >= SDL_BLE_CONNECT_RETRY_MS - 500) {
            config.open_fails = false;
            DT_SetConfig(&config);
            switched = true;
        }
        (void)DT_Advertise(&ad);
        DT_PumpFor(20);
    }
    if (DT_CHECK(DT_Position(FAKE_OPEN, -1, 1, &second) >= 0, "no second connect within %d ms of the failed one",
                 SDL_BLE_CONNECT_RETRY_MS + DT_WAIT_MS)) {
        const Uint64 gap = (second.time_ns - first.time_ns) / SDL_NS_PER_MS;

        printf("scenario (p): the second connect came %" SDL_PRIu64 " ms after the failed one\n", gap);
        DT_CHECK(gap + DT_TICK_SLACK_MS >= SDL_BLE_CONNECT_RETRY_MS && gap < SDL_BLE_CONNECT_RETRY_MS + DT_WAIT_MS,
                 "the second connect came %" SDL_PRIu64 " ms after the failed one, expected %d", gap, SDL_BLE_CONNECT_RETRY_MS);
        DT_CHECK(second.result, "the second connect failed");
        if (DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "the Poke Ball did not start after the second connect")) {
            DT_CheckSteps(__LINE__, DT_Link(pokeball), startup, DT_COUNT(startup), true);
        }
    }
    DT_Stop();

    /* The connection's value queue cannot be allocated, as when memory runs
       out: no connect, and the address waits SDL_BLE_CONNECT_RETRY_MS from
       the advertisement */
    Fake_Reset();
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, starved, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    before = SDL_GetTicks();
    SDL_SetAtomicInt(&dt_failing_calloc, (int)(SDL_BLE_QUEUE_CAPACITY * sizeof(SDL_BLEValue)));
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    SDL_SetAtomicInt(&dt_failing_calloc, 0);
    failed = SDL_GetTicks();
    if (DT_CHECK(DT_HostUntil(starved, &until), "the host holds no entry for the address")) {
        DT_CHECK(until >= before + SDL_BLE_CONNECT_RETRY_MS && until <= failed + SDL_BLE_CONNECT_RETRY_MS,
                 "the address waits until %" SDL_PRIu64 ", expected %" SDL_PRIu64 " to %" SDL_PRIu64, until,
                 before + SDL_BLE_CONNECT_RETRY_MS, failed + SDL_BLE_CONNECT_RETRY_MS);
    }
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Count(FAKE_OPEN, -1) == 0, "%d connects while the address waits", DT_Count(FAKE_OPEN, -1));

done:
    SDL_SetAtomicInt(&dt_failing_calloc, 0);
    DT_Stop();
    DT_End();
}

/* The first bits of the Daydream record's touch X and Y, counted from bit 7
   of byte 0 (SDL_ble_daydream_proto.c:126-127) */
#define DT_DAYDREAM_TOUCH_X_BIT 131
#define DT_DAYDREAM_TOUCH_Y_BIT 139

/* Writes value into count bits of a Daydream record from bit start, in the
   order SDL_Daydream_Bits reads them */
static void DT_DaydreamSetBits(Uint8 *data, int start, int count, Uint32 value)
{
    int i;

    for (i = 0; i < count; ++i) {
        const int bit = start + i;
        const Uint8 mask = (Uint8)(0x80 >> (bit % 8));

        if (value & ((Uint32)1 << (count - 1 - i))) {
            data[bit / 8] |= mask;
        } else {
            data[bit / 8] &= (Uint8)~mask;
        }
    }
}

/* Record r of scenario (q)'s run of changes: capture 3 with the finger at
   (1 + r % 200, 1 + r / 200), so each record moves it */
static void DT_RunRecord(const Uint8 *flat, int r, Uint8 *record)
{
    SDL_memcpy(record, flat, SDL_DAYDREAM_REPORT_SIZE);
    DT_DaydreamSetBits(record, DT_DAYDREAM_TOUCH_X_BIT, 8, (Uint32)(1 + r % 200));
    DT_DaydreamSetBits(record, DT_DAYDREAM_TOUCH_Y_BIT, 8, (Uint32)(1 + r / 200));
}

/* The run record a touchpad event came from, by the finger's position */
static int DT_RunRecordOf(const SDL_GamepadTouchpadEvent *event)
{
    const int x = (int)(event->x * 255.0f + 0.5f);
    const int y = (int)(event->y * 255.0f + 0.5f);

    return (y - 1) * 200 + (x - 1);
}

/* Scenario (q): SDL's updates stall while a Daydream streams with its right
   shoulder held. With the sensors off, the release, 300 records alike and a
   touch queue two changes and no sample. With them on, the release and 300
   records alike bring 602 samples, more than the ring holds, and the
   release still arrives. A run of 300 changes, more than their queue
   holds, with 600 samples: the newest 256 changes and 512 samples arrive,
   each record's change before its two samples, in time order, and the
   finger ends where the last record put it. Sensors turned off again, and a
   closed gamepad, queue no sample. */
static void ScenarioStall(void)
{
    static const Uint64 address = 0xD0B5C27A4E31;
    static SDL_Event events[BLEGATT_CHANGE_CAPACITY + BLEGATT_SAMPLE_CAPACITY + 64];
    const int records = 300;
    Uint8 flat[20], touch[20], volume[20], record[20];
    SDL_BLEAdvertisement ad;
    SDL_Gamepad *gamepad = NULL;
    SDL_JoystickID id;
    FakeConfig config;
    DT_Queues before, after;
    Uint64 previous = 0;
    float pressure = 0.0f;
    bool order = true;
    int link, i, n, touches = 0, samples = 0, first = -1, last = -1;

    DT_Begin("q", "a stall of SDL's updates while a Daydream streams");
    (void)DT_Hex(dt_daydream_flat, flat, sizeof(flat));
    (void)DT_Hex(dt_daydream_touch, touch, sizeof(touch));
    (void)DT_Hex(dt_daydream_volume, volume, sizeof(volume));
    DT_GetConfig(&config);
    config.bonded = true;
    DT_SetConfig(&config);
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Daydream controller");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "no battery read followed the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    id = DT_StreamUntilJoystick(link, SDL_DAYDREAM_POSE, volume, sizeof(volume));
    if (!DT_CHECK(id != 0, "no joystick after the first record")) {
        goto done;
    }
    gamepad = SDL_OpenGamepad(id);
    if (!DT_CHECK(gamepad != NULL, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true, DT_WAIT_MS), "volume up did not reach the right shoulder");
    DT_PumpFor(20);

    /* The sensors off, as a new gamepad has them. From here to the next
       wait for a button, no SDL update runs. */
    before = DT_GetQueues(address);
    DT_CHECK(before.found && !before.sensors && before.changes == 0 && before.samples == 0,
             "before the first stall: found %d, sensors %d, %d changes and %d samples queued", before.found ? 1 : 0,
             before.sensors ? 1 : 0, before.changes, before.samples);
    DT_CHECK(DT_Push(link, SDL_DAYDREAM_POSE, flat, sizeof(flat)), "the pose characteristic has no callback");
    for (i = 0; i < records; ++i) {
        (void)DT_Push(link, SDL_DAYDREAM_POSE, flat, sizeof(flat));
    }
    DT_CHECK(DT_Push(link, SDL_DAYDREAM_POSE, touch, sizeof(touch)), "the pose characteristic has no callback");
    DT_CHECK(DT_WaitQueued(address, before.sequence, 2, DT_WAIT_MS), "the release and the touch were not queued as two changes alone");
    after = DT_GetQueues(address);
    DT_CHECK(after.changes == 2 && after.samples == 0 && after.samples_dropped == before.samples_dropped,
             "with the sensors off, %d changes and %d samples were queued and %u samples dropped, expected 2 changes alone",
             after.changes, after.samples, after.samples_dropped - before.samples_dropped);
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false, DT_WAIT_MS),
             "the release during the stall was lost: the right shoulder stays down");
    DT_CHECK(DT_WaitFinger(gamepad, true, 136.0f / 255.0f, 75.0f / 255.0f, &pressure, DT_WAIT_MS), "no finger down at (136, 75) after the stall");

    /* The sensors on and the right shoulder held again. The release and 300
       records alike bring 602 samples, more than the ring holds. */
    DT_CHECK(SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, true) && SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_GYRO, true),
             "the sensors could not be enabled: %s", SDL_GetError());
    DT_CHECK(DT_Push(link, SDL_DAYDREAM_POSE, volume, sizeof(volume)), "the pose characteristic has no callback");
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true, DT_WAIT_MS), "volume up did not reach the right shoulder");
    DT_PumpFor(20);
    before = DT_GetQueues(address);
    DT_CHECK(before.sensors && before.changes == 0 && before.samples == 0,
             "before the second stall: sensors %d, %d changes and %d samples queued", before.sensors ? 1 : 0, before.changes,
             before.samples);
    DT_CHECK(DT_Push(link, SDL_DAYDREAM_POSE, flat, sizeof(flat)), "the pose characteristic has no callback");
    for (i = 0; i < records; ++i) {
        (void)DT_Push(link, SDL_DAYDREAM_POSE, flat, sizeof(flat));
    }
    DT_CHECK(DT_WaitQueued(address, before.sequence, 1 + 2 * (records + 1), DT_WAIT_MS), "the release and its 602 samples were not queued");
    after = DT_GetQueues(address);
    DT_CHECK(after.changes == 1 && after.changes_dropped == before.changes_dropped,
             "%d changes queued and %u dropped under 602 samples, expected the release alone", after.changes,
             after.changes_dropped - before.changes_dropped);
    DT_CHECK(after.samples == BLEGATT_SAMPLE_CAPACITY &&
                 after.samples_dropped - before.samples_dropped == (Uint32)(2 * (records + 1) - BLEGATT_SAMPLE_CAPACITY),
             "%d samples queued and %u dropped, expected %d and %d", after.samples, after.samples_dropped - before.samples_dropped,
             BLEGATT_SAMPLE_CAPACITY, 2 * (records + 1) - BLEGATT_SAMPLE_CAPACITY);
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, false, DT_WAIT_MS),
             "the samples pushed the release out: the right shoulder stays down");

    /* A run of 300 records, each moving the finger, with 600 samples */
    DT_PumpFor(20);
    SDL_FlushEvents(SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN, SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
    before = DT_GetQueues(address);
    for (i = 0; i < records; ++i) {
        DT_RunRecord(flat, i, record);
        (void)DT_Push(link, SDL_DAYDREAM_POSE, record, sizeof(record));
    }
    DT_CHECK(SDL_Daydream_Bits(record, DT_DAYDREAM_TOUCH_X_BIT, 8) == (Uint32)(1 + (records - 1) % 200) &&
                 SDL_Daydream_Bits(record, DT_DAYDREAM_TOUCH_Y_BIT, 8) == (Uint32)(1 + (records - 1) / 200),
             "the last run record holds touch (%u, %u)", (unsigned int)SDL_Daydream_Bits(record, DT_DAYDREAM_TOUCH_X_BIT, 8),
             (unsigned int)SDL_Daydream_Bits(record, DT_DAYDREAM_TOUCH_Y_BIT, 8));
    DT_CHECK(DT_WaitQueued(address, before.sequence, 3 * records, DT_WAIT_MS), "the run's changes and samples were not queued");
    after = DT_GetQueues(address);
    DT_CHECK(after.changes == BLEGATT_CHANGE_CAPACITY &&
                 after.changes_dropped - before.changes_dropped == (Uint32)(records - BLEGATT_CHANGE_CAPACITY),
             "%d changes queued and %u dropped, expected %d and %d", after.changes, after.changes_dropped - before.changes_dropped,
             BLEGATT_CHANGE_CAPACITY, records - BLEGATT_CHANGE_CAPACITY);
    DT_CHECK(after.samples == BLEGATT_SAMPLE_CAPACITY &&
                 after.samples_dropped - before.samples_dropped == (Uint32)(2 * records - BLEGATT_SAMPLE_CAPACITY),
             "%d samples queued and %u dropped, expected %d and %d", after.samples, after.samples_dropped - before.samples_dropped,
             BLEGATT_SAMPLE_CAPACITY, 2 * records - BLEGATT_SAMPLE_CAPACITY);
    DT_PumpFor(20);
    n = SDL_PeepEvents(events, DT_COUNT(events), SDL_GETEVENT, SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN, SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
    for (i = 0; i < n; ++i) {
        const SDL_Event *event = &events[i];
        const int position = (touches + samples) % 3;

        if (event->type == SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN || event->type == SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION) {
            const int r = DT_RunRecordOf(&event->gtouchpad);

            if (position != 0 || (touches == 0) != (event->type == SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN) ||
                (last >= 0 && r != last + 1)) {
                order = false;
            }
            if (first < 0) {
                first = r;
            }
            last = r;
            ++touches;
        } else if (event->type == SDL_EVENT_GAMEPAD_SENSOR_UPDATE) {
            if (position != ((event->gsensor.sensor == SDL_SENSOR_ACCEL) ? 1 : 2)) {
                order = false;
            }
            ++samples;
        } else {
            order = false;
        }
        if (event->common.timestamp < previous) {
            order = false;
        }
        previous = event->common.timestamp;
    }
    DT_CHECK(touches == BLEGATT_CHANGE_CAPACITY && samples == BLEGATT_SAMPLE_CAPACITY,
             "%d touchpad and %d sensor events after the run, expected %d and %d", touches, samples, BLEGATT_CHANGE_CAPACITY,
             BLEGATT_SAMPLE_CAPACITY);
    DT_CHECK(first == records - BLEGATT_CHANGE_CAPACITY && last == records - 1,
             "the touchpad events run from record %d to %d, expected %d to %d", first, last, records - BLEGATT_CHANGE_CAPACITY,
             records - 1);
    DT_CHECK(order, "the events after the run are not, record by record, a touch, an accelerometer and a gyroscope sample in time order");
    DT_CHECK(DT_WaitFinger(gamepad, true, (float)(1 + (records - 1) % 200) / 255.0f, (float)(1 + (records - 1) / 200) / 255.0f,
                           &pressure, DT_WAIT_MS),
             "the finger did not end where the last run record put it");

    /* The sensors off again: the finger's lift and ten records alike queue
       the one change and no sample */
    DT_CHECK(SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, false) && SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_GYRO, false),
             "the sensors could not be disabled: %s", SDL_GetError());
    DT_PumpFor(20);
    before = DT_GetQueues(address);
    for (i = 0; i < 11; ++i) {
        DT_CHECK(DT_Push(link, SDL_DAYDREAM_POSE, flat, sizeof(flat)), "the pose characteristic has no callback");
    }
    DT_CHECK(DT_WaitQueued(address, before.sequence, 1, DT_WAIT_MS), "the finger's lift was not queued as one change alone");
    after = DT_GetQueues(address);
    DT_CHECK(!after.sensors && after.changes == 1 && after.samples == 0,
             "with the sensors off again: sensors %d, %d changes and %d samples queued", after.sensors ? 1 : 0, after.changes,
             after.samples);
    DT_PumpFor(20);

    /* A closed gamepad queues no sample, though its sensors were on */
    DT_CHECK(SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, true), "the accelerometer could not be enabled: %s", SDL_GetError());
    DT_CHECK(DT_GetQueues(address).sensors, "the accelerometer is on, and the connection queues no sample");
    SDL_CloseGamepad(gamepad);
    gamepad = NULL;
    before = DT_GetQueues(address);
    DT_CHECK(DT_Push(link, SDL_DAYDREAM_POSE, touch, sizeof(touch)), "the pose characteristic has no callback");
    DT_CHECK(DT_WaitQueued(address, before.sequence, 1, DT_WAIT_MS), "the touch was not queued as one change alone");
    after = DT_GetQueues(address);
    DT_CHECK(!after.sensors && after.samples == 0, "after the gamepad closed: sensors %d, %d samples queued", after.sensors ? 1 : 0,
             after.samples);

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (r): a link lost before the joystick appeared makes the address
   wait SDL_BLE_CONNECT_RETRY_MS, as a failed connect does. A Poke Ball lost
   after its start-up and before its first report is not connected again at
   the next advertisement, and connects once the wait is over. A loss while
   the session repairs a failed subscription frees the address at once: an
   Oculus Go whose link drops while it pairs is connected again at its next
   advertisement. */
static void ScenarioEarlyLoss(void)
{
    static const Uint64 pokeball = 0xA4C138F1E2F1, oculus = 0x2CD0AB16E7FA;
    static const DT_Step startup[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_POKEBALL_INPUT, SDL_BLE_CCCD_NOTIFY),
        DT_SUB(SDL_POKEBALL_BATTERY, SDL_BLE_CCCD_NOTIFY), DT_READ(SDL_POKEBALL_BATTERY), DT_CLOSE
    };
    static const DT_Step repairing[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_OCULUSGO_FACE, SDL_BLE_CCCD_NOTIFY), DT_PAIR, DT_CLOSE
    };
    static const Uint8 rest[SDL_POKEBALL_REPORT_SIZE] = { 0x00, 0x00, 0x00, 0x07, 0x6C };
    SDL_BLEAdvertisement ad;
    FakeConfig config;
    FakeCall second;
    Uint64 lost_ns, idle, until = 0, start;
    int link, entered = 0;

    DT_Begin("r", "a link lost before the joystick appeared");

    /* The Poke Ball's link drops after its start-up, before its first report */
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, pokeball, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "no battery read followed the advertisement")) {
        goto done;
    }
    link = DT_Link(pokeball);
    DT_PumpFor(50);
    DT_CHECK(DT_Joysticks(NULL) == 0, "the Poke Ball was published without input");
    lost_ns = SDL_GetTicksNS();
    DT_CHECK(DT_LoseLink(link), "Open received no atomic for link loss");
    DT_CHECK(DT_WaitCalls(FAKE_CLOSE, link, 1, DT_WAIT_MS), "the lost link was not closed");
    if (!DT_CHECK(DT_WaitHostIdle(pokeball, DT_WAIT_MS), "the Poke Ball's session did not end")) {
        goto done;
    }
    idle = SDL_GetTicks();
    DT_CheckSteps(__LINE__, link, startup, DT_COUNT(startup), true);
    if (DT_CHECK(DT_HostUntil(pokeball, &until), "the host holds no entry for the Poke Ball")) {
        DT_CHECK(until >= SDL_NS_TO_MS(lost_ns) + SDL_BLE_CONNECT_RETRY_MS && until <= idle + SDL_BLE_CONNECT_RETRY_MS,
                 "the address waits until %" SDL_PRIu64 ", expected %" SDL_PRIu64 " to %" SDL_PRIu64, until,
                 SDL_NS_TO_MS(lost_ns) + SDL_BLE_CONNECT_RETRY_MS, idle + SDL_BLE_CONNECT_RETRY_MS);
    }
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Count(FAKE_OPEN, -1) == 1, "%d connects right after the loss, expected the address to wait", DT_Count(FAKE_OPEN, -1));

    /* An advertisement every 20 ms: the next connect comes once the wait is
       over, and the Poke Ball starts up and appears */
    start = SDL_GetTicks();
    while (DT_Count(FAKE_OPEN, -1) < 2 && !DT_Expired(start, SDL_BLE_CONNECT_RETRY_MS + DT_WAIT_MS)) {
        (void)DT_Advertise(&ad);
        DT_PumpFor(20);
    }
    if (DT_CHECK(DT_Position(FAKE_OPEN, -1, 1, &second) >= 0, "no connect within %d ms of the loss",
                 SDL_BLE_CONNECT_RETRY_MS + DT_WAIT_MS)) {
        const Uint64 gap = (second.time_ns - lost_ns) / SDL_NS_PER_MS;

        printf("scenario (r): the Poke Ball connected again %" SDL_PRIu64 " ms after the loss\n", gap);
        DT_CHECK(gap + DT_TICK_SLACK_MS >= SDL_BLE_CONNECT_RETRY_MS && gap < SDL_BLE_CONNECT_RETRY_MS + DT_WAIT_MS,
                 "the Poke Ball connected again %" SDL_PRIu64 " ms after the loss, expected %d", gap, SDL_BLE_CONNECT_RETRY_MS);
        if (DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 2, DT_WAIT_MS), "the Poke Ball did not start up again")) {
            DT_CHECK(DT_StreamUntilJoystick(DT_Link(pokeball), SDL_POKEBALL_INPUT, rest, sizeof(rest)) != 0,
                     "no joystick after the Poke Ball connected again");
        }
    }
    DT_Stop();

    /* An Oculus Go loses its link while it pairs after its first
       subscription failed for want of encryption: the address is free at
       once */
    Fake_Reset();
    DT_GetConfig(&config);
    config.subscribe_fail = SDL_OCULUSGO_FACE;
    config.subscribe_failures = 1;
    config.subscribe_status = SDL_BLE_STATUS_PROTOCOL_ERROR;
    config.subscribe_error = SDL_BLE_ATT_INSUFFICIENT_ENCRYPTION;
    config.pair_blocks = true;
    DT_SetConfig(&config);
    if (!DT_StartListening("1")) {
        goto done;
    }
    DT_Ad(&ad, oculus, SDL_BLE_AD_ADVERTISEMENT, "OMVR-V190");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    start = SDL_GetTicks();
    while (!DT_Expired(start, DT_WAIT_MS)) {
        SDL_LockMutex(fake.mutex);
        entered = fake.pairs_entered;
        SDL_UnlockMutex(fake.mutex);
        if (entered) {
            break;
        }
        DT_Pump();
    }
    if (!DT_CHECK(entered == 1, "%d pairings began after the failed subscription", entered)) {
        goto done;
    }
    link = DT_Link(oculus);
    DT_CHECK(DT_LoseLink(link), "Open received no atomic for link loss");
    DT_CHECK(DT_WaitCalls(FAKE_CLOSE, link, 1, DT_WAIT_MS), "the link lost while pairing was not closed");
    if (!DT_CHECK(DT_WaitHostIdle(oculus, DT_WAIT_MS), "the Oculus Go's session did not end")) {
        goto done;
    }
    DT_CheckSteps(__LINE__, link, repairing, DT_COUNT(repairing), true);
    if (DT_CHECK(DT_HostUntil(oculus, &until), "the host holds no entry for the Oculus Go")) {
        DT_CHECK(until <= SDL_GetTicks(), "the address waits until %" SDL_PRIu64 " after a loss while pairing, expected no wait",
                 until);
    }
    DT_GetConfig(&config);
    config.pair_blocks = false;
    DT_SetConfig(&config);
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    DT_CHECK(DT_WaitCalls(FAKE_OPEN, -1, 2, DT_WAIT_MS), "the Oculus Go was not connected again at its next advertisement");

done:
    DT_Stop();
    DT_End();
}

/* Waits until the session thread of a connection SDL_Quit left to end on
   its own has ended */
static bool DT_WaitAbandonedSession(BLEGATT_Connection *connection, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (SDL_GetAtomicInt(&connection->session_exited)) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        SDL_Delay(1);
    }
}

/* Waits until both threads of a connection SDL_Quit left to end on its own
   have ended */
static bool DT_WaitAbandoned(BLEGATT_Connection *connection, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (SDL_GetAtomicInt(&connection->session_exited) && SDL_GetAtomicInt(&connection->executor_exited)) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        SDL_Delay(1);
    }
}

/* Scenario (s): SDL_Quit while a link's Close hangs, as
   GattDeviceService.Close sometimes does (bleak
   backends/winrt/client.py:488-491). SDL_Quit returns once
   BLEGATT_QUIT_WAIT_MS has passed and leaves the connection to end on its
   own, with one line in the log and no thread left joinable. A new SDL
   session connects the same address. The old session thread stops waiting
   for the close after BLEGATT_CLOSE_WAIT_MS, and when the old Close
   returns, the old executor ends too. Neither logs, and the new session's
   hold on the address stays. */
static void ScenarioHungClose(void)
{
    static const Uint64 address = 0xA4C138F1E2F5;
    static const Uint8 rest[SDL_POKEBALL_REPORT_SIZE] = { 0x00, 0x00, 0x00, 0x07, 0x6C };
    char line[256], expected[256];
    SDL_BLEAdvertisement ad;
    BLEGATT_Connection *old = NULL;
    FakeConfig config;
    Uint64 start;
    int link, elapsed, lines, leaked, hanging, ended;

    DT_Begin("s", "SDL_Quit while a link's Close hangs");
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "no battery read followed the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    if (!DT_CHECK(DT_StreamUntilJoystick(link, SDL_POKEBALL_INPUT, rest, sizeof(rest)) != 0, "no joystick after the first report")) {
        goto done;
    }
    old = DT_FindConnection(address);
    if (!DT_CHECK(old != NULL, "the driver holds no connection to the address")) {
        goto done;
    }
    DT_GetConfig(&config);
    config.close_blocks = true;
    DT_SetConfig(&config);

    lines = DT_AbandonLog(NULL, 0);
    leaked = DT_LeakedThreads();
    start = SDL_GetPerformanceCounter();
    SDL_Quit();
    elapsed = (int)((SDL_GetPerformanceCounter() - start) * 1000 / SDL_GetPerformanceFrequency());
    SDL_LockMutex(fake.mutex);
    hanging = fake.closes_hanging;
    SDL_UnlockMutex(fake.mutex);
    printf("scenario (s): SDL_Quit took %d ms while the Close hung\n", elapsed);
    DT_CHECK(hanging == 1, "%d Close calls hung through SDL_Quit, expected 1", hanging);
    DT_CHECK(elapsed >= BLEGATT_QUIT_WAIT_MS - DT_TICK_SLACK_MS && elapsed < BLEGATT_QUIT_WAIT_MS + 1000,
             "SDL_Quit took %d ms while the Close hung, expected the %d ms wait and little more", elapsed, BLEGATT_QUIT_WAIT_MS);
    (void)SDL_snprintf(expected, sizeof(expected),
                       "BLE GATT A4:C1:38:F1:E2:F5 (Poke Ball Plus): still closing after %d ms, left to end on its own",
                       BLEGATT_QUIT_WAIT_MS);
    if (DT_CHECK(DT_AbandonLog(line, sizeof(line)) == lines + 1, "%d lines for a connection left to end on its own, expected 1",
                 DT_AbandonLog(NULL, 0) - lines)) {
        DT_CHECK(SDL_strcmp(line, expected) == 0, "the driver logged \"%s\", expected \"%s\"", line, expected);
    }
    DT_CHECK(DT_LeakedThreads() == leaked, "SDL_Quit found %d threads still joinable", DT_LeakedThreads() - leaked);
    DT_CHECK(!SDL_GetAtomicInt(&old->executor_exited), "the connection's executor ended while its Close hung");

    /* A new SDL session connects the same address while the old Close
       still hangs */
    config.close_blocks = false;
    DT_SetConfig(&config);
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_CHECK(DT_FindConnection(address) == NULL, "the abandoned connection is in the new session's list");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 2, DT_WAIT_MS), "the Poke Ball did not start in the new session")) {
        goto done;
    }
    DT_CHECK(DT_Link(address) != link, "the new session reused link %d", link);
    DT_CHECK(DT_HostActive(address), "the new session's host holds no session for the address");

    /* The old session thread stops waiting for the close after
       BLEGATT_CLOSE_WAIT_MS, and ends without a word and without touching
       the new session's hold on the address */
    ended = DT_EndedLines();
    lines = DT_CloseWaitLog(NULL, 0);
    DT_CHECK(DT_WaitAbandonedSession(old, BLEGATT_CLOSE_WAIT_MS + DT_WAIT_MS), "the old session thread still waits for the close");
    DT_CHECK(!SDL_GetAtomicInt(&old->executor_exited), "the old connection's executor ended before its Close returned");
    DT_CHECK(DT_EndedLines() == ended && DT_CloseWaitLog(NULL, 0) == lines,
             "the old session logged %d end lines and %d close lines after SDL_Quit had left it", DT_EndedLines() - ended,
             DT_CloseWaitLog(NULL, 0) - lines);
    DT_CHECK(DT_HostActive(address), "the old session thread ended the new session's hold on the address");

    /* The old Close returns, and the old executor ends without a word */
    SDL_SetAtomicInt(&fake.close_release, 1);
    DT_CHECK(DT_WaitAbandoned(old, DT_WAIT_MS), "the connection's threads did not end once its Close returned");
    DT_CHECK(DT_EndedLines() == ended, "the old session logged its end after SDL_Quit had left it");
    DT_CHECK(DT_HostActive(address), "the old session ended the new session's hold on the address");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Count(FAKE_OPEN, -1) == 2, "%d connects, expected the new session to keep the address", DT_Count(FAKE_OPEN, -1));

done:
    /* Whatever failed, the hang ends and the old threads finish before the
       fake's records are checked */
    SDL_SetAtomicInt(&fake.close_release, 1);
    if (old) {
        (void)DT_WaitAbandoned(old, DT_WAIT_MS);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (t): the session publishes a ready module while a write is
   still out with the executor, since a publish awaits no answer. A Zwift
   Play half's RideOn write is held while the controller answers it and
   sends a key pad message: the joystick appears with the write still out,
   and the write's answer, taken when it comes, leaves the joystick as it
   was. */
static void ScenarioPublishDuringWrite(void)
{
    static const Uint64 address = 0xF1D7329A4C63;
    static const Uint8 ride_on[6] = { 0x52, 0x69, 0x64, 0x65, 0x4F, 0x6E };
    static const Uint8 ride_on_play[8] = { 0x52, 0x69, 0x64, 0x65, 0x4F, 0x6E, 0x01, 0x04 };
    static const Uint8 type[3] = { SDL_ZWIFT_PLAY_RIGHT, 0x4C, 0x63 };
    static const DT_Step startup[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_ZWIFT_ASYNC, SDL_BLE_CCCD_NOTIFY), DT_SUB(SDL_ZWIFT_SYNC_TX, SDL_BLE_CCCD_INDICATE),
        DT_WRITE(SDL_ZWIFT_SYNC_RX)
    };
    Uint8 a[32], pull[32];
    size_t a_length, pull_length;
    SDL_BLEAdvertisement ad;
    SDL_Gamepad *gamepad = NULL;
    SDL_JoystickID id;
    FakeConfig config;
    int link;

    DT_Begin("t", "a publish while a write is out");
    a_length = DT_Hex(dt_zwift_a, a, sizeof(a));
    pull_length = DT_Hex(dt_zwift_pull, pull, sizeof(pull));
    DT_GetConfig(&config);
    config.write_holds = true;
    DT_SetConfig(&config);
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Zwift Play");
    DT_AdService(&ad, "00000001-19ca-4651-86e5-fa29dcdd09d1");
    DT_AdManufacturer(&ad, 0x094A, type, (Uint8)sizeof(type));
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitHeld(1, DT_WAIT_MS), "the RideOn write did not go out")) {
        goto done;
    }
    link = DT_Link(address);

    /* The controller answers the RideOn and sends a key pad message while
       the write is out */
    DT_CHECK(DT_Push(link, SDL_ZWIFT_SYNC_TX, ride_on_play, sizeof(ride_on_play)), "SYNC_TX has no callback");
    id = DT_StreamUntilJoystick(link, SDL_ZWIFT_ASYNC, a, a_length);
    if (!DT_CHECK(id != 0, "no joystick while the RideOn write was out")) {
        goto done;
    }
    DT_CHECK(DT_Held() == 1 && DT_Count(FAKE_WRITE, link) == 0, "the RideOn write came back before the joystick appeared");
    gamepad = SDL_OpenGamepad(id);
    if (!DT_CHECK(gamepad != NULL, "SDL_OpenGamepad failed: %s", SDL_GetError())) {
        goto done;
    }
    DT_CHECK(DT_WaitButton(gamepad, SDL_GAMEPAD_BUTTON_EAST, true, DT_WAIT_MS), "A did not reach East while the write was out");

    /* The write's answer comes after the publish */
    SDL_SetAtomicInt(&fake.hold_release, 1);
    if (DT_CHECK(DT_WaitCalls(FAKE_WRITE, link, 1, DT_WAIT_MS), "the RideOn write did not come back once released")) {
        DT_CheckWrite(__LINE__, link, 0, SDL_ZWIFT_SYNC_RX, ride_on, sizeof(ride_on), false);
    }
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Joysticks(NULL) == 1, "the joystick went once the write's answer came");
    DT_CHECK(DT_Push(link, SDL_ZWIFT_ASYNC, pull, pull_length), "ASYNC has no callback");
    DT_CHECK(DT_WaitAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767, DT_WAIT_MS), "the right trigger reads %d on a full pull",
             SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    DT_CheckSteps(__LINE__, link, startup, DT_COUNT(startup), true);

done:
    SDL_SetAtomicInt(&fake.hold_release, 1);
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (u): the session ends while a subscription is still out with the
   executor. An Oculus Go silent for SDL_OCULUSGO_SILENCE_MS is subscribed
   again, and its link drops while that subscription is held: the joystick
   goes at once. When the subscription comes back, its answer is dropped,
   no other subscription follows, and the link closes once. */
static void ScenarioEndDuringSubscribe(void)
{
    static const Uint64 address = 0x2CD0AB16E7FB;
    static const DT_Step calls[] = {
        DT_OPEN, DT_DISCOVER, DT_SUB(SDL_OCULUSGO_FACE, SDL_BLE_CCCD_NOTIFY), DT_SUB(SDL_OCULUSGO_BEEF, SDL_BLE_CCCD_NOTIFY),
        DT_SUB(SDL_OCULUSGO_FACE, SDL_BLE_CCCD_NOTIFY), DT_CLOSE
    };
    Uint8 report[SDL_OCULUSGO_REPORT_SIZE];
    SDL_BLEAdvertisement ad;
    FakeConfig config;
    int link;

    DT_Begin("u", "an end while a subscription is out");
    SDL_zeroa(report);
    report[19] = 0x01; /* The Oculus button */
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "OMVR-V190");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_SUBSCRIBE, -1, 2, DT_WAIT_MS), "the subscriptions did not follow the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    if (!DT_CHECK(DT_StreamUntilJoystick(link, SDL_OCULUSGO_FACE, report, sizeof(report)) != 0, "no joystick after the first report")) {
        goto done;
    }

    /* The stream stops: after the silence the module subscribes again, and
       the fake holds that subscription */
    DT_GetConfig(&config);
    config.subscribe_holds = true;
    DT_SetConfig(&config);
    if (!DT_CHECK(DT_WaitHeld(1, SDL_OCULUSGO_SILENCE_MS + DT_WAIT_MS), "no subscription followed the silence")) {
        goto done;
    }
    DT_CHECK(DT_Joysticks(NULL) == 1, "the joystick went with the silence");

    /* The link drops while the subscription is out */
    DT_CHECK(DT_LoseLink(link), "Open received no atomic for link loss");
    DT_CHECK(DT_WaitNoJoystick(DT_WAIT_MS), "the joystick stayed while the subscription was out");
    DT_CHECK(DT_Held() == 1 && DT_Count(FAKE_CLOSE, link) == 0, "the subscription came back, or the link closed, before the joystick went");

    /* The subscription comes back after the end */
    SDL_SetAtomicInt(&fake.hold_release, 1);
    DT_CHECK(DT_WaitCalls(FAKE_CLOSE, link, 1, DT_WAIT_MS), "the link did not close once the subscription came back");
    DT_CHECK(DT_WaitHostIdle(address, DT_WAIT_MS), "the session did not end");
    DT_PumpFor(DT_QUIET_MS);
    DT_CheckSteps(__LINE__, link, calls, DT_COUNT(calls), true);

done:
    SDL_SetAtomicInt(&fake.hold_release, 1);
    DT_Stop();
    DT_End();
}

/* Scenario (w): a family turned off while a handshake write is out. The
   stop is stored before the cancel, and the session closes before it takes
   the write's failure, so that failure costs the address nothing: no
   backoff, and the family turned on again connects at the next
   advertisement. */
static void ScenarioStopDuringWrite(void)
{
    static const Uint64 address = 0xF1D7329A4C71;
    static const Uint8 type[3] = { SDL_ZWIFT_PLAY_RIGHT, 0x4C, 0x71 };
    SDL_BLEAdvertisement ad;
    FakeConfig config;
    Uint64 until = 0;
    int writes;

    DT_Begin("w", "a family turned off while a handshake write is out");
    DT_GetConfig(&config);
    config.write_delay_ms = 2000;
    DT_SetConfig(&config);
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Zwift Play");
    DT_AdManufacturer(&ad, 0x094A, type, (Uint8)sizeof(type));
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_SUBSCRIBE, -1, 2, DT_WAIT_MS), "no subscriptions")) {
        goto done;
    }
    /* The RideOn write is out for 2000 ms */
    DT_PumpFor(200);
    writes = DT_Count(FAKE_WRITE, -1);
    DT_CHECK(writes == 0, "the RideOn write came back early, %d writes", writes);

    DT_SetHint(dt_family_hints[SDL_BLE_FAMILY_ZWIFT], "0");
    DT_CHECK(DT_WaitHostIdle(address, DT_WAIT_MS), "the session did not end after the hint went off");
    DT_CHECK(!DT_HostUntil(address, &until) || until <= SDL_GetTicks(),
             "the canceled write made the address wait until %" SDL_PRIu64 ", now %" SDL_PRIu64, until, SDL_GetTicks());

    /* Turned on again, the next advertisement connects at once */
    DT_SetHint(dt_family_hints[SDL_BLE_FAMILY_ZWIFT], "1");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement after the hint came back");
    DT_CHECK(DT_WaitCalls(FAKE_SUBSCRIBE, -1, 4, DT_WAIT_MS), "the address did not connect again at once");

done:
    DT_Stop();
    DT_End();
}

/* The driver's connections to the address, the ones still closing included */
static int DT_Connections(Uint64 address)
{
    BLEGATT_Connection *connection;
    int count = 0;

    SDL_LockJoysticks();
    for (connection = blegatt_connections; connection; connection = connection->next) {
        if (connection->address == address) {
            ++count;
        }
    }
    SDL_UnlockJoysticks();
    return count;
}

/* True when the driver's newest connection to the address has published its
   joystick, whether or not a joystick was added for it */
static bool DT_Published(Uint64 address)
{
    BLEGATT_Connection *connection;
    bool published = false;

    SDL_LockJoysticks();
    for (connection = blegatt_connections; connection; connection = connection->next) {
        if (connection->address == address) {
            SDL_LockMutex(connection->mutex);
            published = (connection->generation != 0);
            SDL_UnlockMutex(connection->mutex);
        }
    }
    SDL_UnlockJoysticks();
    return published;
}

/* The failed pairings the driver's host counts for the address, -1 when it
   holds no entry for it */
static int DT_HostPairingFailures(Uint64 address)
{
    int value = -1, i;

    SDL_LockMutex(blegatt_lock);
    for (i = 0; i < blegatt_host.count; ++i) {
        if (blegatt_host.entries[i].address == address) {
            value = blegatt_host.entries[i].pairing_failures;
        }
    }
    SDL_UnlockMutex(blegatt_lock);
    return value;
}

/* Scenario (v): a Close that hangs after a link loss, outside SDL_Quit, as
   GattDeviceService.Close sometimes does (bleak
   backends/winrt/client.py:488-491). The session thread waits
   BLEGATT_CLOSE_WAIT_MS for the executor, then gives the address back with
   one line in the log, so an advertisement every 20 ms connects again then,
   while the old Close still hangs. Once that Close returns, the old record
   is freed and the new connection streams. */
static void ScenarioHungCloseOutsideQuit(void)
{
    static const Uint64 address = 0xA4C138F1E301;
    static const Uint8 rest[SDL_POKEBALL_REPORT_SIZE] = { 0x00, 0x00, 0x00, 0x07, 0x6C };
    char line[256], expected[256];
    SDL_BLEAdvertisement ad;
    FakeConfig config;
    FakeCall close, second;
    Uint64 start;
    int link, hanging, lines;

    DT_Begin("v", "a Close that hangs outside SDL_Quit frees the address after the wait");
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "no battery read followed the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    if (!DT_CHECK(DT_StreamUntilJoystick(link, SDL_POKEBALL_INPUT, rest, sizeof(rest)) != 0, "no joystick")) {
        goto done;
    }
    DT_GetConfig(&config);
    config.close_blocks = true;
    DT_SetConfig(&config);
    lines = DT_CloseWaitLog(NULL, 0);
    DT_CHECK(DT_LoseLink(link), "Open received no atomic for link loss");
    DT_CHECK(DT_WaitNoJoystick(DT_WAIT_MS), "the joystick stayed after the loss");
    if (!DT_CHECK(DT_WaitCalls(FAKE_CLOSE, link, 1, DT_WAIT_MS), "no Close followed the loss") ||
        !DT_CHECK(DT_Position(FAKE_CLOSE, link, 0, &close) >= 0, "the Close was not recorded")) {
        goto done;
    }

    /* An advertisement every 20 ms, as the watcher reports the device */
    start = SDL_GetTicks();
    while (DT_Count(FAKE_OPEN, -1) < 2 && !DT_Expired(start, BLEGATT_CLOSE_WAIT_MS + DT_WAIT_MS)) {
        (void)DT_Advertise(&ad);
        DT_PumpFor(20);
    }
    SDL_LockMutex(fake.mutex);
    hanging = fake.closes_hanging;
    SDL_UnlockMutex(fake.mutex);
    if (DT_CHECK(DT_Position(FAKE_OPEN, -1, 1, &second) >= 0, "%d opens in %d ms while the Close hung, expected a second",
                 DT_Count(FAKE_OPEN, -1), BLEGATT_CLOSE_WAIT_MS + DT_WAIT_MS)) {
        const Uint64 gap = (second.time_ns - close.time_ns) / SDL_NS_PER_MS;

        printf("scenario (v): the second connect came %" SDL_PRIu64 " ms after the Close began to hang\n", gap);
        DT_CHECK(gap + DT_TICK_SLACK_MS >= BLEGATT_CLOSE_WAIT_MS && gap < BLEGATT_CLOSE_WAIT_MS + DT_WAIT_MS,
                 "the second connect came %" SDL_PRIu64 " ms after the Close began to hang, expected %d", gap,
                 BLEGATT_CLOSE_WAIT_MS);
    }
    DT_CHECK(hanging == 1, "%d Close calls hang, expected the first", hanging);
    DT_CHECK(DT_HostActive(address), "the host holds no session for the new connection");
    DT_CHECK(DT_Connections(address) == 2, "%d connections to the address, expected the closing one and the new one",
             DT_Connections(address));
    (void)SDL_snprintf(expected, sizeof(expected),
                       "BLE GATT A4:C1:38:F1:E3:01 (Poke Ball Plus): still closing after %d ms, the address is free for a new connection",
                       BLEGATT_CLOSE_WAIT_MS);
    if (DT_CHECK(DT_CloseWaitLog(line, sizeof(line)) == lines + 1, "%d lines for a session that stopped waiting for its close, expected 1",
                 DT_CloseWaitLog(NULL, 0) - lines)) {
        DT_CHECK(SDL_strcmp(line, expected) == 0, "the driver logged \"%s\", expected \"%s\"", line, expected);
    }

    /* The old Close returns: its record goes, and the new connection streams */
    config.close_blocks = false;
    DT_SetConfig(&config);
    SDL_SetAtomicInt(&fake.close_release, 1);
    start = SDL_GetTicks();
    while (DT_Connections(address) != 1 && !DT_Expired(start, DT_WAIT_MS)) {
        DT_Pump();
    }
    DT_CHECK(DT_Connections(address) == 1, "the closed connection's record stayed");
    if (DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 2, DT_WAIT_MS), "the new connection did not start up")) {
        DT_CHECK(DT_StreamUntilJoystick(DT_Link(address), SDL_POKEBALL_INPUT, rest, sizeof(rest)) != 0,
                 "no joystick for the new connection");
    }

done:
    SDL_SetAtomicInt(&fake.close_release, 1);
    DT_Stop();
    DT_End();
}

/* Scenario (x): a connection whose Open fails before the transport keeps a
   pointer into its inbox frees the inbox with the record. The module state,
   which the same BLEGATT_FreeConnection frees, is the positive control. */
static void ScenarioFailedOpenInbox(void)
{
    static const Uint64 address = 0xA4C138F1E302;
    SDL_BLEAdvertisement ad;
    BLEGATT_Connection *connection;
    FakeConfig config;
    FakeCall open;
    Uint64 start;
    bool reaped = false;

    DT_Begin("x", "the inbox of a connection whose Open failed");
    SDL_SetAtomicInt(&dt_inbox_frees, 0);
    SDL_SetAtomicInt(&dt_state_frees, 0);
    DT_GetConfig(&config);
    config.open_fails = true;
    DT_SetConfig(&config);
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    /* No SDL update has run since, so the record is still in blegatt_new */
    SDL_LockMutex(blegatt_lock);
    connection = blegatt_new;
    if (connection) {
        SDL_SetAtomicPointer(&dt_watch_inbox, connection->inbox);
        SDL_SetAtomicPointer(&dt_watch_state, connection->state);
    }
    SDL_UnlockMutex(blegatt_lock);
    if (!DT_CHECK(connection != NULL, "the listener made no connection")) {
        goto done;
    }
    DT_CHECK(DT_WaitCalls(FAKE_OPEN, -1, 1, DT_WAIT_MS), "no Open");
    DT_CHECK(DT_Position(FAKE_OPEN, -1, 0, &open) >= 0 && !open.result, "the Open did not fail");
    DT_CHECK(DT_WaitHostIdle(address, DT_WAIT_MS), "the session did not end");
    start = SDL_GetTicks();
    while (!DT_Expired(start, DT_WAIT_MS)) {
        DT_Pump();
        if (SDL_GetAtomicInt(&dt_state_frees) > 0 && DT_FindConnection(address) == NULL) {
            reaped = true;
            break;
        }
    }
    DT_CHECK(reaped, "the record of the failed connect was not reaped");
    DT_CHECK(SDL_GetAtomicInt(&dt_state_frees) == 1, "the module state was freed %d times", SDL_GetAtomicInt(&dt_state_frees));
    DT_CHECK(SDL_GetAtomicInt(&dt_inbox_frees) == 1, "the inbox was freed %d times, expected once with the record",
             SDL_GetAtomicInt(&dt_inbox_frees));

done:
    SDL_SetAtomicPointer(&dt_watch_inbox, NULL);
    SDL_SetAtomicPointer(&dt_watch_state, NULL);
    DT_Stop();
    DT_End();
}

/* Suspends the session thread where it holds the connection's mutex free */
static bool DT_SuspendQuiet(BLEGATT_Connection *connection, HANDLE thread)
{
    int tries;

    for (tries = 0; tries < 1000; ++tries) {
        if (SuspendThread(thread) == (DWORD)-1) {
            return false;
        }
        if (SDL_TryLockMutex(connection->mutex)) {
            SDL_UnlockMutex(connection->mutex);
            return true;
        }
        ResumeThread(thread);
        SDL_Delay(1);
    }
    return false;
}

/* Scenario (y): a value that arrived before an Open and was decoded after
   it. The first update sends the state Open took, stamped at the Open, and
   then the change, which may not be stamped before it: one joystick's
   events never go back in time. The session thread is suspended to hold
   the decode past the Open. */
static void ScenarioOpenTimestamps(void)
{
    static const Uint64 address = 0xA4C138F1E303;
    static const Uint8 rest[SDL_POKEBALL_REPORT_SIZE] = { 0x00, 0x00, 0x00, 0x07, 0x6C };
    Uint8 pressed[SDL_POKEBALL_REPORT_SIZE];
    SDL_BLEAdvertisement ad;
    BLEGATT_Connection *connection;
    SDL_Joystick *joystick = NULL;
    SDL_JoystickID id;
    HANDLE thread = NULL;
    SDL_Event events[64];
    Uint64 pushed_ns = 0, open_ns = 0, down_ts = 0, up_ts = 0;
    int count, i, link, order = 0, down_order = -1, up_order = -1;
    bool suspended = false;

    DT_Begin("y", "event times after Open");
    SDL_memcpy(pressed, rest, sizeof(pressed));
    pressed[1] = 0x01; /* The top button */
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "no battery read followed the advertisement")) {
        goto done;
    }
    link = DT_Link(address);
    id = DT_StreamUntilJoystick(link, SDL_POKEBALL_INPUT, pressed, sizeof(pressed));
    if (!DT_CHECK(id != 0, "no joystick")) {
        goto done;
    }
    DT_PumpFor(100);
    connection = DT_FindConnection(address);
    if (!DT_CHECK(connection != NULL, "no connection")) {
        goto done;
    }
    thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, (DWORD)SDL_GetThreadID(connection->session_thread));
    if (!DT_CHECK(thread != NULL, "OpenThread failed")) {
        goto done;
    }
    suspended = DT_SuspendQuiet(connection, thread);
    if (!DT_CHECK(suspended, "the session thread could not be suspended")) {
        goto done;
    }
    /* The release arrives while the session thread cannot decode it */
    pushed_ns = SDL_GetTicksNS();
    DT_CHECK(DT_Push(link, SDL_POKEBALL_INPUT, rest, sizeof(rest)), "the input characteristic has no callback");
    SDL_Delay(5);
    SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    open_ns = SDL_GetTicksNS();
    joystick = SDL_OpenJoystick(id);
    ResumeThread(thread);
    suspended = false;
    if (!DT_CHECK(joystick != NULL, "SDL_OpenJoystick failed: %s", SDL_GetError())) {
        goto done;
    }
    SDL_Delay(20); /* The session thread decodes the release */
    DT_PumpFor(100);
    count = SDL_PeepEvents(events, DT_COUNT(events), SDL_PEEKEVENT, SDL_EVENT_JOYSTICK_BUTTON_DOWN, SDL_EVENT_JOYSTICK_BUTTON_UP);
    for (i = 0; i < count; ++i) {
        if (events[i].jbutton.which != id) {
            continue;
        }
        if (events[i].type == SDL_EVENT_JOYSTICK_BUTTON_DOWN && down_order < 0) {
            down_order = order;
            down_ts = events[i].common.timestamp;
        } else if (events[i].type == SDL_EVENT_JOYSTICK_BUTTON_UP && up_order < 0) {
            up_order = order;
            up_ts = events[i].common.timestamp;
        }
        ++order;
    }
    printf("scenario (y): value pushed at %" SDL_PRIu64 " ns, joystick opened at %" SDL_PRIu64 " ns, press stamped %" SDL_PRIu64
           " ns, release stamped %" SDL_PRIu64 " ns\n",
           pushed_ns, open_ns, down_ts, up_ts);
    DT_CHECK(down_order == 0 && up_order == 1, "expected the Open-time press first and the release second, got orders %d and %d",
             down_order, up_order);
    DT_CHECK(down_ts >= open_ns, "the press is stamped %" SDL_PRIu64 ", before the Open at %" SDL_PRIu64, down_ts, open_ns);
    DT_CHECK(up_ts >= down_ts, "the release is stamped %" SDL_PRIu64 ", %" SDL_PRIu64 " ns before the press queued ahead of it",
             up_ts, (up_ts < down_ts) ? down_ts - up_ts : 0);

done:
    if (thread) {
        if (suspended) {
            ResumeThread(thread);
        }
        CloseHandle(thread);
    }
    if (joystick) {
        SDL_CloseJoystick(joystick);
    }
    DT_Stop();
    DT_End();
}

/* Waits on the connection's exit flags with Windows' clock, so no SDL tick
   function runs */
static bool DT_WaitThreadsRaw(BLEGATT_Connection *connection, ULONGLONG timeout_ms)
{
    const ULONGLONG start = GetTickCount64();

    while (GetTickCount64() - start < timeout_ms) {
        if (SDL_GetAtomicInt(&connection->session_exited) && SDL_GetAtomicInt(&connection->executor_exited)) {
            return true;
        }
        Sleep(1);
    }
    return false;
}

/* One part of scenario (z): SDL_Quit while a Close hangs, with or without a
   lost link. After SDL_Quit returns, no SDL tick function runs on this
   thread until the final SDL_GetTicks, which reports how long ago SDL's
   tick base was set. 0 on a setup failure. */
static Uint64 DT_QuitThenRelease(Uint64 address, bool lose, bool *ended)
{
    static const Uint8 rest[SDL_POKEBALL_REPORT_SIZE] = { 0x00, 0x00, 0x00, 0x07, 0x6C };
    SDL_BLEAdvertisement ad;
    BLEGATT_Connection *old;
    FakeConfig config;
    int link;

    *ended = false;
    Fake_Reset();
    if (!DT_StartListening(NULL)) {
        return 0;
    }
    DT_Ad(&ad, address, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "no battery read followed the advertisement")) {
        SDL_Quit();
        return 0;
    }
    link = DT_Link(address);
    if (!DT_CHECK(DT_StreamUntilJoystick(link, SDL_POKEBALL_INPUT, rest, sizeof(rest)) != 0, "no joystick")) {
        SDL_Quit();
        return 0;
    }
    old = DT_FindConnection(address);
    DT_GetConfig(&config);
    config.close_blocks = true;
    DT_SetConfig(&config);
    if (lose) {
        DT_CHECK(DT_LoseLink(link), "Open received no atomic for link loss");
        DT_CHECK(DT_WaitNoJoystick(DT_WAIT_MS), "the joystick stayed after the loss");
        DT_CHECK(DT_WaitCalls(FAKE_CLOSE, link, 1, DT_WAIT_MS), "no Close followed the loss");
    }
    SDL_Quit();
    /* From here on, no SDL tick function on this thread */
    SDL_SetAtomicInt(&fake.close_release, 1);
    *ended = DT_WaitThreadsRaw(old, 5000);
    Sleep(1500);
    return SDL_GetTicks();
}

/* Scenario (z): the threads of a connection SDL_Quit left to end on its
   own read no SDL clock once its session has ended, since SDL_GetTicks
   after SDL_Quit starts SDL's tick base and timer resolution again
   (SDL_timer.c). With the link lost before SDL_Quit, and without, as the
   control, SDL's tick base 1500 ms after the threads ended is still unset. */
static void ScenarioNoClockAfterQuit(void)
{
    Uint64 control, lost;
    bool control_ended, lost_ended;

    DT_Begin("z", "no SDL clock from a connection SDL_Quit left");
    control = DT_QuitThenRelease(0xA4C138F1E304, false, &control_ended);
    lost = DT_QuitThenRelease(0xA4C138F1E305, true, &lost_ended);
    printf("scenario (z): SDL_GetTicks 1500 ms after the abandoned threads ended: %" SDL_PRIu64 " ms without a lost link, %" SDL_PRIu64
           " ms with one\n",
           control, lost);
    DT_CHECK(control_ended && lost_ended, "the abandoned threads did not end once the Close returned");
    DT_CHECK(control < 500, "without a lost link the tick base was set %" SDL_PRIu64 " ms before the check", control);
    DT_CHECK(lost < 500, "with a lost link the tick base was set %" SDL_PRIu64 " ms before the check", lost);
    Fake_Reset();
    DT_End();
}

/* Scenario (A): a pairing that succeeds as the link drops. The fake sets the
   lost flag inside Pair, before the executor posts the success. The
   session takes the success first, queues its discovery and ends on the
   loss as for a loss during discovery, so the host counts no failed
   pairing. A second Daydream that pairs without the drop and loses its link
   later counts none either. */
static void ScenarioPairThenLoss(void)
{
    static const Uint64 first = 0xD0B5C27A4E31, second = 0xD0B5C27A4E32;
    SDL_BLEAdvertisement ad;
    FakeConfig config;
    FakeCall pair;
    Uint64 until = 0;
    int failures, control;

    DT_Begin("A", "a pairing that succeeds as the link drops");
    DT_GetConfig(&config);
    config.pair_then_lose = true;
    DT_SetConfig(&config);
    if (!DT_StartListening("1")) {
        goto done;
    }
    DT_Ad(&ad, first, SDL_BLE_AD_ADVERTISEMENT, "Daydream controller");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    DT_CHECK(DT_WaitCalls(FAKE_PAIR, -1, 1, DT_WAIT_MS), "no pairing");
    DT_CHECK(DT_WaitHostIdle(first, DT_WAIT_MS), "the session did not end");
    DT_CHECK(DT_Position(FAKE_PAIR, -1, 0, &pair) >= 0 && pair.result, "the pairing did not succeed");
    failures = DT_HostPairingFailures(first);
    printf("scenario (A): the pairing succeeded, then the host counts %d failed pairings and %d discoveries ran\n", failures,
           DT_Count(FAKE_DISCOVER, -1));
    DT_CHECK(failures == 0, "the host counts %d failed pairings after a pairing that succeeded", failures);
    DT_CHECK(DT_Count(FAKE_DISCOVER, -1) == 1, "%d discoveries after the pairing, expected the one it queued", DT_Count(FAKE_DISCOVER, -1));
    if (DT_CHECK(DT_HostUntil(first, &until), "the host holds no entry for the address")) {
        DT_CHECK(until > SDL_GetTicks(), "the address waits no time after a loss before the joystick appeared");
    }

    /* Positive control */
    DT_GetConfig(&config);
    config.pair_then_lose = false;
    DT_SetConfig(&config);
    DT_Ad(&ad, second, SDL_BLE_AD_ADVERTISEMENT, "Daydream controller");
    DT_CHECK(DT_Advertise(&ad), "no listener took the advertisement");
    if (DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 1, DT_WAIT_MS), "the second Daydream did not start")) {
        DT_CHECK(DT_LoseLink(DT_Link(second)), "no lost atomic");
        DT_CHECK(DT_WaitHostIdle(second, DT_WAIT_MS), "the second session did not end");
        control = DT_HostPairingFailures(second);
        DT_CHECK(control == 0, "the control counts %d failed pairings", control);
    }

done:
    DT_Stop();
    DT_End();
}

/* Scenario (B): SDL_Quit while a session thread that has given the host its
   end is held before its last log line, here in the destruction of a Zwift
   Play half's keys. SDL_Quit waits for that thread instead of leaving it,
   so its line comes before SDL_Quit returns and nothing is logged after. */
static void ScenarioQuitWhileFinishing(void)
{
    static const Uint64 address = 0xF1D7329A4C81;
    static const char idle[] = "07 08 00 10 01 18 01 20 01 28 01 30 01 38 01 40 00 48 00";
    Uint8 message[32];
    size_t length;
    Uint64 start;
    int link, ended, abandoned, after, elapsed;

    DT_Begin("B", "SDL_Quit while a session thread finishes");
    length = DT_Hex(idle, message, sizeof(message));
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    if (!DT_CHECK(DT_ConnectZwiftHalf(address, SDL_ZWIFT_PLAY_RIGHT, message, length, 1, 0, &link) != 0, "no Zwift joystick")) {
        goto done;
    }
    SDL_SetAtomicInt(&fake.hold_destroy, 1);
    ended = DT_EndedLines();
    abandoned = DT_AbandonLog(NULL, 0);
    start = SDL_GetPerformanceCounter();
    SDL_Quit();
    elapsed = (int)((SDL_GetPerformanceCounter() - start) * 1000 / SDL_GetPerformanceFrequency());
    after = DT_EndedLines();
    SDL_SetAtomicInt(&fake.hold_destroy, 0);
    printf("scenario (B): SDL_Quit took %d ms with the session thread held\n", elapsed);
    DT_CHECK(SDL_GetAtomicInt(&fake.destroys_entered) == 1, "the keys were destroyed %d times before SDL_Quit returned",
             SDL_GetAtomicInt(&fake.destroys_entered));
    DT_CHECK(after == ended + 1, "the session logged %d end lines before SDL_Quit returned, expected 1", after - ended);
    DT_CHECK(DT_AbandonLog(NULL, 0) == abandoned, "SDL_Quit left the finishing session to end on its own");
    /* A thread still held would log once released */
    {
        const ULONGLONG wait = GetTickCount64();

        while (SDL_GetAtomicInt(&fake.destroys_left) < 1 && GetTickCount64() - wait < DT_DESTROY_CEILING_MS + 1000) {
            Sleep(1);
        }
        Sleep(200);
    }
    DT_CHECK(DT_EndedLines() == after, "the session logged its end %d times after SDL_Quit returned", DT_EndedLines() - after);

done:
    SDL_SetAtomicInt(&fake.hold_destroy, 0);
    DT_Stop();
    DT_End();
}

/* Scenario (C): SDL's ignore lists apply where the joystick is added, by
   the identity's vendor, product and name.
   SDL_HINT_JOYSTICK_BLACKLIST_DEVICES naming the Daydream's IDs leaves its
   published connection without a joystick, while a Poke Ball, which no list
   names, appears in the same run, and SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES
   does the same. SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT naming only
   the Daydream leaves the Poke Ball, whose IDs are 0, without one, and the
   Daydream appears. */
static void DT_IgnoreRun(const char *hint, const char *value, bool daydream_listed)
{
    static const Uint64 daydream = 0xD0B5C27A4E41, pokeball = 0xA4C138F1E311;
    static const Uint8 rest[SDL_POKEBALL_REPORT_SIZE] = { 0x00, 0x00, 0x00, 0x07, 0x6C };
    const bool daydream_shown = !daydream_listed;
    Uint8 flat[20];
    SDL_BLEAdvertisement ad;
    SDL_JoystickID id = 0;
    FakeConfig config;
    const char *name;
    Uint64 start;
    int lines;

    Fake_Reset();
    (void)DT_Hex(dt_daydream_flat, flat, sizeof(flat));
    DT_GetConfig(&config);
    config.bonded = true;
    DT_SetConfig(&config);
    DT_SetHint(hint, value);
    lines = DT_IgnoredLines();
    if (!DT_StartListening(NULL)) {
        goto done;
    }
    /* Both start up and stream */
    DT_Ad(&ad, daydream, SDL_BLE_AD_ADVERTISEMENT, "Daydream controller");
    DT_CHECK(DT_Advertise(&ad), "no listener took the Daydream's advertisement");
    DT_Ad(&ad, pokeball, SDL_BLE_AD_ADVERTISEMENT, "Pokemon PBP");
    DT_CHECK(DT_Advertise(&ad), "no listener took the Poke Ball's advertisement");
    if (!DT_CHECK(DT_WaitCalls(FAKE_READ, -1, 2, DT_WAIT_MS), "the devices did not start up")) {
        goto done;
    }
    start = SDL_GetTicks();
    while (!(DT_Published(daydream) && DT_Published(pokeball)) && !DT_Expired(start, DT_WAIT_MS)) {
        (void)DT_Push(DT_Link(daydream), SDL_DAYDREAM_POSE, flat, sizeof(flat));
        (void)DT_Push(DT_Link(pokeball), SDL_POKEBALL_INPUT, rest, sizeof(rest));
        DT_PumpFor(20);
    }
    DT_CHECK(DT_Published(daydream) && DT_Published(pokeball), "the devices did not publish");
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(DT_Joysticks(&id) == 1, "%d joysticks with %s set to %s, expected 1", DT_Joysticks(NULL), hint, value);
    name = SDL_GetJoystickNameForID(id);
    DT_CHECK(name && SDL_strcmp(name, daydream_shown ? "Google Daydream Controller" : "Poke Ball Plus") == 0,
             "the joystick with %s set to %s is \"%s\"", hint, value, name ? name : "(null)");
    DT_CHECK(DT_IgnoredLines() == lines + 1, "%d lines for an ignored device, expected 1", DT_IgnoredLines() - lines);
    DT_CHECK(DT_Connections(daydream_shown ? pokeball : daydream) == 1, "the ignored device's connection went");

done:
    DT_Stop();
}

static void ScenarioIgnoreLists(void)
{
    DT_Begin("C", "SDL's ignore lists");
    DT_IgnoreRun(SDL_HINT_JOYSTICK_BLACKLIST_DEVICES, "0x18D1/0x9210", true);
    DT_IgnoreRun(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES, "0x18D1/0x9210", true);
    DT_IgnoreRun(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT, "0x18D1/0x9210", false);
    DT_End();
}

/* Scenario (D): with the Switch 2 driver alone on, as PadForge runs it, its
   Detect has the transport check the watcher every
   BLEGATT_WATCHER_CHECK_MS, as the BLE GATT driver's Detect does, so a
   watcher that did not start or that aborted runs again. */
static void ScenarioSwitch2WatcherCheck(void)
{
    FakeCall added, call;
    Uint64 start;
    int restarts = 0;

    DT_Begin("D", "the Switch 2 driver's watcher check");
    dt_switch2 = true;
    SDL_LockMutex(fake.mutex);
    fake.watcher_aborted = true;
    SDL_UnlockMutex(fake.mutex);
    if (!DT_Start(NULL, NULL)) {
        goto done;
    }
    if (!DT_CHECK(DT_Count(FAKE_ADD_LISTENER, -1) == 1 && DT_ListenerPresent(), "the Switch 2 driver added no listener")) {
        goto done;
    }
    /* One branch, an 0xFF section that starts with Nintendo's company ID,
       0x0553, low byte first (hifihedgehog/SDL#55). A Pro Controller's
       advertisement passes it. */
    {
        SDL_BLEFilterBranch want;
        SDL_BLEAdvertisement sw2;
        bool passes;

        SDL_zero(want);
        want.kind = SDL_BLE_FILTER_BYTES;
        want.ad_type = 0xFF;
        want.offset = 0;
        want.length = 2;
        want.bytes[0] = 0x53;
        want.bytes[1] = 0x05;
        DT_SW2Ad(&sw2, 0x98B6E9000055ULL, USB_PRODUCT_NINTENDO_SWITCH2_PRO);
        SDL_LockMutex(fake.mutex);
        DT_CHECK(fake.nbranches == 1 && DT_SameBranch(&fake.branches[0], &want),
                 "the Switch 2 driver brought %d filter branches, not its one 0xFF branch 53 05", fake.nbranches);
        passes = (fake.nbranches == 1 && SDL_BLE_FilterBranchMatches(&fake.branches[0], &sw2));
        SDL_UnlockMutex(fake.mutex);
        DT_CHECK(passes, "a Pro Controller's advertisement does not pass the Switch 2 driver's branch");
    }
    start = SDL_GetTicks();
    for (;;) {
        SDL_LockMutex(fake.mutex);
        restarts = fake.watcher_restarts;
        SDL_UnlockMutex(fake.mutex);
        if (restarts != 0 || DT_Expired(start, 2 * BLEGATT_WATCHER_CHECK_MS)) {
            break;
        }
        DT_Pump();
    }
    DT_CHECK(restarts == 1, "%d watcher restarts in %d ms with only the Switch 2 driver listening", restarts,
             2 * BLEGATT_WATCHER_CHECK_MS);
    if (DT_Position(FAKE_ADD_LISTENER, -1, 0, &added) >= 0 && DT_Position(FAKE_CHECK_WATCHER, -1, 0, &call) >= 0) {
        DT_CHECK(call.time_ns - added.time_ns >= SDL_MS_TO_NS(BLEGATT_WATCHER_CHECK_MS - DT_TICK_SLACK_MS),
                 "the first watcher check came %" SDL_PRIu64 " ms after the listener", SDL_NS_TO_MS(call.time_ns - added.time_ns));
    }
    DT_CHECK(SW2_HelperCalls() == 0, "the Switch 2 driver called %d helpers with no Switch 2 in range", SW2_HelperCalls());

done:
    DT_Stop();
    dt_switch2 = false;
    DT_End();
}

/* The Switch 2 driver against the scripted Switch 2 of testblegattswitch2.c
   (hifihedgehog/SDL#38). Each scenario arms one device, starts SDL with
   only the Switch 2 driver on, hands the driver the device's advertisement
   and waits for its connect thread to end. */

/* A clone's connect: two reads of 500 ms that nothing answers, for a clone
   that answers 649d4ac9 the wait for the unified input, and the console
   session */
#define DT_SW2_WAIT_MS 10000
/* BLE_WATCHER_CHECK_MS of the Switch 2 driver, which the scripted Switch 2's
   own file compiles */
#define DT_SW2_WATCHER_CHECK_MS 2000

/* BLE_CONSOLE_FALLBACK_MS of SDL_ble_switch2joystick.c */
#define DT_SW2_FALLBACK_MS 1500

/* How much sooner than its timeout a semaphore wait may end, at the
   granularity of the Windows clock */
#define DT_SW2_WAIT_SLACK_MS 50

/* The console's commands with every reply matched. Each reply arrives
   within a few ms, and a reply the driver misses costs its 700 ms wait
   (BLE_CONSOLE_REPLY_MS). */
#define DT_SW2_SESSION_LIMIT_MS 3000

/* BLE_CONSOLE_COMMAND_GAP_MS, the spacing of the console commands whose
   replies the driver does not wait for, and how much sooner the next call
   may come at the clock's granularity */
#define DT_SW2_GAP_MS       25
#define DT_SW2_GAP_SLACK_MS 5

/* BLE_RECOVERY_WAIT_MS and BLE_RECOVERY_POLL_MS: how long a lost link may
   take to come back, and how often the driver reads its status meanwhile */
#define DT_SW2_RECOVERY_MS 12000
#define DT_SW2_POLL_MS     250
/* The longest the reads may lie apart on average. Each poll sleeps five
   50 ms slices, which a loaded machine stretches: 280 ms was measured in
   the AddressSanitizer build with four other processes busy. */
#define DT_SW2_POLL_LIMIT_MS 400

/* How much later than its 12 s a recovery that failed may end: the last
   poll, then a pass of Detect */
#define DT_SW2_RECOVERY_SLACK_MS 1000

/* Scenario (G)'s replies, each this slow, and the time its console commands
   take with only the two calibration reads waiting for theirs: 14 gaps of
   25 ms and two replies, about 650 ms. A driver that waited for all 16
   replies would take 2400 ms or more. */
#define DT_SW2_SLOW_REPLIES_MS  150
#define DT_SW2_QUICK_SESSION_MS 1500

/* BLE_ReadMotion's scales: 8 g, and 34.8 rad/s, over 32767 */
#define DT_SW2_ACCEL (9.80665 * 8.0 / 32767.0)
#define DT_SW2_GYRO  (34.8 / 32767.0)

/* A scenario's own address. The driver keeps a failed address's backoff
   across SDL_Quit (BLE_NoteConnectFailure), so no two scenarios share one. */
#define DT_SW2_ADDRESS(n) (0x98B6E9000000ULL | (Uint64)(n))

#define DT_SW2_BUTTON(b) ((Uint32)1 << (b))

/* The first two reports of an OEM Joy-Con 2 (R) on the unified input, and
   its factory stick block at 0x130A8, from the capture in PadForge
   discussion #491 */
static const char dt_sw2_oem_report1[] =
    "9b080000000000e0ff0ffff77fc2b78100000000ff11080c0066002b01e6ff480d000000000000000001d1900000bdfe1ffdb9047f0e6d0095ff7b00000000";
static const char dt_sw2_oem_report2[] =
    "a2080000000000e0ff0ffff77fc2b78100000000ff11080c0064002d01e8ff480d00000000000000000127930000b8fedffc1305df0e8a00feff5f00000000";
static const char dt_sw2_oem_factory[] = "fb 77 81 97 b4 49 db 44 4b";

/* Console reports of a NYXI Hyperion 3 from joycon2android
   ConsolePacketParserTest.kt: the right half at rest, and both halves lying
   flat with gravity on z and no button down */
static const char dt_sw2_resting_right[] = "02 18 00 00 07 00 F8 7F 00 00 00 00 00 00 00 1E";
static const char dt_sw2_flat_right[] =
    "46 18 00 00 07 00 B8 7F 00 00 00 00 00 00 00 1E FF 86 01 0C 02 00 33 56 01 2F 0F 2C 00 "
    "3A AB 89 00 00 02 01 00 00 84 FF 00 00 F6 0F 00 00 00 00 00 00 00 00 00 00 00 00 00 "
    "00 00 00 00 00 00";
static const char dt_sw2_flat_left[] =
    "46 18 00 00 07 F1 17 82 00 00 00 00 00 00 1E FC 8E 01 0C 00 2E 88 BA 01 8E 52 08 01 A3 "
    "ED 77 00 00 99 FF 00 00 1C 00 00 00 EF 0F 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "
    "00 00 00 00 00 00";

/* A user block, the B2 A1 magic then neutral (2100, 1990), max (1300, 1310)
   and min (1200, 1210), and a second factory block, neutral (2000, 2060),
   max (1250, 1260) and min (1150, 1160) */
static const char dt_sw2_user[] = "B2 A1 34 68 7C 14 E5 51 B0 A4 4B";
static const char dt_sw2_factory2[] = "D0 C7 80 E2 C4 4E 7E 84 48";

/* The user block without the magic, which holds no user calibration */
static const char dt_sw2_user_no_magic[] = "00 00 34 68 7C 14 E5 51 B0 A4 4B";

/* The unified path's input-mode write (BLE_StartUnifiedJoyCon) */
static const char dt_sw2_input_mode[] = "01 00 00 00 00 00 00 00 00 03 30";

/* A console's commands, as the side's command characteristic receives them
   after their 17 zero bytes: switch2_controller_research
   bluetooth_interface.md "JoyCon 2" without the pairing commands 0x15 and
   the two 0x03 commands after them, as joycon2android ConsoleCommands.kt and
   ConsoleSession.kt send it. The LED byte lights all four, as joycon2android
   starts its session with no player assigned. Only the reads of 0x13080
   and 0x1FC040, which carry the stick calibration, wait for their replies.
   Every other command goes out without, DT_SW2_GAP_MS apart, as FlexInput's
   write_quick spaces them (hifihedgehog/SDL#49). */
static const struct
{
    const char *hex;
    bool waited;
} dt_sw2_console_sequence[] = {
    { "07 91 01 01 00 00 00 00", false },
    { "02 91 01 04 00 08 00 00 40 7E 00 00 00 30 01 00", false },
    { "10 91 01 01 00 00 00 00", false },
    { "16 91 01 01 00 00 00 00", false },
    { "0A 91 01 02 00 04 00 00 03 00 00 00", false },
    { "09 91 01 07 00 08 00 00 0F 00 00 00 00 00 00 00", false },
    { "0C 91 01 02 00 04 00 00 37 00 00 00", false },
    { "02 91 01 04 00 08 00 00 40 7E 00 00 80 30 01 00", true },
    { "02 91 01 04 00 08 00 00 40 7E 00 00 40 C0 1F 00", true },
    { "02 91 01 04 00 08 00 00 10 7E 00 00 40 30 01 00", false },
    { "02 91 01 04 00 08 00 00 18 7E 00 00 00 31 01 00", false },
    { "11 91 01 03 00 00 00 00", false },
    { "02 91 01 04 00 08 00 00 20 7E 00 00 60 30 01 00", false },
    { "0A 91 01 08 00 14 00 00 01 59 09 00 00 FF FF FF FF 35 00 46 00 00 00 00 00 00 00 00", false },
    { "11 91 01 01 00 00 00 00", false },
    { "0C 91 01 04 00 04 00 00 37 00 00 00", false }
};

/* A transport call of the Switch 2 driver, as the scripted Switch 2
   records it */
typedef struct DT_SW2Step
{
    SW2EventKind kind;
    int characteristic;
    bool response;   /* a write's */
    const char *hex; /* the bytes, NULL for none, a console command's after its 17 zero bytes */
} DT_SW2Step;

#define DT_SW2_HANDLER(c)     { SW2_EVENT_HANDLER, (c), false, NULL }
#define DT_SW2_AGAIN(c)       { SW2_EVENT_HANDLER_AGAIN, (c), false, NULL }
#define DT_SW2_NOTIFY(c)      { SW2_EVENT_NOTIFY, (c), false, NULL }
#define DT_SW2_WRITE(c, r, h) { SW2_EVENT_WRITE, (c), (r), (h) }
#define DT_SW2_RATE           { SW2_EVENT_DESCRIPTOR, SW2_NATIVE_INPUT, false, "85 00" }
#define DT_SW2_STATUS         { SW2_EVENT_STATUS, -1, false, NULL }
#define DT_SW2_SESSION_OPEN   { SW2_EVENT_SESSION_OPEN, -1, false, NULL }
#define DT_SW2_SESSION_CLOSE  { SW2_EVENT_SESSION_CLOSE, -1, false, NULL }
#define DT_SW2_LINK_DOWN      { SW2_EVENT_LINK, -1, false, "00" }
#define DT_SW2_LINK_UP        { SW2_EVENT_LINK, -1, false, "01" }
#define DT_SW2_LED(c, led)    DT_SW2_WRITE((c), true, "09 91 01 07 00 08 00 00 " led " 00 00 00 00 00 00 00")

/* The steps of a clone's connect up to its console commands: the session
   with MaintainConnection, the two reads of the stick calibration that
   nothing answers, the unified input, then the session start and the
   side's extended response */
static const DT_SW2Step dt_sw2_clone_before[] = {
    DT_SW2_SESSION_OPEN,
    DT_SW2_STATUS,
    DT_SW2_HANDLER(SW2_RESPONSE),
    DT_SW2_NOTIFY(SW2_RESPONSE),
    DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 40 C0 1F 00"),
    DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 A8 30 01 00"),
    DT_SW2_HANDLER(SW2_UNIFIED_INPUT),
    DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
    DT_SW2_WRITE(SW2_SESSION_START, true, "01 00"),
    DT_SW2_HANDLER(SW2_EXTENDED_RESPONSE),
    DT_SW2_NOTIFY(SW2_EXTENDED_RESPONSE)
};

static const char *const dt_sw2_roles[SW2_CHARACTERISTICS] = {
    "the unified input", "649d4ac9", "c765a961", "the vibration output",
    "the side's command", "the side's input", "the side's extended response", "the session start"
};

static SW2Event dt_sw2_events[SW2_MAX_EVENTS];
static int dt_sw2_nevents;

/* Takes the scripted Switch 2's record of the driver's calls */
static int DT_SW2Events(void)
{
    dt_sw2_nevents = SDL_min(SW2_Events(dt_sw2_events, SW2_MAX_EVENTS), SW2_MAX_EVENTS);
    return dt_sw2_nevents;
}

static void DT_SW2Describe(SW2EventKind kind, int characteristic, bool response, const Uint8 *data, int length, char *out, size_t size)
{
    static const char *const kinds[] = {
        "a write to", "notifications on", "a handler on", "a descriptor write to", "the status handler of",
        "the same handler again on", "the session of", "the session's close on", "the link of"
    };
    char hex[3 * sizeof(dt_sw2_events[0].data) + 1];

    DT_HexText(data, (size_t)SDL_max(length, 0), hex, sizeof(hex));
    (void)SDL_snprintf(out, size, "%s %s%s%s%s", kinds[kind],
                       (characteristic >= 0 && characteristic < SW2_CHARACTERISTICS) ? dt_sw2_roles[characteristic] : "the device",
                       response ? " with response" : "", length > 0 ? ": " : "", hex);
}

static bool DT_SW2Matches(const SW2Event *event, const DT_SW2Step *step)
{
    Uint8 bytes[sizeof(event->data)];
    int length = 0, skip = 0, i;

    if (event->kind != step->kind || event->characteristic != step->characteristic) {
        return false;
    }
    if (step->kind == SW2_EVENT_WRITE && event->response != step->response) {
        return false;
    }
    if (step->kind == SW2_EVENT_DESCRIPTOR && !event->report_rate) {
        return false;
    }
    if (step->hex) {
        length = (int)DT_Hex(step->hex, bytes, sizeof(bytes));
    }
    if (step->kind == SW2_EVENT_WRITE && step->characteristic == SW2_CONSOLE_COMMAND) {
        skip = 17;
        if (event->length < skip) {
            return false;
        }
        for (i = 0; i < skip; ++i) {
            if (event->data[i] != 0) {
                return false;
            }
        }
    }
    return event->length - skip == length && SDL_memcmp(&event->data[skip], bytes, (size_t)length) == 0;
}

/* The recorded calls from first on are the steps, in order. Returns the
   index after them, or -1. */
static int DT_SW2CheckSteps(int line, int first, const DT_SW2Step *steps, int nsteps)
{
    char expected[400], got[400];
    Uint8 bytes[sizeof(dt_sw2_events[0].data)];
    int i, length;

    if (first < 0) {
        return -1;
    }
    for (i = 0; i < nsteps; ++i) {
        const DT_SW2Step *step = &steps[i];

        length = step->hex ? (int)DT_Hex(step->hex, bytes, sizeof(bytes)) : 0;
        DT_SW2Describe(step->kind, step->characteristic, step->response, bytes, length, expected, sizeof(expected));
        if (first + i >= dt_sw2_nevents) {
            DT_Check(false, line, "call %d: the driver made none where %s was due", first + i, expected);
            return -1;
        }
        if (!DT_SW2Matches(&dt_sw2_events[first + i], step)) {
            const SW2Event *event = &dt_sw2_events[first + i];

            DT_SW2Describe(event->kind, event->characteristic, event->response, event->data, event->length, got, sizeof(got));
            DT_Check(false, line, "call %d: the driver made %s where %s was due", first + i, got, expected);
            return -1;
        }
    }
    DT_Check(true, line, "steps");
    return first + nsteps;
}

/* The index of the first recorded call of that kind on that characteristic
   from first on, or -1 */
static int DT_SW2Find(int first, SW2EventKind kind, int characteristic)
{
    int i;

    for (i = SDL_max(first, 0); i < dt_sw2_nevents; ++i) {
        if (dt_sw2_events[i].kind == kind && dt_sw2_events[i].characteristic == characteristic) {
            return i;
        }
    }
    return -1;
}

static int DT_SW2Count(SW2EventKind kind, int characteristic)
{
    int i, count = 0;

    for (i = 0; i < dt_sw2_nevents; ++i) {
        if (dt_sw2_events[i].kind == kind && dt_sw2_events[i].characteristic == characteristic) {
            ++count;
        }
    }
    return count;
}

/* The index of the first write of exactly these bytes, on any
   characteristic and a console command's after its 17 zero bytes, or -1 */
static int DT_SW2FindWrite(const char *hex)
{
    Uint8 bytes[sizeof(dt_sw2_events[0].data)];
    const int length = (int)DT_Hex(hex, bytes, sizeof(bytes));
    int i;

    for (i = 0; i < dt_sw2_nevents; ++i) {
        const SW2Event *event = &dt_sw2_events[i];
        const int skip = (event->characteristic == SW2_CONSOLE_COMMAND) ? 17 : 0;

        if (event->kind == SW2_EVENT_WRITE && event->length - skip == length &&
            SDL_memcmp(&event->data[skip], bytes, (size_t)length) == 0) {
            return i;
        }
    }
    return -1;
}

/* The Switch 2 driver's lines since DT_SW2Start that hold text */
static int DT_SW2LogCount(const char *text)
{
    int i, count = 0;

    SDL_LockMutex(dt_log_lock);
    for (i = 0; i < dt_sw2_log_count; ++i) {
        if (SDL_strstr(dt_sw2_log[i], text)) {
            ++count;
        }
    }
    SDL_UnlockMutex(dt_log_lock);
    return count;
}

static bool DT_SW2WaitLog(const char *text, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (DT_SW2LogCount(text) > 0) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

/* Pumps until count of the Switch 2 driver's lines hold text */
static bool DT_SW2WaitLogCount(const char *text, int count, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        if (DT_SW2LogCount(text) >= count) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

/* The number right after text in the nth, from 0, of the Switch 2 driver's
   lines that hold it, or -1 */
static long DT_SW2LogNumber(const char *text, int nth)
{
    long value = -1;
    int i;

    SDL_LockMutex(dt_log_lock);
    for (i = 0; i < dt_sw2_log_count; ++i) {
        const char *at = SDL_strstr(dt_sw2_log[i], text);

        if (at && nth-- == 0) {
            value = SDL_strtol(at + SDL_strlen(text), NULL, 10);
            break;
        }
    }
    SDL_UnlockMutex(dt_log_lock);
    return value;
}

/* The recorded calls of that kind, on any characteristic */
static int DT_SW2CountKind(SW2EventKind kind)
{
    int i, count = 0;

    for (i = 0; i < dt_sw2_nevents; ++i) {
        if (dt_sw2_events[i].kind == kind) {
            ++count;
        }
    }
    return count;
}

/* The index of the first recorded call of that kind on that characteristic
   of that link's objects from first on, or -1 */
static int DT_SW2FindOn(int first, SW2EventKind kind, int characteristic, int generation)
{
    int i;

    for (i = SDL_max(first, 0); i < dt_sw2_nevents; ++i) {
        const SW2Event *event = &dt_sw2_events[i];

        if (event->kind == kind && event->characteristic == characteristic && event->generation == generation) {
            return i;
        }
    }
    return -1;
}

/* Pumps until the scripted Switch 2 has recorded such a call. Returns its
   index, or -1. */
static int DT_SW2WaitCall(SW2EventKind kind, int characteristic, int generation, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        int at;

        (void)DT_SW2Events();
        at = DT_SW2FindOn(0, kind, characteristic, generation);
        if (at >= 0) {
            return at;
        }
        if (DT_Expired(start, timeout_ms)) {
            return -1;
        }
        DT_Pump();
    }
}

/* The advertisement of a Switch 2 controller: Nintendo's company ID, then
   the vendor and product IDs at 3 and 5, where BLE_OnAdvertisement reads
   them */
static void DT_SW2Ad(SDL_BLEAdvertisement *ad, Uint64 address, Uint16 product)
{
    const Uint8 data[] = { 0x01, 0x00, 0x03, 0x7E, 0x05, (Uint8)product, (Uint8)(product >> 8), 0x00, 0x01, 0x00,
                           0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0F };

    DT_Ad(ad, address, SDL_BLE_AD_ADVERTISEMENT, NULL);
    DT_AdManufacturer(ad, 0x0553, data, (Uint8)sizeof(data));
}

static bool DT_SW2Advertise(Uint64 address, Uint16 product)
{
    SDL_BLEAdvertisement ad;

    DT_SW2Ad(&ad, address, product);
    return DT_Advertise(&ad);
}

/* Arms the script and starts SDL with only the Switch 2 driver on */
static bool DT_SW2Start(const SW2Script *script)
{
    SDL_LockMutex(dt_log_lock);
    dt_sw2_log_count = 0;
    dt_sw2_log_dropped = 0;
    SDL_UnlockMutex(dt_log_lock);
    SW2_Arm(script);
    dt_switch2 = true;
    return DT_Start(NULL, NULL);
}

/* Pumps until count connect threads have ended. Each joins the MTA through
   SDL_BLEGATT_InitThread first and leaves it last (BLE_ConnectThread). */
static bool DT_SW2WaitConnects(int count, int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    for (;;) {
        int inits, quits;

        SDL_LockMutex(fake.mutex);
        inits = fake.thread_inits;
        quits = fake.thread_quits;
        SDL_UnlockMutex(fake.mutex);
        if (inits >= count && quits == inits) {
            return true;
        }
        if (DT_Expired(start, timeout_ms)) {
            return false;
        }
        DT_Pump();
    }
}

/* Hands the driver the script's advertisement and waits for its connect
   thread to end. Returns the joystick it added, or 0. */
static SDL_JoystickID DT_SW2Connect(const SW2Script *script)
{
    SDL_JoystickID id = 0;

    if (!DT_CHECK(DT_SW2Advertise(script->address, script->product), "the Switch 2 driver added no listener")) {
        return 0;
    }
    if (!DT_CHECK(DT_SW2WaitConnects(1, DT_SW2_WAIT_MS), "the Switch 2 driver's connect thread did not end within %d ms",
                  DT_SW2_WAIT_MS)) {
        return 0;
    }
    return (DT_Joysticks(&id) == 1) ? id : 0;
}

/* Scenario (S) drops the link under the driver's writes, which then fail
   on the dropped link's objects */
static bool dt_sw2_closed_calls_expected;

/* SDL_Quit, then what the driver must leave of the device: no reference
   held, the session among them, no value handler registered, no call that
   breaks its rules or uses the objects of a link that dropped, no thread
   left running, and no call once SDL_Quit has returned. Returns how long
   SDL_Quit took, in ms. */
static int DT_SW2Stop(void)
{
    int dropped, elapsed;

    elapsed = DT_Stop();
    dt_switch2 = false;
    DT_CHECK(SW2_References() == 0, "the Switch 2 driver held %d references after SDL_Quit", SW2_References());
    DT_CHECK(SW2_Registrations() == 0, "the Switch 2 driver left %d value handlers registered after SDL_Quit", SW2_Registrations());
    DT_CHECK(SW2_BadCalls() == 0, "the Switch 2 driver made %d calls that break the device's rules", SW2_BadCalls());
    if (!dt_sw2_closed_calls_expected) {
        DT_CHECK(SW2_ClosedCalls() == 0, "the Switch 2 driver made %d calls on the objects of a dropped link", SW2_ClosedCalls());
    }
    DT_CHECK(SW2_NullCancels() == 0, "the Switch 2 driver passed no cancel flag to %d helper calls", SW2_NullCancels());
    dt_sw2_closed_calls_expected = false;
    DT_CHECK(DT_SW2LogCount("threads still running") == 0, "SDL_Quit left the Switch 2 driver's threads running");
    SDL_Delay(DT_QUIET_MS);
    DT_CHECK(SW2_CallsAfterQuit() == 0, "the Switch 2 driver made %d calls after SDL_Quit returned", SW2_CallsAfterQuit());
    SDL_LockMutex(dt_log_lock);
    dropped = dt_sw2_log_dropped;
    SDL_UnlockMutex(dt_log_lock);
    DT_CHECK(dropped == 0, "%d of the Switch 2 driver's log lines did not fit", dropped);
    SW2_Disarm();
    return elapsed;
}

/* Each helper makes its call before the message reads SDL_GetError: the
   order in which a call's arguments are evaluated is unspecified */
static void DT_SW2EnableSensor(int line, SDL_Gamepad *gamepad, SDL_SensorType type)
{
    const bool enabled = SDL_SetGamepadSensorEnabled(gamepad, type, true);

    DT_Check(enabled, line, "sensor %d did not turn on: %s", (int)type, SDL_GetError());
}

static void DT_SW2SendEffect(int line, SDL_Gamepad *gamepad, const Uint8 *effect, int size)
{
    const bool sent = SDL_SendGamepadEffect(gamepad, effect, size);

    DT_Check(sent, line, "SDL_SendGamepadEffect failed: %s", SDL_GetError());
}

static void DT_SW2Rumble(int line, SDL_Gamepad *gamepad, Uint16 low, Uint16 high, Uint32 duration_ms)
{
    const bool started = SDL_RumbleGamepad(gamepad, low, high, duration_ms);

    DT_Check(started, line, "SDL_RumbleGamepad failed: %s", SDL_GetError());
}

static SDL_Gamepad *DT_SW2Open(int line, SDL_JoystickID id)
{
    SDL_Gamepad *gamepad = SDL_OpenGamepad(id);

    DT_Check(gamepad != NULL, line, "SDL_OpenGamepad failed: %s", SDL_GetError());
    return gamepad;
}

static bool DT_SW2Push(int line, int characteristic, const Uint8 *data, int length)
{
    return DT_Check(SW2_Push(characteristic, data, length), line, "the scripted Switch 2 could not send on %s",
                    dt_sw2_roles[characteristic]);
}

/* Puts a 12-bit stick at report[at], as the decoders read one. A stick far
   over, at (3500, 600), takes the axes past SDL's jitter filter:
   SDL_OpenJoystick starts every axis of a joystick with a HIDAPI GUID at 0,
   and SDL_SendJoystickAxis holds an axis there through a first move of 409
   or less. So a scenario sends a stick far over before one near the
   center. */
static void DT_SW2SetStick(Uint8 *report, int at, int x, int y)
{
    report[at] = (Uint8)x;
    report[at + 1] = (Uint8)(((x >> 8) & 0x0F) | ((y & 0x0F) << 4));
    report[at + 2] = (Uint8)(y >> 4);
}

/* The wait runs before the axis is read for the message: the order in which
   a call's arguments are evaluated is unspecified */
static void DT_SW2CheckAxis(int line, SDL_Joystick *joystick, int axis, Sint16 value)
{
    const bool reached = DT_WaitJoystickAxis(joystick, axis, value, DT_WAIT_MS);

    DT_Check(reached, line, "axis %d is %d, not %d", axis, SDL_GetJoystickAxis(joystick, axis), value);
}

/* The joystick's raw buttons, one bit each */
static Uint32 DT_SW2Buttons(SDL_Joystick *joystick)
{
    Uint32 mask = 0;
    int i;

    for (i = 0; i < SDL_GetNumJoystickButtons(joystick) && i < 32; ++i) {
        if (SDL_GetJoystickButton(joystick, i)) {
            mask |= DT_SW2_BUTTON(i);
        }
    }
    return mask;
}

static void DT_SW2CheckButtons(int line, SDL_Joystick *joystick, Uint32 mask)
{
    const Uint64 start = SDL_GetTicks();

    while (DT_SW2Buttons(joystick) != mask && !DT_Expired(start, DT_WAIT_MS)) {
        DT_Pump();
    }
    DT_Check(DT_SW2Buttons(joystick) == mask, line, "buttons 0x%05x, not 0x%05x", (unsigned)DT_SW2Buttons(joystick), (unsigned)mask);
}

/* The sensor reaches the expected values, or with wait false holds them now */
static void DT_SW2CheckSensor(int line, SDL_Gamepad *gamepad, SDL_SensorType type, const float *expected, bool wait)
{
    float data[3] = { 0.0f, 0.0f, 0.0f };
    bool reached;

    if (wait) {
        reached = DT_WaitSensor(gamepad, type, expected, data, DT_WAIT_MS);
    } else {
        reached = SDL_GetGamepadSensorData(gamepad, type, data, 3) && DT_Near(data[0], expected[0]) &&
                  DT_Near(data[1], expected[1]) && DT_Near(data[2], expected[2]);
    }
    DT_Check(reached, line, "%s (%f, %f, %f), not (%f, %f, %f)", (type == SDL_SENSOR_ACCEL) ? "accelerometer" : "gyroscope",
             data[0], data[1], data[2], expected[0], expected[1], expected[2]);
}

/* The console's commands as steps, each waited read asking for a
   response */
static void DT_SW2ConsoleSteps(DT_SW2Step *sequence)
{
    int i;

    for (i = 0; i < DT_COUNT(dt_sw2_console_sequence); ++i) {
        sequence[i].kind = SW2_EVENT_WRITE;
        sequence[i].characteristic = SW2_CONSOLE_COMMAND;
        sequence[i].response = dt_sw2_console_sequence[i].waited;
        sequence[i].hex = dt_sw2_console_sequence[i].hex;
    }
}

/* From first on, the console's commands: after each whose reply the driver
   does not wait for, the next call comes no sooner than DT_SW2_GAP_MS
   later */
static void DT_SW2CheckGaps(int line, int first)
{
    int i;

    if (first < 0) {
        return;
    }
    for (i = 0; i < DT_COUNT(dt_sw2_console_sequence); ++i) {
        const int at = first + i;

        if (dt_sw2_console_sequence[i].waited) {
            continue;
        }
        if (!DT_Check(at + 1 < dt_sw2_nevents, line, "no call after console command %d", i)) {
            return;
        }
        DT_Check(dt_sw2_events[at + 1].ms - dt_sw2_events[at].ms >= DT_SW2_GAP_MS - DT_SW2_GAP_SLACK_MS, line,
                 "console command %d was followed %" SDL_PRIu64 " ms later, under the %d ms gap", i,
                 dt_sw2_events[at + 1].ms - dt_sw2_events[at].ms, DT_SW2_GAP_MS);
    }
}

/* The calls of a console connect: before's steps, the console's commands,
   the report rate and the side's input, and the status handler. SDL gives
   the driver a player index only once the joystick opens, so the player LED
   waits for the open. A clone that answered a calibration read on
   649d4ac9, as the Hyperion 3 Ultra does, waits the fallback for the
   unified input before its session (fallback), and one that answered
   neither starts its session at once (hifihedgehog/SDL#49). The commands
   keep their gaps and take less than limit_ms, and nothing gets the
   input-mode write. Returns the index after them, or -1. */
static int DT_SW2CheckConsoleConnect(int line, const DT_SW2Step *before, int nbefore, bool fallback, int limit_ms)
{
    static const DT_SW2Step after[] = {
        DT_SW2_RATE,
        DT_SW2_HANDLER(SW2_NATIVE_INPUT),
        DT_SW2_NOTIFY(SW2_NATIVE_INPUT)
    };
    DT_SW2Step sequence[DT_COUNT(dt_sw2_console_sequence)];
    int first, next, notify, start, rate;

    DT_SW2ConsoleSteps(sequence);
    (void)DT_SW2Events();
    first = DT_SW2CheckSteps(line, 0, before, nbefore);
    next = DT_SW2CheckSteps(line, first, sequence, DT_COUNT(sequence));
    if (next >= 0) {
        DT_SW2CheckGaps(line, first);
    }
    next = DT_SW2CheckSteps(line, next, after, DT_COUNT(after));
    notify = DT_SW2Find(0, SW2_EVENT_NOTIFY, SW2_UNIFIED_INPUT);
    start = DT_SW2Find(0, SW2_EVENT_WRITE, SW2_SESSION_START);
    if (notify >= 0 && start >= 0) {
        const Uint64 waited = dt_sw2_events[start].ms - dt_sw2_events[notify].ms;

        if (fallback) {
            DT_Check(waited >= DT_SW2_FALLBACK_MS - DT_SW2_WAIT_SLACK_MS, line,
                     "the console session started %" SDL_PRIu64 " ms after the unified input's notifications", waited);
        } else {
            DT_Check(waited < DT_SW2_FALLBACK_MS / 4, line,
                     "the console session started %" SDL_PRIu64 " ms after the unified input's notifications, with no reply on 649d4ac9",
                     waited);
        }
    }
    rate = DT_SW2Find(0, SW2_EVENT_DESCRIPTOR, SW2_NATIVE_INPUT);
    if (start >= 0 && rate > start) {
        DT_Check(dt_sw2_events[rate].ms - dt_sw2_events[start].ms < (Uint64)limit_ms, line,
                 "the console's commands took %" SDL_PRIu64 " ms, not under %d ms", dt_sw2_events[rate].ms - dt_sw2_events[start].ms,
                 limit_ms);
    }
    DT_Check(DT_SW2FindWrite(dt_sw2_input_mode) < 0, line, "a Joy-Con 2 on the console path got the input-mode write");
    if (fallback) {
        DT_Check(DT_SW2LogCount("no report on the unified input within 1500 ms: starting the console session") == 1, line,
                 "no log line for the console fallback");
    } else {
        DT_Check(DT_SW2LogCount("no reply to the calibration reads on 649d4ac9: starting the console session") == 1, line,
                 "no log line for the console session without the fallback");
    }
    DT_Check(DT_SW2LogCount("starting the console session") == 1, line, "%d log lines for the start of the console session",
             DT_SW2LogCount("starting the console session"));
    return next;
}

/* The unified path's input-mode write follows the first report, well
   inside the console fallback */
static void DT_SW2CheckNoWait(int line, int write)
{
    const int notify = DT_SW2Find(0, SW2_EVENT_NOTIFY, SW2_UNIFIED_INPUT);

    if (DT_Check(notify >= 0 && write > notify, line, "no call after the unified input's notifications")) {
        DT_Check(dt_sw2_events[write].ms - dt_sw2_events[notify].ms < DT_SW2_FALLBACK_MS / 2, line,
                 "the unified path waited %" SDL_PRIu64 " ms after the unified input's notifications",
                 dt_sw2_events[write].ms - dt_sw2_events[notify].ms);
    }
}

/* The same for a connect that ends at the unified input's notifications:
   its thread had ended by at, on SW2_Now's clock */
static void DT_SW2CheckNoWaitAt(int line, Uint64 at)
{
    const int notify = DT_SW2Find(0, SW2_EVENT_NOTIFY, SW2_UNIFIED_INPUT);

    if (DT_Check(notify >= 0, line, "no notifications on the unified input")) {
        DT_Check(at - dt_sw2_events[notify].ms < DT_SW2_FALLBACK_MS / 2, line,
                 "the connect ended %" SDL_PRIu64 " ms after the unified input's notifications", at - dt_sw2_events[notify].ms);
    }
}

/* An effect the driver must refuse */
static void DT_SW2SendEffectRefused(int line, SDL_Gamepad *gamepad, const Uint8 *effect, int size)
{
    const bool sent = SDL_SendGamepadEffect(gamepad, effect, size);

    DT_Check(!sent, line, "an effect went out while the link was down");
}

/* Every call from first up to end went to the objects of the link
   generation */
static void DT_SW2CheckGeneration(int line, int first, int end, int generation)
{
    int i;

    if (first < 0 || end < 0) {
        return;
    }
    for (i = first; i < end; ++i) {
        if (dt_sw2_events[i].generation != generation) {
            DT_Check(false, line, "call %d went to the objects of link %d, not of link %d", i, dt_sw2_events[i].generation,
                     generation);
            return;
        }
    }
    DT_Check(true, line, "link objects");
}

/* From down on, the drop of link generation - 1, then the calls of a
   clone's console start on link generation: the link up, the connect's two
   subscriptions with the controller's own handlers, the session start and
   the side's extended response, the console's commands with their gaps,
   the report rate and the side's input, then the open joystick's LED, each
   on the new link's objects. With led NULL, the start ends at the side's
   input, as one whose link dropped before the joystick thread lit the LED.
   Returns the index after them, or -1. */
static int DT_SW2CheckConsoleRestart(int line, int down, int generation, const DT_SW2Step *led)
{
    static const DT_SW2Step head[] = {
        DT_SW2_LINK_DOWN,
        DT_SW2_LINK_UP,
        DT_SW2_AGAIN(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_AGAIN(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_WRITE(SW2_SESSION_START, true, "01 00"),
        DT_SW2_AGAIN(SW2_EXTENDED_RESPONSE),
        DT_SW2_NOTIFY(SW2_EXTENDED_RESPONSE)
    };
    static const DT_SW2Step tail[] = {
        DT_SW2_RATE,
        DT_SW2_AGAIN(SW2_NATIVE_INPUT),
        DT_SW2_NOTIFY(SW2_NATIVE_INPUT)
    };
    DT_SW2Step sequence[DT_COUNT(dt_sw2_console_sequence)];
    int first, next;

    DT_SW2ConsoleSteps(sequence);
    first = DT_SW2CheckSteps(line, down, head, DT_COUNT(head));
    next = DT_SW2CheckSteps(line, first, sequence, DT_COUNT(sequence));
    if (next >= 0) {
        DT_SW2CheckGaps(line, first);
    }
    next = DT_SW2CheckSteps(line, next, tail, DT_COUNT(tail));
    if (led) {
        next = DT_SW2CheckSteps(line, next, led, 1);
    }
    if (next >= 0) {
        DT_Check(dt_sw2_events[down].generation == generation - 1, line, "link %d dropped, not link %d",
                 dt_sw2_events[down].generation, generation - 1);
        DT_SW2CheckGeneration(line, down + 1, next, generation);
    }
    return next;
}

/* Scenario (E): a genuine Joy-Con 2 (R) takes the unified path. The driver
   reads the stick calibration over 649d4ac9, subscribes the unified input,
   and at its first report writes the input mode and the magnetometer's
   feature bit, with no console session. The capture's report gives the
   stick through the factory block, and the motion and the magnetometer at
   the offsets of hid_reports.md, turned for a Joy-Con held sideways. */
static void ScenarioSwitch2Unified(void)
{
    static const DT_SW2Step connect[] = {
        DT_SW2_SESSION_OPEN,
        DT_SW2_STATUS,
        DT_SW2_HANDLER(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 40 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 A8 30 01 00"),
        DT_SW2_HANDLER(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_WRITE(SW2_COMMAND, false, "01 00 00 00 00 00 00 00 00 03 30"),
        DT_SW2_WRITE(SW2_COMMAND, false, "0C 91 01 02 00 04 00 00 80 00 00 00"),
        DT_SW2_WRITE(SW2_COMMAND, false, "0C 91 01 04 00 04 00 00 80 00 00 00")
    };
    static const DT_SW2Step open[] = {
        DT_SW2_LED(SW2_COMMAND, "01")
    };
    /* Motion with the magnetometer kept on, then a raw effect */
    static const DT_SW2Step later[] = {
        DT_SW2_WRITE(SW2_COMMAND, true, "0C 91 01 02 00 04 00 00 84 00 00 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "0C 91 01 04 00 04 00 00 84 00 00 00"),
        DT_SW2_LED(SW2_COMMAND, "03")
    };
    static const Uint8 effect[] = { 0x09, 0x07, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    /* The capture's (-737, 1209, 3711) and (109, -107, 123) through
       BLE_ReadMotion, turned for a Joy-Con (R) held sideways */
    const float accel[3] = { (float)(1209 * DT_SW2_ACCEL), (float)(3711 * DT_SW2_ACCEL), (float)(-737 * DT_SW2_ACCEL) };
    const float gyro[3] = { (float)(-107 * DT_SW2_GYRO), (float)(123 * DT_SW2_GYRO), (float)(109 * DT_SW2_GYRO) };
    SW2Script script;
    Uint8 factory[9], report1[63], report2[63], outer[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int next;

    DT_Begin("E", "a genuine Joy-Con 2 (R) on the unified input");
    (void)DT_Hex(dt_sw2_oem_factory, factory, sizeof(factory));
    (void)DT_Hex(dt_sw2_oem_report1, report1, sizeof(report1));
    (void)DT_Hex(dt_sw2_oem_report2, report2, sizeof(report2));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x0E);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_GENUINE;
    script.factory1 = factory;
    script.auto_report = report1;
    script.auto_report_length = (int)sizeof(report1);
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    DT_SetHint(SDL_HINT_JOYSTICK_BLE_SWITCH2_MAGNETOMETER, "1");
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a genuine Joy-Con 2 (R)")) {
        goto done;
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, 0, connect, DT_COUNT(connect));
    DT_SW2CheckNoWait(__LINE__, DT_SW2FindWrite(dt_sw2_input_mode));

    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, next, open, DT_COUNT(open));
    DT_CHECK(SDL_GamepadHasSensor(gamepad, SDL_SENSOR_ACCEL) && SDL_GamepadHasSensor(gamepad, SDL_SENSOR_GYRO),
             "the unified path lacks the accelerometer or the gyroscope");
    DT_CHECK(SDL_GetNumJoystickAxes(joystick) == SDL_GAMEPAD_AXIS_COUNT + 3, "%d axes with the magnetometer on",
             SDL_GetNumJoystickAxes(joystick));

    /* The stick far over first */
    SDL_memcpy(outer, report1, sizeof(outer));
    DT_SW2SetStick(outer, 13, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MIN_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, SDL_MAX_SINT16);
    }
    /* The capture's stick, x 1986 and y 2075, through the factory block:
       neutral (2043, 2071), max (1175, 1179), min (1243, 1204). A Joy-Con
       (R) held sideways turns y into LEFTX and x into LEFTY. The
       magnetometer is at 0x19, 0x1B and 0x1D, on the axes after the
       gamepad's six. */
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, report1, (int)sizeof(report1))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 111);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, -1502);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_COUNT + 0, 102);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_COUNT + 1, 299);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_COUNT + 2, -26);
    }
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, report2, (int)sizeof(report2))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_COUNT + 0, 100);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_COUNT + 1, 301);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_COUNT + 2, -24);
    }

    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL);
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_GYRO);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, report1, (int)sizeof(report1))) {
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL, accel, true);
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_GYRO, gyro, true);
    }
    DT_SW2SendEffect(__LINE__, gamepad, effect, (int)sizeof(effect));
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, next, later, DT_COUNT(later));
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);
    DT_CHECK(DT_SW2LogCount("console session") == 0 && DT_SW2LogCount("starting the console session") == 0,
             "a genuine Joy-Con 2 logged the console session");
    DT_CHECK(DT_SW2LogCount("first input report") == 1, "%d log lines for the first input report", DT_SW2LogCount("first input report"));

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (F): a genuine Joy-Con 2 (L) held upright keeps the axes of a
   Joy-Con in a pair, as the Switch 1 driver leaves its vertical mode
   unturned. Its stick reads as the left stick of a pair. */
static void ScenarioSwitch2Vertical(void)
{
    static const DT_SW2Step connect[] = {
        DT_SW2_SESSION_OPEN,
        DT_SW2_STATUS,
        DT_SW2_HANDLER(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 40 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 A8 30 01 00"),
        DT_SW2_HANDLER(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_WRITE(SW2_COMMAND, false, "01 00 00 00 00 00 00 00 00 03 30")
    };
    static const DT_SW2Step later[] = {
        DT_SW2_LED(SW2_COMMAND, "01"),
        DT_SW2_WRITE(SW2_COMMAND, true, "0C 91 01 02 00 04 00 00 04 00 00 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "0C 91 01 04 00 04 00 00 04 00 00 00")
    };
    /* The capture's motion through BLE_ReadMotion, not turned */
    const float accel[3] = { (float)(-737 * DT_SW2_ACCEL), (float)(3711 * DT_SW2_ACCEL), (float)(-1209 * DT_SW2_ACCEL) };
    const float gyro[3] = { (float)(109 * DT_SW2_GYRO), (float)(123 * DT_SW2_GYRO), (float)(107 * DT_SW2_GYRO) };
    SW2Script script;
    Uint8 factory[9], report[63], outer[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int next;

    DT_Begin("F", "a genuine Joy-Con 2 (L) held upright");
    (void)DT_Hex(dt_sw2_oem_factory, factory, sizeof(factory));
    (void)DT_Hex(dt_sw2_oem_report1, report, sizeof(report));
    /* The capture's stick bytes where a left Joy-Con 2 reports its stick */
    SDL_memcpy(&report[10], &report[13], 3);
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x0F);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_LEFT;
    script.kind = SW2_GENUINE;
    script.factory1 = factory;
    script.auto_report = report;
    script.auto_report_length = (int)sizeof(report);
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    DT_SetHint(SDL_HINT_JOYSTICK_HIDAPI_VERTICAL_JOY_CONS, "1");
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a genuine Joy-Con 2 (L)")) {
        goto done;
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, 0, connect, DT_COUNT(connect));
    DT_SW2CheckNoWait(__LINE__, DT_SW2FindWrite(dt_sw2_input_mode));

    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    DT_CHECK(SDL_GetNumJoystickAxes(joystick) == SDL_GAMEPAD_AXIS_COUNT, "%d axes", SDL_GetNumJoystickAxes(joystick));
    /* The stick far over first, then x 1986 and y 2075 through the factory
       block, y inverted */
    SDL_memcpy(outer, report, sizeof(outer));
    DT_SW2SetStick(outer, 10, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MAX_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, SDL_MAX_SINT16);
    }
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -1502);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, -112);
    }

    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL);
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_GYRO);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL, accel, true);
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_GYRO, gyro, true);
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, next, later, DT_COUNT(later));
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (G): a Joy-Con 2 (R) clone that answers only the console channel
   and replies on the side's extended response. With no reply to the
   calibration reads on 649d4ac9, it gets the console session at once, with
   no wait for the unified input: the session start, the console's commands
   behind 17 zero bytes, the report rate, then the side's input. Its replies
   take DT_SW2_SLOW_REPLIES_MS each, and only the two calibration reads wait
   for theirs, so the commands take under DT_SW2_QUICK_SESSION_MS. It never
   gets the input-mode write. The stick calibration comes from the factory
   block at 0x28 in the read of 0x13080, with the later replies of the reads
   before it going by. Its reports post the buttons and the stick, and the
   accelerometer only from a motion block of the right length with its low
   halves zero. Every command after the session start, the LED and an
   effect among them, goes to the side's command characteristic. */
static void ScenarioSwitch2Console(void)
{
    static const DT_SW2Step open[] = {
        DT_SW2_LED(SW2_CONSOLE_COMMAND, "01")
    };
    static const DT_SW2Step later[] = {
        DT_SW2_LED(SW2_CONSOLE_COMMAND, "07"),
        DT_SW2_LED(SW2_CONSOLE_COMMAND, "0F")
    };
    static const Uint8 effect[] = { 0x09, 0x07, 0x0F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    /* flatRight's (258, -124, 4086) with y negated, turned for a Joy-Con
       (R) held sideways, then the same with z at 2048 */
    const float flat[3] = { (float)(124 * DT_SW2_ACCEL), (float)(4086 * DT_SW2_ACCEL), (float)(258 * DT_SW2_ACCEL) };
    const float raised[3] = { (float)(124 * DT_SW2_ACCEL), (float)(2048 * DT_SW2_ACCEL), (float)(258 * DT_SW2_ACCEL) };
    SW2Script script;
    Uint8 factory[9], resting[63], flat_report[63], unified[63], report[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int next, events, after;

    DT_Begin("G", "a Joy-Con 2 (R) clone on the console channel");
    (void)DT_Hex(dt_sw2_oem_factory, factory, sizeof(factory));
    SDL_zeroa(resting);
    (void)DT_Hex(dt_sw2_resting_right, resting, sizeof(resting));
    (void)DT_Hex(dt_sw2_flat_right, flat_report, sizeof(flat_report));
    (void)DT_Hex(dt_sw2_oem_report1, unified, sizeof(unified));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x10);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_CLONE;
    script.extended_replies = true;
    script.factory1 = factory;
    script.reply_ms = DT_SW2_SLOW_REPLIES_MS;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Joy-Con 2 (R) clone")) {
        goto done;
    }
    next = DT_SW2CheckConsoleConnect(__LINE__, dt_sw2_clone_before, DT_COUNT(dt_sw2_clone_before), false, DT_SW2_QUICK_SESSION_MS);
    DT_CHECK(DT_SW2LogCount("console session: start written, extended response subscribed") == 1 &&
             DT_SW2LogCount("console session: right input subscribed") == 1,
             "the console session's log lines are missing");
    DT_CHECK(DT_SW2LogCount("Windows pairing: not paired") == 1, "no log line for the clone's pairing state");

    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, next, open, DT_COUNT(open));
    DT_CHECK(SDL_GamepadHasSensor(gamepad, SDL_SENSOR_ACCEL) && !SDL_GamepadHasSensor(gamepad, SDL_SENSOR_GYRO),
             "the console path has a gyroscope or no accelerometer");

    /* B, A, Home, C and SR, ConsolePacketParserTest's right buttons, with
       the stick far over */
    SDL_memcpy(report, resting, sizeof(report));
    report[2] = 0x03;
    report[3] = 0x51;
    DT_SW2SetStick(report, 5, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckButtons(__LINE__, joystick,
                           DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_SOUTH) | DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_EAST) |
                               DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_GUIDE) | DT_SW2_BUTTON(12) |
                               DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER));
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MIN_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, SDL_MAX_SINT16);
    }
    DT_CHECK(DT_SW2WaitLog("first console report", DT_WAIT_MS), "no log line for the first console report");

    /* restingRight's stick, x 2048 and y 2047, through the factory block */
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, resting, 16)) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -653);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 139);
        DT_SW2CheckButtons(__LINE__, joystick, 0);
    }

    /* The session's feature mask already runs motion, so the accelerometer
       turns on with no command */
    events = DT_SW2Events();
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL);
    after = DT_SW2Events();
    DT_CHECK(after == events, "turning the accelerometer on made %d calls", after - events);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, flat_report, (int)sizeof(flat_report))) {
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL, flat, true);
        DT_SW2CheckButtons(__LINE__, joystick, 0);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -762);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 139);
    }

    /* A motion block whose length byte is short, then one with a low half
       that is not zero, each with z at 2048: no sample. Each report's
       stick shows it was decoded. */
    SDL_memcpy(report, flat_report, sizeof(report));
    report[0x0F] = 0x04;
    report[0x2A] = 0x00;
    report[0x2B] = 0x08;
    DT_SW2SetStick(report, 5, 2048, 2047);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -653);
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL, flat, false);
    }
    SDL_memcpy(report, flat_report, sizeof(report));
    report[0x20] = 0x01;
    report[0x2A] = 0x00;
    report[0x2B] = 0x08;
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -762);
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL, flat, false);
    }
    /* The same z in a sound block posts */
    SDL_memcpy(report, flat_report, sizeof(report));
    report[0x2A] = 0x00;
    report[0x2B] = 0x08;
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL, raised, true);
    }

    /* A report on the unified input after the console path was chosen is
       logged and never decoded. Read as a console report, the capture's
       stick bytes would pin LEFTX. */
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, unified, (int)sizeof(unified))) {
        DT_CHECK(DT_SW2WaitLog("unified input reported after the console path was chosen", DT_WAIT_MS),
                 "no log line for a report on the unified input");
        DT_CHECK(SDL_GetJoystickAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX) == -762, "LEFTX moved to %d",
                 SDL_GetJoystickAxis(joystick, SDL_GAMEPAD_AXIS_LEFTX));
    }

    SDL_SetGamepadPlayerIndex(gamepad, 2);
    DT_SW2SendEffect(__LINE__, gamepad, effect, (int)sizeof(effect));
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, next, later, DT_COUNT(later));
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);
    DT_CHECK(DT_SW2Count(SW2_EVENT_WRITE, SW2_COMMAND) == 2, "649d4ac9 got %d writes, not the two reads before the session",
             DT_SW2Count(SW2_EVENT_WRITE, SW2_COMMAND));
    DT_CHECK(DT_SW2LogCount("first vendor frame") == 0, "a vendor frame was logged with none sent");

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (H): a Joy-Con 2 (L) clone that replies on c765a961 with nothing
   in flash. The console session runs on the left side's characteristics,
   the stick maps linearly, and flatLeft's motion block, a byte earlier
   than the right's, gives the accelerometer. */
static void ScenarioSwitch2ConsoleLeft(void)
{
    /* flatLeft's (-103, 28, 4079) with y negated, turned for a Joy-Con (L)
       held sideways */
    const float flat[3] = { (float)(28 * DT_SW2_ACCEL), (float)(4079 * DT_SW2_ACCEL), (float)(103 * DT_SW2_ACCEL) };
    SW2Script script;
    Uint8 flat_report[63], report[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;

    DT_Begin("H", "a Joy-Con 2 (L) clone that replies on c765a961");
    (void)DT_Hex(dt_sw2_flat_left, flat_report, sizeof(flat_report));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x11);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_LEFT;
    script.kind = SW2_CLONE;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Joy-Con 2 (L) clone")) {
        goto done;
    }
    (void)DT_SW2CheckConsoleConnect(__LINE__, dt_sw2_clone_before, DT_COUNT(dt_sw2_clone_before), false, DT_SW2_SESSION_LIMIT_MS);
    DT_CHECK(DT_SW2LogCount("console session: left input subscribed") == 1, "no log line for the left input");

    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    /* Down, L, ZL, Minus, the stick, Capture and SL, ConsolePacketParserTest's
       left buttons, with the stick far over */
    SDL_memcpy(report, flat_report, sizeof(report));
    report[2] = 0xF1;
    report[3] = 0x81;
    DT_SW2SetStick(report, 5, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckButtons(__LINE__, joystick,
                           DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_WEST) | DT_SW2_BUTTON(14) | DT_SW2_BUTTON(16) |
                               DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_START) | DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_LEFT_STICK) |
                               DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_GUIDE) | DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 23167);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, -23233);
    }
    /* flatLeft's stick, x 2033 and y 2081, mapped linearly and inverted */
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, flat_report, (int)sizeof(flat_report))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -529);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 239);
        DT_SW2CheckButtons(__LINE__, joystick, 0);
    }
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, flat_report, (int)sizeof(flat_report))) {
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL, flat, true);
        DT_SW2CheckButtons(__LINE__, joystick, 0);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -529);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 239);
    }

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (I): a Hyperion 3 Ultra right half. It answers 649d4ac9 but never
   streams on the unified input, and before every reply it sends a vendor
   frame on c765a961 and the decoys of testblegattswitch2.c, notifications
   that differ from the reply in its command, its status, its subcommand,
   or for a read its length or its address. Its console read of 0x1FC040
   answers after SW2_SLOW_REPLY_MS, inside the console channel's reply
   wait. The user block it holds replaces the factory one on both paths,
   no decoy is taken for a reply, and the first vendor frame is logged
   once. */
static void ScenarioSwitch2Ultra(void)
{
    static const DT_SW2Step before[] = {
        DT_SW2_SESSION_OPEN,
        DT_SW2_STATUS,
        DT_SW2_HANDLER(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 40 C0 1F 00"),
        DT_SW2_HANDLER(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_WRITE(SW2_SESSION_START, true, "01 00"),
        DT_SW2_HANDLER(SW2_EXTENDED_RESPONSE),
        DT_SW2_NOTIFY(SW2_EXTENDED_RESPONSE)
    };
    const float flat[3] = { (float)(124 * DT_SW2_ACCEL), (float)(4086 * DT_SW2_ACCEL), (float)(258 * DT_SW2_ACCEL) };
    SW2Script script;
    Uint8 factory[9], user[11], resting[63], flat_report[63], report[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;

    DT_Begin("I", "a Hyperion 3 Ultra with vendor frames and decoy replies");
    (void)DT_Hex(dt_sw2_oem_factory, factory, sizeof(factory));
    (void)DT_Hex(dt_sw2_user, user, sizeof(user));
    SDL_zeroa(resting);
    (void)DT_Hex(dt_sw2_resting_right, resting, sizeof(resting));
    (void)DT_Hex(dt_sw2_flat_right, flat_report, sizeof(flat_report));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x12);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_CLONE_ULTRA;
    script.extended_replies = true;
    script.factory1 = factory;
    script.user1 = user;
    script.vendor_before_replies = true;
    script.decoys_before_replies = true;
    script.slow_console_read = 0x1FC040;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Hyperion 3 Ultra")) {
        goto done;
    }
    (void)DT_SW2CheckConsoleConnect(__LINE__, before, DT_COUNT(before), true, DT_SW2_SESSION_LIMIT_MS);
    /* Detect logs it once the joystick is added, on the joystick thread */
    DT_CHECK(DT_SW2WaitLog("first vendor frame", DT_WAIT_MS), "no log line for the first vendor frame");

    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    /* restingRight's stick through the user block: neutral (2100, 1990),
       max (1300, 1310), min (1200, 1210). A decoy taken for the read of
       0x1FC040, or its slow reply missed, leaves the factory block, which
       maps the stick to (-653, 139). */
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, resting, 16)) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 1425);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, -1419);
    }
    SDL_memcpy(report, resting, sizeof(report));
    DT_SW2SetStick(report, 5, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MIN_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, SDL_MAX_SINT16);
    }
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, flat_report, (int)sizeof(flat_report))) {
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL, flat, true);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 1325);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, -1419);
    }
    DT_CHECK(DT_SW2LogCount("first vendor frame") == 1, "%d log lines for the first vendor frame", DT_SW2LogCount("first vendor frame"));

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (J): a Switch 2 Pro Controller reads both sticks' factory
   blocks, 0x130A8 and 0x130E8, after their user slots, 0x1FC040 and
   0x1FC080: the first slot is erased, and the second holds a stick block
   without the magic, which is no user calibration. It waits for no report
   and posts both sensors, unturned. */
static void ScenarioSwitch2Pro(void)
{
    static const DT_SW2Step connect[] = {
        DT_SW2_SESSION_OPEN,
        DT_SW2_STATUS,
        DT_SW2_HANDLER(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 40 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 A8 30 01 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 80 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 E8 30 01 00"),
        DT_SW2_HANDLER(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT)
    };
    static const DT_SW2Step later[] = {
        DT_SW2_LED(SW2_COMMAND, "01"),
        DT_SW2_WRITE(SW2_COMMAND, true, "0C 91 01 02 00 04 00 00 04 00 00 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "0C 91 01 04 00 04 00 00 04 00 00 00")
    };
    const float accel[3] = { (float)(-737 * DT_SW2_ACCEL), (float)(3711 * DT_SW2_ACCEL), (float)(-1209 * DT_SW2_ACCEL) };
    const float gyro[3] = { (float)(109 * DT_SW2_GYRO), (float)(123 * DT_SW2_GYRO), (float)(107 * DT_SW2_GYRO) };
    SW2Script script;
    Uint8 factory1[9], factory2[9], user2[11], report[63], outer[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    Uint64 ended;
    int next;

    DT_Begin("J", "a Switch 2 Pro Controller's two calibration slots");
    (void)DT_Hex(dt_sw2_oem_factory, factory1, sizeof(factory1));
    (void)DT_Hex(dt_sw2_factory2, factory2, sizeof(factory2));
    (void)DT_Hex(dt_sw2_user_no_magic, user2, sizeof(user2));
    (void)DT_Hex(dt_sw2_oem_report1, report, sizeof(report));
    DT_SW2SetStick(report, 10, 2100, 2000);
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x13);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;
    script.factory1 = factory1;
    script.factory2 = factory2;
    script.user2 = user2;
    script.auto_report = report;
    script.auto_report_length = (int)sizeof(report);
    script.paired = true;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    ended = SW2_Now();
    if (!DT_CHECK(id != 0, "no joystick for a Switch 2 Pro Controller")) {
        goto done;
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, 0, connect, DT_COUNT(connect));
    DT_SW2CheckNoWaitAt(__LINE__, ended);
    DT_CHECK(DT_SW2LogCount("Windows pairing: paired") == 1 && DT_SW2LogCount("not paired") == 0,
             "no log line for the Pro Controller's pairing");

    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    DT_CHECK(SDL_GamepadHasSensor(gamepad, SDL_SENSOR_ACCEL) && SDL_GamepadHasSensor(gamepad, SDL_SENSOR_GYRO),
             "the Pro Controller lacks the accelerometer or the gyroscope");
    /* Both sticks far over first */
    SDL_memcpy(outer, report, sizeof(outer));
    DT_SW2SetStick(outer, 10, 3500, 600);
    DT_SW2SetStick(outer, 13, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MAX_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, SDL_MAX_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTX, SDL_MAX_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTY, SDL_MAX_SINT16);
    }
    /* The left stick, (2100, 2000), through the first factory block, and the
       right, (1986, 2075), through the second, y inverted */
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 1589);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 1931);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTX, -398);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTY, -391);
    }

    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL);
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_GYRO);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL, accel, true);
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_GYRO, gyro, true);
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, next, later, DT_COUNT(later));
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (K): a genuine Joy-Con 2 (R) with erased flash. The 0xFF blocks
   hold no calibration, so the stick maps linearly instead of pinning. Then
   the pad goes off, and its link never comes back. The joystick stays, at
   rest, while the driver reads the link's status for 12 s, then goes, as
   FlexInput gives a link up after RECONNECT_WAIT (hifihedgehog/SDL#49).
   The status reads come every 250 ms. The driver closes the session, so
   Windows stops connecting the pad, and makes no call after it. */
static void ScenarioSwitch2Erased(void)
{
    SW2Script script;
    Uint8 report[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    Uint64 dropped, removed, reads[128];
    int helpers, nreads;

    DT_Begin("K", "a genuine Joy-Con 2 (R) with erased flash, then a link that stays down");
    (void)DT_Hex(dt_sw2_oem_report1, report, sizeof(report));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x14);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_GENUINE;
    script.auto_report = report;
    script.auto_report_length = (int)sizeof(report);
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a genuine Joy-Con 2 (R)")) {
        goto done;
    }
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    /* x 1986 and y 2075 at 16 per count from 2048 */
    DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 432);
    DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, -992);

    if (!DT_CHECK(SW2_DropLink(-1), "the driver added no status handler")) {
        goto done;
    }
    dropped = SDL_GetTicks();
    DT_CHECK(DT_SW2WaitLog("after it came up (unified path): waiting up to 12 s for it", DT_WAIT_MS), "no log line for the lost link");
    DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 0);
    DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 0);
    DT_PumpFor(DT_SW2_RECOVERY_MS / 2);
    DT_CHECK(SDL_JoystickConnected(joystick) && DT_Joysticks(NULL) == 1, "the joystick went %" SDL_PRIu64 " ms after its link was lost",
             SDL_GetTicks() - dropped);

    DT_CHECK(DT_WaitNoJoystick(DT_SW2_RECOVERY_MS), "the joystick stayed %" SDL_PRIu64 " ms after its link was lost",
             SDL_GetTicks() - dropped);
    removed = SDL_GetTicks();
    DT_CHECK(removed - dropped + DT_TICK_SLACK_MS >= DT_SW2_RECOVERY_MS && removed - dropped < DT_SW2_RECOVERY_MS + DT_SW2_RECOVERY_SLACK_MS,
             "the joystick went %" SDL_PRIu64 " ms after its link was lost", removed - dropped);
    DT_CHECK(DT_SW2LogCount("link not restored after 12 s (unified path): removing the joystick") == 1, "no log line for the removal");
    DT_CHECK(DT_SW2LogCount("link restored") == 0, "a link that stayed down was logged as restored");
    DT_CHECK(SW2_References() == 0, "the driver held %d references after the removal", SW2_References());
    (void)DT_SW2Events();
    DT_CHECK(DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE) == 1, "the session was closed %d times", DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE));

    /* The driver read the status every 250 ms until 12 s had passed: the
       first read 250 ms after the loss and the last at 12 s */
    nreads = SDL_min(SW2_StatusReads(reads, DT_COUNT(reads)), DT_COUNT(reads));
    if (DT_CHECK(nreads >= 2, "%d status reads during the wait", nreads)) {
        const Uint64 mean = (reads[nreads - 1] - reads[0]) / (Uint64)(nreads - 1);
        Uint64 shortest = reads[1] - reads[0];
        int i;

        for (i = 2; i < nreads; ++i) {
            shortest = SDL_min(shortest, reads[i] - reads[i - 1]);
        }
        DT_CHECK(nreads >= DT_SW2_RECOVERY_MS / DT_SW2_POLL_LIMIT_MS && nreads <= DT_SW2_RECOVERY_MS / DT_SW2_POLL_MS,
                 "%d status reads in 12 s", nreads);
        DT_CHECK(shortest + DT_SW2_GAP_SLACK_MS >= DT_SW2_POLL_MS && mean < DT_SW2_POLL_LIMIT_MS,
                 "status reads %" SDL_PRIu64 " ms apart at the least and %" SDL_PRIu64 " ms on average", shortest, mean);
    }

    helpers = SW2_HelperCalls();
    DT_PumpFor(DT_QUIET_MS);
    DT_CHECK(SW2_HelperCalls() == helpers, "the driver made %d helper calls after it let the pad go", SW2_HelperCalls() - helpers);

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (L): a Joy-Con 2 clone whose side's input is missing has no
   console channel. No joystick is added, the session is closed and every
   reference released, and the address backs off, so its next
   advertisement starts no connect. */
static void ScenarioSwitch2NoInput(void)
{
    static const DT_SW2Step connect[] = {
        DT_SW2_SESSION_OPEN,
        DT_SW2_STATUS,
        DT_SW2_HANDLER(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 40 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 A8 30 01 00"),
        DT_SW2_HANDLER(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_SESSION_CLOSE
    };
    SW2Script script;
    SDL_JoystickID id;
    int next, helpers, inits;

    DT_Begin("L", "a Joy-Con 2 clone without the side's input");
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x15);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_CLONE;
    script.extended_replies = true;
    script.no_native_input = true;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    DT_CHECK(id == 0 && DT_Joysticks(NULL) == 0, "a joystick was added with no console channel");
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, 0, connect, DT_COUNT(connect));
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);
    DT_CHECK(DT_SW2LogCount("console channel missing: command=1 input=0") == 1, "no log line for the missing input");
    DT_CHECK(SW2_References() == 0, "the failed connect held %d references", SW2_References());

    helpers = SW2_HelperCalls();
    SDL_LockMutex(fake.mutex);
    inits = fake.thread_inits;
    SDL_UnlockMutex(fake.mutex);
    if (DT_CHECK(helpers > 0, "the first advertisement made no helper calls")) {
        DT_CHECK(DT_SW2Advertise(script.address, script.product), "the Switch 2 driver's listener is gone");
        DT_PumpFor(DT_QUIET_MS);
        SDL_LockMutex(fake.mutex);
        DT_CHECK(fake.thread_inits == inits, "an advertisement inside the backoff started a connect");
        SDL_UnlockMutex(fake.mutex);
        DT_CHECK(SW2_HelperCalls() == helpers, "an advertisement inside the backoff made %d helper calls", SW2_HelperCalls() - helpers);
    }

done:
    DT_SW2Stop();
    DT_End();
}

/* How long after a drop the scripted Switch 2's link comes back in the
   recovery scenarios: a few of the driver's status reads */
#define DT_SW2_RESTORE_MS 800

/* Scenario (M): a Joy-Con 2 (R) clone's link drops, as a Mobapad M12-S
   drops at the SMP timeout that follows its Security Request (FlexInput
   commit f395e3511), and Windows connects it again while the session holds
   MaintainConnection (hifihedgehog/SDL#49). The joystick stays, the same
   instance, at rest through the gap, with no button held. Once the link is
   back, the driver finds the service and the characteristics again,
   registers its own handlers on them, runs the console session again with
   its gaps, and lights the open joystick's LED. It adds no handler, no
   status handler and no session. Reports on the new link post, and all of
   it holds for a second drop. During the second gap the app moves the
   joystick to player 3 and sends an effect: the effect fails, nothing is
   written, and the LED of player 3 is lit once the link is back. The
   erased flash maps restingRight's stick linearly before and after. */
static void ScenarioSwitch2ConsoleLoss(void)
{
    static const DT_SW2Step leds[2] = {
        DT_SW2_LED(SW2_CONSOLE_COMMAND, "01"),
        DT_SW2_LED(SW2_CONSOLE_COMMAND, "07")
    };
    static const Uint8 effect[] = { 0x09, 0x07, 0x0F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    /* B, A, Home, C and SR, as scenario (G) holds them */
    const Uint32 held_mask = DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_SOUTH) | DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_EAST) |
                             DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_GUIDE) | DT_SW2_BUTTON(12) |
                             DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    SW2Script script;
    Uint8 resting[16], held[16];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int cycle, handlers, down, next;
    long restored, lost;

    DT_Begin("M", "a Joy-Con 2 (R) clone's link drops and comes back, twice");
    (void)DT_Hex(dt_sw2_resting_right, resting, sizeof(resting));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x16);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_CLONE;
    script.extended_replies = true;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Joy-Con 2 (R) clone")) {
        goto done;
    }
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    (void)DT_SW2Events();
    handlers = DT_SW2CountKind(SW2_EVENT_HANDLER);

    /* The buttons held and the stick far over, then x 2048 and y 2047 at 16
       per count from 2048 */
    SDL_memcpy(held, resting, sizeof(held));
    held[2] = 0x03;
    held[3] = 0x51;
    DT_SW2SetStick(held, 5, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, held, (int)sizeof(held))) {
        DT_SW2CheckButtons(__LINE__, joystick, held_mask);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -23168);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 23232);
    }

    for (cycle = 1; cycle <= 2; ++cycle) {
        down = DT_SW2Events();
        if (!DT_CHECK(SW2_DropLink(DT_SW2_RESTORE_MS), "the driver added no status handler")) {
            break;
        }
        /* At rest through the gap, the buttons held as it dropped among
           them */
        DT_SW2CheckButtons(__LINE__, joystick, 0);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 0);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 0);
        DT_CHECK(DT_SW2LogCount("after it came up (console path): waiting up to 12 s for it") == cycle, "no log line for drop %d", cycle);
        if (cycle == 2) {
            SDL_SetGamepadPlayerIndex(gamepad, 2);
            DT_SW2SendEffectRefused(__LINE__, gamepad, effect, (int)sizeof(effect));
        }

        if (!DT_CHECK(DT_SW2WaitLogCount("link restored after ", cycle, DT_SW2_RESTORE_MS + DT_WAIT_MS), "link %d did not come back", cycle)) {
            break;
        }
        restored = DT_SW2LogNumber("link restored after ", cycle - 1);
        DT_CHECK(restored + DT_TICK_SLACK_MS >= DT_SW2_RESTORE_MS && restored < DT_SW2_RESTORE_MS + DT_SW2_POLL_MS + DT_SW2_SESSION_LIMIT_MS,
                 "link %d was restored after %ld ms", cycle, restored);
        DT_CHECK(DT_SW2LogCount("ms (console path)") == cycle, "link %d was not restored on the console path", cycle);
        (void)DT_SW2Events();
        next = DT_SW2CheckConsoleRestart(__LINE__, down, cycle, &leds[cycle - 1]);
        DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);
        DT_CHECK(SDL_JoystickConnected(joystick) && DT_Joysticks(NULL) == 1 && DT_RemovedTime(id) == 0,
                 "the joystick did not stay through drop %d", cycle);

        /* Reports on the new link post */
        if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, resting, (int)sizeof(resting))) {
            DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -16);
            DT_SW2CheckButtons(__LINE__, joystick, 0);
        }
        if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, held, (int)sizeof(held))) {
            DT_SW2CheckButtons(__LINE__, joystick, held_mask);
            DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 23232);
        }
    }
    (void)DT_SW2Events();
    DT_CHECK(DT_SW2CountKind(SW2_EVENT_HANDLER) == handlers && DT_SW2CountKind(SW2_EVENT_STATUS) == 1 &&
             DT_SW2CountKind(SW2_EVENT_SESSION_OPEN) == 1 && DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE) == 0,
             "the recoveries added handlers, a status handler or a session, or closed the session");
    DT_CHECK(DT_SW2LogCount("not restored") == 0, "a link that came back was logged as not restored");
    /* Each loss line counts from the link's last coming up: the publish, then
       the first restore, both a few ms before their drops, where the
       publish is more than a second before the second drop */
    lost = DT_SW2LogNumber("link lost ", 1);
    DT_CHECK(DT_SW2LogNumber("link lost ", 0) < 1000 && lost >= 0 && lost < 1000, "the second loss came %ld ms after the link came up", lost);

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (N): a Joy-Con 2 (R) clone held upright, with nothing in flash.
   Its console reports post through the upright layout, as a Joy-Con of a
   pair: the face buttons, Home and C, the stick on the right stick, and the
   accelerometer unturned. SR and SL have no place in that layout. */
static void ScenarioSwitch2ConsoleUpright(void)
{
    /* flatRight's (258, -124, 4086) with y negated, unturned */
    const float flat[3] = { (float)(258 * DT_SW2_ACCEL), (float)(4086 * DT_SW2_ACCEL), (float)(-124 * DT_SW2_ACCEL) };
    SW2Script script;
    Uint8 resting[63], flat_report[63], report[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;

    DT_Begin("N", "a Joy-Con 2 (R) clone held upright");
    SDL_zeroa(resting);
    (void)DT_Hex(dt_sw2_resting_right, resting, sizeof(resting));
    (void)DT_Hex(dt_sw2_flat_right, flat_report, sizeof(flat_report));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x17);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_CLONE;
    script.extended_replies = true;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    DT_SetHint(SDL_HINT_JOYSTICK_HIDAPI_VERTICAL_JOY_CONS, "1");
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Joy-Con 2 (R) clone")) {
        goto done;
    }
    (void)DT_SW2CheckConsoleConnect(__LINE__, dt_sw2_clone_before, DT_COUNT(dt_sw2_clone_before), false, DT_SW2_SESSION_LIMIT_MS);

    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    /* B, A, Home, C and SR, with the stick far over. SR posts nothing
       upright. */
    SDL_memcpy(report, resting, sizeof(report));
    report[2] = 0x03;
    report[3] = 0x51;
    DT_SW2SetStick(report, 5, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckButtons(__LINE__, joystick,
                           DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_SOUTH) | DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_EAST) |
                               DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_GUIDE) | DT_SW2_BUTTON(12));
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTX, 23232);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTY, 23167);
    }
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL);
    /* flatRight's stick, x 2048 and y 2043, at 16 per count from 2048, y
       inverted */
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, flat_report, (int)sizeof(flat_report))) {
        DT_SW2CheckSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL, flat, true);
        DT_SW2CheckButtons(__LINE__, joystick, 0);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTX, 0);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTY, 79);
    }

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (O): a genuine Joy-Con 2 (R) on the unified path, paired with
   Windows, with the magnetometer on. The app takes its player away and
   closes it. Its link drops, and while it is down the app opens the
   gamepad, which has no player, and turns motion on: Open turns no LED off
   and the sensors wait for the link. Once it is back, the driver registers
   its own handlers on the new link's c765a961 and unified input, writes the
   input mode and the magnetometer's feature bit again, then turns the LEDs
   off and motion on. Reports on the new link post the stick through the
   calibration the connect read. */
static void ScenarioSwitch2UnifiedLoss(void)
{
    static const DT_SW2Step restart[] = {
        DT_SW2_LINK_DOWN,
        DT_SW2_LINK_UP,
        DT_SW2_AGAIN(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_AGAIN(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_WRITE(SW2_COMMAND, false, "01 00 00 00 00 00 00 00 00 03 30"),
        DT_SW2_WRITE(SW2_COMMAND, false, "0C 91 01 02 00 04 00 00 80 00 00 00"),
        DT_SW2_WRITE(SW2_COMMAND, false, "0C 91 01 04 00 04 00 00 80 00 00 00"),
        DT_SW2_LED(SW2_COMMAND, "00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "0C 91 01 02 00 04 00 00 84 00 00 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "0C 91 01 04 00 04 00 00 84 00 00 00")
    };
    SW2Script script;
    Uint8 factory[9], report1[63], outer[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int handlers, down, next;
    long restored;

    DT_Begin("O", "a genuine Joy-Con 2 (R)'s link drops and comes back on the unified path");
    (void)DT_Hex(dt_sw2_oem_factory, factory, sizeof(factory));
    (void)DT_Hex(dt_sw2_oem_report1, report1, sizeof(report1));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x18);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_GENUINE;
    script.factory1 = factory;
    script.auto_report = report1;
    script.auto_report_length = (int)sizeof(report1);
    script.paired = true;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    DT_SetHint(SDL_HINT_JOYSTICK_BLE_SWITCH2_MAGNETOMETER, "1");
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a genuine Joy-Con 2 (R)")) {
        goto done;
    }
    DT_CHECK(DT_SW2LogCount("Windows pairing: paired") == 1, "no log line for the pad's pairing");
    /* No player, then closed */
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    SDL_SetGamepadPlayerIndex(gamepad, -1);
    SDL_CloseGamepad(gamepad);
    gamepad = NULL;
    (void)DT_SW2Events();
    handlers = DT_SW2CountKind(SW2_EVENT_HANDLER);
    down = dt_sw2_nevents;
    if (!DT_CHECK(SW2_DropLink(DT_SW2_RESTORE_MS), "the driver added no status handler")) {
        goto done;
    }
    if (!DT_CHECK(DT_SW2WaitLog("waiting up to 12 s for it", DT_WAIT_MS), "no log line for the lost link")) {
        goto done;
    }
    /* Opened and with motion on while the link is down. The restart's steps
       follow the drop at once, so a call made now would show there. */
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL);
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_GYRO);
    if (!DT_CHECK(DT_SW2WaitLog("link restored after ", DT_SW2_RESTORE_MS + DT_WAIT_MS), "the link did not come back")) {
        goto done;
    }
    restored = DT_SW2LogNumber("link restored after ", 0);
    DT_CHECK(restored > 0 && restored < DT_SW2_RECOVERY_MS, "the link was restored after %ld ms", restored);
    DT_CHECK(DT_SW2LogCount("ms (unified path)") == 1, "the link was not restored on the unified path");
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, down, restart, DT_COUNT(restart));
    DT_SW2CheckGeneration(__LINE__, down + 1, next, 1);

    /* The stick far over, then the capture's x 1986 and y 2075 through the
       factory block, turned for a Joy-Con (R) held sideways */
    SDL_memcpy(outer, report1, sizeof(outer));
    DT_SW2SetStick(outer, 13, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MIN_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, SDL_MAX_SINT16);
    }
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, report1, (int)sizeof(report1))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 111);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, -1502);
    }
    (void)DT_SW2Events();
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);
    DT_CHECK(DT_SW2CountKind(SW2_EVENT_HANDLER) == handlers && DT_SW2CountKind(SW2_EVENT_STATUS) == 1 &&
             DT_SW2CountKind(SW2_EVENT_SESSION_OPEN) == 1,
             "the recovery added handlers, a status handler or a session");
    DT_CHECK(SDL_JoystickConnected(joystick) && DT_RemovedTime(id) == 0, "the joystick did not stay through the drop");

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (P): a Switch 2 Pro Controller's link drops while the app has
   motion on, and comes back to a discovery whose characteristics are not
   all enumerated, as Windows fails them for a moment while it still holds
   the dropped link's GATT state (FlexInput hub.rs:790-805). A rumble the
   app starts during the gap writes nothing on the dropped link. The first
   restart finds all but the vibration output and gives back what it found,
   the next status read tries again and succeeds, and the driver
   registers its handlers on the new link, lights the LED, turns motion
   back on, and drives the rumble on the new link's vibration output. A
   held through the drop is released for the gap, and the pad's first report
   on the new link, which repeats the button bytes of its last one before
   the drop, posts A held again and both sticks through the calibration the
   connect read. */
static void ScenarioSwitch2ProLoss(void)
{
    static const DT_SW2Step restart[] = {
        DT_SW2_LINK_DOWN,
        DT_SW2_LINK_UP,
        DT_SW2_AGAIN(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_AGAIN(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_LED(SW2_COMMAND, "01"),
        DT_SW2_WRITE(SW2_COMMAND, true, "0C 91 01 02 00 04 00 00 04 00 00 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "0C 91 01 04 00 04 00 00 04 00 00 00")
    };
    SW2Script script;
    Uint8 factory1[9], factory2[9], user2[11], report[63], outer[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int down, next, rumble, lookups;
    long restored;

    DT_Begin("P", "a Pro Controller's link comes back after a discovery that finds nothing");
    (void)DT_Hex(dt_sw2_oem_factory, factory1, sizeof(factory1));
    (void)DT_Hex(dt_sw2_factory2, factory2, sizeof(factory2));
    (void)DT_Hex(dt_sw2_user_no_magic, user2, sizeof(user2));
    (void)DT_Hex(dt_sw2_oem_report1, report, sizeof(report));
    DT_SW2SetStick(report, 10, 2100, 2000);
    report[4] |= 0x08; /* A */
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x19);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;
    script.factory1 = factory1;
    script.factory2 = factory2;
    script.user2 = user2;
    script.auto_report = report;
    script.auto_report_length = (int)sizeof(report);
    /* The first restart's service shows every characteristic but the
       vibration output, so that restart gives back the three it found */
    script.stale_services = 1;
    script.stale_missing_roles = 1u << SW2_VIBRATION;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Switch 2 Pro Controller")) {
        goto done;
    }
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_ACCEL);
    DT_SW2EnableSensor(__LINE__, gamepad, SDL_SENSOR_GYRO);
    SDL_memcpy(outer, report, sizeof(outer));
    DT_SW2SetStick(outer, 10, 3500, 600);
    DT_SW2SetStick(outer, 13, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MAX_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTY, SDL_MAX_SINT16);
        DT_SW2CheckButtons(__LINE__, joystick, DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_EAST));
    }

    down = DT_SW2Events();
    lookups = SW2_ServiceLookups();
    if (!DT_CHECK(SW2_DropLink(DT_SW2_RESTORE_MS), "the driver added no status handler")) {
        goto done;
    }
    DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 0);
    DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTY, 0);
    DT_SW2CheckButtons(__LINE__, joystick, 0);
    DT_SW2Rumble(__LINE__, gamepad, 0x8000, 0x8000, 10000);
    if (!DT_CHECK(DT_SW2WaitLog("link restored after ", DT_SW2_RESTORE_MS + DT_WAIT_MS), "the link did not come back")) {
        goto done;
    }
    /* Two lookups: the one without characteristics, then the next status
       read's */
    restored = DT_SW2LogNumber("link restored after ", 0);
    DT_CHECK(restored > 0 && restored < DT_SW2_RECOVERY_MS, "the link was restored after %ld ms", restored);
    DT_CHECK(SW2_ServiceLookups() - lookups == 2, "%d service lookups after the drop", SW2_ServiceLookups() - lookups);
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, down, restart, DT_COUNT(restart));
    DT_SW2CheckGeneration(__LINE__, down + 1, next, 1);

    /* The rumble on the new link */
    rumble = DT_SW2WaitCall(SW2_EVENT_WRITE, SW2_VIBRATION, 1, DT_WAIT_MS);
    DT_CHECK(rumble >= 0 && (next < 0 || rumble >= next), "the rumble did not go to the new link's vibration output after the restart");
    DT_CHECK(SW2_ClosedCalls() == 0, "%d calls went to the dropped link's objects", SW2_ClosedCalls());
    (void)SDL_RumbleGamepad(gamepad, 0, 0, 0);

    /* The left stick, (2100, 2000), through the first factory block, and the
       right, (1986, 2075), through the second, y inverted */
    DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 1589);
    DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 1931);
    DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTX, -398);
    DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTY, -391);
    DT_SW2CheckButtons(__LINE__, joystick, DT_SW2_BUTTON(SDL_GAMEPAD_BUTTON_EAST));
    DT_CHECK(SDL_JoystickConnected(joystick) && DT_RemovedTime(id) == 0, "the joystick did not stay through the drop");

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (Q): SDL_Quit while the driver waits for a lost link that does
   not come back. Quit stops the recovery thread at its next 50 ms slice and
   waits for it, so SDL_Quit returns at once, with no thread left running,
   the session closed, every reference released and no call after. */
static void ScenarioSwitch2QuitDuringRecovery(void)
{
    SW2Script script;
    SDL_JoystickID id;
    int elapsed;

    DT_Begin("Q", "SDL_Quit while the driver waits for a lost link");
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x1A);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Switch 2 Pro Controller")) {
        goto done;
    }
    if (DT_CHECK(SW2_DropLink(-1), "the driver added no status handler")) {
        DT_CHECK(DT_SW2WaitLog("waiting up to 12 s for it", DT_WAIT_MS), "no log line for the lost link");
        DT_PumpFor(2 * DT_SW2_POLL_MS);
    }

done:
    elapsed = DT_SW2Stop();
    DT_CHECK(elapsed < 1000, "SDL_Quit took %d ms while the driver waited for the link", elapsed);
    (void)DT_SW2Events();
    DT_CHECK(DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE) == 1, "the session was closed %d times", DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE));
    DT_End();
}

/* Scenario (R): SDL_Quit while a Hyperion 3 Ultra's connect waits the
   fallback for the unified input, since it answered the calibration read
   on 649d4ac9. The wait ends at Quit's stop, the connect lets go of the
   device and the session, and SDL_Quit returns well inside the fallback,
   with no joystick added, no console session, no thread left running and
   no call after. */
static void ScenarioSwitch2QuitDuringFallback(void)
{
    SW2Script script;
    Uint8 factory[9], user[11];
    int elapsed;

    DT_Begin("R", "SDL_Quit while a connect waits for the unified input");
    (void)DT_Hex(dt_sw2_oem_factory, factory, sizeof(factory));
    (void)DT_Hex(dt_sw2_user, user, sizeof(user));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x1B);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_CLONE_ULTRA;
    script.extended_replies = true;
    script.factory1 = factory;
    script.user1 = user;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    if (DT_CHECK(DT_SW2Advertise(script.address, script.product), "the Switch 2 driver added no listener")) {
        DT_CHECK(DT_SW2WaitCall(SW2_EVENT_NOTIFY, SW2_UNIFIED_INPUT, 0, DT_WAIT_MS) >= 0, "the connect did not reach the unified input");
        DT_PumpFor(100);
        DT_CHECK(DT_Joysticks(NULL) == 0, "a joystick was added during the wait");
    }

done:
    elapsed = DT_SW2Stop();
    DT_CHECK(elapsed < DT_SW2_FALLBACK_MS / 2, "SDL_Quit took %d ms while the connect waited", elapsed);
    (void)DT_SW2Events();
    DT_CHECK(DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE) == 1, "the session was closed %d times", DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE));
    DT_CHECK(DT_SW2Find(0, SW2_EVENT_WRITE, SW2_SESSION_START) < 0 && DT_SW2LogCount("starting the console session") == 0,
             "the console session started after SDL_Quit's stop");
    DT_End();
}

/* Scenario (S): a clone's link drops, comes back, and drops again at the
   driver's third write of the console session on the link that came back.
   The rest of that start fails on the dropped link's objects. The same
   recovery reads the status again and runs the session once more on the
   third link, inside its 12 s. On the links that came back the memory
   reads go unanswered, so neither start gives a calibration and the one
   the connect read stays. One loss is logged and one restore, the joystick
   stays, and reports on the third link post through the factory block. */
static void ScenarioSwitch2DropDuringRestart(void)
{
    static const DT_SW2Step led = DT_SW2_LED(SW2_CONSOLE_COMMAND, "01");
    static const DT_SW2Step partial[] = {
        DT_SW2_LINK_DOWN,
        DT_SW2_LINK_UP,
        DT_SW2_AGAIN(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_AGAIN(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_WRITE(SW2_SESSION_START, true, "01 00"),
        DT_SW2_AGAIN(SW2_EXTENDED_RESPONSE),
        DT_SW2_NOTIFY(SW2_EXTENDED_RESPONSE),
        DT_SW2_WRITE(SW2_CONSOLE_COMMAND, false, "07 91 01 01 00 00 00 00")
    };
    SW2Script script;
    Uint8 factory[9], resting[16], outer[16];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int down, next, closed = 0;
    long restored;

    DT_Begin("S", "a clone's link drops again while the driver restarts it");
    (void)DT_Hex(dt_sw2_oem_factory, factory, sizeof(factory));
    (void)DT_Hex(dt_sw2_resting_right, resting, sizeof(resting));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x1C);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_CLONE;
    script.extended_replies = true;
    script.factory1 = factory;
    script.silent_reads_after_restore = true;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Joy-Con 2 (R) clone")) {
        goto done;
    }
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    /* The stick far over, then restingRight's through the factory block */
    SDL_memcpy(outer, resting, sizeof(outer));
    DT_SW2SetStick(outer, 5, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MIN_SINT16);
    }
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, resting, (int)sizeof(resting))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -653);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 139);
    }

    down = DT_SW2Events();
    SW2_DropAgainAt(SW2_EVENT_WRITE, 3, DT_SW2_RESTORE_MS);
    if (!DT_CHECK(SW2_DropLink(DT_SW2_RESTORE_MS), "the driver added no status handler")) {
        goto done;
    }
    if (!DT_CHECK(DT_SW2WaitLog("link restored after ", 2 * DT_SW2_RESTORE_MS + DT_WAIT_MS), "the link did not come back")) {
        goto done;
    }
    restored = DT_SW2LogNumber("link restored after ", 0);
    DT_CHECK(restored + DT_TICK_SLACK_MS >= 2 * DT_SW2_RESTORE_MS && restored < DT_SW2_RECOVERY_MS,
             "the link was restored after %ld ms", restored);
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, down, partial, DT_COUNT(partial));
    DT_SW2CheckGeneration(__LINE__, down + 1, next, 1);
    next = DT_SW2CheckConsoleRestart(__LINE__, next, 2, &led);
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);
    /* The rest of the start on the second link failed on its objects, and
       nothing went to them after the third link came up */
    closed = SW2_ClosedCalls();
    DT_CHECK(closed > 0, "the start went on with no call on the dropped link's objects");
    dt_sw2_closed_calls_expected = true;
    DT_CHECK(DT_SW2LogCount("waiting up to 12 s for it") == 1 && DT_SW2LogCount("link restored after ") == 1 &&
             DT_SW2LogCount("not restored") == 0,
             "%d losses and %d restores logged", DT_SW2LogCount("waiting up to 12 s for it"), DT_SW2LogCount("link restored after "));
    DT_CHECK(SDL_JoystickConnected(joystick) && DT_Joysticks(NULL) == 1 && DT_RemovedTime(id) == 0,
             "the joystick did not stay through the drops");

    /* The third link's reports, through the factory block */
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MIN_SINT16);
    }
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, resting, (int)sizeof(resting))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -653);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 139);
    }
    DT_CHECK(SW2_ClosedCalls() == closed, "%d calls went to a dropped link's objects after the restore", SW2_ClosedCalls() - closed);

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (T): a clone's link drops right after the driver's last call of
   the console session on the link that came back, before the recovery
   thread clears the loss. The status read after the restart sees it, so the
   recovery goes on, and the session starts once more on the third link.
   One loss is logged and one restore, nothing is written to the dropped
   link, and reports on the third link post. */
static void ScenarioSwitch2DropAfterRestart(void)
{
    static const DT_SW2Step led = DT_SW2_LED(SW2_CONSOLE_COMMAND, "01");
    SW2Script script;
    Uint8 factory[9], resting[16], outer[16];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int down, next;

    DT_Begin("T", "a clone's link drops right after the driver restarts it");
    (void)DT_Hex(dt_sw2_oem_factory, factory, sizeof(factory));
    (void)DT_Hex(dt_sw2_resting_right, resting, sizeof(resting));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x1D);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_CLONE;
    script.extended_replies = true;
    script.factory1 = factory;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Joy-Con 2 (R) clone")) {
        goto done;
    }
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    SDL_memcpy(outer, resting, sizeof(outer));
    DT_SW2SetStick(outer, 5, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MIN_SINT16);
    }

    /* The restart's fourth notification enable is the side's input, its
       last call */
    down = DT_SW2Events();
    SW2_DropAgainAt(SW2_EVENT_NOTIFY, 4, DT_SW2_RESTORE_MS);
    if (!DT_CHECK(SW2_DropLink(DT_SW2_RESTORE_MS), "the driver added no status handler")) {
        goto done;
    }
    if (!DT_CHECK(DT_SW2WaitLog("link restored after ", 2 * DT_SW2_RESTORE_MS + DT_WAIT_MS), "the link did not come back")) {
        goto done;
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckConsoleRestart(__LINE__, down, 1, NULL);
    next = DT_SW2CheckConsoleRestart(__LINE__, next, 2, &led);
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);
    DT_CHECK(DT_SW2LogCount("waiting up to 12 s for it") == 1 && DT_SW2LogCount("link restored after ") == 1,
             "%d losses and %d restores logged", DT_SW2LogCount("waiting up to 12 s for it"), DT_SW2LogCount("link restored after "));
    DT_CHECK(SDL_JoystickConnected(joystick) && DT_Joysticks(NULL) == 1 && DT_RemovedTime(id) == 0,
             "the joystick did not stay through the drops");
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, resting, (int)sizeof(resting))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -653);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 139);
    }

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (U): SDL_Quit while a restart's discovery waits on a link that
   reads Connected but does not answer. The lookup takes the run's cancel
   flag, so Quit's stop ends it within a slice, and SDL_Quit returns at once
   with no thread left running. */
static void ScenarioSwitch2QuitDuringDiscovery(void)
{
    SW2Script script;
    SDL_JoystickID id;
    Uint64 start;
    int elapsed;

    DT_Begin("U", "SDL_Quit while a restart's discovery waits");
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x1E);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Switch 2 Pro Controller")) {
        goto done;
    }
    /* The restart's lookup holds up to 2.5 s */
    SW2_HangAt(SW2_HANG_FIND_SERVICE, 1, 2500);
    if (!DT_CHECK(SW2_DropLink(300), "the driver added no status handler")) {
        goto done;
    }
    start = SDL_GetTicks();
    while (!SW2_Hanging() && !DT_Expired(start, DT_WAIT_MS)) {
        DT_Pump();
    }
    DT_CHECK(SW2_Hanging(), "the restart did not reach its lookup");
    DT_PumpFor(100);

done:
    elapsed = DT_SW2Stop();
    DT_CHECK(elapsed < 1000, "SDL_Quit took %d ms while a restart's lookup waited", elapsed);
    DT_End();
}

/* How many of the Switch 2 driver's lines the log has taken */
static int DT_SW2LogLines(void)
{
    int lines;

    SDL_LockMutex(dt_log_lock);
    lines = dt_sw2_log_count + dt_sw2_log_dropped;
    SDL_UnlockMutex(dt_log_lock);
    return lines;
}

/* SDL_Quit with a hung call of a Switch 2 thread running past Quit's wait,
   then what the thread must do once the call returns: end, release every
   object, close the session, log nothing, and read no SDL clock, so 1.5 s
   later SDL's tick base is still unset. No SDL tick function runs on this
   thread from SDL_Quit to that last check. what names the thread for the
   messages. */
static void DT_SW2QuitLeavingThread(int line, const char *what)
{
    ULONGLONG start, quit_ms;
    Uint64 ticks;
    int inits, quits, lines;
    bool ended = false;

    start = GetTickCount64();
    SDL_Quit();
    quit_ms = GetTickCount64() - start;
    /* From here on, no SDL tick function on this thread */
    dt_switch2 = false;
    lines = DT_SW2LogLines();
    start = GetTickCount64();
    while (GetTickCount64() - start < 6000) {
        SDL_LockMutex(fake.mutex);
        inits = fake.thread_inits;
        quits = fake.thread_quits;
        SDL_UnlockMutex(fake.mutex);
        if (!SW2_Hanging() && SW2_References() == 0 && quits == inits) {
            ended = true;
            break;
        }
        Sleep(5);
    }
    Sleep(1500);
    ticks = SDL_GetTicks();

    printf("scenario (V), %s: SDL_Quit took %llu ms, SDL_GetTicks 1500 ms after the thread ended: %" SDL_PRIu64 " ms\n", what,
           (unsigned long long)quit_ms, ticks);
    DT_Check(quit_ms + 20 >= 3000 && quit_ms < 3000 + 1000, line, "%s: SDL_Quit took %llu ms with the thread left running", what,
             (unsigned long long)quit_ms);
    DT_Check(DT_SW2LogCount("threads still running") == 1, line, "%s: %d log lines for the thread left running", what,
             DT_SW2LogCount("threads still running"));
    DT_Check(ended, line, "%s: the thread did not end once its call returned", what);
    DT_Check(SW2_References() == 0, line, "%s: the thread left %d references", what, SW2_References());
    DT_Check(SW2_Registrations() == 0, line, "%s: the thread left %d value handlers registered", what, SW2_Registrations());
    DT_Check(SW2_BadCalls() == 0, line, "%s: %d calls broke the device's rules", what, SW2_BadCalls());
    DT_Check(SW2_NullCancels() == 0, line, "%s: %d helper calls had no cancel flag", what, SW2_NullCancels());
    (void)DT_SW2Events();
    DT_Check(DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE) == 1, line, "%s: the session was closed %d times", what,
             DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE));
    DT_Check(ticks < 500, line, "%s: the tick base was set %" SDL_PRIu64 " ms before the check", what, ticks);
    /* A line logged after SDL_Quit restarts SDL's log, which then takes the
       input category's priority from SDL_LOGGING (main), so the line
       arrives here */
    DT_Check(DT_SW2LogLines() == lines, line, "%s: the thread logged %d lines after SDL_Quit", what, DT_SW2LogLines() - lines);
    SW2_Disarm();
    Fake_Reset();
}

/* Pumps until the hung call SW2_HangAt armed has begun */
static bool DT_SW2WaitHanging(int timeout_ms)
{
    const Uint64 start = SDL_GetTicks();

    while (!SW2_Hanging() && !DT_Expired(start, timeout_ms)) {
        DT_Pump();
    }
    return SW2_Hanging();
}

/* Scenario (V): SDL_Quit while a Switch 2 thread is in a call that takes no
   cancel flag and hangs past Quit's wait, so the thread is left to end on
   its own, as the BLE GATT driver leaves a connection (scenario z). Quit
   logs it and returns after its 3 s, and the thread ends cleanly
   (DT_SW2QuitLeavingThread). Three threads: a recovery whose first status
   read hangs, with the controller's teardown handed to it; a recovery whose
   status read after a restart hangs, so it ends restored but after the
   stop; and a connect whose pairing read hangs. */
static void ScenarioSwitch2AbandonedRecovery(void)
{
    SW2Script script;
    SDL_JoystickID id;

    DT_Begin("V", "Switch 2 threads SDL_Quit leaves to end on their own");
    SDL_zero(script);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;

    /* The recovery's first status read holds 1.5 s past Quit's wait */
    script.address = DT_SW2_ADDRESS(0x1F);
    if (DT_SW2Start(&script)) {
        id = DT_SW2Connect(&script);
        if (DT_CHECK(id != 0, "no joystick for a Switch 2 Pro Controller")) {
            SW2_HangAt(SW2_HANG_IS_CONNECTED, 1, 4500);
            if (DT_CHECK(SW2_DropLink(-1), "the driver added no status handler")) {
                DT_CHECK(DT_SW2WaitHanging(DT_WAIT_MS), "the recovery did not reach its status read");
            }
        }
    }
    DT_SW2QuitLeavingThread(__LINE__, "a hung status read");

    /* The status read after the restart: the second that finds the link
       up, after the one that found it back */
    script.address = DT_SW2_ADDRESS(0x24);
    if (DT_SW2Start(&script)) {
        id = DT_SW2Connect(&script);
        if (DT_CHECK(id != 0, "no joystick for a Switch 2 Pro Controller")) {
            SW2_HangAt(SW2_HANG_IS_CONNECTED_UP, 2, 4500);
            if (DT_CHECK(SW2_DropLink(300), "the driver added no status handler")) {
                DT_CHECK(DT_SW2WaitHanging(DT_WAIT_MS), "the recovery did not reach the status read after its restart");
            }
        }
    }
    DT_SW2QuitLeavingThread(__LINE__, "a hung status read after a restart");

    /* The connect's pairing read */
    script.address = DT_SW2_ADDRESS(0x25);
    if (DT_SW2Start(&script)) {
        SW2_HangAt(SW2_HANG_IS_PAIRED, 1, 4500);
        if (DT_CHECK(DT_SW2Advertise(script.address, script.product), "the Switch 2 driver added no listener")) {
            DT_CHECK(DT_SW2WaitHanging(DT_WAIT_MS), "the connect did not reach its pairing read");
        }
    }
    DT_SW2QuitLeavingThread(__LINE__, "a hung pairing read");
    DT_End();
}

/* Scenario (W): a Pro Controller's link drops at the second calibration
   read of its connect, and Windows connects it again at once, before the
   setup ends, so a status handler registered at the end of the setup would
   find the link up and see no loss. The status handler is in place by the
   drop, so the joystick is published with the loss recorded, and its
   recovery finds the characteristics again, reads the calibration the
   connect could not, subscribes the input the connect could not, and the
   LED of the joystick the app opened is lit. Reports post through the
   calibration. Then the same with the drop under the connect's
   characteristic lookups (DT_SW2DropDuringLookups). */
static void DT_SW2DropDuringLookups(void);

static void ScenarioSwitch2DropDuringConnect(void)
{
    static const DT_SW2Step connect[] = {
        DT_SW2_SESSION_OPEN,
        DT_SW2_STATUS,
        DT_SW2_HANDLER(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 40 C0 1F 00"),
        DT_SW2_LINK_DOWN,
        DT_SW2_LINK_UP
    };
    static const DT_SW2Step restart[] = {
        DT_SW2_AGAIN(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 40 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 A8 30 01 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 80 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 E8 30 01 00"),
        DT_SW2_HANDLER(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_LED(SW2_COMMAND, "01")
    };
    SW2Script script;
    Uint8 factory1[9], factory2[9], user2[11], report[63], outer[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int next, closed = 0;

    DT_Begin("W", "a Pro Controller's link drops during its connect and comes back");
    (void)DT_Hex(dt_sw2_oem_factory, factory1, sizeof(factory1));
    (void)DT_Hex(dt_sw2_factory2, factory2, sizeof(factory2));
    (void)DT_Hex(dt_sw2_user_no_magic, user2, sizeof(user2));
    (void)DT_Hex(dt_sw2_oem_report1, report, sizeof(report));
    DT_SW2SetStick(report, 10, 2100, 2000);
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x20);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;
    script.factory1 = factory1;
    script.factory2 = factory2;
    script.user2 = user2;
    script.auto_report = report;
    script.auto_report_length = (int)sizeof(report);
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    SW2_DropAt(SW2_EVENT_WRITE, 2, 0);
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Pro Controller whose link dropped during its connect")) {
        goto done;
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, 0, connect, DT_COUNT(connect));
    /* The connect's last two reads and its input registration failed on the
       dropped link's objects */
    closed = SW2_ClosedCalls();
    DT_CHECK(closed == 3, "%d calls of the connect on the dropped link's objects, not 3", closed);
    dt_sw2_closed_calls_expected = true;
    if (!DT_CHECK(DT_SW2WaitLog("waiting up to 12 s for it", DT_WAIT_MS), "no recovery for the loss during the connect")) {
        goto done;
    }
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    if (!DT_CHECK(DT_SW2WaitLog("link restored after ", DT_WAIT_MS), "the link did not come back")) {
        goto done;
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, next, restart, DT_COUNT(restart));
    DT_SW2CheckGeneration(__LINE__, DT_SW2FindOn(0, SW2_EVENT_LINK, -1, 1), next, 1);

    /* Both sticks far over, then the left at (2100, 2000) and the right at
       (1986, 2075) through the factory blocks the restart read */
    SDL_memcpy(outer, report, sizeof(outer));
    DT_SW2SetStick(outer, 10, 3500, 600);
    DT_SW2SetStick(outer, 13, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MAX_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTY, SDL_MAX_SINT16);
    }
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 1589);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 1931);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTX, -398);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_RIGHTY, -391);
    }
    (void)DT_SW2Events();
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);
    DT_CHECK(SW2_ClosedCalls() == closed, "%d calls went to the dropped link's objects after the restore", SW2_ClosedCalls() - closed);

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_SW2DropDuringLookups();
    DT_End();
}

/* The second part of scenario (W): the link drops under the connect's
   first characteristic lookup and comes back at once, so the connect finds
   none of the four. The joystick is published with the loss recorded, and
   the restart fills in every characteristic, adds the handlers the connect
   could not, reads the calibration, and gives the joystick the rumble the
   connect could not. */
static void DT_SW2DropDuringLookups(void)
{
    static const DT_SW2Step connect[] = {
        DT_SW2_SESSION_OPEN,
        DT_SW2_STATUS,
        DT_SW2_LINK_DOWN
    };
    static const DT_SW2Step restart[] = {
        DT_SW2_LINK_UP,
        DT_SW2_HANDLER(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 40 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 A8 30 01 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 80 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 E8 30 01 00"),
        DT_SW2_HANDLER(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_LED(SW2_COMMAND, "01")
    };
    SW2Script script;
    Uint8 factory1[9], factory2[9], user2[11], report[63], outer[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int next, closed = 0, rumble;

    /* The first part's thread counts are the fake's until it is reset */
    Fake_Reset();
    (void)DT_Hex(dt_sw2_oem_factory, factory1, sizeof(factory1));
    (void)DT_Hex(dt_sw2_factory2, factory2, sizeof(factory2));
    (void)DT_Hex(dt_sw2_user_no_magic, user2, sizeof(user2));
    (void)DT_Hex(dt_sw2_oem_report1, report, sizeof(report));
    DT_SW2SetStick(report, 10, 2100, 2000);
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x26);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;
    script.factory1 = factory1;
    script.factory2 = factory2;
    script.user2 = user2;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    SW2_DropAtLookup(1, 0);
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Pro Controller whose link dropped under its lookups")) {
        goto done;
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, 0, connect, DT_COUNT(connect));
    /* The three lookups after the drop, on the closed service */
    closed = SW2_ClosedCalls();
    DT_CHECK(closed == 3, "%d calls of the connect on the dropped link's objects, not 3", closed);
    dt_sw2_closed_calls_expected = true;
    if (!DT_CHECK(DT_SW2WaitLog("waiting up to 12 s for it", DT_WAIT_MS), "no recovery for the loss during the lookups")) {
        goto done;
    }
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    if (!DT_CHECK(DT_SW2WaitLog("link restored after ", DT_WAIT_MS), "the link did not come back")) {
        goto done;
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, next, restart, DT_COUNT(restart));
    DT_CHECK(SDL_GetBooleanProperty(SDL_GetJoystickProperties(joystick), SDL_PROP_JOYSTICK_CAP_RUMBLE_BOOLEAN, false),
             "the joystick has no rumble after the restart found the vibration output");
    DT_SW2Rumble(__LINE__, gamepad, 0x8000, 0x8000, 100);
    rumble = DT_SW2WaitCall(SW2_EVENT_WRITE, SW2_VIBRATION, 1, DT_WAIT_MS);
    DT_CHECK(rumble >= 0, "no rumble on the vibration output the restart found");
    SDL_memcpy(outer, report, sizeof(outer));
    DT_SW2SetStick(outer, 10, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MAX_SINT16);
    }
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, report, (int)sizeof(report))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, 1589);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, 1931);
    }
    DT_CHECK(SW2_ClosedCalls() == closed, "%d calls went to the dropped link's objects after the restore", SW2_ClosedCalls() - closed);

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
}

/* Scenario (X): a Pro Controller whose input notifications fail on a link
   that holds. It would stay silent, so no joystick is added, the session is
   closed and every reference released, and the address backs off. */
static void ScenarioSwitch2NoInputNotifications(void)
{
    static const DT_SW2Step connect[] = {
        DT_SW2_SESSION_OPEN,
        DT_SW2_STATUS,
        DT_SW2_HANDLER(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 40 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 A8 30 01 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 80 C0 1F 00"),
        DT_SW2_WRITE(SW2_COMMAND, true, "02 91 01 04 00 08 00 00 0B 7E 00 00 E8 30 01 00"),
        DT_SW2_HANDLER(SW2_UNIFIED_INPUT),
        DT_SW2_SESSION_CLOSE
    };
    SW2Script script;
    SDL_JoystickID id;
    int next, inits;

    DT_Begin("X", "a Pro Controller whose input notifications fail");
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x21);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;
    script.input_notify_fails = true;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    DT_CHECK(id == 0 && DT_Joysticks(NULL) == 0, "a joystick was added with no input");
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, 0, connect, DT_COUNT(connect));
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);
    DT_CHECK(DT_SW2LogCount("input could not be subscribed") == 1, "no log line for the input");
    DT_CHECK(SW2_References() == 0, "the failed connect held %d references", SW2_References());
    SDL_LockMutex(fake.mutex);
    inits = fake.thread_inits;
    SDL_UnlockMutex(fake.mutex);
    DT_CHECK(DT_SW2Advertise(script.address, script.product), "the Switch 2 driver's listener is gone");
    DT_PumpFor(DT_QUIET_MS);
    SDL_LockMutex(fake.mutex);
    DT_CHECK(fake.thread_inits == inits, "an advertisement inside the backoff started a connect");
    SDL_UnlockMutex(fake.mutex);

done:
    DT_SW2Stop();
    DT_End();
}

/* Scenario (Y): a Pro Controller's link comes back, and the first restart
   cannot turn the input's notifications on. A restart without the input
   would leave the joystick silent, so the recovery goes on, and the next
   status read's restart registers the handlers again on the same link and
   turns the input on. The LED follows, and reports post. */
static void ScenarioSwitch2RestartWithoutInput(void)
{
    static const DT_SW2Step restart[] = {
        DT_SW2_LINK_DOWN,
        DT_SW2_LINK_UP,
        DT_SW2_AGAIN(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_AGAIN(SW2_UNIFIED_INPUT),
        DT_SW2_AGAIN(SW2_RESPONSE),
        DT_SW2_NOTIFY(SW2_RESPONSE),
        DT_SW2_AGAIN(SW2_UNIFIED_INPUT),
        DT_SW2_NOTIFY(SW2_UNIFIED_INPUT),
        DT_SW2_LED(SW2_COMMAND, "01")
    };
    SW2Script script;
    Uint8 factory1[9], factory2[9], report[63], outer[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    int down, next;

    DT_Begin("Y", "a restart that cannot turn the input on, then one that can");
    (void)DT_Hex(dt_sw2_oem_factory, factory1, sizeof(factory1));
    (void)DT_Hex(dt_sw2_factory2, factory2, sizeof(factory2));
    (void)DT_Hex(dt_sw2_oem_report1, report, sizeof(report));
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x22);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;
    /* The connect reads both sticks' calibration, so no restart reads it */
    script.factory1 = factory1;
    script.factory2 = factory2;
    script.input_notify_failures_after_restore = 1;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Switch 2 Pro Controller")) {
        goto done;
    }
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    down = DT_SW2Events();
    if (!DT_CHECK(SW2_DropLink(400), "the driver added no status handler")) {
        goto done;
    }
    if (!DT_CHECK(DT_SW2WaitLog("link restored after ", DT_WAIT_MS), "the link did not come back")) {
        goto done;
    }
    (void)DT_SW2Events();
    next = DT_SW2CheckSteps(__LINE__, down, restart, DT_COUNT(restart));
    DT_SW2CheckGeneration(__LINE__, down + 1, next, 1);
    DT_CHECK(next < 0 || next == dt_sw2_nevents, "the driver made %d calls more", dt_sw2_nevents - next);

    /* The input posts on the link that came back */
    SDL_memcpy(outer, report, sizeof(outer));
    DT_SW2SetStick(outer, 10, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MAX_SINT16);
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTY, SDL_MAX_SINT16);
    }

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (Z): SDL_Quit while a clone's console session waits for the
   reply to its read of 0x13080, which never comes. The reply wait checks
   Quit's stop every 50 ms, so SDL_Quit returns well inside the console
   channel's 700 ms, with no joystick added and no thread left running. */
static void ScenarioSwitch2QuitDuringReply(void)
{
    static const char read_13080[] = "02 91 01 04 00 08 00 00 40 7E 00 00 80 30 01 00";
    SW2Script script;
    Uint64 start;
    int elapsed;
    bool waiting = false;

    DT_Begin("Z", "SDL_Quit while the console session waits for a reply");
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x23);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_CLONE;
    script.extended_replies = true;
    script.silent_reads = true;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    if (DT_CHECK(DT_SW2Advertise(script.address, script.product), "the Switch 2 driver added no listener")) {
        start = SDL_GetTicks();
        while (!DT_Expired(start, DT_SW2_WAIT_MS)) {
            (void)DT_SW2Events();
            if (DT_SW2FindWrite(read_13080) >= 0) {
                waiting = true;
                break;
            }
            DT_Pump();
        }
    }
    DT_CHECK(waiting, "the console session did not reach its read of 0x13080");
    DT_CHECK(DT_Joysticks(NULL) == 0, "a joystick was added during the session");

done:
    elapsed = DT_SW2Stop();
    DT_CHECK(elapsed < 300, "SDL_Quit took %d ms while a reply was awaited", elapsed);
    DT_End();
}

/* An advertisement callback of the watcher, on a Win32 thread the scenario
   can suspend */
typedef struct DT_SW2AdCall
{
    SDL_BLEGATT_Listener listener;
    void *userdata;
    SDL_BLEAdvertisement ad;
    HANDLE thread;
    volatile LONG entered;    /* The thread is about to call the listener */
    volatile LONG returned;   /* The listener has returned */
    volatile LONG64 resumed;  /* The performance counter just before the thread was let go */
} DT_SW2AdCall;

static unsigned __stdcall DT_SW2AdCallThread(void *data)
{
    DT_SW2AdCall *call = (DT_SW2AdCall *)data;

    InterlockedExchange(&call->entered, 1);
    call->listener(&call->ad, call->userdata);
    InterlockedExchange(&call->returned, 1);
    return 0;
}

#define DT_SW2_AD_HOLD_MS 400

/* Lets the suspended callback run again after DT_SW2_AD_HOLD_MS */
static unsigned __stdcall DT_SW2AdResumeThread(void *data)
{
    DT_SW2AdCall *call = (DT_SW2AdCall *)data;

    Sleep(DT_SW2_AD_HOLD_MS);
    InterlockedExchange64(&call->resumed, (LONG64)SDL_GetPerformanceCounter());
    ResumeThread(call->thread);
    return 0;
}

/* Scenario (1): SDL_Quit while an advertisement callback is inside the
   Switch 2 driver. The watcher can still call a listener once after the
   driver removed it, and SDL_Quit destroys the joystick lock the callback
   reserves an address under, so Quit must not go on while a callback is
   inside. Here the main thread holds the joystick lock, so the callback of a
   Switch 2 advertisement waits for it, and its thread is suspended for
   DT_SW2_AD_HOLD_MS while SDL_Quit runs. SDL_Quit returns only after the
   thread was let go and the callback has left, the callback starts no
   connect, and one that comes after SDL_Quit starts none either. */
static void ScenarioSwitch2QuitDuringAdvertisement(void)
{
    SW2Script script;
    DT_SW2AdCall call;
    HANDLE resumer = NULL;
    ULONGLONG start;
    int inits;
    bool locked = false, suspended = false;

    DT_Begin("1", "SDL_Quit while an advertisement callback is inside the Switch 2 driver");
    SDL_zero(script);
    SDL_zero(call);
    script.address = DT_SW2_ADDRESS(0x27);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    SDL_LockMutex(fake.mutex);
    call.listener = fake.listener;
    call.userdata = fake.listener_userdata;
    SDL_UnlockMutex(fake.mutex);
    if (!DT_CHECK(call.listener != NULL, "the Switch 2 driver added no listener")) {
        goto done;
    }
    DT_SW2Ad(&call.ad, script.address, script.product);

    /* The callback waits for the joystick lock, which this thread holds */
    SDL_LockJoysticks();
    locked = true;
    call.thread = (HANDLE)_beginthreadex(NULL, 0, DT_SW2AdCallThread, &call, 0, NULL);
    if (!DT_CHECK(call.thread != NULL, "no thread for the advertisement callback")) {
        goto done;
    }
    start = GetTickCount64();
    while (InterlockedCompareExchange(&call.entered, 0, 0) == 0 && GetTickCount64() - start < DT_WAIT_MS) {
        Sleep(1);
    }
    /* Time for the few steps from there to the wait for the lock */
    Sleep(100);
    DT_CHECK(InterlockedCompareExchange(&call.entered, 0, 0) == 1 && InterlockedCompareExchange(&call.returned, 0, 0) == 0,
             "the callback did not wait while the joystick lock was held");
    suspended = (SuspendThread(call.thread) != (DWORD)-1);
    if (!DT_CHECK(suspended, "the callback's thread could not be suspended")) {
        goto done;
    }
    resumer = (HANDLE)_beginthreadex(NULL, 0, DT_SW2AdResumeThread, &call, 0, NULL);
    if (!DT_CHECK(resumer != NULL, "no thread to resume the callback")) {
        ResumeThread(call.thread);
        goto done;
    }

done:
    /* SDL_Quit with the callback inside the driver, its thread suspended */
    (void)DT_SW2Stop();
    if (locked) {
        /* SDL_Quit has destroyed the lock. This only gives SDL's count of
           the lock's holders its 1 back. */
        SDL_UnlockJoysticks();
    }
    if (resumer) {
        const LONG64 resumed = InterlockedCompareExchange64(&call.resumed, 0, 0);

        /* SDL_Quit cannot return while the callback is inside the driver,
           so the thread was let go first */
        DT_CHECK(resumed != 0 && (LONG64)dt_quit_end >= resumed,
                 "SDL_Quit returned before the callback held inside the driver was let go");
        DT_CHECK(InterlockedCompareExchange(&call.returned, 0, 0) == 1, "the callback did not return once it was let go");
        WaitForSingleObject(resumer, 5000);
        CloseHandle(resumer);
    }
    if (call.thread) {
        DT_CHECK(WaitForSingleObject(call.thread, 5000) == WAIT_OBJECT_0, "the callback's thread did not end");
        CloseHandle(call.thread);
    }
    SDL_LockMutex(fake.mutex);
    inits = fake.thread_inits;
    SDL_UnlockMutex(fake.mutex);
    DT_CHECK(inits == 0, "the callback started %d connect threads", inits);

    /* A callback after SDL_Quit */
    if (call.listener) {
        call.listener(&call.ad, call.userdata);
        Sleep(100);
        SDL_LockMutex(fake.mutex);
        inits = fake.thread_inits;
        SDL_UnlockMutex(fake.mutex);
        DT_CHECK(inits == 0, "a callback after SDL_Quit started %d connect threads", inits);
    }
    DT_End();
}

/* The app's shutdown as PadForge sends it through SDL_SendGamepadEffect:
   command 0x06, subcommand 0x02 and 12 zero bytes (commands.md "Subcommand
   0x02 - Shutdown Controller?"), and the frame the driver makes of it */
static const Uint8 dt_sw2_shutdown[] = { 0x06, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
#define DT_SW2_SHUTDOWN_FRAME "06 91 01 02 00 0C 00 00 00 00 00 00 00 00 00 00 00 00 00 00"
/* BLE_SHUTDOWN_GRACE_MS: input later than this after the shutdown marks a
   controller that ignored it */
#define DT_SW2_SHUTDOWN_GRACE_MS 2000

/* Holds blegatt_lock until told to let it go */
static int SDLCALL DT_HoldGattLock(void *data)
{
    SDL_Semaphore **semaphores = (SDL_Semaphore **)data;

    SDL_LockMutex(blegatt_lock);
    SDL_SignalSemaphore(semaphores[0]);
    SDL_WaitSemaphore(semaphores[1]);
    SDL_UnlockMutex(blegatt_lock);
    return 0;
}

/* Over ms of updates: how many times a driver's DetectDevices body ran, and
   how many watcher checks the transport got (hifihedgehog/SDL#57) */
static void DT_GateWindow(int driver, int ms, Uint32 *runs, int *checks)
{
    const Uint32 runs_before = SDL_fork_detect.runs[driver];
    const int checks_before = DT_Count(FAKE_CHECK_WATCHER, -1);

    DT_PumpFor(ms);
    *runs = SDL_fork_detect.runs[driver] - runs_before;
    *checks = DT_Count(FAKE_CHECK_WATCHER, -1) - checks_before;
}

/* Scenario (4): the BLE GATT driver's DetectDevices runs its body only when
   a flag is set, a connection is listed or the watcher check is due
   (hifihedgehog/SDL#57) */
static void ScenarioDetectGateGatt(void)
{
    SDL_Semaphore *semaphores[2] = { NULL, NULL };
    SDL_Thread *holder;
    Uint32 runs;
    int checks, listeners, i;

    DT_Begin("4", "the BLE GATT driver runs its body only when it has work");
    if (!DT_Start(NULL, NULL)) {
        goto done;
    }
    DT_PumpFor(DT_QUIET_MS);

    /* No family on: no listener, and no update runs the body */
    runs = SDL_fork_detect.runs[SDL_FORK_DETECT_BLEGATT];
    for (i = 0; i < 500; ++i) {
        SDL_UpdateJoysticks();
    }
    DT_CHECK(SDL_fork_detect.runs[SDL_FORK_DETECT_BLEGATT] == runs, "the body ran %u times in 500 updates with no family on",
             (unsigned int)(SDL_fork_detect.runs[SDL_FORK_DETECT_BLEGATT] - runs));
    DT_CHECK(SDL_fork_detect.blegatt_due == SDL_FORK_DETECT_NEVER, "the driver is due at %" SDL_PRIu64 " with no family on",
             SDL_fork_detect.blegatt_due);

    /* Side by side: the body itself, on that state, calls and changes
       nothing */
    checks = DT_Count(FAKE_CHECK_WATCHER, -1);
    listeners = DT_Count(FAKE_ADD_LISTENER, -1);
    BLEGATT_DetectBody();
    DT_CHECK(DT_Count(FAKE_CHECK_WATCHER, -1) == checks && DT_Count(FAKE_ADD_LISTENER, -1) == listeners,
             "the body reached the transport with no family on");
    DT_CHECK(DT_Joysticks(NULL) == 0 && !blegatt_connections && !SDL_GetAtomicInt(&blegatt_hints_changed) &&
                 !SDL_GetAtomicInt(&blegatt_new_pending),
             "the body changed the driver's state with no family on");

    /* With nothing linked, the take takes no lock: it returns while another
       thread holds blegatt_lock */
    semaphores[0] = SDL_CreateSemaphore(0);
    semaphores[1] = SDL_CreateSemaphore(0);
    if (DT_CHECK(semaphores[0] && semaphores[1], "no semaphores")) {
        holder = SDL_CreateThread(DT_HoldGattLock, "blegatt-lock-holder", semaphores);
        if (DT_CHECK(holder != NULL, "no thread to hold blegatt_lock")) {
            SDL_WaitSemaphore(semaphores[0]);
            BLEGATT_TakeNewConnections();
            DT_CHECK(true, "the take returned while blegatt_lock was held");
            SDL_SignalSemaphore(semaphores[1]);
            SDL_WaitThread(holder, NULL);
        }
    }

    /* A family on: the hint change runs the body, and then only the watcher
       checks do, one run for each */
    DT_SetHint(DT_HINT_BLE, "1");
    if (!DT_CHECK(DT_WaitListener(true, DT_WAIT_MS), "no listener after SDL_JOYSTICK_BLE turned on")) {
        goto done;
    }
    DT_PumpFor(DT_QUIET_MS);
    DT_GateWindow(SDL_FORK_DETECT_BLEGATT, 2 * BLEGATT_WATCHER_CHECK_MS + DT_QUIET_MS, &runs, &checks);
    DT_CHECK(checks >= 2 && (int)runs == checks, "the body ran %u times for %d watcher checks while listening", (unsigned int)runs, checks);

    /* Off again: at rest */
    DT_SetHint(DT_HINT_BLE, "0");
    DT_CHECK(DT_WaitListener(false, DT_WAIT_MS), "the listener stayed after SDL_JOYSTICK_BLE turned off");
    DT_PumpFor(DT_QUIET_MS);
    DT_GateWindow(SDL_FORK_DETECT_BLEGATT, BLEGATT_WATCHER_CHECK_MS + DT_QUIET_MS, &runs, &checks);
    DT_CHECK(runs == 0 && checks == 0, "the body ran %u times and the watcher was checked %d times after the families went off",
             (unsigned int)runs, checks);

done:
    if (semaphores[0]) {
        SDL_DestroySemaphore(semaphores[0]);
    }
    if (semaphores[1]) {
        SDL_DestroySemaphore(semaphores[1]);
    }
    DT_Stop();
    DT_End();
}

/* Scenario (5): the Switch 2 driver's DetectDevices runs its body only when
   a controller is listed or the watcher check is due (hifihedgehog/SDL#57) */
static void ScenarioDetectGateSwitch2(void)
{
    Uint32 runs;
    int checks, before;
    Uint64 start;

    DT_Begin("5", "the Switch 2 driver runs its body only when it has work");
    dt_switch2 = true;
    if (!DT_Start(NULL, NULL)) {
        goto done;
    }
    if (!DT_CHECK(DT_ListenerPresent(), "the Switch 2 driver added no listener")) {
        goto done;
    }
    DT_PumpFor(DT_QUIET_MS);
    DT_GateWindow(SDL_FORK_DETECT_SWITCH2, 2 * DT_SW2_WATCHER_CHECK_MS + DT_QUIET_MS, &runs, &checks);
    DT_CHECK(checks >= 2 && (int)runs == checks, "the body ran %u times for %d watcher checks with no controller", (unsigned int)runs, checks);

    /* Side by side, just after a check: the body on that state checks
       nothing, since no check is due */
    before = DT_Count(FAKE_CHECK_WATCHER, -1);
    start = SDL_GetTicks();
    while (DT_Count(FAKE_CHECK_WATCHER, -1) == before && !DT_Expired(start, DT_SW2_WATCHER_CHECK_MS + DT_WAIT_MS)) {
        DT_Pump();
    }
    if (DT_CHECK(DT_Count(FAKE_CHECK_WATCHER, -1) == before + 1, "no watcher check came")) {
        SDL_LockJoysticks();
        DT_CHECK(SDL_fork_detect.switch2_due == SW2_WatcherChecked() + DT_SW2_WATCHER_CHECK_MS,
                 "the driver is due at %" SDL_PRIu64 ", %" SDL_PRIu64 " ms after the check", SDL_fork_detect.switch2_due,
                 SDL_fork_detect.switch2_due - SW2_WatcherChecked());
        SW2_RunDetectBody();
        SDL_UnlockJoysticks();
        DT_CHECK(DT_Count(FAKE_CHECK_WATCHER, -1) == before + 1 && DT_Joysticks(NULL) == 0,
                 "the body acted just after a check");
    }

done:
    DT_Stop();
    dt_switch2 = false;
    DT_End();
}

/* Scenario (2): a Pro Controller the app shuts down (hifihedgehog/SDL#50).
   The shutdown goes out as one command frame and gets no reply. The
   controller sends one more report inside the grace and powers off. When
   its link drops, the joystick goes at once: one log line, no recovery, no
   status read, the session closed. Turned on again, the controller connects
   as a new joystick. */
static void ScenarioSwitch2Shutdown(void)
{
    SW2Script script;
    Uint8 factory1[9], factory2[9], user2[11], report[63], outer[63];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id, again = 0;
    Uint64 dropped;
    long since;

    DT_Begin("2", "a Pro Controller the app shuts down leaves as its link drops");
    (void)DT_Hex(dt_sw2_oem_factory, factory1, sizeof(factory1));
    (void)DT_Hex(dt_sw2_factory2, factory2, sizeof(factory2));
    (void)DT_Hex(dt_sw2_user_no_magic, user2, sizeof(user2));
    (void)DT_Hex(dt_sw2_oem_report1, report, sizeof(report));
    DT_SW2SetStick(report, 10, 2100, 2000);
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x28);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_PRO;
    script.kind = SW2_GENUINE;
    script.factory1 = factory1;
    script.factory2 = factory2;
    script.user2 = user2;
    script.auto_report = report;
    script.auto_report_length = (int)sizeof(report);
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Switch 2 Pro Controller")) {
        goto done;
    }
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    /* With a controller listed, every update runs the body
       (hifihedgehog/SDL#57) */
    {
        const Uint32 runs_before = SDL_fork_detect.runs[SDL_FORK_DETECT_SWITCH2];
        int i;

        for (i = 0; i < 50; ++i) {
            SDL_UpdateJoysticks();
        }
        DT_CHECK(SDL_fork_detect.runs[SDL_FORK_DETECT_SWITCH2] - runs_before == 50, "the body ran %u times in 50 updates with a controller",
                 (unsigned int)(SDL_fork_detect.runs[SDL_FORK_DETECT_SWITCH2] - runs_before));
    }
    SDL_memcpy(outer, report, sizeof(outer));
    DT_SW2SetStick(outer, 10, 3500, 600);
    if (DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, outer, (int)sizeof(outer))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, SDL_MAX_SINT16);
    }

    DT_SW2SendEffect(__LINE__, gamepad, dt_sw2_shutdown, (int)sizeof(dt_sw2_shutdown));
    (void)DT_SW2Events();
    DT_CHECK(DT_SW2FindWrite(DT_SW2_SHUTDOWN_FRAME) >= 0, "the shutdown frame did not go out");
    /* A report the controller still sends as it powers off, inside the
       grace, then silence */
    DT_PumpFor(100);
    (void)DT_SW2Push(__LINE__, SW2_UNIFIED_INPUT, outer, (int)sizeof(outer));
    DT_PumpFor(200);
    dropped = SDL_GetTicks();
    if (!DT_CHECK(SW2_DropLink(-1), "the driver added no status handler")) {
        goto done;
    }
    DT_CHECK(DT_WaitNoJoystick(DT_WAIT_MS), "the joystick stayed %" SDL_PRIu64 " ms after the link of a controller the app shut down was lost",
             SDL_GetTicks() - dropped);
    DT_CHECK(DT_SW2LogCount("after a shutdown the app sent: removing the joystick") == 1, "%d log lines for the loss after the shutdown",
             DT_SW2LogCount("after a shutdown the app sent: removing the joystick"));
    since = DT_SW2LogNumber("BLE Switch2 link lost ", 0);
    DT_CHECK(since + DT_TICK_SLACK_MS >= 300 && since < 300 + DT_WAIT_MS, "the log puts the loss %ld ms after the shutdown", since);
    DT_CHECK(DT_SW2LogCount("waiting up to 12 s") == 0, "a recovery started for a controller the app shut down");
    DT_CHECK(SW2_StatusReads(NULL, 0) == 0, "the driver read the status %d times after the shutdown", SW2_StatusReads(NULL, 0));
    DT_CHECK(SW2_References() == 0, "the driver held %d references after the removal", SW2_References());
    (void)DT_SW2Events();
    DT_CHECK(DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE) == 1, "the session was closed %d times", DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE));
    SDL_CloseGamepad(gamepad);
    gamepad = NULL;

    /* With the controller gone, only the watcher checks run the body
       (hifihedgehog/SDL#57) */
    {
        Uint32 runs;
        int checks;

        DT_PumpFor(DT_QUIET_MS);
        DT_GateWindow(SDL_FORK_DETECT_SWITCH2, DT_SW2_WATCHER_CHECK_MS + DT_QUIET_MS, &runs, &checks);
        DT_CHECK(checks >= 1 && (int)runs == checks, "the body ran %u times for %d watcher checks after the controller left",
                 (unsigned int)runs, checks);
    }

    /* Turned on again */
    SW2_Arm(&script);
    if (DT_CHECK(DT_SW2Advertise(script.address, script.product), "the Switch 2 driver's listener is gone") &&
        DT_CHECK(DT_SW2WaitConnects(2, DT_SW2_WAIT_MS), "the controller turned on again did not connect within %d ms", DT_SW2_WAIT_MS)) {
        DT_CHECK(DT_Joysticks(&again) == 1 && again != 0 && again != id, "the controller turned on again is joystick %u, the one before was %u",
                 (unsigned)again, (unsigned)id);
    }

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

/* Scenario (3): what keeps its recovery beside hifihedgehog/SDL#50, on a
   Joy-Con 2 (R) clone. A shutdown whose write fails as the link drops was
   not delivered. An effect that is no shutdown leaves no record. A shutdown
   the clone ignores is followed by input later than the grace. Each of
   those losses is recovered in place. Then a second shutdown, which the
   clone obeys: no input follows it, and the joystick goes as the link
   drops. */
static void ScenarioSwitch2ShutdownIgnored(void)
{
    static const Uint8 led[] = { 0x09, 0x07, 0x0F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    SW2Script script;
    Uint8 resting[16], held[16];
    SDL_Gamepad *gamepad = NULL;
    SDL_Joystick *joystick;
    SDL_JoystickID id;
    Uint64 dropped;
    bool sent;
    int restores = 0;

    DT_Begin("3", "a clone that ignores the app's shutdown keeps its recovery");
    (void)DT_Hex(dt_sw2_resting_right, resting, sizeof(resting));
    SDL_memcpy(held, resting, sizeof(held));
    DT_SW2SetStick(held, 5, 3500, 600);
    SDL_zero(script);
    script.address = DT_SW2_ADDRESS(0x29);
    script.product = USB_PRODUCT_NINTENDO_SWITCH2_JOYCON_RIGHT;
    script.kind = SW2_CLONE;
    script.extended_replies = true;
    if (!DT_SW2Start(&script)) {
        goto done;
    }
    id = DT_SW2Connect(&script);
    if (!DT_CHECK(id != 0, "no joystick for a Joy-Con 2 (R) clone")) {
        goto done;
    }
    gamepad = DT_SW2Open(__LINE__, id);
    if (!gamepad) {
        goto done;
    }
    joystick = SDL_GetGamepadJoystick(gamepad);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, held, (int)sizeof(held))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -23168);
    }

    /* A shutdown whose write fails, since the link drops as it goes out */
    SW2_DropAt(SW2_EVENT_WRITE, 1, DT_SW2_RESTORE_MS);
    sent = SDL_SendGamepadEffect(gamepad, dt_sw2_shutdown, (int)sizeof(dt_sw2_shutdown));
    DT_CHECK(!sent, "a shutdown whose write failed counted as sent");
    if (!DT_CHECK(DT_SW2WaitLogCount("link restored after ", ++restores, DT_SW2_RESTORE_MS + DT_WAIT_MS),
                  "the link lost under a shutdown's write did not come back")) {
        goto done;
    }
    DT_PumpFor(100);

    /* An effect that is no shutdown, then silence and a drop */
    DT_SW2SendEffect(__LINE__, gamepad, led, (int)sizeof(led));
    DT_PumpFor(200);
    if (!DT_CHECK(SW2_DropLink(DT_SW2_RESTORE_MS), "the driver added no status handler")) {
        goto done;
    }
    if (!DT_CHECK(DT_SW2WaitLogCount("link restored after ", ++restores, DT_SW2_RESTORE_MS + DT_WAIT_MS),
                  "the link lost after an effect that is no shutdown did not come back")) {
        goto done;
    }
    DT_PumpFor(100);

    /* A shutdown the clone ignores: it still reports later than the grace */
    DT_SW2SendEffect(__LINE__, gamepad, dt_sw2_shutdown, (int)sizeof(dt_sw2_shutdown));
    (void)DT_SW2Events();
    DT_CHECK(DT_SW2FindWrite(DT_SW2_SHUTDOWN_FRAME) >= 0, "the shutdown frame did not go out on the console channel");
    DT_PumpFor(DT_SW2_SHUTDOWN_GRACE_MS + 300);
    if (DT_SW2Push(__LINE__, SW2_NATIVE_INPUT, resting, (int)sizeof(resting))) {
        DT_SW2CheckAxis(__LINE__, joystick, SDL_GAMEPAD_AXIS_LEFTX, -16);
    }
    if (!DT_CHECK(SW2_DropLink(DT_SW2_RESTORE_MS), "the driver added no status handler")) {
        goto done;
    }
    if (!DT_CHECK(DT_SW2WaitLogCount("link restored after ", ++restores, DT_SW2_RESTORE_MS + DT_WAIT_MS),
                  "the link of a clone that ignored the shutdown did not come back")) {
        goto done;
    }
    DT_CHECK(DT_SW2LogCount("waiting up to 12 s") == restores, "%d recoveries started for %d losses", DT_SW2LogCount("waiting up to 12 s"),
             restores);
    DT_CHECK(DT_SW2LogCount("after a shutdown the app sent") == 0, "a loss counted as following a shutdown");
    DT_CHECK(SDL_JoystickConnected(joystick) && DT_Joysticks(NULL) == 1 && DT_RemovedTime(id) == 0, "the joystick did not stay");
    DT_PumpFor(100);

    /* A second shutdown, which the clone obeys */
    DT_SW2SendEffect(__LINE__, gamepad, dt_sw2_shutdown, (int)sizeof(dt_sw2_shutdown));
    DT_PumpFor(200);
    dropped = SDL_GetTicks();
    if (!DT_CHECK(SW2_DropLink(-1), "the driver added no status handler")) {
        goto done;
    }
    DT_CHECK(DT_WaitNoJoystick(DT_WAIT_MS), "the joystick stayed %" SDL_PRIu64 " ms after the link of a clone the app shut down was lost",
             SDL_GetTicks() - dropped);
    DT_CHECK(DT_SW2LogCount("after a shutdown the app sent: removing the joystick") == 1, "%d log lines for the loss after the shutdown",
             DT_SW2LogCount("after a shutdown the app sent: removing the joystick"));
    DT_CHECK(DT_SW2LogCount("waiting up to 12 s") == restores, "a recovery started for a clone the app shut down");
    DT_CHECK(SW2_References() == 0, "the driver held %d references after the removal", SW2_References());
    (void)DT_SW2Events();
    DT_CHECK(DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE) == 1, "the session was closed %d times", DT_SW2CountKind(SW2_EVENT_SESSION_CLOSE));

done:
    if (gamepad) {
        SDL_CloseGamepad(gamepad);
    }
    DT_SW2Stop();
    DT_End();
}

static const struct
{
    char id;
    void (*run)(void);
} dt_scenarios[] = {
    { 'a', ScenarioPokeBall },
    { 'b', ScenarioDaydream },
    { 'c', ScenarioGearVR },
    { 'd', ScenarioOculusGo },
    { 'e', ScenarioGuitar },
    { 'f', ScenarioZwift },
    { 'g', ScenarioMyo },
    { 'h', ScenarioLinkLoss },
    { 'i', ScenarioQuitWhileOpening },
    { 'j', ScenarioHintOff },
    { 'k', ScenarioZwiftHalves },
    { 'l', ScenarioGUIDs },
    { 'm', ScenarioClosingWrites },
    { 'n', ScenarioWatcherCheck },
    { 'o', ScenarioExecutorQueue },
    { 'p', ScenarioRetries },
    { 'q', ScenarioStall },
    { 'r', ScenarioEarlyLoss },
    { 's', ScenarioHungClose },
    { 't', ScenarioPublishDuringWrite },
    { 'u', ScenarioEndDuringSubscribe },
    { 'w', ScenarioStopDuringWrite },
    { 'v', ScenarioHungCloseOutsideQuit },
    { 'x', ScenarioFailedOpenInbox },
    { 'y', ScenarioOpenTimestamps },
    { 'z', ScenarioNoClockAfterQuit },
    { 'A', ScenarioPairThenLoss },
    { 'B', ScenarioQuitWhileFinishing },
    { 'C', ScenarioIgnoreLists },
    { 'D', ScenarioSwitch2WatcherCheck },
    { '4', ScenarioDetectGateGatt },
    { '5', ScenarioDetectGateSwitch2 },
    { 'E', ScenarioSwitch2Unified },
    { 'F', ScenarioSwitch2Vertical },
    { 'G', ScenarioSwitch2Console },
    { 'H', ScenarioSwitch2ConsoleLeft },
    { 'I', ScenarioSwitch2Ultra },
    { 'J', ScenarioSwitch2Pro },
    { 'K', ScenarioSwitch2Erased },
    { 'L', ScenarioSwitch2NoInput },
    { 'M', ScenarioSwitch2ConsoleLoss },
    { 'N', ScenarioSwitch2ConsoleUpright },
    { 'O', ScenarioSwitch2UnifiedLoss },
    { 'P', ScenarioSwitch2ProLoss },
    { 'Q', ScenarioSwitch2QuitDuringRecovery },
    { 'R', ScenarioSwitch2QuitDuringFallback },
    { 'S', ScenarioSwitch2DropDuringRestart },
    { 'T', ScenarioSwitch2DropAfterRestart },
    { 'U', ScenarioSwitch2QuitDuringDiscovery },
    { 'V', ScenarioSwitch2AbandonedRecovery },
    { 'W', ScenarioSwitch2DropDuringConnect },
    { 'X', ScenarioSwitch2NoInputNotifications },
    { 'Y', ScenarioSwitch2RestartWithoutInput },
    { 'Z', ScenarioSwitch2QuitDuringReply },
    { '1', ScenarioSwitch2QuitDuringAdvertisement },
    { '2', ScenarioSwitch2Shutdown },
    { '3', ScenarioSwitch2ShutdownIgnored }
};

int main(int argc, char *argv[])
{
    HANDLE watchdog;
    size_t i;
    int arg;

    setvbuf(stdout, NULL, _IONBF, 0);
    /* SDL reads SDL_LOGGING whenever its log starts. With the input category
       at debug there, a debug line that a driver thread logs after SDL_Quit
       has shut the log down passes the restarted log's priority and reaches
       DT_LogOutput, where scenario (V) counts it. */
    SetEnvironmentVariableA("SDL_LOGGING", "input=debug");
    DT_InstallAllocator();
    SDL_SetMainReady();
    dt_main_thread = SDL_GetCurrentThreadID();
    Fake_Setup();
    SW2_Setup();
    dt_log_lock = SDL_CreateMutex();
    if (!fake.mutex || !dt_log_lock) {
        printf("testblegattdriver: no mutex\n");
        return 2;
    }
    DT_LoadGearVRFixtures(argc > 1 ? argv[1] : NULL);
    watchdog = (HANDLE)_beginthreadex(NULL, 0, DT_Watchdog, NULL, 0, NULL);
    if (watchdog) {
        CloseHandle(watchdog);
    }

    for (i = 0; i < SDL_arraysize(dt_scenarios); ++i) {
        bool run = (argc <= 2);

        for (arg = 2; arg < argc; ++arg) {
            if (argv[arg][0] == dt_scenarios[i].id && argv[arg][1] == '\0') {
                run = true;
            }
        }
        if (run) {
            dt_scenarios[i].run();
        }
    }
    Fake_Reset();
    SW2_Cleanup();
    SDL_DestroyMutex(dt_log_lock);
    SDL_DestroyMutex(fake.mutex);
    printf("testblegattdriver: %d checks, %d failures\n", dt_checks, dt_failures);
    return dt_failures ? 1 : 0;
}
