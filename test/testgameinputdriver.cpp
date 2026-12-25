/*
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely.
*/

/* Runs SDL's GameInput joystick driver against a scripted GameInput, for
   hifihedgehog/SDL#45. SDL_QuitJoysticks holds the joystick lock across each
   driver's quit, and GameInput 4.0.302 makes UnregisterCallback wait for a
   running callback, as the hifihedgehog/SDL#44 bench measured. A device
   callback that waited on the joystick lock could therefore hold the quit
   forever. The driver's callback takes only a spinlock around its device
   list and asks SDL's joystick core for a device update.

   The driver starts, is queried and quits under the joystick lock, as
   SDL_InitJoysticks, SDL_UpdateJoystickDevices and SDL_QuitJoysticks call
   it. The test keeps the device records each query returns as SDL's joystick
   core keeps them (SDL_ProcessPendingJoystickDevices): a record stays while
   the queries list its device, a record whose device a query no longer lists
   is removed, and a new record is prepared and added. SDL's joystick
   subsystem never starts, so no other driver runs and no device opens. The
   scripted devices are the raw-report instruments PadForge's build lists by
   default: GameInput's gamepads stay off and raw reports on.

   1. A quit while a device callback runs: the quit returns, and the callback
      finishes inside UnregisterCallback.
   2. Callbacks delivered while another thread holds the joystick lock finish
      without it.
   3. Devices connected before the start, reported again while listed,
      connected and removed while the driver runs, removed and connected again
      before a query, connected and removed before a query, and gone without a
      callback: each query lists the connected devices once, and a device that
      comes and goes between two queries is never added.
   4. A registration failure at the start: no hang, and GameInput released.
   5. Devices reported during a quit, or reported and never queried, are
      dropped with their references.
   6. A flood of callbacks while queries run.
   7. Background input, for hifihedgehog/SDL#54: never turned on at the
      start or by listing devices, on at the first joystick open, off when
      the last one closes, untouched by an open that fails, off at a quit
      that finds a joystick open, and counted from zero after a new start.

   --hotplug runs only scenarios 3, 4, the second half of 5, 6 and 7, which
   never hold a callback inside GameInput's dispatch. */

#define SDL_MAIN_HANDLED
#include "SDL_internal.h"

#include <stdio.h>

#include "joystick/SDL_sysjoystick.h"
#include "core/windows/SDL_windows.h"
#include "core/windows/SDL_gameinput.h"

/* The names through which the driver would start or quit GameInput */
bool Fake_InitGameInput(IGameInput **ppGameInput);
void Fake_QuitGameInput(void);

#define SDL_InitGameInput Fake_InitGameInput
#define SDL_QuitGameInput Fake_QuitGameInput

#include "../src/joystick/gdk/SDL_gameinputjoystick.cpp"

static int gi_checks;
static int gi_failures;
static const char *gi_scenario = "";

#define CHECK(condition, ...)                                        \
    do {                                                             \
        ++gi_checks;                                                 \
        if (!(condition)) {                                          \
            ++gi_failures;                                           \
            printf("FAILED line %d (%s): ", __LINE__, gi_scenario);  \
            printf(__VA_ARGS__);                                     \
            printf("\n");                                            \
        }                                                            \
    } while (0)

namespace {

constexpr int FakeMaxDevices = 8;
constexpr int FakeMaxEvents = 64;
constexpr GameInputCallbackToken FakeToken = 0x45;
constexpr Sint32 GateMilliseconds = 30000;

SDL_AtomicInt s_unexpected;

void Unexpected()
{
    SDL_AddAtomicInt(&s_unexpected, 1);
}

// Set on the thread that runs a callback, for as long as it runs
thread_local bool t_dispatching = false;

SDL_Semaphore *s_entered;  // A held callback has started
SDL_Semaphore *s_release;  // Lets a held callback go on
SDL_AtomicInt s_held;      // A callback waits on s_release
SDL_AtomicInt s_release_timed_out;
SDL_AtomicInt s_callback_running;
SDL_AtomicInt s_unregister_saw_running;

class FakeDevice final : public IGameInputDevice
{
public:
    LONG refs = 1;
    LONG connected = 0;
    Uint16 vendor = 0;
    Uint16 product = 0;
    char name[64] = {};
    char path[128] = {};
    Uint8 id = 0;
    bool hold = false; // The next callback for this device waits inside IsConnected

    IFACEMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        Unexpected();
        if (ppv) {
            *ppv = nullptr;
        }
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
    IFACEMETHODIMP_(ULONG) Release() override { return (ULONG)InterlockedDecrement(&refs); }

