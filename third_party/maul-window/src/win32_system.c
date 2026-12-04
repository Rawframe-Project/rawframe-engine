// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The system's preferences and facts on Win32.

#include "win32_system.h"

#include "win32_locales.h"

#include <dwmapi.h>
#include <string.h>

#define PERSONALIZE   L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"
#define DWM           L"Software\\Microsoft\\Windows\\DWM"
#define ACCESSIBILITY L"Software\\Microsoft\\Accessibility"

// DWMWA_USE_IMMERSIVE_DARK_MODE, which older SDKs and mingw lack.
#define DARK_MODE_ATTRIBUTE 20

// A DWORD of the user's registry; false where it is not set.
MWIN_NODISCARD static bool ReadDword(LPCWSTR key, LPCWSTR name, DWORD* value)
{
    DWORD size = sizeof(*value);
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, value, &size) ==
           ERROR_SUCCESS;
}

static void ReadLook(mwinSystemFacts* facts)
{
    DWORD value = 0;
    facts->theme = !ReadDword(PERSONALIZE, L"AppsUseLightTheme", &value) ? mwin_themeUnknown
                   : value != 0                                          ? mwin_themeLight
                                                                         : mwin_themeDark;
    // The accent as 0xAABBGGRR.
    if (ReadDword(DWM, L"AccentColor", &value))
    {
        facts->hasAccent = true;
        facts->accent = (value & 0xFFu) << 24 | ((value >> 8) & 0xFFu) << 16 |
                        ((value >> 16) & 0xFFu) << 8 | 0xFFu;
    }
    BOOL animations = TRUE;
    facts->reducedMotion =
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0) && !animations;
    facts->textScale =
        ReadDword(ACCESSIBILITY, L"TextScaleFactor", &value) ? mwinWin32TextScaleOf(value) : 1.0f;
}

float mwinWin32TextScaleOf(DWORD percent)
{
    // Windows' slider runs from 100% to 225%; anything outside 100 to
    // 500 is taken as no setting.
    return percent >= 100 && percent <= 500 ? (float)percent / 100.0f : 1.0f;
}

void mwinWin32PowerFacts(const SYSTEM_POWER_STATUS* power, mwinSystemFacts* facts)
{
    // Flag 128: no battery, so never on one; 255: the flag unknown.
    bool noBattery = power->BatteryFlag != 255 && (power->BatteryFlag & 128) != 0;
    facts->onBattery = noBattery                  ? mwin_no
                       : power->ACLineStatus == 0 ? mwin_yes
                       : power->ACLineStatus == 1 ? mwin_no
                                                  : mwin_unknown;
    // Battery saver.
    facts->lowPower = power->SystemStatusFlag != 0 ? mwin_yes : mwin_no;
}

static void ReadPower(mwinSystemFacts* facts)
{
    SYSTEM_POWER_STATUS power;
    if (GetSystemPowerStatus(&power))
    {
        mwinWin32PowerFacts(&power, facts);
    }
}

uint32_t mwinWin32JoinLocales(WCHAR* units, ULONG count)
{
    // The names end in nulls, the list in two: a comma for each but the
    // last two.
    uint32_t length = count >= 2 ? (uint32_t)count - 2 : 0;
    for (uint32_t i = 0; i < length; i++)
    {
        units[i] = units[i] == 0 ? L',' : units[i];
    }
    return length;
}

// The preferred UI languages as a list with commas, in UTF-8.
static void ReadLocales(mwinWin32Platform* platform)
{
    mwinContext* context = platform->context;
    ULONG languages = 0;
    ULONG units = context->limits.localeBytes + 2u;
    uint32_t length = 0;
    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &languages, platform->localeUnits, &units))
    {
        length = mwinWin32JoinLocales(platform->localeUnits, units);
    }
    else if (GetLastError() == ERROR_INSUFFICIENT_BUFFER)
    {
        // A list too long to read keeps its first language, the one
        // Windows shows, where that fits.
        int named =
            LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT),
                             platform->localeUnits, (int)context->limits.localeBytes + 2, 0);
        length = named > 1 ? (uint32_t)named - 1 : 0;
    }
    else
    {
        return;
    }
    mwinWin32TakeLocales(context, (const uint16_t*)platform->localeUnits, length,
                         platform->localeText, mwinWin32Now());
}

// Windows 11, whose builds start at 22000, shows snap layouts over a
// maximize button. RtlGetVersion tells the version GetVersionEx hides
// from programs without a manifest naming it.
MWIN_NODISCARD static bool HasSnapLayouts(void)
{
    LONG(WINAPI * get)(OSVERSIONINFOW*) = nullptr;
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll != nullptr)
    {
        FARPROC found = GetProcAddress(ntdll, "RtlGetVersion");
        memcpy((void*)&get, (const void*)&found, sizeof(get));
    }
    OSVERSIONINFOW version = {.dwOSVersionInfoSize = sizeof(version)};
    return get != nullptr && get(&version) == 0 && version.dwMajorVersion >= 10 &&
           version.dwBuildNumber >= 22000;
}

