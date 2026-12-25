/*
  Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely.
*/

/* Tests the community mappings in src/joystick/SDL_gamepad_db_community.h
   against the static library from this tree. test/community-mappings builds
   and runs it.

   testcommunitymappings <SDL_gamepad_db.h>

   1. Every generated row parses: SDL_AddGamepadMapping finds it already in the
      built-in database, and every one of its fields becomes a binding when a
      gamepad opens with it.
   2. No generated vendor and product pair appears in a part of
      SDL_gamepad_db.h a Windows build compiles, or in controller_list.h,
      and at least one generated row maps a device SDL maps only on another
      platform. The test reads the header's sections itself and checks that
      reading against the library's own lookups.
   3. A GUID built the way the DirectInput backend builds it, with a nonzero
      version and a device name, resolves to the row.
   4. No HIDAPI driver supports the device, whether or not a hint enables it.
      Known HIDAPI devices are the positive controls, among them devices a
      driver reads only on one interface number, one interface class or one
      cartridge version, and an original Xbox pad.
   5. SDL does not type the device as a flight stick or a wheel, and it is
      not vJoy's 1234:BEAD. Rows the generator leaves out for these reasons
      are the positive controls.
   6. The SpeedLink Strike FX, whose row the fork keeps in SDL_gamepad_db.h,
      has an A button and its right trigger on a button of its own.
   Regeneration from the pinned file is the other test, run by the generator.
*/

#include <SDL3/SDL.h>

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "../src/joystick/controller_type.h"
#include "../src/joystick/controller_list.h"

/* Internal functions of the static library, declared in
   src/joystick/SDL_joystick_c.h and src/joystick/hidapi/SDL_hidapijoystick_c.h. */
extern SDL_GUID SDL_CreateJoystickGUID(Uint16 bus, Uint16 vendor, Uint16 product, Uint16 version, const char *vendor_name, const char *product_name, Uint8 driver_signature, Uint8 driver_data);
extern bool SDL_IsJoystickFlightStick(Uint16 vendor_id, Uint16 product_id);
extern bool SDL_IsJoystickWheel(Uint16 vendor_id, Uint16 product_id, Uint16 crc);
extern bool HIDAPI_IsDeviceSupportedByAnyDriver(Uint16 vendor_id, Uint16 product_id, Uint16 version, const char *name);

#define HARDWARE_BUS_USB 0x03 /* SDL_HARDWARE_BUS_USB in src/joystick/SDL_sysjoystick.h */
#define ARRAY_COUNT(array) (sizeof(array) / sizeof((array)[0]))

/* The rows exactly as SDL_gamepad_db.h compiles them. */
static const char *community_rows[] = {
#include "../src/joystick/SDL_gamepad_db_community.h"
    NULL
};

static int checks;
static int failures;

#define CHECK(condition, ...)                  \
    do {                                       \
        ++checks;                              \
        if (!(condition)) {                    \
            ++failures;                        \
            if (failures <= 40) {              \
                printf("FAILED line %d: ", __LINE__); \
                printf(__VA_ARGS__);           \
                printf("\n");                  \
            }                                  \
        }                                      \
    } while (0)

typedef struct Row
{
    const char *text;
    char guid[33];
    char name[256];
    const char *fields; /* After the name */
    Uint16 vendor;
    Uint16 product;
} Row;

static bool SplitRow(const char *text, Row *row)
{
    const char *name = text + 33;
    const char *comma;
    Uint16 version = 0, crc = 0;

    if (SDL_strlen(text) < 34 || text[32] != ',') {
        return false;
    }
    comma = SDL_strchr(name, ',');
    if (!comma || (size_t)(comma - name) >= sizeof(row->name)) {
        return false;
    }
    row->text = text;
    SDL_memcpy(row->guid, text, 32);
    row->guid[32] = '\0';
    SDL_memcpy(row->name, name, (size_t)(comma - name));
    row->name[comma - name] = '\0';
    row->fields = comma + 1;
    SDL_GetJoystickGUIDInfo(SDL_StringToGUID(row->guid), &row->vendor, &row->product, &version, &crc);
    return row->vendor && row->product && version == 0 && crc == 0;
}

