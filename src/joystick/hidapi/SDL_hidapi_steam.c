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

#ifdef SDL_JOYSTICK_HIDAPI

#include "../../SDL_hints_c.h"
#include "../SDL_sysjoystick.h"
#include "SDL_hidapijoystick_c.h"
#include "SDL_hidapi_rumble.h"

#ifdef SDL_JOYSTICK_HIDAPI_STEAM

// Define this if you want to log all packets from the controller
#if 0
#define DEBUG_STEAM_PROTOCOL
#endif

#define SDL_HINT_JOYSTICK_HIDAPI_STEAM_PAIRING_ENABLED    "SDL_JOYSTICK_HIDAPI_STEAM_PAIRING_ENABLED"

#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS) || defined(SDL_PLATFORM_TVOS)
// This requires prompting for Bluetooth permissions, so make sure the application really wants it
#define SDL_HINT_JOYSTICK_HIDAPI_STEAM_DEFAULT  false
#else
#define SDL_HINT_JOYSTICK_HIDAPI_STEAM_DEFAULT  SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI, SDL_HIDAPI_DEFAULT)
#endif

#define PAIRING_STATE_DURATION_SECONDS  60


/*****************************************************************************************************/

#include "steam/controller_constants.h"
#include "steam/controller_structs.h"

enum
{
    SDL_GAMEPAD_BUTTON_STEAM_RIGHT_PADDLE = 11,
    SDL_GAMEPAD_BUTTON_STEAM_LEFT_PADDLE,
    SDL_GAMEPAD_NUM_STEAM_BUTTONS,
};

typedef struct SteamControllerStateInternal_t
{
    // Controller Type for this Controller State
    Uint32 eControllerType;

    // If packet num matches that on your prior call, then the controller state hasn't been changed since
    // your last call and there is no need to process it
    Uint32 unPacketNum;

    // bit flags for each of the buttons
    Uint64 ulButtons;

    // Left pad coordinates
    short sLeftPadX;
    short sLeftPadY;

    // Right pad coordinates
    short sRightPadX;
    short sRightPadY;

    // Left analog stick coordinates
    short sLeftStickX;
    short sLeftStickY;

    unsigned short sTriggerL;
    unsigned short sTriggerR;

    short sAccelX;
    short sAccelY;
    short sAccelZ;

    short sGyroX;
    short sGyroY;
    short sGyroZ;

    float sGyroQuatW;
    float sGyroQuatX;
    float sGyroQuatY;
    float sGyroQuatZ;

    short sGyroSteeringAngle;

    unsigned short sBatteryLevel;

    // Pressure sensor data.
    unsigned short sPressurePadLeft;
    unsigned short sPressurePadRight;

    unsigned short sPressureBumperLeft;
    unsigned short sPressureBumperRight;

    // Internal state data
    short sPrevLeftPad[2];
    short sPrevLeftStick[2];
} SteamControllerStateInternal_t;

// Defines for ulButtons in SteamControllerStateInternal_t
#define STEAM_RIGHT_TRIGGER_MASK           0x00000001
#define STEAM_LEFT_TRIGGER_MASK            0x00000002
#define STEAM_RIGHT_BUMPER_MASK            0x00000004
#define STEAM_LEFT_BUMPER_MASK             0x00000008
#define STEAM_BUTTON_NORTH_MASK            0x00000010 // Y
#define STEAM_BUTTON_EAST_MASK             0x00000020 // B
#define STEAM_BUTTON_WEST_MASK             0x00000040 // X
#define STEAM_BUTTON_SOUTH_MASK            0x00000080 // A
#define STEAM_DPAD_UP_MASK                 0x00000100 // DPAD UP
#define STEAM_DPAD_RIGHT_MASK              0x00000200 // DPAD RIGHT
#define STEAM_DPAD_LEFT_MASK               0x00000400 // DPAD LEFT
#define STEAM_DPAD_DOWN_MASK               0x00000800 // DPAD DOWN
#define STEAM_BUTTON_MENU_MASK             0x00001000 // SELECT
#define STEAM_BUTTON_STEAM_MASK            0x00002000 // GUIDE
#define STEAM_BUTTON_ESCAPE_MASK           0x00004000 // START
#define STEAM_BUTTON_BACK_LEFT_MASK        0x00008000
#define STEAM_BUTTON_BACK_RIGHT_MASK       0x00010000
#define STEAM_BUTTON_LEFTPAD_CLICKED_MASK  0x00020000
#define STEAM_BUTTON_RIGHTPAD_CLICKED_MASK 0x00040000
#define STEAM_LEFTPAD_FINGERDOWN_MASK      0x00080000
#define STEAM_RIGHTPAD_FINGERDOWN_MASK     0x00100000
#define STEAM_JOYSTICK_BUTTON_MASK         0x00400000
#define STEAM_LEFTPAD_AND_JOYSTICK_MASK    0x00800000

// Look for report version 0x0001, type WIRELESS (3), length >= 1 byte
#define D0G_IS_VALID_WIRELESS_EVENT(data, len) ((len) >= 5 && (data)[0] == 1 && (data)[1] == 0 && (data)[2] == 3 && (data)[3] >= 1)
#define D0G_GET_WIRELESS_EVENT_TYPE(data)      ((data)[4])
#define D0G_WIRELESS_DISCONNECTED              1
#define D0G_WIRELESS_ESTABLISHED               2
#define D0G_WIRELESS_NEWLYPAIRED               3

#define D0G_IS_WIRELESS_DISCONNECT(data, len) (D0G_IS_VALID_WIRELESS_EVENT(data, len) && D0G_GET_WIRELESS_EVENT_TYPE(data) == D0G_WIRELESS_DISCONNECTED)
#define D0G_IS_WIRELESS_CONNECT(data, len)    (D0G_IS_VALID_WIRELESS_EVENT(data, len) && D0G_GET_WIRELESS_EVENT_TYPE(data) != D0G_WIRELESS_DISCONNECTED)


#define MAX_REPORT_SEGMENT_PAYLOAD_SIZE 18
/*
 * SteamControllerPacketAssembler has to be used when reading output repots from controllers.
 */
typedef struct
{
    uint8_t uBuffer[MAX_REPORT_SEGMENT_PAYLOAD_SIZE * 8 + 1];
    int nExpectedSegmentNumber;
    bool bIsBle;
} SteamControllerPacketAssembler;

#undef clamp
#define clamp(val, min, max) (((val) > (max)) ? (max) : (((val) < (min)) ? (min) : (val)))

#undef offsetof
#define offsetof(s, m) (size_t) & (((s *)0)->m)

#ifdef DEBUG_STEAM_CONTROLLER
#define DPRINTF(format, ...) SDL_Log(format, ##__VA_ARGS__)
#define HEXDUMP(ptr, len)    hexdump(ptr, len)
#else
#define DPRINTF(format, ...)
#define HEXDUMP(ptr, len)
#endif
#define printf SDL_Log

#define MAX_REPORT_SEGMENT_SIZE        (MAX_REPORT_SEGMENT_PAYLOAD_SIZE + 2)
#define CALC_REPORT_SEGMENT_NUM(index) ((index / MAX_REPORT_SEGMENT_PAYLOAD_SIZE) & 0x07)
#define REPORT_SEGMENT_DATA_FLAG       0x80
#define REPORT_SEGMENT_LAST_FLAG       0x40
#define BLE_REPORT_NUMBER              0x03

#define STEAMCONTROLLER_TRIGGER_MAX_ANALOG 26000

// Enable mouse mode when using the Steam Controller locally
#undef ENABLE_MOUSE_MODE

// Wireless firmware quirk: the firmware intentionally signals "failure" when performing
// SET_FEATURE / GET_FEATURE when it actually means "pending radio roundtrip". The only
// way to make SET_FEATURE / GET_FEATURE work is to loop several times with a sleep. If
// it takes more than 50ms to get the response for SET_FEATURE / GET_FEATURE, we assume
// that the controller has failed.
#define RADIO_WORKAROUND_SLEEP_ATTEMPTS    50
#define RADIO_WORKAROUND_SLEEP_DURATION_US 500

// This was defined by experimentation. 2000 seemed to work but to give that extra bit of margin, set to 3ms.
#define CONTROLLER_CONFIGURATION_DELAY_US 3000

static uint8_t GetSegmentHeader(int nSegmentNumber, bool bLastPacket)
{
    uint8_t header = REPORT_SEGMENT_DATA_FLAG;
    header |= nSegmentNumber;
    if (bLastPacket) {
        header |= REPORT_SEGMENT_LAST_FLAG;
    }

    return header;
}

static void hexdump(const uint8_t *ptr, int len)
{
    HIDAPI_DumpPacket("Data", ptr, len);
}

static void ResetSteamControllerPacketAssembler(SteamControllerPacketAssembler *pAssembler)
{
    SDL_zeroa(pAssembler->uBuffer);
    pAssembler->nExpectedSegmentNumber = 0;
}

static void InitializeSteamControllerPacketAssembler(SteamControllerPacketAssembler *pAssembler, bool bIsBle)
{
    pAssembler->bIsBle = bIsBle;
    ResetSteamControllerPacketAssembler(pAssembler);
}

