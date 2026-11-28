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
#include "SDL_internal.h"

#ifndef SDL_joystick_locked_c_h_
#define SDL_joystick_locked_c_h_

#include "SDL_sysjoystick.h"

/* What SDL_GetJoystickAxis, SDL_GetJoystickHat and SDL_GetJoystickButton read,
   for a caller that holds the joystick lock and has checked the joystick:
   those three, the gamepad getters and SDL_GetGamepadSnapshot
   (hifihedgehog/SDL#58). Inline, since the gamepad getters call them once a
   binding. A negative index gets the error an index past the end gets, where
   the getters read before the start of the array. */

SDL_FORCE_INLINE Sint16 SDL_GetJoystickAxis_Locked(SDL_Joystick *joystick, int axis)
{
    if (axis >= 0 && axis < joystick->naxes) {
        return joystick->axes[axis].value;
    }
    SDL_SetError("Joystick only has %d axes", joystick->naxes);
    return 0;
}

SDL_FORCE_INLINE Uint8 SDL_GetJoystickHat_Locked(SDL_Joystick *joystick, int hat)
{
    if (hat >= 0 && hat < joystick->nhats) {
        return joystick->hats[hat];
    }
    SDL_SetError("Joystick only has %d hats", joystick->nhats);
    return 0;
}

SDL_FORCE_INLINE bool SDL_GetJoystickButton_Locked(SDL_Joystick *joystick, int button)
{
    if (button >= 0 && button < joystick->nbuttons) {
        return joystick->buttons[button];
    }
    SDL_SetError("Joystick only has %d buttons", joystick->nbuttons);
    return false;
}

#endif // SDL_joystick_locked_c_h_