/* One quoted GUID of SDL_gamepad_db.h */
typedef struct DbGUID
{
    char guid[33];
    Uint32 pair;  /* (vendor << 16) | product */
    bool windows; /* In a part a Windows build compiles */
    bool crc;     /* Its row has a crc: field, which a lookup by GUID alone does not match */
} DbGUID;

static bool IsWord(const char *line, size_t length, const char *word)
{
    const size_t word_length = SDL_strlen(word);
    size_t i;

    for (i = 0; i + word_length <= length; ++i) {
        if (SDL_strncmp(line + i, word, word_length) == 0 &&
            (i == 0 || !(SDL_isalnum((unsigned char)line[i - 1]) || line[i - 1] == '_')) &&
            (i + word_length == length || !(SDL_isalnum((unsigned char)line[i + word_length]) || line[i + word_length] == '_'))) {
            return true;
        }
    }
    return false;
}

/* Every quoted GUID of SDL_gamepad_db.h with a vendor and product, and
   whether a Windows build compiles it: inside a section whose condition names
   SDL_JOYSTICK_XINPUT or SDL_JOYSTICK_DINPUT, or outside every section. This
   reading is the test's own, line by line, and TestNoOverlap checks it
   against the library. Returns the count, or -1 for a directive it does not
   read. */
static int CollectGUIDs(const char *text, size_t length, DbGUID *guids, int capacity)
{
    size_t i = 0;
    int count = 0, depth = 0;
    bool windows = false, comment = false;

    while (i < length) {
        const char *line_end = (const char *)memchr(text + i, '\n', length - i);
        const size_t line_length = line_end ? (size_t)(line_end - (text + i)) : length - i;
        const char *line = text + i;
        size_t j = 0;

        i += line_length + (line_end ? 1 : 0);
        while (j < line_length && (line[j] == ' ' || line[j] == '\t')) {
            ++j;
        }
        if (!comment && j < line_length && line[j] == '#') {
            if (SDL_strncmp(line + j, "#ifdef ", 7) == 0 || SDL_strncmp(line + j, "#if ", 4) == 0) {
                if (depth != 0) {
                    return -1;
                }
                depth = 1;
                windows = IsWord(line, line_length, "SDL_JOYSTICK_XINPUT") || IsWord(line, line_length, "SDL_JOYSTICK_DINPUT");
            } else if (SDL_strncmp(line + j, "#endif", 6) == 0) {
                if (depth != 1) {
                    return -1;
                }
                depth = 0;
                windows = false;
            } else if (SDL_strncmp(line + j, "#include", 8) != 0) {
                return -1;
            }
            continue;
        }
        for (; j < line_length; ++j) {
            if (comment) {
                if (line[j] == '*' && j + 1 < line_length && line[j + 1] == '/') {
                    comment = false;
                    ++j;
                }
            } else if (line[j] == '/' && j + 1 < line_length && line[j + 1] == '/') {
                break;
            } else if (line[j] == '/' && j + 1 < line_length && line[j + 1] == '*') {
                comment = true;
                ++j;
            } else if (line[j] == '"') {
                const size_t start = ++j;
                while (j < line_length && line[j] != '"') {
                    j += (line[j] == '\\') ? 2 : 1;
                }
                if (j - start >= 33 && line[start + 32] == ',') {
                    bool hex = true;
                    int k;
                    for (k = 0; k < 32; ++k) {
                        hex = hex && SDL_isxdigit((unsigned char)line[start + k]);
                    }
                    if (hex && count < capacity) {
                        DbGUID *entry = &guids[count];
                        Uint16 vendor = 0, product = 0;
                        SDL_memcpy(entry->guid, &line[start], 32);
                        entry->guid[32] = '\0';
                        SDL_GetJoystickGUIDInfo(SDL_StringToGUID(entry->guid), &vendor, &product, NULL, NULL);
                        if (vendor && product) {
                            entry->pair = ((Uint32)vendor << 16) | product;
                            entry->windows = (depth == 0 || windows);
                            entry->crc = IsWord(&line[start], j - start, "crc");
                            ++count;
                        }
                    }
                }
            }
        }
    }
    return depth == 0 ? count : -1;
}