// Returns:
//     <0 on error
//     0 on not ready
//     Complete packet size on completion
static int WriteSegmentToSteamControllerPacketAssembler(SteamControllerPacketAssembler *pAssembler, const uint8_t *pSegment, int nSegmentLength)
{
    if (pAssembler->bIsBle) {
        uint8_t uSegmentHeader = pSegment[1];
        int nSegmentNumber = uSegmentHeader & 0x07;

        HEXDUMP(pSegment, nSegmentLength);

        if (pSegment[0] != BLE_REPORT_NUMBER) {
            // We may get keyboard/mouse input events until controller stops sending them
            return 0;
        }

        if (nSegmentLength != MAX_REPORT_SEGMENT_SIZE) {
            SDL_Log("Bad segment size! %d", nSegmentLength);
            hexdump(pSegment, nSegmentLength);
            ResetSteamControllerPacketAssembler(pAssembler);
            return -1;
        }

        DPRINTF("GOT PACKET HEADER = 0x%x\n", uSegmentHeader);

        if (!(uSegmentHeader & REPORT_SEGMENT_DATA_FLAG)) {
            // We get empty segments, just ignore them
            return 0;
        }

        if (nSegmentNumber != pAssembler->nExpectedSegmentNumber) {
            ResetSteamControllerPacketAssembler(pAssembler);

            if (nSegmentNumber) {
                // This happens occasionally
                DPRINTF("Bad segment number, got %d, expected %d\n",
                        nSegmentNumber, pAssembler->nExpectedSegmentNumber);
                return -1;
            }
        }

        SDL_memcpy(pAssembler->uBuffer + nSegmentNumber * MAX_REPORT_SEGMENT_PAYLOAD_SIZE,
                   pSegment + 2, // ignore header and report number
                   MAX_REPORT_SEGMENT_PAYLOAD_SIZE);

        if (uSegmentHeader & REPORT_SEGMENT_LAST_FLAG) {
            pAssembler->nExpectedSegmentNumber = 0;
            return (nSegmentNumber + 1) * MAX_REPORT_SEGMENT_PAYLOAD_SIZE;
        }

        pAssembler->nExpectedSegmentNumber++;
    } else {
        // Just pass through
        SDL_memcpy(pAssembler->uBuffer,
                   pSegment,
                   nSegmentLength);
        return nSegmentLength;
    }

    return 0;
}

#define BLE_MAX_READ_RETRIES 8

/* Serializes BLE segmented feature writes across threads. One logical write is
   several 0x03-framed feature reports the controller reassembles by segment
   number, so two writers interleaving segments corrupt both packets. All
   writers shared the joystick lock until haptic effects moved to the rumble
   thread (hifihedgehog/SDL#22); this leaf lock is what serializes the queued
   effect stream against the remaining synchronous writers (sensor toggle,
   home LED, close-time mode restore). Created on first InitDevice under the
   joystick lock and never destroyed: the rumble thread can still be inside a
   queued write during device cleanup, which frees the driver context and
   closes the handle before the rumble_pending drain, so there is no safe
   destruction point tied to device lifetime. */
static SDL_Mutex *s_SegmentedWriteLock;

/* BLE segmented feature write: data[0] is the report number (skipped), the
   remaining bytes go out as 18-byte payloads in 20-byte 0x03 packets. Runs
   synchronously for init/config writers via SetFeatureReport, and on the
   rumble thread for queued haptic effects, so it must not touch
   dev->context (freed before the rumble_pending drain on cleanup). Matches
   SDL_HIDAPI_RumbleWriteFunc. */
static int SteamWriteSegmentedFeatureReport(SDL_HIDAPI_Device *dev, const Uint8 *data, int size)
{
    int nRet = -1;
    int nSegmentNumber = 0;
    uint8_t uPacketBuffer[MAX_REPORT_SEGMENT_SIZE];
    const unsigned char *pBufferPtr = data + 1;

    if (size < 1) {
        return -1;
    }

    // Skip report number in data
    size--;

    if (s_SegmentedWriteLock) {
        SDL_LockMutex(s_SegmentedWriteLock);
    }
    while (size > 0) {
        int nBytesInPacket = size > MAX_REPORT_SEGMENT_PAYLOAD_SIZE ? MAX_REPORT_SEGMENT_PAYLOAD_SIZE : size;

        size -= nBytesInPacket;

        // Construct packet
        SDL_zeroa(uPacketBuffer);
        uPacketBuffer[0] = BLE_REPORT_NUMBER;
        uPacketBuffer[1] = GetSegmentHeader(nSegmentNumber, size == 0);
        SDL_memcpy(&uPacketBuffer[2], pBufferPtr, nBytesInPacket);

        pBufferPtr += nBytesInPacket;
        nSegmentNumber++;

        nRet = SDL_hid_send_feature_report(dev->dev, uPacketBuffer, sizeof(uPacketBuffer));
    }
    if (s_SegmentedWriteLock) {
        SDL_UnlockMutex(s_SegmentedWriteLock);
    }
    return nRet;
}

static int SetFeatureReport(SDL_HIDAPI_Device *dev, const unsigned char uBuffer[65], int nActualDataLen)
{
    int nRet = -1;

    DPRINTF("SetFeatureReport %p %p %d\n", dev, uBuffer, nActualDataLen);

    if (dev->is_bluetooth) {
        nRet = SteamWriteSegmentedFeatureReport(dev, uBuffer, nActualDataLen);
    } else {
        for (int nRetries = 0; nRetries < RADIO_WORKAROUND_SLEEP_ATTEMPTS; nRetries++) {
            nRet = SDL_hid_send_feature_report(dev->dev, uBuffer, 65);
            if (nRet >= 0) {
                break;
            }

            SDL_DelayNS(RADIO_WORKAROUND_SLEEP_DURATION_US * 1000);
        }
    }

    DPRINTF("SetFeatureReport() ret = %d\n", nRet);

    return nRet;
}

static int GetFeatureReport(SDL_HIDAPI_Device *dev, unsigned char uBuffer[65])
{
    int nRet = -1;

    DPRINTF("GetFeatureReport( %p %p )\n", dev, uBuffer);

    if (dev->is_bluetooth) {
        int nRetries = 0;
        uint8_t uSegmentBuffer[MAX_REPORT_SEGMENT_SIZE + 1];
        uint8_t ucBytesToRead = MAX_REPORT_SEGMENT_SIZE;
        uint8_t ucDataStartOffset = 0;

        SteamControllerPacketAssembler assembler;
        InitializeSteamControllerPacketAssembler(&assembler, dev->is_bluetooth);

        // On Windows and macOS, BLE devices get 2 copies of the feature report ID, one that is removed by ReadFeatureReport,
        // and one that's included in the buffer we receive. We pad the bytes to read and skip over the report ID
        // if necessary.
#if defined(SDL_PLATFORM_WIN32) || defined(SDL_PLATFORM_MACOS)
        ++ucBytesToRead;
        ++ucDataStartOffset;
#endif

        while (nRetries < BLE_MAX_READ_RETRIES) {
            SDL_zeroa(uSegmentBuffer);
            uSegmentBuffer[0] = BLE_REPORT_NUMBER;
            nRet = SDL_hid_get_feature_report(dev->dev, uSegmentBuffer, ucBytesToRead);

            DPRINTF("GetFeatureReport ble ret=%d\n", nRet);
            HEXDUMP(uSegmentBuffer, nRet);

            // Zero retry counter if we got data
            if (nRet > 2 && (uSegmentBuffer[ucDataStartOffset + 1] & REPORT_SEGMENT_DATA_FLAG)) {
                nRetries = 0;
            } else {
                nRetries++;
            }

            if (nRet > 0) {
                int nPacketLength = WriteSegmentToSteamControllerPacketAssembler(&assembler,
                                                                                 uSegmentBuffer + ucDataStartOffset,
                                                                                 nRet - ucDataStartOffset);

                if (nPacketLength > 0 && nPacketLength < 65) {
                    // Leave space for "report number"
                    uBuffer[0] = 0;
                    SDL_memcpy(uBuffer + 1, assembler.uBuffer, nPacketLength);
                    return nPacketLength;
                }
            }
        }
        SDL_Log("Could not get a full ble packet after %d retries", nRetries);
        return -1;
    } else {
        SDL_memset(uBuffer, 0, 65);

        for (int nRetries = 0; nRetries < RADIO_WORKAROUND_SLEEP_ATTEMPTS; nRetries++) {
            nRet = SDL_hid_get_feature_report(dev->dev, uBuffer, 65);
            if (nRet >= 0) {
                break;
            }

            SDL_DelayNS(RADIO_WORKAROUND_SLEEP_DURATION_US * 1000);
        }

        DPRINTF("GetFeatureReport USB ret=%d\n", nRet);
        HEXDUMP(uBuffer, nRet);
    }

    return nRet;
}

static int ReadResponse(SDL_HIDAPI_Device *dev, uint8_t uBuffer[65], int nExpectedResponse)
{
    for (int nRetries = 0; nRetries < 10; nRetries++) {
        int nRet = GetFeatureReport(dev, uBuffer);

        DPRINTF("ReadResponse( %p %p 0x%x )\n", dev, uBuffer, nExpectedResponse);

        if (nRet < 0) {
            continue;
        }

        DPRINTF("ReadResponse got %d bytes of data: ", nRet);
        HEXDUMP(uBuffer, nRet);

        if (uBuffer[1] != nExpectedResponse) {
            continue;
        }

        return nRet;
    }
    return -1;
}