uint32_t mwinWin32ZoneOf(mwinWin32ZoneMap map, const WCHAR* key, const char* region, char* out)
{
    if (map == nullptr || key[0] == 0)
    {
        return 0;
    }
    WCHAR id[MWIN_TIME_ZONE_BYTES + 1] = {0};
    int status = 0;
    int32_t length = map(key, -1, region, id, MWIN_TIME_ZONE_BYTES + 1, &status);
    if (status > 0 || length <= 0 || length > MWIN_TIME_ZONE_BYTES)
    {
        return 0;
    }
    for (int32_t i = 0; i < length; i++)
    {
        if (id[i] == 0 || id[i] > 0x7F)
        {
            return 0;
        }
        out[i] = (char)id[i];
    }
    return (uint32_t)length;
}

// The user's region as two letters, from Windows 10 1709 on; null for
// none, which maps a zone to its own city.
static const char* RegionOf(char region[3])
{
    int(WINAPI * name)(LPWSTR, int) = nullptr;
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    FARPROC found = kernel != nullptr ? GetProcAddress(kernel, "GetUserDefaultGeoName") : nullptr;
    memcpy((void*)&name, (const void*)&found, sizeof(name));
    WCHAR units[16] = {0};
    // The count includes the null.
    if (name == nullptr || name(units, 16) != 3 || units[0] < L'A' || units[0] > L'Z' ||
        units[1] < L'A' || units[1] > L'Z')
    {
        return nullptr;
    }
    region[0] = (char)units[0];
    region[1] = (char)units[1];
    region[2] = '\0';
    return region;
}

// The time zone: icu.dll from the system folder alone, so that no file
// beside the program stands in for it.
static void ReadTimeZone(mwinWin32Platform* platform)
{
    if (!platform->icuTried)
    {
        platform->icuTried = true;
        platform->icu = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        FARPROC found = platform->icu != nullptr
                            ? GetProcAddress(platform->icu, "ucal_getTimeZoneIDForWindowsID")
                            : nullptr;
        memcpy((void*)&platform->zoneMap, (const void*)&found, sizeof(platform->zoneMap));
    }
    DYNAMIC_TIME_ZONE_INFORMATION zone = {0};
    char region[3] = {0};
    char id[MWIN_TIME_ZONE_BYTES];
    uint32_t length = 0;
    if (GetDynamicTimeZoneInformation(&zone) != TIME_ZONE_ID_INVALID)
    {
        length = mwinWin32ZoneOf(platform->zoneMap, zone.TimeZoneKeyName, RegionOf(region), id);
    }
    mwinSetTimeZone(platform->context, id, length, mwinWin32Now());
}

void mwinWin32StopSystem(mwinWin32Platform* platform)
{
    if (platform->icu != nullptr)
    {
        FreeLibrary(platform->icu);
    }
    platform->icu = nullptr;
    platform->zoneMap = nullptr;
    platform->icuTried = false;
}

void mwinWin32ApplyTheme(const mwinWin32Window* window)
{
    BOOL dark = window->platform->context->facts.theme == mwin_themeDark;
    // Windows before 10 20H1 lack the attribute and keep a light frame.
    (void)DwmSetWindowAttribute(window->hwnd, DARK_MODE_ATTRIBUTE, &dark, sizeof(dark));
}

void mwinWin32ReadSystem(mwinWin32Platform* platform)
{
    mwinContext* context = platform->context;
    mwinTheme theme = context->facts.theme;
    mwinSystemFacts facts = {.textScale = 1.0f};
    ReadLook(&facts);
    ReadPower(&facts);
    facts.snapLayouts = HasSnapLayouts();
    mwinSetSystemFacts(context, &facts, mwinWin32Now());
    ReadLocales(platform);
    ReadTimeZone(platform);
    for (uint32_t i = 0; i < context->limits.windows && facts.theme != theme; i++)
    {
        if (platform->windows[i].hwnd != nullptr)
        {
            mwinWin32ApplyTheme(&platform->windows[i]);
        }
    }
}

bool mwinWin32IsSystemChange(UINT message, WPARAM wParam)
{
    switch (message)
    {
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
    case WM_TIMECHANGE:
        return true;
    case WM_POWERBROADCAST:
        return wParam == PBT_APMPOWERSTATUSCHANGE;
    default:
        return false;
    }
}