static bool HasWindowsPair(const DbGUID *guids, int count, Uint32 pair)
{
    int i;

    for (i = 0; i < count; ++i) {
        if (guids[i].windows && guids[i].pair == pair) {
            return true;
        }
    }
    return false;
}

static bool IsGeneratedPair(const Row *rows, int row_count, Uint32 pair)
{
    int i;

    for (i = 0; i < row_count; ++i) {
        if ((((Uint32)rows[i].vendor << 16) | rows[i].product) == pair) {
            return true;
        }
    }
    return false;
}

/* A binding element as SDL's mapping parser accepts it: a gamepad button or
   axis, optionally half, and a joystick axis, button or hat. */
static bool IsBindingField(const char *field, size_t length)
{
    char key[32], value[32];
    const char *colon = SDL_strchr(field, ':');
    const char *key_start = field;
    const char *v;
    size_t key_length, value_length;

    if (!colon || (size_t)(colon - field) >= length) {
        return false;
    }
    key_length = (size_t)(colon - field);
    value_length = length - key_length - 1;
    if (key_length == 0 || key_length >= sizeof(key) || value_length == 0 || value_length >= sizeof(value)) {
        return false;
    }
    if (*key_start == '+' || *key_start == '-') {
        ++key_start;
        --key_length;
    }
    SDL_memcpy(key, key_start, key_length);
    key[key_length] = '\0';
    SDL_memcpy(value, colon + 1, value_length);
    value[value_length] = '\0';

    if (SDL_GetGamepadAxisFromString(key) == SDL_GAMEPAD_AXIS_INVALID &&
        SDL_GetGamepadButtonFromString(key) == SDL_GAMEPAD_BUTTON_INVALID) {
        return false;
    }

    v = value;
    if (*v == '+' || *v == '-') {
        ++v;
    }
    if (v[0] == 'a' && SDL_isdigit((unsigned char)v[1])) {
        v += 1;
        while (SDL_isdigit((unsigned char)*v)) {
            ++v;
        }
        if (*v == '~') {
            ++v;
        }
        return *v == '\0';
    }
    if (value[0] == 'b' && SDL_isdigit((unsigned char)value[1])) {
        v = value + 1;
        while (SDL_isdigit((unsigned char)*v)) {
            ++v;
        }
        return *v == '\0';
    }
    if (value[0] == 'h' && SDL_isdigit((unsigned char)value[1]) && value[2] == '.' && SDL_isdigit((unsigned char)value[3])) {
        v = value + 3;
        while (SDL_isdigit((unsigned char)*v)) {
            ++v;
        }
        return *v == '\0';
    }
    return false;
}

/* SDL_gamepad.c's fields that carry no binding. */
static bool IsSpecialField(const char *field, size_t length)
{
    static const char *prefixes[] = { "crc:", "type:", "face:", "platform:", "hint:", "sdk>=:", "sdk<=:" };
    size_t i;

    for (i = 0; i < ARRAY_COUNT(prefixes); ++i) {
        const size_t prefix_length = SDL_strlen(prefixes[i]);
        if (length >= prefix_length && SDL_strncmp(field, prefixes[i], prefix_length) == 0) {
            return true;
        }
    }
    return false;
}

/* The number of distinct binding fields, or -1 when a field is neither a
   binding nor one of SDL's special fields. */