//---------------------------------------------------------------------------
// Reset steam controller (unmap buttons and pads) and re-fetch capability bits
//---------------------------------------------------------------------------
static bool ResetSteamController(SDL_HIDAPI_Device *dev, bool bSuppressErrorSpew, uint32_t *punUpdateRateUS)
{
    // Firmware quirk: Set Feature and Get Feature requests always require a 65-byte buffer.
    unsigned char buf[65];
    unsigned int i;
    int res = -1;
    int nSettings = 0;
    int nAttributesLength;
    FeatureReportMsg *msg;
    uint32_t unUpdateRateUS = 9000; // Good default rate

    DPRINTF("ResetSteamController hid=%p\n", dev);

    SDL_zero(buf);
    buf[0] = 0;
    buf[1] = ID_GET_ATTRIBUTES_VALUES;
    res = SetFeatureReport(dev, buf, 2);
    if (res < 0) {
        if (!bSuppressErrorSpew) {
            SDL_Log("GET_ATTRIBUTES_VALUES failed for controller %p", dev);
        }
        return false;
    }

    // Retrieve GET_ATTRIBUTES_VALUES result
    // Wireless controller endpoints without a connected controller will return nAttrs == 0
    res = ReadResponse(dev, buf, ID_GET_ATTRIBUTES_VALUES);
    if (res < 0 || buf[1] != ID_GET_ATTRIBUTES_VALUES) {
        HEXDUMP(buf, res);
        if (!bSuppressErrorSpew) {
            SDL_Log("Bad GET_ATTRIBUTES_VALUES response for controller %p", dev);
        }
        return false;
    }

    nAttributesLength = buf[2];
    if (nAttributesLength > res) {
        if (!bSuppressErrorSpew) {
            SDL_Log("Bad GET_ATTRIBUTES_VALUES response for controller %p", dev);
        }
        return false;
    }

    msg = (FeatureReportMsg *)&buf[1];
    for (i = 0; i < (int)msg->header.length / sizeof(ControllerAttribute); ++i) {
        uint8_t unAttribute = msg->payload.getAttributes.attributes[i].attributeTag;
        uint32_t unValue = msg->payload.getAttributes.attributes[i].attributeValue;

        switch (unAttribute) {
        case ATTRIB_UNIQUE_ID:
            break;
        case ATTRIB_PRODUCT_ID:
            break;
        case ATTRIB_CAPABILITIES:
            break;
        case ATTRIB_CONNECTION_INTERVAL_IN_US:
            unUpdateRateUS = unValue;
            break;
        default:
            break;
        }
    }
    if (punUpdateRateUS) {
        *punUpdateRateUS = unUpdateRateUS;
    }

    // Clear digital button mappings
    SDL_zero(buf);
    buf[0] = 0;
    buf[1] = ID_CLEAR_DIGITAL_MAPPINGS;
    res = SetFeatureReport(dev, buf, 2);
    if (res < 0) {
        if (!bSuppressErrorSpew) {
            SDL_Log("CLEAR_DIGITAL_MAPPINGS failed for controller %p", dev);
        }
        return false;
    }

    // Reset the default settings
    SDL_zero(buf);
    buf[1] = ID_LOAD_DEFAULT_SETTINGS;
    buf[2] = 0;
    res = SetFeatureReport(dev, buf, 3);
    if (res < 0) {
        if (!bSuppressErrorSpew) {
            SDL_Log("LOAD_DEFAULT_SETTINGS failed for controller %p\n", dev);
        }
        return false;
    }

    // Apply custom settings - clear trackpad modes (cancel mouse emulation), etc
#define ADD_SETTING(SETTING, VALUE)                        \
    buf[3 + nSettings * 3] = SETTING;                      \
    buf[3 + nSettings * 3 + 1] = ((uint16_t)VALUE) & 0xFF; \
    buf[3 + nSettings * 3 + 2] = ((uint16_t)VALUE) >> 8;   \
    ++nSettings

    SDL_zero(buf);
    buf[1] = ID_SET_SETTINGS_VALUES;
    ADD_SETTING(SETTING_WIRELESS_PACKET_VERSION, 2);
    ADD_SETTING(SETTING_LEFT_TRACKPAD_MODE, TRACKPAD_NONE);
#ifdef ENABLE_MOUSE_MODE
    ADD_SETTING(SETTING_RIGHT_TRACKPAD_MODE, TRACKPAD_ABSOLUTE_MOUSE);
    ADD_SETTING(SETTING_SMOOTH_ABSOLUTE_MOUSE, 1);
    ADD_SETTING(SETTING_MOMENTUM_MAXIMUM_VELOCITY, 20000); // [0-20000] default 8000
    ADD_SETTING(SETTING_MOMENTUM_DECAY_AMOUNT, 50);       // [0-50] default 5
#else
    ADD_SETTING(SETTING_RIGHT_TRACKPAD_MODE, TRACKPAD_NONE);
    ADD_SETTING(SETTING_SMOOTH_ABSOLUTE_MOUSE, 0);
#endif
    buf[2] = (unsigned char)(nSettings * 3);

    res = SetFeatureReport(dev, buf, 3 + nSettings * 3);
    if (res < 0) {
        if (!bSuppressErrorSpew) {
            SDL_Log("SET_SETTINGS failed for controller %p", dev);
        }
        return false;
    }

#ifdef ENABLE_MOUSE_MODE
    // Wait for ID_CLEAR_DIGITAL_MAPPINGS to be processed on the controller
    bool bMappingsCleared = false;
    int iRetry;
    for (iRetry = 0; iRetry < 2; ++iRetry) {
        SDL_zero(buf);
        buf[1] = ID_GET_DIGITAL_MAPPINGS;
        buf[2] = 1; // one byte - requesting from index 0
        buf[3] = 0;
        res = SetFeatureReport(dev, buf, 4);
        if (res < 0) {
            SDL_Log("GET_DIGITAL_MAPPINGS failed for controller %p\n", dev);
            return false;
        }

        res = ReadResponse(dev, buf, ID_GET_DIGITAL_MAPPINGS);
        if (res < 0 || buf[1] != ID_GET_DIGITAL_MAPPINGS) {
            SDL_Log("Bad GET_DIGITAL_MAPPINGS response for controller %p", dev);
            return false;
        }

        // If the length of the digital mappings result is not 1 (index byte, no mappings) then clearing hasn't executed
        if (buf[2] == 1 && buf[3] == 0xFF) {
            bMappingsCleared = true;
            break;
        }
        usleep(CONTROLLER_CONFIGURATION_DELAY_US);
    }

    if (!bMappingsCleared && !bSuppressErrorSpew) {
        SDL_Log("Warning: CLEAR_DIGITAL_MAPPINGS never completed for controller %p", dev);
    }

    // Set our new mappings
    SDL_zero(buf);
    buf[1] = ID_SET_DIGITAL_MAPPINGS;
    buf[2] = 6; // 2 settings x 3 bytes
    buf[3] = IO_DIGITAL_BUTTON_RIGHT_TRIGGER;
    buf[4] = DEVICE_MOUSE;
    buf[5] = MOUSE_BTN_LEFT;
    buf[6] = IO_DIGITAL_BUTTON_LEFT_TRIGGER;
    buf[7] = DEVICE_MOUSE;
    buf[8] = MOUSE_BTN_RIGHT;

    res = SetFeatureReport(dev, buf, 9);
    if (res < 0) {
        if (!bSuppressErrorSpew) {
            SDL_Log("SET_DIGITAL_MAPPINGS failed for controller %p", dev);
        }
        return false;
    }
#endif // ENABLE_MOUSE_MODE

    return true;
}

//---------------------------------------------------------------------------
// Read from a Steam Controller
//---------------------------------------------------------------------------
static int ReadSteamController(SDL_hid_device *dev, uint8_t *pData, int nDataSize)
{
    SDL_memset(pData, 0, nDataSize);
    pData[0] = BLE_REPORT_NUMBER; // hid_read will also overwrite this with the same value, 0x03
    return SDL_hid_read(dev, pData, nDataSize);
}

//---------------------------------------------------------------------------
// Set Steam Controller pairing state
//---------------------------------------------------------------------------
static void SetPairingState(SDL_HIDAPI_Device *dev, bool bEnablePairing)
{
    unsigned char buf[65];
    SDL_zero(buf);
    buf[1] = ID_ENABLE_PAIRING;
    buf[2] = 2; // 2 payload bytes: bool + timeout
    buf[3] = bEnablePairing ? 1 : 0;
    buf[4] = bEnablePairing ? PAIRING_STATE_DURATION_SECONDS : 0;
    SetFeatureReport(dev, buf, 5);
}

//---------------------------------------------------------------------------
// Commit Steam Controller pairing
//---------------------------------------------------------------------------
static void CommitPairing(SDL_HIDAPI_Device *dev)
{
    unsigned char buf[65];
    SDL_zero(buf);
    buf[1] = ID_DONGLE_COMMIT_DEVICE;
    SetFeatureReport(dev, buf, 2);
}

//---------------------------------------------------------------------------
// Close a Steam Controller
//---------------------------------------------------------------------------
static void CloseSteamController(SDL_HIDAPI_Device *dev)
{
    // Switch the Steam Controller back to lizard mode so it works with the OS
    unsigned char buf[65];
    int nSettings = 0;

    // Reset digital button mappings
    SDL_zero(buf);
    buf[1] = ID_SET_DEFAULT_DIGITAL_MAPPINGS;
    SetFeatureReport(dev, buf, 2);

    // Reset the default settings
    SDL_zero(buf);
    buf[1] = ID_LOAD_DEFAULT_SETTINGS;
    buf[2] = 0;
    SetFeatureReport(dev, buf, 3);

    // Reset mouse mode for lizard mode
    SDL_zero(buf);
    buf[1] = ID_SET_SETTINGS_VALUES;
    ADD_SETTING(SETTING_RIGHT_TRACKPAD_MODE, TRACKPAD_ABSOLUTE_MOUSE);
    buf[2] = (unsigned char)(nSettings * 3);
    SetFeatureReport(dev, buf, 3 + nSettings * 3);
}

//---------------------------------------------------------------------------
// Scale and clamp values to a range
//---------------------------------------------------------------------------
static float RemapValClamped(float val, float A, float B, float C, float D)
{
    if (A == B) {
        return (val - B) >= 0.0f ? D : C;
    } else {
        float cVal = (val - A) / (B - A);
        cVal = clamp(cVal, 0.0f, 1.0f);

        return C + (D - C) * cVal;
    }
}

//---------------------------------------------------------------------------
// Rotate the pad coordinates
//---------------------------------------------------------------------------
static void RotatePad(int *pX, int *pY, float flAngleInRad)
{
    int origX = *pX, origY = *pY;

    *pX = (int)(SDL_cosf(flAngleInRad) * origX - SDL_sinf(flAngleInRad) * origY);
    *pY = (int)(SDL_sinf(flAngleInRad) * origX + SDL_cosf(flAngleInRad) * origY);
}