    // The device information the driver reads to list a device
    IFACEMETHODIMP_(uint16_t) GetVendorId() override { return vendor; }
    IFACEMETHODIMP_(uint16_t) GetProductId() override { return product; }
    IFACEMETHODIMP_(GameInputKind) GetSupportedInput() override { return GameInputKindRawDeviceReport; }
    IFACEMETHODIMP_(uint32_t) GetDisplayName(uint32_t bufferByteCount, char *buffer) override
    {
        const uint32_t bytes = (uint32_t)SDL_strlen(name) + 1;

        if (buffer && bufferByteCount >= bytes) {
            SDL_memcpy(buffer, name, bytes);
        }
        return bytes;
    }
    IFACEMETHODIMP_(void) GetDeviceId(APP_LOCAL_DEVICE_ID *deviceId) override
    {
        SDL_zerop(deviceId);
        deviceId->value[0] = id;
    }
    IFACEMETHODIMP_(uint32_t) GetPnpPath(uint32_t bufferByteCount, char *buffer) override
    {
        const uint32_t bytes = (uint32_t)SDL_strlen(path) + 1;

        if (buffer && bufferByteCount >= bytes) {
            SDL_memcpy(buffer, path, bytes);
        }
        return bytes;
    }
    IFACEMETHODIMP_(uint32_t) GetForceFeedbackMotorCount() override { return 0; }
    IFACEMETHODIMP_(bool) IsConnected() override
    {
        if (t_dispatching && hold) {
            hold = false;
            SDL_SetAtomicInt(&s_held, 1);
            SDL_SignalSemaphore(s_entered);
            if (!SDL_WaitSemaphoreTimeout(s_release, GateMilliseconds)) {
                SDL_SetAtomicInt(&s_release_timed_out, 1);
            }
            SDL_SetAtomicInt(&s_held, 0);
        }
        return InterlockedCompareExchange(&connected, 0, 0) != 0;
    }