static int CountBindings(const char *fields)
{
    const char *seen[64];
    size_t seen_length[64];
    int count = 0;
    const char *p = fields;

    while (*p) {
        const char *end = SDL_strchr(p, ',');
        const size_t length = end ? (size_t)(end - p) : SDL_strlen(p);
        int i;
        bool duplicate = false;

        if (length && !IsSpecialField(p, length)) {
            if (!IsBindingField(p, length)) {
                return -1;
            }
            for (i = 0; i < count; ++i) {
                duplicate = duplicate || (seen_length[i] == length && SDL_strncmp(seen[i], p, length) == 0);
            }
            if (!duplicate) {
                if (count == (int)ARRAY_COUNT(seen)) {
                    return -1;
                }
                seen[count] = p;
                seen_length[count] = length;
                ++count;
            }
        }
        if (!end) {
            break;
        }
        p = end + 1;
    }
    return count;
}

static void ClearSDLEnvironment(void)
{
    SDL_Environment *environment = SDL_GetEnvironment();
    char **variables = SDL_GetEnvironmentVariables(environment);
    int i;

    if (!variables) {
        return;
    }
    for (i = 0; variables[i]; ++i) {
        if (SDL_strncmp(variables[i], "SDL_", 4) == 0) {
            char *equals = SDL_strchr(variables[i], '=');
            if (equals) {
                *equals = '\0';
            }
            SDL_UnsetEnvironmentVariable(environment, variables[i]);
        }
    }
    SDL_free(variables);
}

/* 3. The DirectInput backend's GUID for the device resolves to the row.
   SDL_GetGamepadMappingForGUID prints the requested GUID, then the mapping as
   SDL stores it, so the text after the GUID identifies the mapping. */
static void TestDirectInputGUIDs(const Row *rows, int row_count)
{
    int i;

    /* Negative control: a device nothing maps resolves to nothing. */
    {
        char *none = SDL_GetGamepadMappingForGUID(SDL_CreateJoystickGUID(HARDWARE_BUS_USB, 0x1234, 0x5678, 0x0110, "Community Test", "Unmapped Pad", 0, 0));
        CHECK(none == NULL, "an unmapped DirectInput device resolves to %s", none);
        SDL_free(none);
    }

    for (i = 0; i < row_count; ++i) {
        const Row *row = &rows[i];
        const SDL_GUID guid = SDL_CreateJoystickGUID(HARDWARE_BUS_USB, row->vendor, row->product, 0x0110,
                                                     "Community Test", row->name, 0, 0);
        Uint16 vendor = 0, product = 0, version = 0, crc = 0;
        char expected[1024];
        char *own, *mapping;

        SDL_GetJoystickGUIDInfo(guid, &vendor, &product, &version, &crc);
        CHECK(vendor == row->vendor && product == row->product && version == 0x0110 && crc != 0,
              "%s: the DirectInput GUID lacks a version or a name CRC", row->guid);

        /* The row's own GUID finds the built-in mapping. A row with no hint
           field is stored exactly as written. A label hint, the row's own or
           the one SDL_gamepad.c gives a GameCube controller's row, makes SDL
           rename face buttons, which the parse test covers. */
        own = SDL_GetGamepadMappingForGUID(SDL_StringToGUID(row->guid));
        SDL_snprintf(expected, sizeof(expected), "%s%splatform:%s,", row->text,
                     row->text[SDL_strlen(row->text) - 1] == ',' ? "" : ",", SDL_GetPlatform());
        CHECK(own != NULL, "%s: own GUID finds no mapping: %s", row->guid, SDL_GetError());
        if (own && !SDL_strstr(row->fields, "hint:") && !SDL_strstr(own, "hint:")) {
            CHECK(SDL_strcmp(own, expected) == 0, "%s: own GUID resolves to %s", row->guid, own);
        }

        mapping = SDL_GetGamepadMappingForGUID(guid);
        CHECK(mapping && own && SDL_strcmp(mapping + 32, own + 32) == 0, "%s %s: DirectInput GUID resolves to %s",
              row->guid, row->name, mapping ? mapping : SDL_GetError());
        SDL_free(mapping);
        SDL_free(own);
    }
}