//---------------------------------------------------------------------------
// Format the first part of the state packet
//---------------------------------------------------------------------------
static void FormatStatePacketUntilGyro(SteamControllerStateInternal_t *pState, ValveControllerStatePacket_t *pStatePacket)
{
    int nLeftPadX;
    int nLeftPadY;
    int nRightPadX;
    int nRightPadY;
    int nPadOffset;

    // 15 degrees in rad
    const float flRotationAngle = 0.261799f;

    SDL_memset(pState, 0, offsetof(SteamControllerStateInternal_t, sBatteryLevel));

    // pState->eControllerType = m_eControllerType;
    pState->eControllerType = 2; // k_eControllerType_SteamController;
    pState->unPacketNum = pStatePacket->unPacketNum;

    // We have a chunk of trigger data in the packet format here, so zero it out afterwards
    SDL_memcpy(&pState->ulButtons, &pStatePacket->ButtonTriggerData.ulButtons, 8);
    pState->ulButtons &= ~0xFFFF000000LL;

    // The firmware uses this bit to tell us what kind of data is packed into the left two axes
    if (pStatePacket->ButtonTriggerData.ulButtons & STEAM_LEFTPAD_FINGERDOWN_MASK) {
        // Finger-down bit not set; "left pad" is actually trackpad
        pState->sLeftPadX = pState->sPrevLeftPad[0] = pStatePacket->sLeftPadX;
        pState->sLeftPadY = pState->sPrevLeftPad[1] = pStatePacket->sLeftPadY;

        if (pStatePacket->ButtonTriggerData.ulButtons & STEAM_LEFTPAD_AND_JOYSTICK_MASK) {
            // The controller is interleaving both stick and pad data, both are active
            pState->sLeftStickX = pState->sPrevLeftStick[0];
            pState->sLeftStickY = pState->sPrevLeftStick[1];
        } else {
            // The stick is not active
            pState->sPrevLeftStick[0] = 0;
            pState->sPrevLeftStick[1] = 0;
        }
    } else {
        // Finger-down bit not set; "left pad" is actually joystick

        // XXX there's a firmware bug where sometimes padX is 0 and padY is a large number (actually the battery voltage)
        // If that happens skip this packet and report last frames stick
        /*
                if ( m_eControllerType == k_eControllerType_SteamControllerV2 && pStatePacket->sLeftPadY > 900 ) {
                    pState->sLeftStickX = pState->sPrevLeftStick[0];
                    pState->sLeftStickY = pState->sPrevLeftStick[1];
                } else
        */
        {
            pState->sPrevLeftStick[0] = pState->sLeftStickX = pStatePacket->sLeftPadX;
            pState->sPrevLeftStick[1] = pState->sLeftStickY = pStatePacket->sLeftPadY;
        }
        /*
                if (m_eControllerType == k_eControllerType_SteamControllerV2) {
                    UpdateV2JoystickCap(&state);
                }
        */

        if (pStatePacket->ButtonTriggerData.ulButtons & STEAM_LEFTPAD_AND_JOYSTICK_MASK) {
            // The controller is interleaving both stick and pad data, both are active
            pState->sLeftPadX = pState->sPrevLeftPad[0];
            pState->sLeftPadY = pState->sPrevLeftPad[1];
        } else {
            // The trackpad is not active
            pState->sPrevLeftPad[0] = 0;
            pState->sPrevLeftPad[1] = 0;

            // Old controllers send trackpad click for joystick button when trackpad is not active
            if (pState->ulButtons & STEAM_BUTTON_LEFTPAD_CLICKED_MASK) {
                pState->ulButtons &= ~STEAM_BUTTON_LEFTPAD_CLICKED_MASK;
                pState->ulButtons |= STEAM_JOYSTICK_BUTTON_MASK;
            }
        }
    }

    // Fingerdown bit indicates if the packed left axis data was joystick or pad,
    // but if we are interleaving both, the left finger is definitely on the pad.
    if (pStatePacket->ButtonTriggerData.ulButtons & STEAM_LEFTPAD_AND_JOYSTICK_MASK) {
        pState->ulButtons |= STEAM_LEFTPAD_FINGERDOWN_MASK;
    }

    pState->sRightPadX = pStatePacket->sRightPadX;
    pState->sRightPadY = pStatePacket->sRightPadY;

    nLeftPadX = pState->sLeftPadX;
    nLeftPadY = pState->sLeftPadY;
    nRightPadX = pState->sRightPadX;
    nRightPadY = pState->sRightPadY;

    RotatePad(&nLeftPadX, &nLeftPadY, -flRotationAngle);
    RotatePad(&nRightPadX, &nRightPadY, flRotationAngle);

    if (pState->ulButtons & STEAM_LEFTPAD_FINGERDOWN_MASK) {
        nPadOffset = 1000;
    } else {
        nPadOffset = 0;
    }

    pState->sLeftPadX = (short)clamp(nLeftPadX + nPadOffset, SDL_MIN_SINT16, SDL_MAX_SINT16);
    pState->sLeftPadY = (short)clamp(nLeftPadY + nPadOffset, SDL_MIN_SINT16, SDL_MAX_SINT16);

    nPadOffset = 0;
    if (pState->ulButtons & STEAM_RIGHTPAD_FINGERDOWN_MASK) {
        nPadOffset = 1000;
    } else {
        nPadOffset = 0;
    }

    pState->sRightPadX = (short)clamp(nRightPadX + nPadOffset, SDL_MIN_SINT16, SDL_MAX_SINT16);
    pState->sRightPadY = (short)clamp(nRightPadY + nPadOffset, SDL_MIN_SINT16, SDL_MAX_SINT16);

    pState->sTriggerL = (unsigned short)RemapValClamped((float)((pStatePacket->ButtonTriggerData.Triggers.nLeft << 7) | pStatePacket->ButtonTriggerData.Triggers.nLeft), 0, STEAMCONTROLLER_TRIGGER_MAX_ANALOG, 0, SDL_MAX_SINT16);
    pState->sTriggerR = (unsigned short)RemapValClamped((float)((pStatePacket->ButtonTriggerData.Triggers.nRight << 7) | pStatePacket->ButtonTriggerData.Triggers.nRight), 0, STEAMCONTROLLER_TRIGGER_MAX_ANALOG, 0, SDL_MAX_SINT16);
}

//---------------------------------------------------------------------------
// Update Steam Controller state from a BLE data packet, returns true if it parsed data
//---------------------------------------------------------------------------
static bool UpdateBLESteamControllerState(const uint8_t *pData, int nDataSize, SteamControllerStateInternal_t *pState)
{
    int nLeftPadX;
    int nLeftPadY;
    int nRightPadX;
    int nRightPadY;
    int nPadOffset;
    uint32_t ucOptionDataMask;

    // 15 degrees in rad
    const float flRotationAngle = 0.261799f;

    pState->unPacketNum++;
    ucOptionDataMask = (*pData++ & 0xF0);
    ucOptionDataMask |= (uint32_t)(*pData++) << 8;
    if (ucOptionDataMask & k_EBLEButtonChunk1) {
        SDL_memcpy(&pState->ulButtons, pData, 3);
        pData += 3;
    }
    if (ucOptionDataMask & k_EBLEButtonChunk2) {
        // The middle 2 bytes of the button bits over the wire are triggers when over the wire and non-SC buttons in the internal controller state packet
        pState->sTriggerL = (unsigned short)RemapValClamped((float)((pData[0] << 7) | pData[0]), 0, STEAMCONTROLLER_TRIGGER_MAX_ANALOG, 0, SDL_MAX_SINT16);
        pState->sTriggerR = (unsigned short)RemapValClamped((float)((pData[1] << 7) | pData[1]), 0, STEAMCONTROLLER_TRIGGER_MAX_ANALOG, 0, SDL_MAX_SINT16);
        pData += 2;
    }
    if (ucOptionDataMask & k_EBLEButtonChunk3) {
        uint8_t *pButtonByte = (uint8_t *)&pState->ulButtons;
        pButtonByte[5] = *pData++;
        pButtonByte[6] = *pData++;
        pButtonByte[7] = *pData++;
    }
    if (ucOptionDataMask & k_EBLELeftJoystickChunk) {
        // This doesn't handle any of the special headcrab stuff for raw joystick which is OK for now since that FW doesn't support
        // this protocol yet either
        int nLength = sizeof(pState->sLeftStickX) + sizeof(pState->sLeftStickY);
        SDL_memcpy(&pState->sLeftStickX, pData, nLength);
        pData += nLength;
    }
    if (ucOptionDataMask & k_EBLELeftTrackpadChunk) {
        int nLength = sizeof(pState->sLeftPadX) + sizeof(pState->sLeftPadY);
        SDL_memcpy(&pState->sLeftPadX, pData, nLength);
        if (pState->ulButtons & STEAM_LEFTPAD_FINGERDOWN_MASK) {
            nPadOffset = 1000;
        } else {
            nPadOffset = 0;
        }

        nLeftPadX = pState->sLeftPadX;
        nLeftPadY = pState->sLeftPadY;
        RotatePad(&nLeftPadX, &nLeftPadY, -flRotationAngle);
        pState->sLeftPadX = (short)clamp(nLeftPadX + nPadOffset, SDL_MIN_SINT16, SDL_MAX_SINT16);
        pState->sLeftPadY = (short)clamp(nLeftPadY + nPadOffset, SDL_MIN_SINT16, SDL_MAX_SINT16);
        pData += nLength;
    }
    if (ucOptionDataMask & k_EBLERightTrackpadChunk) {
        int nLength = sizeof(pState->sRightPadX) + sizeof(pState->sRightPadY);

        SDL_memcpy(&pState->sRightPadX, pData, nLength);

        if (pState->ulButtons & STEAM_RIGHTPAD_FINGERDOWN_MASK) {
            nPadOffset = 1000;
        } else {
            nPadOffset = 0;
        }

        nRightPadX = pState->sRightPadX;
        nRightPadY = pState->sRightPadY;
        RotatePad(&nRightPadX, &nRightPadY, flRotationAngle);
        pState->sRightPadX = (short)clamp(nRightPadX + nPadOffset, SDL_MIN_SINT16, SDL_MAX_SINT16);
        pState->sRightPadY = (short)clamp(nRightPadY + nPadOffset, SDL_MIN_SINT16, SDL_MAX_SINT16);
        pData += nLength;
    }
    if (ucOptionDataMask & k_EBLEIMUAccelChunk) {
        int nLength = sizeof(pState->sAccelX) + sizeof(pState->sAccelY) + sizeof(pState->sAccelZ);
        SDL_memcpy(&pState->sAccelX, pData, nLength);
        pData += nLength;
    }
    if (ucOptionDataMask & k_EBLEIMUGyroChunk) {
        int nLength = sizeof(pState->sAccelX) + sizeof(pState->sAccelY) + sizeof(pState->sAccelZ);
        SDL_memcpy(&pState->sGyroX, pData, nLength);
        pData += nLength;
    }
    if (ucOptionDataMask & k_EBLEIMUQuatChunk) {
        int nLength = sizeof(pState->sGyroQuatW) + sizeof(pState->sGyroQuatX) + sizeof(pState->sGyroQuatY) + sizeof(pState->sGyroQuatZ);
        SDL_memcpy(&pState->sGyroQuatW, pData, nLength);
        pData += nLength;
    }
    return true;
}