    // Everything else
    IFACEMETHODIMP_(uint16_t) GetRevisionNumber() override { Unexpected(); return 0; }
    IFACEMETHODIMP_(void) GetUsage(GameInputUsage *usage) override { Unexpected(); SDL_zerop(usage); }
    IFACEMETHODIMP_(void) GetHardwareVersion(GameInputVersion *version) override { Unexpected(); SDL_zerop(version); }
    IFACEMETHODIMP_(void) GetFirmwareVersion(GameInputVersion *version) override { Unexpected(); SDL_zerop(version); }
    IFACEMETHODIMP_(void) GetDeviceRootId(APP_LOCAL_DEVICE_ID *deviceRootId) override { Unexpected(); SDL_zerop(deviceRootId); }
    IFACEMETHODIMP_(GameInputDeviceFamily) GetDeviceFamily() override { Unexpected(); return (GameInputDeviceFamily)0; }
    // Read at a joystick open: an instrument has no rumble, no share button
    // (asked since SDL_IsJoystickXboxSeriesX lists its IDs) and no lights
    IFACEMETHODIMP_(GameInputRumbleMotors) GetSupportedRumbleMotors() override { return GameInputRumbleNone; }
    IFACEMETHODIMP_(GameInputSystemButtons) GetSupportedSystemButtons() override { return GameInputSystemButtonNone; }
    IFACEMETHODIMP_(GameInputLightingGroups) GetSupportedLightingGroups() override { return GameInputLightingGroupUnknown; }
    IFACEMETHODIMP_(uint32_t) GetSupportedLightingGroupSize(GameInputLightingGroups group) override { Unexpected(); return 0; }
    // A record's container ID, read when it is prepared
    IFACEMETHODIMP_(void) GetContainerId(GUID *containerId) override { SDL_zerop(containerId); }
    // A raw instrument has no XInput slot, so its record has no XInput match
    IFACEMETHODIMP_(bool) GetXInputDeviceIndex(uint32_t *index) override { *index = 0; return false; }
    IFACEMETHODIMP_(bool) GetKeyboardInfo(GameInputKeyboardInfo *info) override { Unexpected(); return false; }
    IFACEMETHODIMP_(bool) GetMouseInfo(GameInputMouseInfo *info) override { Unexpected(); return false; }
    IFACEMETHODIMP_(bool) GetSensorsInfo(GameInputSensorsInfo *info) override { Unexpected(); return false; }
    IFACEMETHODIMP_(uint32_t) GetControllerAxisCount() override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetControllerAxisLabels(uint32_t labelArrayCount, GameInputLabel *labelArray) override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetControllerButtonCount() override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetControllerButtonLabels(uint32_t labelArrayCount, GameInputLabel *labelArray) override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetControllerSwitchCount() override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetControllerSwitchInfo(uint32_t infoArrayCount, GameInputControllerSwitchInfo *infoArray) override { Unexpected(); return 0; }
    IFACEMETHODIMP_(bool) GetArcadeStickInfo(GameInputArcadeStickInfo *info) override { Unexpected(); return false; }
    IFACEMETHODIMP_(bool) GetFlightStickInfo(GameInputFlightStickInfo *info) override { Unexpected(); return false; }
    IFACEMETHODIMP_(bool) GetGamepadInfo(GameInputGamepadInfo *info) override { Unexpected(); return false; }
    IFACEMETHODIMP_(bool) GetRacingWheelInfo(GameInputRacingWheelInfo *info) override { Unexpected(); return false; }
    IFACEMETHODIMP_(uint32_t) GetForceFeedbackMotorInfo(uint32_t infoArrayCount, GameInputForceFeedbackMotorInfo *infoArray) override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetInputReportCount() override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetInputReportInfo(uint32_t infoArrayCount, GameInputRawDeviceReportInfo *infoArray) override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetOutputReportCount() override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetOutputReportInfo(uint32_t infoArrayCount, GameInputRawDeviceReportInfo *infoArray) override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetFeatureReportCount() override { Unexpected(); return 0; }
    IFACEMETHODIMP_(uint32_t) GetFeatureReportInfo(uint32_t infoArrayCount, GameInputRawDeviceReportInfo *infoArray) override { Unexpected(); return 0; }
    IFACEMETHODIMP GetHapticInfo(GameInputHapticInfo *info) override { Unexpected(); return E_NOTIMPL; }
    IFACEMETHODIMP CreateForceFeedbackEffect(uint32_t motorIndex, const GameInputForceFeedbackParams *params, IGameInputForceFeedbackEffect **effect) override
    {
        Unexpected();
        *effect = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP_(bool) IsForceFeedbackMotorPoweredOn(uint32_t motorIndex) override { Unexpected(); return false; }
    IFACEMETHODIMP_(void) SetForceFeedbackMotorGain(uint32_t motorIndex, float masterGain) override { Unexpected(); }
    IFACEMETHODIMP_(void) SetRumbleState(const GameInputRumbleParams *params) override { Unexpected(); }
    IFACEMETHODIMP DirectInputEscape(uint32_t command, const void *bufferIn, uint32_t bufferInSize, void *bufferOut, uint32_t bufferOutSize, uint32_t *bufferOutSizeWritten) override
    {
        Unexpected();
        return E_NOTIMPL;
    }
    IFACEMETHODIMP CreateInputMapper(IGameInputMapper **inputMapper) override
    {
        Unexpected();
        *inputMapper = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP GetExtraAxisCount(GameInputKind inputKind, uint32_t *extraAxisCount) override { Unexpected(); return E_NOTIMPL; }
    IFACEMETHODIMP GetExtraButtonCount(GameInputKind inputKind, uint32_t *extraButtonCount) override { Unexpected(); return E_NOTIMPL; }
    IFACEMETHODIMP GetExtraAxisIndexes(GameInputKind inputKind, uint32_t extraAxisCount, uint8_t *extraAxisIndexes) override { Unexpected(); return E_NOTIMPL; }
    IFACEMETHODIMP GetExtraButtonIndexes(GameInputKind inputKind, uint32_t extraButtonCount, uint8_t *extraButtonIndexes) override { Unexpected(); return E_NOTIMPL; }
    IFACEMETHODIMP CreateRawDeviceReport(uint32_t reportId, GameInputRawDeviceReportKind reportKind, IGameInputRawDeviceReport **report) override
    {
        Unexpected();
        *report = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP GetRawDeviceFeature(uint32_t reportId, IGameInputRawDeviceReport **report) override
    {
        Unexpected();
        *report = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP SetRawDeviceFeature(IGameInputRawDeviceReport *report) override { Unexpected(); return E_NOTIMPL; }
    IFACEMETHODIMP SendRawDeviceOutput(IGameInputRawDeviceReport *report) override { Unexpected(); return E_NOTIMPL; }
    IFACEMETHODIMP_(void) SetLightingColor(GameInputColor color, GameInputLightingGroups group, uint32_t groupOrderIndex) override { Unexpected(); }
    IFACEMETHODIMP_(void) ApplyLightingColors() override { Unexpected(); }
    IFACEMETHODIMP_(void) ApplyLightingSystemDefault() override { Unexpected(); }
    IFACEMETHODIMP_(uint32_t) GetTouchSurfaceCount() override { Unexpected(); return 0; }
    IFACEMETHODIMP GetTouchSurfaceInfo(uint32_t surfaceIndex, GameInputTouchSurfaceInfo *info) override { Unexpected(); return E_NOTIMPL; }
};

class FakeGameInput final : public IGameInput
{
public:
    GameInputDeviceCallback callback = nullptr;
    void *context = nullptr;
    SDL_AtomicInt registered;
    bool register_fails = false;
    SDL_AtomicInt registrations;
    SDL_AtomicInt unregistrations;
    char background[64] = {}; // EnableBackgroundInput calls in order: 1 on, 0 off

    IFACEMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        Unexpected();
        if (ppv) {
            *ppv = nullptr;
        }
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { Unexpected(); return 1; }
    IFACEMETHODIMP_(ULONG) Release() override { Unexpected(); return 1; }

    IFACEMETHODIMP RegisterDeviceCallback(IGameInputDevice *device, GameInputKind inputKind, void *callbackContext, GameInputDeviceCallback callbackFunc, GameInputCallbackToken *callbackToken) override;
    IFACEMETHODIMP_(bool) UnregisterCallback(GameInputCallbackToken callbackToken) override;
    IFACEMETHODIMP_(uint64_t) GetCurrentTimestamp() override { return 0; }
    IFACEMETHODIMP_(void) EnableBackgroundInput(bool enable) override
    {
        SDL_strlcat(background, enable ? "1" : "0", sizeof(background));
    }

    IFACEMETHODIMP GetCurrentReading(GameInputKind inputKind, IGameInputDevice *device, IGameInputReading **reading) override
    {
        Unexpected();
        *reading = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP GetNextReading(IGameInputReading *referenceReading, GameInputKind inputKind, IGameInputDevice *device, IGameInputReading **reading) override
    {
        Unexpected();
        *reading = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP GetPreviousReading(IGameInputReading *referenceReading, GameInputKind inputKind, IGameInputDevice *device, IGameInputReading **reading) override
    {
        Unexpected();
        *reading = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP RegisterReadingCallback(IGameInputDevice *device, GameInputKind inputKind, void *callbackContext, GameInputReadingCallback callbackFunc, GameInputCallbackToken *callbackToken) override
    {
        Unexpected();
        return E_NOTIMPL;
    }
    IFACEMETHODIMP CreateDispatcher(IGameInputDispatcher **dispatcher) override
    {
        Unexpected();
        *dispatcher = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP FindDeviceFromId(const APP_LOCAL_DEVICE_ID *value, IGameInputDevice **device) override
    {
        Unexpected();
        *device = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP FindDeviceFromPlatformString(LPCWSTR value, IGameInputDevice **device) override
    {
        Unexpected();
        *device = nullptr;
        return E_NOTIMPL;
    }
    IFACEMETHODIMP CreateAggregateDevice(GameInputKind inputKind, APP_LOCAL_DEVICE_ID *deviceId) override { Unexpected(); return E_NOTIMPL; }
    IFACEMETHODIMP DisableAggregateDevice(const APP_LOCAL_DEVICE_ID *deviceId) override { Unexpected(); return E_NOTIMPL; }
};

struct FakeEvent
{
    int device;
    bool connect;
};

FakeGameInput s_gameinput;
FakeDevice s_devices[FakeMaxDevices];
int s_device_count;
FakeEvent s_events[FakeMaxEvents];
int s_event_count;
bool s_available;
int s_inits;
int s_quits;
SDL_Mutex *s_dispatch; // Held while a callback runs, as GameInput runs one at a time
SDL_Thread *s_async;
SDL_Semaphore *s_async_done;
SDL_Thread *s_flood;
int s_flood_device;
int s_flood_count;
char s_log[512];

// SDL's allocator, wrapped so that one joystick open can run out of memory
SDL_malloc_func s_malloc;
SDL_calloc_func s_calloc;
SDL_realloc_func s_realloc;
SDL_free_func s_free;
bool s_fail_open;   // The next open's allocation fails
int s_failed_opens; // Opens whose allocation failed

void *SDLCALL FailingCalloc(size_t nmemb, size_t size)
{
    if (s_fail_open && nmemb == 1 && size == sizeof(GAMEINPUT_InternalJoystickHwdata)) {
        s_fail_open = false;
        ++s_failed_opens;
        return NULL;
    }
    return s_calloc(nmemb, size);
}

// Runs one callback on the calling thread, as GameInput's dispatch thread does
void Dispatch(int device, bool connect)
{
    SDL_LockMutex(s_dispatch);
    if (SDL_GetAtomicInt(&s_gameinput.registered)) {
        InterlockedExchange(&s_devices[device].connected, connect ? 1 : 0);
        SDL_SetAtomicInt(&s_callback_running, 1);
        t_dispatching = true;
        s_gameinput.callback(FakeToken, s_gameinput.context,
                             connect ? GameInputDeviceEventConnected : GameInputDeviceEventDisconnected,
                             &s_devices[device]);
        t_dispatching = false;
        SDL_SetAtomicInt(&s_callback_running, 0);
    }
    SDL_UnlockMutex(s_dispatch);
}

int SDLCALL DeliverThread(void *unused)
{
    int i;

    (void)unused;
    for (i = 0; i < s_event_count; ++i) {
        Dispatch(s_events[i].device, s_events[i].connect);
    }
    s_event_count = 0;
    SDL_SignalSemaphore(s_async_done);
    return 0;
}

int SDLCALL FloodThread(void *unused)
{
    int i;

    (void)unused;
    for (i = 0; i < s_flood_count; ++i) {
        Dispatch(s_flood_device, (i % 2) != 0);
    }
    return 0;
}

void QueueEvent(int device, bool connect)
{
    if (s_event_count < FakeMaxEvents) {
        s_events[s_event_count].device = device;
        s_events[s_event_count].connect = connect;
        ++s_event_count;
    } else {
        Unexpected();
    }
}

} // namespace

HRESULT STDMETHODCALLTYPE FakeGameInput::RegisterDeviceCallback(IGameInputDevice *device, GameInputKind inputKind, void *callbackContext, GameInputDeviceCallback callbackFunc, GameInputCallbackToken *callbackToken)
{
    HRESULT result = S_OK;

    if (callbackToken) {
        *callbackToken = 0;
    }
    if (device || !(inputKind & GameInputKindRawDeviceReport) || !callbackFunc || !callbackToken) {
        Unexpected();
        return E_INVALIDARG;
    }
    // Waits for any running callback
    SDL_LockMutex(s_dispatch);
    if (register_fails || SDL_GetAtomicInt(&registered)) {
        result = E_FAIL;
    } else {
        callback = callbackFunc;
        context = callbackContext;
        *callbackToken = FakeToken;
        SDL_SetAtomicInt(&registered, 1);
    }
    SDL_AddAtomicInt(&registrations, 1);
    SDL_UnlockMutex(s_dispatch);
    return result;
}

bool STDMETHODCALLTYPE FakeGameInput::UnregisterCallback(GameInputCallbackToken callbackToken)
{
    bool result = false;

    SDL_AddAtomicInt(&unregistrations, 1);
    if (SDL_GetAtomicInt(&s_callback_running)) {
        SDL_SetAtomicInt(&s_unregister_saw_running, 1);
    }
    if (SDL_GetAtomicInt(&s_held)) {
        SDL_SignalSemaphore(s_release);
    }
    // Waits for any running callback, as GameInput 4.0.302 did on the bench
    SDL_LockMutex(s_dispatch);
    if (SDL_GetAtomicInt(&registered) && callbackToken == FakeToken) {
        SDL_SetAtomicInt(&registered, 0);
        callback = nullptr;
        result = true;
    }
    SDL_UnlockMutex(s_dispatch);
    return result;
}

bool Fake_InitGameInput(IGameInput **ppGameInput)
{
    if (!s_available) {
        return SDL_SetError("The scripted GameInput is unavailable");
    }
    ++s_inits;
    *ppGameInput = &s_gameinput;
    return true;
}

void Fake_QuitGameInput(void)
{
    ++s_quits;
}

static char Letter(IGameInputDevice *device)
{
    const ptrdiff_t index = static_cast<FakeDevice *>(device) - s_devices;

    return (index >= 0 && index < FakeMaxDevices) ? (char)('A' + index) : '?';
}

/* The records the joystick core keeps, at most one per scripted device */
static SDL_JoystickDevice *s_published[FakeMaxDevices];
static int s_published_count;

static char RecordLetter(SDL_JoystickDevice *record)
{
    return record->internal ? Letter(record->internal->device) : '?';
}

static void Log(char action, SDL_JoystickDevice *record)
{
    char entry[4] = { action, RecordLetter(record), ' ', '\0' };

    SDL_strlcat(s_log, entry, sizeof(s_log));
}

static bool SameRecord(const SDL_JoystickDevice *a, const SDL_JoystickDevice *b)
{
    return a->driver == b->driver && a->unique_id_len > 0 && a->unique_id_len == b->unique_id_len &&
           SDL_memcmp(a->unique_id, b->unique_id, a->unique_id_len) == 0;
}

/* Under the joystick lock, as SDL_ProcessPendingJoystickDevices keeps the
   records of a query: the kept record of a device the query lists again
   stays and the query's copy goes, a kept record the query does not list is
   removed, and the query's other records are prepared and added */
static void Reconcile(SDL_JoystickDevice *pending)
{
    SDL_JoystickDevice *kept[FakeMaxDevices];
    int nkept = 0;
    int i;

    for (i = 0; i < s_published_count; ++i) {
        SDL_JoystickDevice *old = s_published[i];
        SDL_JoystickDevice **link = &pending;
        bool listed = false;

        while (*link) {
            if (SameRecord(*link, old)) {
                SDL_JoystickDevice *copy = *link;

                *link = copy->next;
                copy->next = NULL;
                SDL_DestroyJoystickDevice(copy);
                listed = true;
                break;
            }
            link = &(*link)->next;
        }
        if (listed) {
            kept[nkept++] = old;
        } else {
            Log('-', old);
            SDL_DestroyJoystickDevice(old);
        }
    }
    while (pending) {
        SDL_JoystickDevice *record = pending;

        pending = record->next;
        record->next = NULL;
        if (nkept < FakeMaxDevices && SDL_GAMEINPUT_JoystickDriver.PrepareDevice(record)) {
            record->prepared = true;
            record->published = true;
            Log('+', record);
            kept[nkept++] = record;
        } else {
            Unexpected();
            SDL_DestroyJoystickDevice(record);
        }
    }
    for (i = 0; i < nkept; ++i) {
        s_published[i] = kept[i];
    }
    s_published_count = nkept;
}

/* As SDL_QuitJoysticks destroys every record before the drivers quit */
static void DropRecords(void)
{
    int i;

    for (i = 0; i < s_published_count; ++i) {
        SDL_DestroyJoystickDevice(s_published[i]);
    }
    s_published_count = 0;
}

static void Begin(const char *name, bool available, bool register_fails)
{
    int i;

    gi_scenario = name;
    if (!s_dispatch) {
        s_dispatch = SDL_CreateMutex();
        s_entered = SDL_CreateSemaphore(0);
        s_release = SDL_CreateSemaphore(0);
        s_async_done = SDL_CreateSemaphore(0);
    }
    s_gameinput.register_fails = register_fails;
    s_gameinput.background[0] = '\0';
    SDL_SetAtomicInt(&s_gameinput.registrations, 0);
    SDL_SetAtomicInt(&s_gameinput.unregistrations, 0);
    SDL_SetAtomicInt(&s_unexpected, 0);
    SDL_SetAtomicInt(&s_release_timed_out, 0);
    SDL_SetAtomicInt(&s_unregister_saw_running, 0);
    for (i = 0; i < FakeMaxDevices; ++i) {
        s_devices[i].refs = 1;
        s_devices[i].connected = 0;
        s_devices[i].hold = false;
    }
    s_device_count = 0;
    s_event_count = 0;
    s_available = available;
    s_inits = 0;
    s_quits = 0;
    s_log[0] = '\0';
}

/* A Mad Catz Stratocaster or a PDP drum kit, both in the raw instrument table
   (SDL_gameinput_rawtype.h). Queues its connection. */
static int AddDevice(bool drums)
{
    FakeDevice *device;
    const int index = s_device_count;

    if (index == FakeMaxDevices) {
        Unexpected();
        return 0;
    }
    device = &s_devices[index];
    device->vendor = drums ? USB_VENDOR_PDP : USB_VENDOR_MADCATZ;
    device->product = drums ? USB_PRODUCT_PDP_XB1_DRUM_KIT : USB_PRODUCT_MADCATZ_XB1_STRATOCASTER_GUITAR;
    SDL_snprintf(device->name, sizeof(device->name), "Instrument %c", 'A' + index);
    SDL_snprintf(device->path, sizeof(device->path), "\\\\?\\GIP#VID_%04X&PID_%04X#%d", device->vendor, device->product, index);
    device->id = (Uint8)(index + 1);
    QueueEvent(index, true);
    return s_device_count++;
}

static void Connect(int device)
{
    QueueEvent(device, true);
}

static void Disconnect(int device)
{
    QueueEvent(device, false);
}

// Runs the queued callbacks on a thread of their own and waits for them
static void Deliver(void)
{
    SDL_Thread *thread = SDL_CreateThread(DeliverThread, "FakeGameInput", NULL);

    if (thread) {
        SDL_WaitThread(thread, NULL);
        SDL_WaitSemaphore(s_async_done);
    } else {
        Unexpected();
    }
}

// Starts the queued callbacks on a thread of their own and returns
static void DeliverAsync(void)
{
    s_async = SDL_CreateThread(DeliverThread, "FakeGameInputAsync", NULL);
    if (!s_async) {
        Unexpected();
    }
}

// False when the callbacks have not finished within the time given
static bool FinishAsync(Sint32 milliseconds)
{
    const bool done = SDL_WaitSemaphoreTimeout(s_async_done, milliseconds);

    if (done && s_async) {
        SDL_WaitThread(s_async, NULL);
        s_async = NULL;
    }
    return done;
}

static bool Start(void)
{
    bool result;

    SDL_LockJoysticks();
    result = SDL_GAMEINPUT_JoystickDriver.Init();
    SDL_UnlockJoysticks();
    return result;
}

/* A rescan of SDL_UpdateJoystickDevices, under the joystick lock: the query
   and the records the joystick core keeps from it */
static void Query(void)
{
    SDL_LockJoysticks();
    Reconcile(SDL_GAMEINPUT_JoystickDriver.QueryDevices());
    SDL_UnlockJoysticks();
}

// As SDL_QuitJoysticks quits, under the joystick lock: the records, then the driver
static void Stop(void)
{
    SDL_LockJoysticks();
    DropRecords();
    SDL_GAMEINPUT_JoystickDriver.Quit();
    SDL_UnlockJoysticks();
}

// The joysticks the queries added and removed, then the kept records, in letter order
static void Expect(const char *log, const char *listed)
{
    char list[FakeMaxDevices + 1];
    int count = 0;
    int i;
    char c;

    SDL_LockJoysticks();
    for (c = 'A'; c < 'A' + FakeMaxDevices; ++c) {
        for (i = 0; i < s_published_count; ++i) {
            SDL_JoystickDevice *record = s_published[i];

            if (RecordLetter(record) == c) {
                list[count++] = c;
                CHECK(record->name && SDL_strcmp(record->name, s_devices[c - 'A'].name) == 0,
                      "joystick %c was named %s", c, record->name ? record->name : "(none)");
            }
        }
    }
    list[count] = '\0';
    SDL_UnlockJoysticks();
    CHECK(SDL_strcmp(s_log, log) == 0, "the queries logged \"%s\", expected \"%s\"", s_log, log);
    CHECK(SDL_strcmp(list, listed) == 0, "the driver listed \"%s\", expected \"%s\"", list, listed);
    s_log[0] = '\0';
}

static void Finish(void)
{
    int i;

    CHECK(s_published_count == 0, "%d records stayed after the quit", s_published_count);
    for (i = 0; i < s_device_count; ++i) {
        CHECK(s_devices[i].refs == 1, "device %c kept %ld references", 'A' + i, s_devices[i].refs - 1);
    }
    CHECK(!SDL_GetAtomicInt(&s_gameinput.registered), "the callback stayed registered");
    CHECK(s_quits == s_inits, "GameInput was started %d times and quit %d times", s_inits, s_quits);
    CHECK(SDL_GetAtomicInt(&s_unexpected) == 0, "%d calls the driver has no use for", SDL_GetAtomicInt(&s_unexpected));
    // Background input is left off: no call, or an off after the last on
    {
        const size_t calls = SDL_strlen(s_gameinput.background);

        CHECK(calls == 0 || s_gameinput.background[calls - 1] == '0',
              "background input was left on, calls \"%s\"", s_gameinput.background);
    }
}

static void TestHotplug(void)
{
    int a, b, c, d;

    Begin("devices connected before the start", true, false);
    a = AddDevice(false);
    b = AddDevice(true);
    CHECK(Start(), "the driver did not start: %s", SDL_GetError());
    CHECK(SDL_GetAtomicInt(&s_gameinput.registrations) == 1, "%d registrations", SDL_GetAtomicInt(&s_gameinput.registrations));
    // GameInput 4.0.302 lists the devices already connected after the registration returns
    Query();
    Expect("", "");
    Deliver();
    Query();
    Expect("+A +B ", "AB");

    gi_scenario = "a listed device reported connected again";
    Connect(a);
    Deliver();
    Query();
    Expect("", "AB");

    gi_scenario = "a device connected and one removed while the driver runs";
    c = AddDevice(false);
    Deliver();
    Query();
    Expect("+C ", "ABC");
    Disconnect(a);
    Deliver();
    Query();
    Expect("-A ", "BC");
    CHECK(s_devices[a].refs == 1, "the removed device kept %ld references", s_devices[a].refs - 1);

    gi_scenario = "a device removed and connected again before a query";
    Disconnect(b);
    Connect(b);
    Deliver();
    Query();
    Expect("", "BC");

    gi_scenario = "a device connected and removed before a query";
    d = AddDevice(true);
    Disconnect(d);
    Deliver();
    Query();
    Expect("", "BC");
    CHECK(s_devices[d].refs == 1, "the device that came and went kept %ld references", s_devices[d].refs - 1);

    gi_scenario = "a device gone without a callback";
    InterlockedExchange(&s_devices[c].connected, 0);
    Query();
    Expect("-C ", "B");

    gi_scenario = "a device connected again after its removal";
    Connect(a);
    Deliver();
    Query();
    Expect("+A ", "AB");

    Stop();
    Expect("", "");
    Finish();
}

static void TestRegistrationFailure(void)
{
    Begin("a registration failure at the start", true, true);
    (void)AddDevice(false);
    CHECK(!Start(), "the driver started with its callback refused");
    CHECK(s_inits == 1 && s_quits == 1, "GameInput was started %d times and quit %d times", s_inits, s_quits);
    // SDL_QuitJoysticks still calls the quit
    Stop();
    CHECK(s_quits == 1, "the second quit released GameInput again");
    Finish();
    s_event_count = 0;

    Begin("GameInput missing", false, false);
    CHECK(!Start(), "the driver started without GameInput");
    Stop();
    Finish();
}

static void TestQuitDropsQueue(void)
{
    int a;

    Begin("a device reported and never queried", true, false);
    CHECK(Start(), "the driver did not start: %s", SDL_GetError());
    a = AddDevice(false);
    Deliver();
    Stop();
    CHECK(s_devices[a].refs == 1, "the device kept %ld references", s_devices[a].refs - 1);
    Expect("", "");
    Finish();
}

static void TestFlood(void)
{
    int a, b;
    int i;

    Begin("a flood of callbacks while queries run", true, false);
    a = AddDevice(false);
    b = AddDevice(true);
    CHECK(Start(), "the driver did not start: %s", SDL_GetError());
    Deliver();
    Query();
    Expect("+A +B ", "AB");
    // 2000 events for B, alternating removal and connection, ending connected
    s_flood_device = b;
    s_flood_count = 2000;
    s_flood = SDL_CreateThread(FloodThread, "FakeGameInputFlood", NULL);
    CHECK(s_flood != NULL, "the flood did not start");
    for (i = 0; i < 500; ++i) {
        Query();
    }
    SDL_WaitThread(s_flood, NULL);
    s_flood = NULL;
    Query();
    // B may have left and come back during the flood. A never left.
    s_log[0] = '\0';
    Expect("", "AB");
    // One reference in the driver's device list and one in the kept record
    CHECK(s_devices[a].refs == 3 && s_devices[b].refs == 3, "the listed devices hold %ld and %ld references", s_devices[a].refs - 1, s_devices[b].refs - 1);
    Stop();
    Finish();
}

static void TestQuitDuringCallback(void)
{
    int b;

    Begin("a quit while a device callback runs", true, false);
    (void)AddDevice(false);
    CHECK(Start(), "the driver did not start: %s", SDL_GetError());
    Deliver();
    Query();
    Expect("+A ", "A");

    // SDL_QuitJoysticks takes the joystick lock before it quits the drivers
    b = AddDevice(true);
    s_devices[b].hold = true;
    SDL_LockJoysticks();
    DeliverAsync();
    CHECK(SDL_WaitSemaphoreTimeout(s_entered, GateMilliseconds), "the callback never started");
    DropRecords();
    SDL_GAMEINPUT_JoystickDriver.Quit();
    SDL_UnlockJoysticks();
    CHECK(FinishAsync(GateMilliseconds), "the callback never finished");
    CHECK(SDL_GetAtomicInt(&s_unregister_saw_running) == 1, "UnregisterCallback found no callback running");
    CHECK(SDL_GetAtomicInt(&s_release_timed_out) == 0, "the callback went on only after its wait timed out");
    CHECK(SDL_GetAtomicInt(&s_gameinput.unregistrations) == 1, "%d unregistrations", SDL_GetAtomicInt(&s_gameinput.unregistrations));
    CHECK(s_devices[b].refs == 1, "the device reported during the quit kept %ld references", s_devices[b].refs - 1);
    Expect("", "");
    Finish();

    gi_scenario = "a start after a quit during a callback";
    s_device_count = 0;
    s_event_count = 0;
    (void)AddDevice(false);
    CHECK(Start(), "the driver did not start again: %s", SDL_GetError());
    Deliver();
    Query();
    Expect("+A ", "A");
    Stop();
    Finish();
}

/* Opens the kept record of a scripted device under the joystick lock, as
   SDL_OpenJoystick does */
static bool OpenJoystick(SDL_Joystick *joystick, int device)
{
    SDL_JoystickDevice *record = NULL;
    bool result = false;
    int i;

    SDL_zerop(joystick);
    SDL_LockJoysticks();
    for (i = 0; i < s_published_count; ++i) {
        if (RecordLetter(s_published[i]) == 'A' + device) {
            record = s_published[i];
        }
    }
    if (record) {
        result = SDL_GAMEINPUT_JoystickDriver.Open(joystick, record);
    } else {
        Unexpected();
    }
    SDL_UnlockJoysticks();
    return result;
}

static void CloseJoystick(SDL_Joystick *joystick)
{
    SDL_LockJoysticks();
    SDL_GAMEINPUT_JoystickDriver.Close(joystick);
    SDL_UnlockJoysticks();
}

static void ExpectBackground(const char *calls)
{
    CHECK(SDL_strcmp(s_gameinput.background, calls) == 0, "EnableBackgroundInput calls \"%s\", expected \"%s\"",
          s_gameinput.background, calls);
}

static void TestBackgroundInput(void)
{
    SDL_Joystick first, second;
    LONG refs;
    int a, b;

    Begin("no background input at the start or while listing", true, false);
    a = AddDevice(false);
    b = AddDevice(true);
    CHECK(Start(), "the driver did not start: %s", SDL_GetError());
    ExpectBackground("");
    Deliver();
    Query();
    Expect("+A +B ", "AB");
    ExpectBackground("");

    gi_scenario = "an open that fails";
    refs = s_devices[a].refs;
    s_fail_open = true;
    CHECK(!OpenJoystick(&first, a), "the open succeeded with its allocation refused");
    CHECK(s_failed_opens == 1 && !s_fail_open, "%d opens ran out of memory", s_failed_opens);
    CHECK(s_devices[a].refs == refs, "the failed open changed the device's references from %ld to %ld", refs, s_devices[a].refs);
    ExpectBackground("");

    gi_scenario = "the first open turns background input on";
    CHECK(OpenJoystick(&first, a), "the open failed: %s", SDL_GetError());
    ExpectBackground("1");

    gi_scenario = "a second open changes nothing";
    CHECK(OpenJoystick(&second, b), "the second open failed: %s", SDL_GetError());
    ExpectBackground("1");

    gi_scenario = "the first of two closes changes nothing";
    CloseJoystick(&first);
    ExpectBackground("1");

    gi_scenario = "the last close turns background input off";
    CloseJoystick(&second);
    ExpectBackground("10");

    gi_scenario = "an open after the last close turns it on again";
    CHECK(OpenJoystick(&first, b), "the open failed: %s", SDL_GetError());
    ExpectBackground("101");
    CloseJoystick(&first);
    ExpectBackground("1010");

    gi_scenario = "a quit with no joystick open";
    Stop();
    ExpectBackground("1010");
    Expect("", "");
    Finish();

    /* SDL_QuitJoysticks closes every joystick before the drivers quit. A quit
       that finds one open still leaves background input off, a close after it
       calls nothing, and the next start counts from zero. */
    Begin("a quit that finds a joystick open", true, false);
    a = AddDevice(false);
    CHECK(Start(), "the driver did not start: %s", SDL_GetError());
    Deliver();
    Query();
    Expect("+A ", "A");
    CHECK(OpenJoystick(&first, a), "the open failed: %s", SDL_GetError());
    ExpectBackground("1");
    Stop();
    ExpectBackground("10");

    gi_scenario = "a start after that quit counts from zero";
    s_event_count = 0;
    Connect(a);
    CHECK(Start(), "the driver did not start again: %s", SDL_GetError());
    Deliver();
    Query();
    Expect("+A ", "A");
    CHECK(OpenJoystick(&second, a), "the open failed: %s", SDL_GetError());
    ExpectBackground("101");
    CloseJoystick(&second);
    ExpectBackground("1010");

    gi_scenario = "a close of the joystick the quit found open";
    CloseJoystick(&first);
    ExpectBackground("1010");
    // The count did not go below zero: the next open turns it on again
    CHECK(OpenJoystick(&second, a), "the open failed: %s", SDL_GetError());
    ExpectBackground("10101");
    CloseJoystick(&second);
    ExpectBackground("101010");
    Stop();
    ExpectBackground("101010");
    Expect("", "");
    Finish();
}

static void TestCallbacksUnderLock(void)
{
    Begin("callbacks while another thread holds the joystick lock", true, false);
    CHECK(Start(), "the driver did not start: %s", SDL_GetError());
    (void)AddDevice(false);
    (void)AddDevice(true);
    SDL_LockJoysticks();
    DeliverAsync();
    CHECK(FinishAsync(GateMilliseconds), "the callbacks waited on the joystick lock");
    SDL_UnlockJoysticks();
    // Waits for them here when they did wait on the lock
    if (s_async) {
        SDL_WaitThread(s_async, NULL);
        s_async = NULL;
        SDL_WaitSemaphore(s_async_done);
    }
    Query();
    Expect("+A +B ", "AB");
    Stop();
    Finish();
}

int main(int argc, char *argv[])
{
    const bool hotplug_only = (argc > 1 && SDL_strcmp(argv[1], "--hotplug") == 0);

    // Before any allocation. Every call but one open's goes to SDL's own functions.
    SDL_GetMemoryFunctions(&s_malloc, &s_calloc, &s_realloc, &s_free);
    if (!SDL_SetMemoryFunctions(s_malloc, FailingCalloc, s_realloc, s_free)) {
        printf("SDL_SetMemoryFunctions failed: %s\n", SDL_GetError());
        return 1;
    }

    if (!SDL_Init(0)) {
        printf("SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    // PadForge's defaults in this build: GameInput's gamepads off, raw reports on
    SDL_SetHint(SDL_HINT_JOYSTICK_GAMEINPUT, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_GAMEINPUT_RAW, "1");

    TestHotplug();
    TestRegistrationFailure();
    TestQuitDropsQueue();
    TestFlood();
    TestBackgroundInput();
    if (!hotplug_only) {
        TestQuitDuringCallback();
        TestCallbacksUnderLock();
    }

    SDL_Quit();
    if (gi_failures) {
        printf("testgameinputdriver FAILED: %d of %d checks\n", gi_failures, gi_checks);
        return 1;
    }
    printf("testgameinputdriver PASSED: %d checks, 0 failures\n", gi_checks);
    return 0;
}