/* 6. The community file's row for 0E8F:3075 has no A button and the right
   trigger on button 1. The generator leaves it out, because controller_list.h
   lists the pad, and SDL_gamepad_db.h maps it. */
static void TestStrikeFX(void)
{
    char *mapping = SDL_GetGamepadMappingForGUID(SDL_CreateJoystickGUID(HARDWARE_BUS_USB, 0x0E8F, 0x3075, 0x0110,
                                                                        "Community Test", "Strike FX", 0, 0));

    CHECK(mapping && SDL_strstr(mapping, ",a:b1,") && SDL_strstr(mapping, ",righttrigger:b7,"), "0E8F:3075 resolves to %s",
          mapping ? mapping : SDL_GetError());
    SDL_free(mapping);
}

/* 2. Nothing SDL maps on Windows is overridden, and a device SDL maps only
   on another platform keeps its row (hifihedgehog/SDL#53). */
static void TestNoOverlap(const Row *rows, int row_count, const char *gamepad_db_path)
{
    static DbGUID guids[8192];
    size_t length = 0;
    char *text = (char *)SDL_LoadFile(gamepad_db_path, &length);
    int guid_count, windows_count = 0, other_only = 0, kept_elsewhere = 0, compiled = 0, absent = 0, i;
    size_t k;

    CHECK(text != NULL, "couldn't read %s", gamepad_db_path);
    if (!text) {
        return;
    }
    guid_count = CollectGUIDs(text, length, guids, (int)ARRAY_COUNT(guids));
    CHECK(guid_count > 500 && guid_count < (int)ARRAY_COUNT(guids), "%d GUIDs read from %s, or a directive the test does not read",
          guid_count, gamepad_db_path);
    if (guid_count <= 0) {
        SDL_free(text);
        return;
    }
    for (i = 0; i < guid_count; ++i) {
        windows_count += guids[i].windows;
    }
    CHECK(windows_count > 200 && windows_count < guid_count, "%d of %d GUIDs read as compiled on Windows", windows_count, guid_count);

    /* Positive controls: a pair SDL_gamepad_db.h maps in its DirectInput
       section, one it maps only on macOS, and one controller_list.h lists. */
    {
        bool macos_only = false, listed = false;
        for (i = 0; i < guid_count; ++i) {
            macos_only = macos_only || guids[i].pair == 0x35371022; /* GameSir G7 Pro, macOS section only */
        }
        for (k = 0; k < ARRAY_COUNT(arrControllers); ++k) {
            listed = listed || arrControllers[k].m_unDeviceID == 0x045E028E; /* Xbox 360 Controller */
        }
        CHECK(HasWindowsPair(guids, guid_count, 0x2DC83019), "the scan of %s misses 2DC8:3019 on Windows", gamepad_db_path);
        CHECK(macos_only && !HasWindowsPair(guids, guid_count, 0x35371022), "the scan of %s reads 3537:1022 as %s", gamepad_db_path,
              macos_only ? "compiled on Windows" : "absent");
        CHECK(listed, "controller_list.h misses 045E:028E");
    }

    /* The reading agrees with the library this test links, which a Windows
       build compiled: every GUID read as compiled resolves, and every GUID of
       a pair mapped only elsewhere resolves to nothing, unless a generated
       row now maps it. */
    for (i = 0; i < guid_count; ++i) {
        char *mapping;
        /* A GUID with a driver signature in byte 14, such as HIDAPI's 'h',
           gets the mapping SDL makes for that driver */
        if (guids[i].crc || SDL_strncmp(guids[i].guid + 28, "00", 2) != 0) {
            continue;
        }
        mapping = SDL_GetGamepadMappingForGUID(SDL_StringToGUID(guids[i].guid));
        if (guids[i].windows) {
            ++compiled;
            CHECK(mapping != NULL, "%s is read as compiled on Windows and resolves to nothing", guids[i].guid);
        } else if (!HasWindowsPair(guids, guid_count, guids[i].pair) && !IsGeneratedPair(rows, row_count, guids[i].pair)) {
            ++absent;
            CHECK(mapping == NULL, "%s is read as compiled only elsewhere and resolves to %s", guids[i].guid, mapping);
        }
        SDL_free(mapping);
    }
    CHECK(compiled > 200 && absent > 50, "%d compiled and %d absent GUIDs checked against the library", compiled, absent);

    for (i = 0; i < row_count; ++i) {
        const Uint32 pair = ((Uint32)rows[i].vendor << 16) | rows[i].product;
        bool found = false;
        int j;

        CHECK(!HasWindowsPair(guids, guid_count, pair), "%s %s: SDL_gamepad_db.h already maps %04X:%04X on Windows",
              rows[i].guid, rows[i].name, rows[i].vendor, rows[i].product);
        for (j = 0; j < guid_count && !found; ++j) {
            found = guids[j].pair == pair;
        }
        kept_elsewhere += found;

        found = false;
        for (k = 0; k < ARRAY_COUNT(arrControllers); ++k) {
            found = found || arrControllers[k].m_unDeviceID == pair;
        }
        CHECK(!found, "%s %s: controller_list.h lists %04X:%04X", rows[i].guid, rows[i].name, rows[i].vendor, rows[i].product);
    }
    for (i = 0; i < guid_count; ++i) {
        other_only += !guids[i].windows;
    }
    /* The rule this test guards: under an every-platform rule no generated
       row would map a device SDL_gamepad_db.h maps anywhere. */
    CHECK(kept_elsewhere > 0, "no generated row maps a device SDL_gamepad_db.h maps only on another platform");
    printf("%d GUIDs in SDL_gamepad_db.h, %d compiled on Windows, %d elsewhere. %d generated rows map a device SDL maps only elsewhere.\n",
           guid_count, windows_count, other_only, kept_elsewhere);
    SDL_free(text);
}