//---------------------------------------------------------------------------
// Update Steam Controller state from a data packet, returns true if it parsed data
//---------------------------------------------------------------------------
static bool UpdateSteamControllerState(const uint8_t *pData, int nDataSize, SteamControllerStateInternal_t *pState)
{
    ValveInReport_t *pInReport = (ValveInReport_t *)pData;

    if (pInReport->header.unReportVersion != k_ValveInReportMsgVersion) {
        if ((pData[0] & 0x0F) == k_EBLEReportState) {
            return UpdateBLESteamControllerState(pData, nDataSize, pState);
        }
        return false;
    }

    if ((pInReport->header.ucType != ID_CONTROLLER_STATE) &&
        (pInReport->header.ucType != ID_CONTROLLER_BLE_STATE)) {
        return false;
    }

    if (pInReport->header.ucType == ID_CONTROLLER_STATE) {
        ValveControllerStatePacket_t *pStatePacket = &pInReport->payload.controllerState;

        // No new data to process; indicate that we received a state packet, but otherwise do nothing.
        if (pState->unPacketNum == pStatePacket->unPacketNum) {
            return true;
        }

        FormatStatePacketUntilGyro(pState, pStatePacket);

        pState->sAccelX = pStatePacket->sAccelX;
        pState->sAccelY = pStatePacket->sAccelY;
        pState->sAccelZ = pStatePacket->sAccelZ;

        pState->sGyroQuatW = pStatePacket->sGyroQuatW;
        pState->sGyroQuatX = pStatePacket->sGyroQuatX;
        pState->sGyroQuatY = pStatePacket->sGyroQuatY;
        pState->sGyroQuatZ = pStatePacket->sGyroQuatZ;

        pState->sGyroX = pStatePacket->sGyroX;
        pState->sGyroY = pStatePacket->sGyroY;
        pState->sGyroZ = pStatePacket->sGyroZ;

    } else if (pInReport->header.ucType == ID_CONTROLLER_BLE_STATE) {
        ValveControllerBLEStatePacket_t *pBLEStatePacket = &pInReport->payload.controllerBLEState;
        ValveControllerStatePacket_t *pStatePacket = &pInReport->payload.controllerState;

        // No new data to process; indicate that we received a state packet, but otherwise do nothing.
        if (pState->unPacketNum == pStatePacket->unPacketNum) {
            return true;
        }

        FormatStatePacketUntilGyro(pState, pStatePacket);

        switch (pBLEStatePacket->ucGyroDataType) {
        case 1:
            pState->sGyroQuatW = ((float)pBLEStatePacket->sGyro[0]);
            pState->sGyroQuatX = ((float)pBLEStatePacket->sGyro[1]);
            pState->sGyroQuatY = ((float)pBLEStatePacket->sGyro[2]);
            pState->sGyroQuatZ = ((float)pBLEStatePacket->sGyro[3]);
            break;

        case 2:
            pState->sAccelX = pBLEStatePacket->sGyro[0];
            pState->sAccelY = pBLEStatePacket->sGyro[1];
            pState->sAccelZ = pBLEStatePacket->sGyro[2];
            break;

        case 3:
            pState->sGyroX = pBLEStatePacket->sGyro[0];
            pState->sGyroY = pBLEStatePacket->sGyro[1];
            pState->sGyroZ = pBLEStatePacket->sGyro[2];
            break;

        default:
            break;
        }
    }

    return true;
}

/*****************************************************************************************************/

typedef struct
{
    SDL_HIDAPI_Device *device;
    bool connected;
    bool report_sensors;
    uint32_t update_rate_in_us;
    Uint64 sensor_timestamp;
    Uint64 pairing_time;
    Uint8 dpad_hat; // hat 0 as last sent, which the D-pad's hysteresis follows

    bool left_touch_down;
    float left_touch_x;
    float left_touch_y;
    bool right_touch_down;
    float right_touch_x;
    float right_touch_y;

    SteamControllerPacketAssembler m_assembler;
    SteamControllerStateInternal_t m_state;
    SteamControllerStateInternal_t m_last_state;
} SDL_DriverSteam_Context;

static bool IsDongle(Uint16 product_id)
{
    return (product_id == USB_PRODUCT_VALVE_STEAM_CONTROLLER_DONGLE);
}

static void HIDAPI_DriverSteam_RegisterHints(SDL_HintCallback callback, void *userdata)
{
    SDL_AddHintCallback(SDL_HINT_JOYSTICK_HIDAPI_STEAM, callback, userdata);
}

static void HIDAPI_DriverSteam_UnregisterHints(SDL_HintCallback callback, void *userdata)
{
    SDL_RemoveHintCallback(SDL_HINT_JOYSTICK_HIDAPI_STEAM, callback, userdata);
}

static bool HIDAPI_DriverSteam_IsEnabled(void)
{
    return SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI_STEAM, SDL_HINT_JOYSTICK_HIDAPI_STEAM_DEFAULT);
}

static bool HIDAPI_DriverSteam_IsSupportedDevice(SDL_HIDAPI_Device *device, const char *name, SDL_GamepadType type, Uint16 vendor_id, Uint16 product_id, Uint16 version, int interface_number, int interface_class, int interface_subclass, int interface_protocol)
{
    if (!SDL_IsJoystickSteamController(vendor_id, product_id)) {
        return false;
    }

    if (!device) {
        // Might be supported by this driver, enumerate and find out
        return true;
    }

    if (device->is_bluetooth) {
        return true;
    }

    if (IsDongle(product_id)) {
        if (interface_number >= 1 && interface_number <= 4) {
            // This is one of the wireless controller interfaces
            return true;
        }
    } else {
        if (interface_number == 2) {
            // This is the controller interface (not mouse or keyboard)
            return true;
        }
    }
    return false;
}

static void HIDAPI_DriverSteam_SetPairingState(SDL_DriverSteam_Context *ctx, bool enabled)
{
    // Only have one dongle in pairing mode at a time
    static SDL_DriverSteam_Context *s_PairingContext = NULL;

    if (enabled && s_PairingContext != NULL) {
        return;
    }

    if (!enabled && s_PairingContext != ctx) {
        return;
    }

    if (ctx->connected) {
        return;
    }

    SetPairingState(ctx->device, enabled);

    if (enabled) {
        ctx->pairing_time = SDL_GetTicks();
        s_PairingContext = ctx;
    } else {
        ctx->pairing_time = 0;
        s_PairingContext = NULL;
    }
}

static void HIDAPI_DriverSteam_RenewPairingState(SDL_DriverSteam_Context *ctx)
{
    Uint64 now = SDL_GetTicks();

    if (now >= ctx->pairing_time + PAIRING_STATE_DURATION_SECONDS * 1000) {
        SetPairingState(ctx->device, true);
        ctx->pairing_time = now;
    }
}

static void HIDAPI_DriverSteam_CommitPairing(SDL_DriverSteam_Context *ctx)
{
    CommitPairing(ctx->device);
}

static void SDLCALL SDL_PairingEnabledHintChanged(void *userdata, const char *name, const char *oldValue, const char *hint)
{
    SDL_DriverSteam_Context *ctx = (SDL_DriverSteam_Context *)userdata;
    bool enabled = SDL_GetStringBoolean(hint, false);

    HIDAPI_DriverSteam_SetPairingState(ctx, enabled);
}

static bool HIDAPI_DriverSteam_InitDevice(SDL_HIDAPI_Device *device)
{
    SDL_DriverSteam_Context *ctx;

    /* InitDevice runs under the joystick lock, so first-call creation is not
       racy. Deliberately never destroyed; see the declaration comment. */
    if (!s_SegmentedWriteLock) {
        s_SegmentedWriteLock = SDL_CreateMutex();
    }

    ctx = (SDL_DriverSteam_Context *)SDL_calloc(1, sizeof(*ctx));
    if (!ctx) {
        return false;
    }
    ctx->device = device;
    device->context = ctx;

#ifdef SDL_PLATFORM_WIN32
    if (device->serial) {
        // We get a garbage serial number on Windows
        SDL_free(device->serial);
        device->serial = NULL;
    }
#endif // SDL_PLATFORM_WIN32

    HIDAPI_SetDeviceName(device, "Steam Controller");

    // If this is a wireless dongle, request a wireless state update
    if (IsDongle(device->product_id)) {
        unsigned char buf[65];
        int res;

        SDL_zero(buf);
        buf[0] = 0;
        buf[1] = ID_DONGLE_GET_WIRELESS_STATE;
        res = SetFeatureReport(device, buf, 2);
        if (res < 0) {
            return SDL_SetError("Failed to send ID_DONGLE_GET_WIRELESS_STATE request");
        }

        for (int attempt = 0; attempt < 5; ++attempt) {
            uint8_t data[128];

            res = ReadSteamController(device->dev, data, sizeof(data));
            if (res == 0) {
                SDL_Delay(1);
                continue;
            }
            if (res < 0) {
                break;
            }

#ifdef DEBUG_STEAM_PROTOCOL
            HIDAPI_DumpPacket("Initial dongle packet: size = %d", data, res);
#endif

            if (D0G_IS_WIRELESS_CONNECT(data, res)) {
                ctx->connected = true;
                break;
            } else if (D0G_IS_WIRELESS_DISCONNECT(data, res)) {
                ctx->connected = false;
                break;
            }
        }

        SDL_AddHintCallback(SDL_HINT_JOYSTICK_HIDAPI_STEAM_PAIRING_ENABLED,
                            SDL_PairingEnabledHintChanged, ctx);
    } else {
        // Wired and BLE controllers are always connected if HIDAPI can see them
        ctx->connected = true;
    }

    if (ctx->connected) {
        return HIDAPI_JoystickConnected(device, NULL);
    } else {
        // We will enumerate any attached controllers in UpdateDevice()
        return true;
    }
}

