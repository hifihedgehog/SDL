/*
  Simple DirectMedia Layer
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.
*/

/* What the fork's six polled drivers need to know to skip DetectDevices
   (hifihedgehog/SDL#57). SDL_UpdateJoystickDevices calls every driver's
   DetectDevices on every update, and with no device of these drivers present
   each one only finds that it has nothing to do. Their flags live here, so a
   gate reads the same flag its body reads and a producer has nothing extra to
   remember, beside a mirror of the joystick-thread state each body leaves:
   whether a list holds anything, and when the next timed check is due.

   Each DetectDevices runs its body unchanged when a flag is set or the
   driver's due time has come, and returns at once otherwise. The body then
   writes the driver's due time again:
   - 0 while the driver holds a controller, connection, port, host or device,
     so the body runs on every update, as before,
   - the time of the next timed check while one is armed (the BLE watcher
     checks and the serial port poll), read with the same SDL_GetTicks
     comparison the body makes,
   - SDL_FORK_DETECT_NEVER otherwise.
   A due time that says to run when nothing is due costs one run of the body.
   One that says to wait while work is due would lose the work, so every Init
   and the Switch 2 driver's connect, which adds a controller from another
   thread under the joystick lock, set it to 0.

   The flags are written by any thread and read with SDL_GetAtomicInt. The due
   times are written and read only with the joystick lock held: DetectDevices,
   Init and Quit run under it, and so does the Switch 2 connect. */

#ifndef SDL_forkdetect_h_
#define SDL_forkdetect_h_

#define SDL_FORK_DETECT_NEVER SDL_MAX_UINT64

typedef enum SDL_ForkDetectDriver
{
    SDL_FORK_DETECT_ICADE,
    SDL_FORK_DETECT_BLEGATT,
    SDL_FORK_DETECT_SWITCH2,
    SDL_FORK_DETECT_SERIAL,
    SDL_FORK_DETECT_RFCOMM,
    SDL_FORK_DETECT_DJITCP,
    SDL_FORK_DETECT_DRIVER_COUNT
} SDL_ForkDetectDriver;

typedef struct SDL_ForkDetect
{
    /* Set by any thread, cleared by the driver */
    SDL_AtomicInt icade_hints_changed;
    SDL_AtomicInt icade_presence_changed;
    SDL_AtomicInt icade_notes_pending;   /* ICADE_Note queued a line or counted a drop */
    SDL_AtomicInt blegatt_hints_changed;
    SDL_AtomicInt blegatt_new_pending;   /* The listener linked a connection into blegatt_new */
    SDL_AtomicInt serial_hint_changed;
    SDL_AtomicInt serial_rescan;
    SDL_AtomicInt rfcomm_hints_changed;
    SDL_AtomicInt rfcomm_paired_changed;
    SDL_AtomicInt djitcp_hint_changed;

    /* Under the joystick lock: when the driver's body runs again */
    Uint64 blegatt_due;
    Uint64 switch2_due;
    Uint64 serial_due;
    Uint64 rfcomm_due;
    Uint64 djitcp_due;

    /* How many times each body ran, for the tests. Written only when a body
       runs, so an idle update writes nothing here. */
    Uint32 runs[SDL_FORK_DETECT_DRIVER_COUNT];
} SDL_ForkDetect;

extern SDL_ForkDetect SDL_fork_detect;

/* Whether a due time has come. The clock is read only while a timed check is
   armed, as the bodies read it. */
static SDL_INLINE bool SDL_ForkDetect_Due(Uint64 due)
{
    return due != SDL_FORK_DETECT_NEVER && (due == 0 || SDL_GetTicks() >= due);
}

#endif /* SDL_forkdetect_h_ */
