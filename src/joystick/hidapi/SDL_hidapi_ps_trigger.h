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

/* The L2 and R2 triggers of the PS4 and PS5 drivers (hifihedgehog/SDL#62).

   A DualShock 4 or DualSense report carries each trigger twice: an analog
   byte, and a digital bit in the second button byte, 0x04 for L2 and 0x08
   for R2 (Linux hid-playstation.c, DS_BUTTONS1_L2 and DS_BUTTONS1_R2). Some
   fightsticks, such as the Victrix Pro FS, set the bit and leave the byte at
   0, so the drivers posted a full press for a set bit while the byte read 0
   (upstream 3154d92473, fc1af1dfde, a67d410501). A pad with analog triggers
   that sets the bit one report before its byte leaves 0 then posted one
   full-press sample at the start of each press.

   Each trigger now takes its kind from its reports, unknown at each open:
   - Unknown: a set bit with the byte at 0 holds the trigger at its last
     value for that report, which is its rest value. The next report
     decides: a byte above 0 makes the trigger analog, the bit still set
     with the byte at 0 makes it digital, and the bit clear leaves it
     unknown. A hold that no report decides within SDL_PS_TRIGGER_HOLD_MS
     also makes it digital, for a stick that sends a report only when its
     input changes.
   - Analog: the byte alone, whatever the bit.
   - Digital: a set bit with the byte at 0 is a full press, as before, and a
     byte above 0 makes the trigger analog. */

#ifndef SDL_hidapi_ps_trigger_h_
#define SDL_hidapi_ps_trigger_h_

#include "../SDL_sysjoystick.h"

/* Far longer than the 1 to 4 ms report interval SDL sets on a DualShock 4
   (SDL_PS4ReportIntervalHintChanged), and short enough that the first press
   of a stick that reports only on a change posts soon after it starts */
#define SDL_PS_TRIGGER_HOLD_MS 50

typedef enum
{
    SDL_PS_TRIGGER_UNKNOWN,
    SDL_PS_TRIGGER_HELD, // Unknown, and the last report set the bit with the byte at 0
    SDL_PS_TRIGGER_ANALOG,
    SDL_PS_TRIGGER_DIGITAL
} SDL_PSTriggerKind;

typedef struct
{
    SDL_PSTriggerKind kind;
    Uint64 held_at; // The SDL_GetTicks time of the report that started the hold
} SDL_PSTrigger;

/* One report's bit and byte at time now. Returns false when the trigger holds
   its last value for this report, or true with the byte to post in *value. */
static SDL_INLINE bool SDL_PS_TriggerReport(SDL_PSTrigger *trigger, bool bit, Uint8 analog, Uint64 now, Uint8 *value)
{
    if (analog > 0) {
        trigger->kind = SDL_PS_TRIGGER_ANALOG;
        *value = analog;
        return true;
    }
    switch (trigger->kind) {
    case SDL_PS_TRIGGER_UNKNOWN:
        if (bit) {
            trigger->kind = SDL_PS_TRIGGER_HELD;
            trigger->held_at = now;
            return false;
        }
        break;
    case SDL_PS_TRIGGER_HELD:
        trigger->kind = bit ? SDL_PS_TRIGGER_DIGITAL : SDL_PS_TRIGGER_UNKNOWN;
        break;
    default:
        break;
    }
    *value = (bit && trigger->kind == SDL_PS_TRIGGER_DIGITAL) ? 255 : 0;
    return true;
}

/* After an update's reads, true when a hold that no report decided has
   lasted SDL_PS_TRIGGER_HOLD_MS. The trigger is then digital and pressed. */
static SDL_INLINE bool SDL_PS_TriggerHoldExpired(SDL_PSTrigger *trigger, Uint64 now)
{
    if (trigger->kind == SDL_PS_TRIGGER_HELD && now >= trigger->held_at + SDL_PS_TRIGGER_HOLD_MS) {
        trigger->kind = SDL_PS_TRIGGER_DIGITAL;
        return true;
    }
    return false;
}

/* Posts one trigger from a report's bit and byte, unless the trigger holds */
static SDL_INLINE void SDL_PS_SendTrigger(Uint64 timestamp, SDL_Joystick *joystick, Uint8 axis, SDL_PSTrigger *trigger, bool bit, Uint8 analog)
{
    Uint8 value;

    if (SDL_PS_TriggerReport(trigger, bit, analog, SDL_GetTicks(), &value)) {
        SDL_SendJoystickAxis(timestamp, joystick, axis, (Sint16)(((int)value * 257) - 32768));
    }
}

/* Posts a full press for each of L2 and R2 whose hold has expired. A driver
   calls this after its update has read every report. */
static SDL_INLINE void SDL_PS_ExpireTriggerHolds(SDL_Joystick *joystick, SDL_PSTrigger triggers[2], Uint64 now)
{
    if (SDL_PS_TriggerHoldExpired(&triggers[0], now)) {
        SDL_SendJoystickAxis(SDL_GetTicksNS(), joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MAX);
    }
    if (SDL_PS_TriggerHoldExpired(&triggers[1], now)) {
        SDL_SendJoystickAxis(SDL_GetTicksNS(), joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MAX);
    }
}

#endif // SDL_hidapi_ps_trigger_h_