static bool SetHomeLED(SDL_HIDAPI_Device *device, Uint8 value)
{
    unsigned char buf[65];
    int nSettings = 0;

    SDL_zero(buf);
    buf[1] = ID_SET_SETTINGS_VALUES;
    ADD_SETTING(SETTING_LED_USER_BRIGHTNESS, value);
    buf[2] = (unsigned char)(nSettings * 3);
    if (SetFeatureReport(device, buf, 3 + nSettings * 3) < 0) {
        return SDL_SetError("Couldn't write feature report");
    }
    return true;
}

static void SDLCALL SDL_HomeLEDHintChanged(void *userdata, const char *name, const char *oldValue, const char *hint)
{
    SDL_DriverSteam_Context *ctx = (SDL_DriverSteam_Context *)userdata;

    if (hint && *hint) {
        int value;

        if (SDL_strchr(hint, '.') != NULL) {
            value = (int)(100.0f * SDL_atof(hint));
            if (value > 255) {
                value = 255;
            }
        } else if (SDL_GetStringBoolean(hint, true)) {
            value = 100;
        } else {
            value = 0;
        }
        SetHomeLED(ctx->device, (Uint8)value);
    }
}

static bool HIDAPI_DriverSteam_OpenJoystick(SDL_HIDAPI_Device *device, SDL_Joystick *joystick)
{
    SDL_DriverSteam_Context *ctx = (SDL_DriverSteam_Context *)device->context;
    float update_rate_in_hz = 0.0f;

    SDL_AssertJoysticksLocked();

    if (device->is_bluetooth) {
        /* A haptic effect queued before a previous close can still be in
           flight on the rumble thread (CloseJoystick's pending wait is
           best-effort), and the segmented-write mutex only serializes whole
           writes: an effect landing between one of ResetSteamController's
           command writes and its response read could clobber the response
           and fail the open. Drain pending sends first. The common case is
           a single atomic read of zero; no lock cycle, since the rumble
           thread never takes the joystick lock. */
        for (int attempt = 0; attempt < 10 && SDL_GetAtomicInt(&device->rumble_pending) > 0; ++attempt) {
            SDL_Delay(10);
        }
    }

    ctx->report_sensors = false;
    ctx->dpad_hat = SDL_HAT_CENTERED;
    SDL_zero(ctx->m_assembler);
    SDL_zero(ctx->m_state);
    SDL_zero(ctx->m_last_state);

    if (!ResetSteamController(device, false, &ctx->update_rate_in_us)) {
        SDL_SetError("Couldn't reset controller");
        return false;
    }
    if (ctx->update_rate_in_us > 0) {
        update_rate_in_hz = 1000000.0f / ctx->update_rate_in_us;
    }

    InitializeSteamControllerPacketAssembler(&ctx->m_assembler, device->is_bluetooth);

    // Initialize the joystick capabilities
    joystick->nbuttons = SDL_GAMEPAD_NUM_STEAM_BUTTONS;
    joystick->naxes = SDL_GAMEPAD_AXIS_COUNT;
    joystick->nhats = 1;

    if (IsDongle(device->product_id)) {
        joystick->connection_state = SDL_JOYSTICK_CONNECTION_WIRELESS;
    }

    SDL_PrivateJoystickAddSensor(joystick, SDL_SENSOR_GYRO, update_rate_in_hz);
    SDL_PrivateJoystickAddSensor(joystick, SDL_SENSOR_ACCEL, update_rate_in_hz);

    SDL_PrivateJoystickAddTouchpad(joystick, 1);
    SDL_PrivateJoystickAddTouchpad(joystick, 1);

    SDL_AddHintCallback(SDL_HINT_JOYSTICK_HIDAPI_STEAM_HOME_LED,
                        SDL_HomeLEDHintChanged, ctx);

    return true;
}

/* The 2015 Steam Controller has no rumble motors. Rumble renders as sustained
   ID_TRIGGER_HAPTIC_PULSE (0x8F) trains on the two touchpad haptic actuators,
   the same emulation Steam Input uses (hifihedgehog/SDL#23, PadForge#261).
   Wire format per MsgFireHapticPulse (steam/controller_structs.h): report
   id 0, then {0x8f, 0x0a, which_pad, on_us16, off_us16, count16, dBgain16,
   priority} little-endian, with 0x01 = left pad, 0x00 = right, and 0x7FFF
   the sustain-until-replaced count SteamControllerSinger and
   SteamHapticsSinger use (main.cpp). This driver sent only the first seven
   payload bytes, with length 0x07, as sc-controller (sc_dongle.py) does,
   so the gain bytes went out as zeros (hifihedgehog/SDL#64). The
   low-frequency motor image renders on the LEFT pad and high on the RIGHT,
   matching SDL's combined Joy-Con convention.
   Intensity maps to duty cycle against a fixed per-side carrier, capped at
   50%. The carriers are bench-tunable constants; the structure is not. */
#define STEAM_RUMBLE_LEFT_PERIOD_US  15000 // ~67 Hz carrier, low-frequency image
#define STEAM_RUMBLE_RIGHT_PERIOD_US 7500  // ~133 Hz carrier, high-frequency image
#define STEAM_RUMBLE_SUSTAIN_COUNT   0x7FFF
/* The pulse gain in decibels. Linux hid-steam documents the 0x8F gain as
   "measured in decibels, ranging from -24 to +6" (drivers/hid/hid-steam.c,
   steam_haptic_pulse), so this is its top. hid-steam sends it as one byte
   after the count, with length 0x08, and Valve's struct as a short with a
   priority byte after it. 06 00 00 reads +6 dB at normal priority either
   way (hifihedgehog/SDL#64). */
#define STEAM_RUMBLE_GAIN_DB         6
#define STEAM_RUMBLE_BLOB_SIZE       13 // report id + {0x8f, 0x0a, pad, on16, off16, count16, dBgain16, priority}

static void BuildHapticPulseCommand(Uint8 *blob, Uint8 which_pad, Uint32 on_us, Uint32 period_us)
{
    // Zero intensity sends the stop form: zero durations, zero count.
    Uint32 off_us = (on_us > 0) ? (period_us - on_us) : 0;
    Uint16 count = (on_us > 0) ? STEAM_RUMBLE_SUSTAIN_COUNT : 0;
    // The gain is a signed short, sent as its two's-complement bytes
    Uint16 gain = (Uint16)(Sint16)STEAM_RUMBLE_GAIN_DB;

    blob[0] = 0; // report number
    blob[1] = ID_TRIGGER_HAPTIC_PULSE;
    blob[2] = 0x0A; // payload length: which_pad + pulse_duration + pulse_interval + pulse_count + dBgain + priority
    blob[3] = which_pad;
    blob[4] = (Uint8)(on_us & 0xFF);
    blob[5] = (Uint8)((on_us >> 8) & 0xFF);
    blob[6] = (Uint8)(off_us & 0xFF);
    blob[7] = (Uint8)((off_us >> 8) & 0xFF);
    blob[8] = (Uint8)(count & 0xFF);
    blob[9] = (Uint8)((count >> 8) & 0xFF);
    blob[10] = (Uint8)(gain & 0xFF);
    blob[11] = (Uint8)((gain >> 8) & 0xFF);
    blob[12] = HAPTIC_PULSE_NORMAL;
}

/* Rumble-thread write func for a queued pair of haptic pulse commands over
   Bluetooth: two consecutive STEAM_RUMBLE_BLOB_SIZE feature blobs, one per
   pad, each a one-segment BLE write. The pair travels as ONE request because
   two queued requests would replace-coalesce and drop the first pad's
   update. Short lengths are the driver's norm for BLE commands (every
   open-time SetFeatureReport sends them), so each pad costs one segment
   here rather than the four a full 65-byte blob would. Like every rumble
   write func, this must not touch dev->context. */
static int SteamWriteRumblePair(SDL_HIDAPI_Device *dev, const Uint8 *data, int size)
{
    int half = size / 2;
    int nRetLeft = SteamWriteSegmentedFeatureReport(dev, data, half);
    int nRetRight = SteamWriteSegmentedFeatureReport(dev, data + half, half);
    return (nRetLeft < 0) ? nRetLeft : nRetRight;
}

static bool HIDAPI_DriverSteam_RumbleJoystick(SDL_HIDAPI_Device *device, SDL_Joystick *joystick, Uint16 low_frequency_rumble, Uint16 high_frequency_rumble)
{
    Uint8 blobs[2 * STEAM_RUMBLE_BLOB_SIZE];
    Uint32 on_left, on_right;

    /* No driver-level change-gate, deliberately. The joystick core already
       drops app calls with unchanged values (SDL_RumbleJoystick only updates
       the expiration), so every call that reaches this function is either a
       genuine value change or the core's 2-second keep-alive resend, and the
       keep-alive must reach the hardware: the 0x7FFF sustain runs out after
       4-8 minutes of constant rumble, and over Bluetooth the resend is also
       what recovers a dropped queued write. */
    on_left = ((Uint32)low_frequency_rumble * (STEAM_RUMBLE_LEFT_PERIOD_US / 2)) / SDL_MAX_UINT16;
    on_right = ((Uint32)high_frequency_rumble * (STEAM_RUMBLE_RIGHT_PERIOD_US / 2)) / SDL_MAX_UINT16;

    BuildHapticPulseCommand(&blobs[0], 1, on_left, STEAM_RUMBLE_LEFT_PERIOD_US);
    BuildHapticPulseCommand(&blobs[STEAM_RUMBLE_BLOB_SIZE], 0, on_right, STEAM_RUMBLE_RIGHT_PERIOD_US);

    if (device->is_bluetooth) {
        /* Queue through the rumble thread so the segmented writes never run
           under the joystick lock (the hifihedgehog/SDL#22 stall class). A
           newer pair replace-coalesces over a pending one. Effects never
           collide with this slot: their request size and write func both
           differ, so the two kinds queue independently. */
        if (SDL_HIDAPI_SendRumbleWithWriteFunc(device, blobs, sizeof(blobs), SteamWriteRumblePair) != sizeof(blobs)) {
            return false;
        }
    } else {
        // Wired and dongle: single fast control transfers, one per pad
        unsigned char buf[65];

        SDL_zero(buf);
        SDL_memcpy(buf, &blobs[0], STEAM_RUMBLE_BLOB_SIZE);
        if (SetFeatureReport(device, buf, STEAM_RUMBLE_BLOB_SIZE) < 0) {
            return SDL_SetError("Couldn't send haptic pulse command");
        }

        SDL_zero(buf);
        SDL_memcpy(buf, &blobs[STEAM_RUMBLE_BLOB_SIZE], STEAM_RUMBLE_BLOB_SIZE);
        if (SetFeatureReport(device, buf, STEAM_RUMBLE_BLOB_SIZE) < 0) {
            return SDL_SetError("Couldn't send haptic pulse command");
        }
    }
    return true;
}