/* 4. No HIDAPI driver reads the device. */
static void TestNoHIDAPIDriver(const Row *rows, int row_count)
{
    static const struct
    {
        Uint16 vendor;
        Uint16 product;
        const char *name;
    } controls[] = {
        { 0x054C, 0x05C4, "Wireless Controller" },   /* DualShock 4, PS4 driver */
        { 0x054C, 0x0CE6, "DualSense Wireless Controller" }, /* PS5 driver */
        { 0x057E, 0x2009, "Pro Controller" },        /* Switch driver */
        { 0x057E, 0x2073, "Switch 2 GameCube Controller" }, /* Switch 2 driver, built only with libusb */
        { 0x057E, 0x2069, "Switch 2 Pro Controller" }, /* Switch 2 driver */
        { 0x057E, 0x0337, "WUP-028" },               /* GameCube adapter driver */
        { 0x045E, 0x02A0, "Xbox 360 Big Button IR" }, /* Big Button driver */
        { 0x28DE, 0x1102, "Steam Controller" },      /* Steam driver */
        { 0x04B4, 0x2412, "Flydigi Vader 2" },       /* Flydigi driver, interface 2 only */
        { 0x8086, 0xC013, "Intel Wireless Series" }, /* Intel Wireless driver, interface 0 only */
        { 0x0B9A, 0x016A, "GunCon 2" },              /* GunCon driver, vendor class only */
        { 0x2CA3, 0x1023, "DJI RC" },                /* DJI remote driver, class FF/43 only */
        { 0x0AE4, 0x0101, "Multi Train Controller" }, /* train driver, by cartridge version */
        { 0x045E, 0x0202, "Xbox Controller" },       /* XID drivers, XID class only */
    };
    size_t k;
    int i;

    for (k = 0; k < ARRAY_COUNT(controls); ++k) {
        CHECK(HIDAPI_IsDeviceSupportedByAnyDriver(controls[k].vendor, controls[k].product, 0, controls[k].name),
              "positive control %04X:%04X %s is not supported", controls[k].vendor, controls[k].product, controls[k].name);
    }
    for (i = 0; i < row_count; ++i) {
        CHECK(!HIDAPI_IsDeviceSupportedByAnyDriver(rows[i].vendor, rows[i].product, 0, rows[i].name),
              "%s %s: a HIDAPI driver supports %04X:%04X", rows[i].guid, rows[i].name, rows[i].vendor, rows[i].product);
    }
}