static Uint32 HIDAPI_DriverSteam_GetJoystickCapabilities(SDL_HIDAPI_Device *device, SDL_Joystick *joystick)
{
    // Rumble renders on the touchpad haptic actuators, see RumbleJoystick
    return SDL_JOYSTICK_CAP_RUMBLE;
}

static bool HIDAPI_DriverSteam_SetJoystickLED(SDL_HIDAPI_Device *device, SDL_Joystick *joystick, Uint8 red, Uint8 green, Uint8 blue)
{
    // You should use the full Steam Input API for LED support
    return SDL_Unsupported();
}

static bool HIDAPI_DriverSteam_SendJoystickEffect(SDL_HIDAPI_Device *device, SDL_Joystick *joystick, const void *data, int size)
{
    if (size == 65) {
        if (device->is_bluetooth) {
            /* Over BLE this is four segmented synchronous feature writes,
               each costing at least one connection interval, and this call
               runs under the global joystick lock, so doing them here stalls
               input polling 30-60 ms per effect (hifihedgehog/SDL#22,
               PadForge#260: haptic pulses teleporting a touchpad-driven
               cursor). Queue the blob as one request instead; the rumble
               thread runs the segmented write with no joystick lock held.
               The simple API replace-coalesces, so a flood of pulses
               collapses to the newest rather than building a stale backlog.
               The queued send reports success once enqueued. A failed write
               on the rumble thread is dropped, which is inherent to the
               async hand-off and acceptable for haptic pulses. */
            if (SDL_HIDAPI_SendRumbleWithWriteFunc(device, (const Uint8 *)data, size, SteamWriteSegmentedFeatureReport) != size) {
                return false;
            }
            return true;
        }
        if (SetFeatureReport(device, data, size) < 0) {
            return SDL_SetError("Couldn't write feature report");
        }
        return true;
    }
    return SDL_Unsupported();
}

static bool HIDAPI_DriverSteam_SetSensorsEnabled(SDL_HIDAPI_Device *device, SDL_Joystick *joystick, bool enabled)
{
    SDL_DriverSteam_Context *ctx = (SDL_DriverSteam_Context *)device->context;
    unsigned char buf[65];
    int nSettings = 0;

    SDL_zero(buf);
    buf[1] = ID_SET_SETTINGS_VALUES;
    if (enabled) {
        ADD_SETTING(SETTING_IMU_MODE, SETTING_GYRO_MODE_SEND_RAW_ACCEL | SETTING_GYRO_MODE_SEND_RAW_GYRO);
    } else {
        ADD_SETTING(SETTING_IMU_MODE, SETTING_GYRO_MODE_OFF);
    }
    buf[2] = (unsigned char)(nSettings * 3);
    if (SetFeatureReport(device, buf, 3 + nSettings * 3) < 0) {
        return SDL_SetError("Couldn't write feature report");
    }

    ctx->report_sensors = enabled;

    return true;
}

static bool ControllerConnected(SDL_HIDAPI_Device *device, SDL_Joystick **joystick)
{
    SDL_DriverSteam_Context *ctx = (SDL_DriverSteam_Context *)device->context;

    if (!HIDAPI_JoystickConnected(device, NULL)) {
        return false;
    }

    // We'll automatically accept this controller if we're in pairing mode
    HIDAPI_DriverSteam_CommitPairing(ctx);

    *joystick = SDL_GetJoystickFromID(device->joysticks[0]);
    ctx->connected = true;
    return true;
}

static float FilterTouch(float newValue, float oldValue)
{
    const float jitter = 256.0f / (1 << 16);
    if (newValue > (oldValue - jitter * 0.5f) && newValue < (oldValue + jitter * 0.5f)) {
        return oldValue;
    }
    if (newValue > (oldValue - jitter) && newValue < (oldValue + jitter)) {
        return oldValue * 0.75f + newValue * 0.25f;
    }
    if (newValue > (oldValue - jitter * 2.0f) && newValue < (oldValue + jitter * 2.0f)) {
        return (oldValue + newValue) * 0.5f;
    }
    return newValue;
}

static void ControllerDisconnected(SDL_HIDAPI_Device *device, SDL_Joystick **joystick)
{
    SDL_DriverSteam_Context *ctx = (SDL_DriverSteam_Context *)device->context;

    if (device->joysticks) {
        HIDAPI_JoystickDisconnected(device, device->joysticks[0]);
    }
    ctx->connected = false;
    *joystick = NULL;
}

/* While a trackpad is touched, the driver adds 1000 to both of its stored
   axes, after the rotation and with the same sign on both mirrored pads
   (FormatStatePacketUntilGyro, UpdateBLESteamControllerState). No source
   says why. That placement fits a touch marker rather than a center
   correction, so the D-pad treats it as one and takes it back off. */
#define STEAM_LEFTPAD_TOUCH_OFFSET 1000
/* How far a diagonal's comparison must fail before its added direction turns
   off: hid-steam's noise allowance for these axes (STEAM_PAD_FUZZ) */
#define STEAM_DPAD_HYSTERESIS 256

/* Whether value is past edge: strictly, or, for a direction the last hat
   held, until it falls more than STEAM_DPAD_HYSTERESIS short of the edge */
static bool PastDPadEdge(int value, int edge, bool held)
{
    return held ? (value >= edge - STEAM_DPAD_HYSTERESIS) : (value > edge);
}

/* Hat 0, the left trackpad's D-pad. The firmware sets one direction bit while
   the trackpad is clicked, so on its own the pad gives four directions
   (hifihedgehog/SDL#66). The neighboring direction is added when the thumb
   sits in that diagonal's band, by the strict comparisons against half the
   other axis's magnitude that the 2018 Linux v8 patch made
   (steam_do_input_event, x2 = abs(x / 2) and y2 = abs(y / 2)). x and y are
   the stored position less the touch offset, so the bands center on the pad,
   with x to the right and y up. The patch negated y on read, so its signs
   are not copied. A direction last_hat held, the hat returned for the
   previous state, stays added until its comparison fails by more than
   STEAM_DPAD_HYSTERESIS, so neither a thumb resting on an edge nor the
   firmware flipping between a band's two directions toggles it. The
   firmware's click and dead zone still decide whether there is a direction,
   and the position counts only while the left trackpad reports a finger, as
   the patch required. Without one, a wired or receiver pad's stored position
   is zero and a Bluetooth pad's is the last touch's. Two firmware bits pass
   through as sent. */
static Uint8 GetDPadHat(const SteamControllerStateInternal_t *pState, Uint8 last_hat)
{
    const Uint8 vertical = SDL_HAT_UP | SDL_HAT_DOWN;
    const Uint8 horizontal = SDL_HAT_LEFT | SDL_HAT_RIGHT;
    const int x = pState->sLeftPadX - STEAM_LEFTPAD_TOUCH_OFFSET;
    const int y = pState->sLeftPadY - STEAM_LEFTPAD_TOUCH_OFFSET;
    Uint8 hat = SDL_HAT_CENTERED;

    if (pState->ulButtons & STEAM_DPAD_UP_MASK) {
        hat |= SDL_HAT_UP;
    }
    if (pState->ulButtons & STEAM_DPAD_DOWN_MASK) {
        hat |= SDL_HAT_DOWN;
    }
    if (pState->ulButtons & STEAM_DPAD_LEFT_MASK) {
        hat |= SDL_HAT_LEFT;
    }
    if (pState->ulButtons & STEAM_DPAD_RIGHT_MASK) {
        hat |= SDL_HAT_RIGHT;
    }

    if (!(pState->ulButtons & STEAM_LEFTPAD_FINGERDOWN_MASK)) {
        return hat;
    }
    if ((hat & vertical) && !(hat & horizontal)) {
        const int y2 = SDL_abs(y / 2);

        if (PastDPadEdge(x, y2, (last_hat & SDL_HAT_RIGHT) != 0)) {
            hat |= SDL_HAT_RIGHT;
        } else if (PastDPadEdge(-x, y2, (last_hat & SDL_HAT_LEFT) != 0)) {
            hat |= SDL_HAT_LEFT;
        }
    } else if ((hat & horizontal) && !(hat & vertical)) {
        const int x2 = SDL_abs(x / 2);

        if (PastDPadEdge(y, x2, (last_hat & SDL_HAT_UP) != 0)) {
            hat |= SDL_HAT_UP;
        } else if (PastDPadEdge(-y, x2, (last_hat & SDL_HAT_DOWN) != 0)) {
            hat |= SDL_HAT_DOWN;
        }
    }
    return hat;
}