/* SDL's own type lists. SDL_gamepad.c makes no default gamepad mapping for
   either type. The crc of 0 asks about the ID alone, as SDL_gamepad.c does. */
static bool IsFlightStickOrWheel(const Row *row)
{
    return SDL_IsJoystickFlightStick(row->vendor, row->product) || SDL_IsJoystickWheel(row->vendor, row->product, 0);
}

/* Every vJoy device has this ID, and each user sets its buttons and axes */
static bool IsVJoy(const Row *row)
{
    return row->vendor == 0x1234 && row->product == 0xBEAD;
}

/* 5. No row is for a device SDL types as a flight stick or a wheel, or for
   vJoy. The controls are GUIDs of such devices, read the way the generated
   rows are read. */
static void TestNoJoystickLayouts(const Row *rows, int row_count)
{
    static const struct
    {
        const char *text;
        bool (*left_out)(const Row *row);
    } controls[] = {
        { "030000004f0400000ab1000000000000,T16000M,a:b0,", IsFlightStickOrWheel }, /* SDL's flight stick list */
        { "030000002c3600000100000000000000,Yawman Arrow,a:b4,", IsFlightStickOrWheel }, /* SDL's flight stick list */
        { "030000006d0400004fc2000000000000,Logitech G29,a:b0,", IsFlightStickOrWheel }, /* SDL's wheel list */
        { "0300000034120000adbe000000000000,vJoy Device,a:b0,", IsVJoy },
    };
    size_t k;
    int i;

    for (k = 0; k < ARRAY_COUNT(controls); ++k) {
        Row control;
        const bool split = SplitRow(controls[k].text, &control);

        CHECK(split && controls[k].left_out(&control), "positive control %s is not left out", controls[k].text);
    }
    for (i = 0; i < row_count; ++i) {
        CHECK(!IsFlightStickOrWheel(&rows[i]), "%s %s: SDL types %04X:%04X as a flight stick or a wheel",
              rows[i].guid, rows[i].name, rows[i].vendor, rows[i].product);
        CHECK(!IsVJoy(&rows[i]), "%s %s: %04X:%04X is vJoy's, whose layout each user sets",
              rows[i].guid, rows[i].name, rows[i].vendor, rows[i].product);
    }
}