static bool HIDAPI_DriverSteam_UpdateDevice(SDL_HIDAPI_Device *device)
{
    SDL_DriverSteam_Context *ctx = (SDL_DriverSteam_Context *)device->context;
    SDL_Joystick *joystick = NULL;

    if (device->num_joysticks > 0) {
        joystick = SDL_GetJoystickFromID(device->joysticks[0]);
    }

    if (ctx->pairing_time) {
        HIDAPI_DriverSteam_RenewPairingState(ctx);
    }

    for (;;) {
        uint8_t data[128];
        int r, nPacketLength;
        const Uint8 *pPacket;

        r = ReadSteamController(device->dev, data, sizeof(data));
        if (r == 0) {
            break;
        }
        if (r < 0) {
            // Failed to read from controller
            ControllerDisconnected(device, &joystick);
            return false;
        }

#ifdef DEBUG_STEAM_PROTOCOL
        HIDAPI_DumpPacket("Steam Controller packet: size = %d", data, r);
#endif

        nPacketLength = WriteSegmentToSteamControllerPacketAssembler(&ctx->m_assembler, data, r);
        pPacket = ctx->m_assembler.uBuffer;

        if (nPacketLength > 0 && UpdateSteamControllerState(pPacket, nPacketLength, &ctx->m_state)) {
            Uint64 timestamp = SDL_GetTicksNS();

            if (!ctx->connected) {
                // Maybe we missed a wireless status packet?
                ControllerConnected(device, &joystick);
            }

            if (!joystick) {
                continue;
            }

            if (ctx->m_state.ulButtons != ctx->m_last_state.ulButtons) {
                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_SOUTH,
                                          ((ctx->m_state.ulButtons & STEAM_BUTTON_SOUTH_MASK) != 0));

                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_EAST,
                                          ((ctx->m_state.ulButtons & STEAM_BUTTON_EAST_MASK) != 0));

                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_WEST,
                                          ((ctx->m_state.ulButtons & STEAM_BUTTON_WEST_MASK) != 0));

                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_NORTH,
                                          ((ctx->m_state.ulButtons & STEAM_BUTTON_NORTH_MASK) != 0));

                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
                                          ((ctx->m_state.ulButtons & STEAM_LEFT_BUMPER_MASK) != 0));

                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
                                          ((ctx->m_state.ulButtons & STEAM_RIGHT_BUMPER_MASK) != 0));

                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_BACK,
                                          ((ctx->m_state.ulButtons & STEAM_BUTTON_MENU_MASK) != 0));

                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_START,
                                          ((ctx->m_state.ulButtons & STEAM_BUTTON_ESCAPE_MASK) != 0));

                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_GUIDE,
                                          ((ctx->m_state.ulButtons & STEAM_BUTTON_STEAM_MASK) != 0));

                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_LEFT_STICK,
                                          ((ctx->m_state.ulButtons & STEAM_JOYSTICK_BUTTON_MASK) != 0));
                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_STEAM_LEFT_PADDLE,
                                          ((ctx->m_state.ulButtons & STEAM_BUTTON_BACK_LEFT_MASK) != 0));
                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_STEAM_RIGHT_PADDLE,
                                          ((ctx->m_state.ulButtons & STEAM_BUTTON_BACK_RIGHT_MASK) != 0));

                SDL_SendJoystickButton(timestamp, joystick, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
                                          ((ctx->m_state.ulButtons & STEAM_BUTTON_RIGHTPAD_CLICKED_MASK) != 0));
            }

            /* The thumb can slide into or out of a diagonal band while the
               buttons stay the same, so hat 0 goes out with every state.
               SDL_SendJoystickHat drops a value it already holds. */
            ctx->dpad_hat = GetDPadHat(&ctx->m_state, ctx->dpad_hat);
            SDL_SendJoystickHat(timestamp, joystick, 0, ctx->dpad_hat);

            SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, (int)ctx->m_state.sTriggerL * 2 - 32768);
            SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, (int)ctx->m_state.sTriggerR * 2 - 32768);

            SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFTX, ctx->m_state.sLeftStickX);
            SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_LEFTY, ~ctx->m_state.sLeftStickY);
            SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHTX, ctx->m_state.sRightPadX);
            SDL_SendJoystickAxis(timestamp, joystick, SDL_GAMEPAD_AXIS_RIGHTY, ~ctx->m_state.sRightPadY);

            // Note that the left pad is normally mapped to D-Pad, so you should ignore that input if you use the touchpad instead.
            {
                const bool down = (ctx->m_state.ulButtons & STEAM_LEFTPAD_FINGERDOWN_MASK) ? true : false;
                if (down || ctx->left_touch_down) {
                    const bool clicked = (ctx->m_state.ulButtons & STEAM_BUTTON_LEFTPAD_CLICKED_MASK) ? true : false;
                    const float leftX = (float)ctx->m_state.sLeftPadX / (1 << 16) + 0.5f;
                    const float leftY = -(float)ctx->m_state.sLeftPadY / (1 << 16) + 0.5f;
                    float pressure = down ? 0.5f : 0.0f;
                    if (clicked) {
                        pressure += 0.5f;
                    }
                    if (down) {
                        ctx->left_touch_x = FilterTouch(leftX, ctx->left_touch_x);
                        ctx->left_touch_y = FilterTouch(leftY, ctx->left_touch_y);
                    }
                    SDL_SendJoystickTouchpad(timestamp, joystick, 0, 0, down, ctx->left_touch_x, ctx->left_touch_y, pressure);
                    ctx->left_touch_down = down;
                }
            }

            // Note that the right pad is normally mapped to right thumbstick, so you should ignore that input if you use the touchpad instead.
            {
                const bool down = (ctx->m_state.ulButtons & STEAM_RIGHTPAD_FINGERDOWN_MASK) ? true : false;
                if (down || ctx->right_touch_down) {
                    const bool clicked = (ctx->m_state.ulButtons & STEAM_BUTTON_RIGHTPAD_CLICKED_MASK) ? true : false;
                    const float rightX = (float)ctx->m_state.sRightPadX / (1 << 16) + 0.5f;
                    const float rightY = -(float)ctx->m_state.sRightPadY / (1 << 16) + 0.5f;
                    float pressure = down ? 0.5f : 0.0f;
                    if (clicked) {
                        pressure += 0.5f;
                    }
                    if (down) {
                        ctx->right_touch_x = FilterTouch(rightX, ctx->right_touch_x);
                        ctx->right_touch_y = FilterTouch(rightY, ctx->right_touch_y);
                    }
                    SDL_SendJoystickTouchpad(timestamp, joystick, 1, 0, down, ctx->right_touch_x, ctx->right_touch_y, pressure);
                    ctx->right_touch_down = down;
                }
            }

            if (ctx->report_sensors) {
                float values[3];

                ctx->sensor_timestamp += SDL_US_TO_NS(ctx->update_rate_in_us);

                values[0] = (ctx->m_state.sGyroX / 32768.0f) * (2000.0f * (SDL_PI_F / 180.0f));
                values[1] = (ctx->m_state.sGyroZ / 32768.0f) * (2000.0f * (SDL_PI_F / 180.0f));
                values[2] = (ctx->m_state.sGyroY / 32768.0f) * (2000.0f * (SDL_PI_F / 180.0f));
                SDL_SendJoystickSensor(timestamp, joystick, SDL_SENSOR_GYRO, ctx->sensor_timestamp, values, 3);

                values[0] = (ctx->m_state.sAccelX / 32768.0f) * 2.0f * SDL_STANDARD_GRAVITY;
                values[1] = (ctx->m_state.sAccelZ / 32768.0f) * 2.0f * SDL_STANDARD_GRAVITY;
                values[2] = (-ctx->m_state.sAccelY / 32768.0f) * 2.0f * SDL_STANDARD_GRAVITY;
                SDL_SendJoystickSensor(timestamp, joystick, SDL_SENSOR_ACCEL, ctx->sensor_timestamp, values, 3);
            }

            ctx->m_last_state = ctx->m_state;
        } else if (!ctx->connected && D0G_IS_WIRELESS_CONNECT(pPacket, nPacketLength)) {
            ControllerConnected(device, &joystick);
        } else if (ctx->connected && D0G_IS_WIRELESS_DISCONNECT(pPacket, nPacketLength)) {
            ControllerDisconnected(device, &joystick);
        }
    }
    return true;
}

static void HIDAPI_DriverSteam_CloseJoystick(SDL_HIDAPI_Device *device, SDL_Joystick *joystick)
{
    SDL_DriverSteam_Context *ctx = (SDL_DriverSteam_Context *)device->context;

    SDL_RemoveHintCallback(SDL_HINT_JOYSTICK_HIDAPI_STEAM_HOME_LED,
                           SDL_HomeLEDHintChanged, ctx);

    CloseSteamController(device);
}

static void HIDAPI_DriverSteam_FreeDevice(SDL_HIDAPI_Device *device)
{
    SDL_DriverSteam_Context *ctx = (SDL_DriverSteam_Context *)device->context;

    if (IsDongle(device->product_id)) {
        SDL_RemoveHintCallback(SDL_HINT_JOYSTICK_HIDAPI_STEAM_PAIRING_ENABLED,
                               SDL_PairingEnabledHintChanged, ctx);

        HIDAPI_DriverSteam_SetPairingState(ctx, false);
    }
}

SDL_HIDAPI_DeviceDriver SDL_HIDAPI_DriverSteam = {
    .name = SDL_HINT_JOYSTICK_HIDAPI_STEAM,
    .enabled = true,
    .RegisterHints = HIDAPI_DriverSteam_RegisterHints,
    .UnregisterHints = HIDAPI_DriverSteam_UnregisterHints,
    .IsEnabled = HIDAPI_DriverSteam_IsEnabled,
    .IsSupportedDevice = HIDAPI_DriverSteam_IsSupportedDevice,
    .InitDevice = HIDAPI_DriverSteam_InitDevice,
    .UpdateDevice = HIDAPI_DriverSteam_UpdateDevice,
    .OpenJoystick = HIDAPI_DriverSteam_OpenJoystick,
    .RumbleJoystick = HIDAPI_DriverSteam_RumbleJoystick,
    .GetJoystickCapabilities = HIDAPI_DriverSteam_GetJoystickCapabilities,
    .SetJoystickLED = HIDAPI_DriverSteam_SetJoystickLED,
    .SendJoystickEffect = HIDAPI_DriverSteam_SendJoystickEffect,
    .SetJoystickSensorsEnabled = HIDAPI_DriverSteam_SetSensorsEnabled,
    .CloseJoystick = HIDAPI_DriverSteam_CloseJoystick,
    .FreeDevice = HIDAPI_DriverSteam_FreeDevice,
};

#endif // SDL_JOYSTICK_HIDAPI_STEAM

#endif // SDL_JOYSTICK_HIDAPI