/* 1. Every row parses, and every field binds. */
static void TestRowsParse(const Row *rows, int row_count)
{
    int i;

    for (i = 0; i < row_count; ++i) {
        const Row *row = &rows[i];
        const int expected = CountBindings(row->fields);
        SDL_VirtualJoystickDesc desc;
        SDL_JoystickID id;
        char guid_string[33];
        char mapping[1024];
        SDL_Gamepad *gamepad;

        /* The built-in database already holds this exact GUID, with this
           content: adding the row again updates it and changes nothing. */
        {
            const SDL_GUID guid = SDL_StringToGUID(row->guid);
            char *before = SDL_GetGamepadMappingForGUID(guid);
            char *after;

            CHECK(SDL_AddGamepadMapping(row->text) == 0, "%s %s: SDL_AddGamepadMapping did not find it built in: %s",
                  row->guid, row->name, SDL_GetError());
            after = SDL_GetGamepadMappingForGUID(guid);
            CHECK(before && after && SDL_strcmp(before, after) == 0, "%s %s: the built-in mapping %s differs from the row, stored as %s",
                  row->guid, row->name, before ? before : "(none)", after ? after : "(none)");
            SDL_free(before);
            SDL_free(after);
        }

        CHECK(expected > 0, "%s %s: a field is not a binding: %s", row->guid, row->name, row->fields);
        if (expected <= 0) {
            continue;
        }

        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.vendor_id = row->vendor;
        desc.product_id = row->product;
        desc.naxes = 16;
        desc.nbuttons = 64;
        desc.nhats = 4;
        desc.name = row->name;
        id = SDL_AttachVirtualJoystick(&desc);
        CHECK(id != 0, "%s: couldn't attach a virtual joystick: %s", row->guid, SDL_GetError());
        if (!id) {
            continue;
        }

        SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), guid_string, sizeof(guid_string));
        SDL_snprintf(mapping, sizeof(mapping), "%s%s", guid_string, row->text + 32);
        CHECK(SDL_AddGamepadMapping(mapping) == 1, "%s: couldn't add the mapping for the virtual joystick: %s", row->guid, SDL_GetError());

        gamepad = SDL_OpenGamepad(id);
        CHECK(gamepad != NULL, "%s: couldn't open the virtual gamepad: %s", row->guid, SDL_GetError());
        if (gamepad) {
            int count = 0;
            SDL_GamepadBinding **bindings = SDL_GetGamepadBindings(gamepad, &count);
            CHECK(count == expected, "%s %s: %d bindings from %d fields: %s", row->guid, row->name, count, expected, row->fields);
            SDL_free(bindings);
            SDL_CloseGamepad(gamepad);
        }
        SDL_DetachVirtualJoystick(id);
    }
}

int main(int argc, char *argv[])
{
    static Row rows[ARRAY_COUNT(community_rows)];
    int row_count = 0;
    size_t i;

    if (argc != 2) {
        printf("Usage: %s <SDL_gamepad_db.h>\n", argv[0]);
        return 2;
    }

    ClearSDLEnvironment();
    /* The mapping database loads without any backend. Keep real devices out,
       with every backend the generator turns off. */
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
    SDL_SetHint(SDL_HINT_XINPUT_ENABLED, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_GAMEINPUT, "0");
    SDL_SetHint("SDL_JOYSTICK_BLE_SWITCH2", "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_BLE, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_SERIAL_AUTO, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_RFCOMM, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_ICADE, "0");
    /* The serial port and DJI remote hints are lists, so they are set empty */
    SDL_SetHint(SDL_HINT_JOYSTICK_SERIAL, "");
    SDL_SetHint(SDL_HINT_JOYSTICK_DJI_REMOTE_TCP_HOSTS, "");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        printf("SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    for (i = 0; community_rows[i]; ++i) {
        const bool split = SplitRow(community_rows[i], &rows[row_count]);
        CHECK(split, "row %u is not a USB-form Windows row: %s", (unsigned int)i, community_rows[i]);
        if (split) {
            ++row_count;
        }
    }
    CHECK(row_count > 0, "no generated rows");
    for (i = 1; i < (size_t)row_count; ++i) {
        CHECK(SDL_strcmp(rows[i - 1].text, rows[i].text) < 0, "rows out of order at %s", rows[i].guid);
    }
    printf("%d generated rows\n", row_count);

    /* The lookups run first, before the parse test adds any mapping. */
    TestDirectInputGUIDs(rows, row_count);
    TestNoOverlap(rows, row_count, argv[1]);
    TestNoHIDAPIDriver(rows, row_count);
    TestNoJoystickLayouts(rows, row_count);
    TestStrikeFX();
    TestRowsParse(rows, row_count);

    SDL_Quit();

    if (failures) {
        printf("FAILED: %d of %d checks\n", failures, checks);
        return 1;
    }
    printf("PASSED: %d checks, 0 failures\n", checks);
    return 0;
}
