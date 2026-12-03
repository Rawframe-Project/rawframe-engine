// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// Win32 generic gamepads.

#include "win32_hid.h"

#include "allocator.h"
#include "utf8.h"

#include <stddef.h>
#include <string.h>
#include <wchar.h>

// USB, as SDL names DirectInput devices in its database.
#define BUS_USB    0x0003
#define PATH_UNITS 512

static void Load(HMODULE library, const char* name, void* function, size_t size)
{
    FARPROC found = GetProcAddress(library, name);
    memcpy(function, (const void*)&found, size);
}

#define LOAD(field, name) Load(library, name, (void*)&api->field, sizeof(api->field))

MWIN_NODISCARD static bool LoadParser(mwinHidApi* api)
{
    HMODULE library = LoadLibraryW(L"hid.dll");
    *api = (mwinHidApi){.library = library,
                        .deviceList = GetRawInputDeviceList,
                        .deviceInfo = GetRawInputDeviceInfoW,
                        .inputData = GetRawInputData,
                        .openFile = CreateFileW,
                        .closeFile = CloseHandle};
    if (library == nullptr)
    {
        return false;
    }
    LOAD(getCaps, "HidP_GetCaps");
    LOAD(buttonCaps, "HidP_GetSpecificButtonCaps");
    LOAD(valueCaps, "HidP_GetSpecificValueCaps");
    LOAD(usages, "HidP_GetUsages");
    LOAD(usageValue, "HidP_GetUsageValue");
    LOAD(productString, "HidD_GetProductString");
    return api->getCaps != nullptr && api->buttonCaps != nullptr && api->valueCaps != nullptr &&
           api->usages != nullptr && api->usageValue != nullptr && api->productString != nullptr;
}

void mwinWin32HidStart(mwinWin32Hid* hid, mwinContext* context, uint64_t timeNs)
{
    *hid = (mwinWin32Hid){.context = context};
    if (!LoadParser(&hid->api))
    {
        mwinWin32HidStop(hid);
        return;
    }
    mwinWin32HidFind(hid, timeNs);
}

static mwinHidPad* Find(mwinWin32Hid* hid, HANDLE device)
{
    for (size_t i = 0; i < MWIN_WIN32_HID_PADS; i++)
    {
        if (hid->pads[i].device == device)
        {
            return &hid->pads[i];
        }
    }
    return nullptr;
}

// The usages or range of a capability, plain.
static void UsagesOf(BOOLEAN isRange, USAGE usage, USAGE minimum, USAGE maximum, mwinHidCap* cap)
{
    cap->first = isRange ? minimum : usage;
    cap->last = isRange ? maximum : usage;
}

// How many capabilities a read gave, of the room it had; none for a
// failed one, or for a page the device has none of. The room holds all
// the device has, but a device may say otherwise from one call to the
// next, and the parser then fills it and says it was too small (Wine
// also sets the count to all of them).
static USHORT CapsRead(NTSTATUS status, USHORT count, USHORT room)
{
    if (status != HIDP_STATUS_SUCCESS && status != HIDP_STATUS_BUFFER_TOO_SMALL)
    {
        return 0;
    }
    return count < room ? count : room;
}

// The capabilities of a device's input report, all of them, in plain
// form: its Button page's, then its Generic Desktop page's.
typedef struct Caps
{
    HIDP_BUTTON_CAPS* buttons;
    HIDP_VALUE_CAPS* values;
    mwinHidCap* plain;
    USHORT buttonCount;
    USHORT valueCount;
} Caps;

static void ReadButtons(const mwinWin32Hid* hid, const mwinHidPad* pad, Caps* caps)
{
    USHORT read = caps->buttonCount;
    // Of the Button page alone, so that no other page's take the room.
    NTSTATUS status = hid->api.buttonCaps(HidP_Input, HID_USAGE_PAGE_BUTTON, 0, 0, caps->buttons,
                                          &read, pad->preparsed);
    caps->buttonCount = CapsRead(status, read, caps->buttonCount);
    for (USHORT i = 0; i < caps->buttonCount; i++)
    {
        const HIDP_BUTTON_CAPS* cap = &caps->buttons[i];
        caps->plain[i] = (mwinHidCap){.page = cap->UsagePage, .bits = 1};
        UsagesOf(cap->IsRange, cap->NotRange.Usage, cap->Range.UsageMin, cap->Range.UsageMax,
                 &caps->plain[i]);
    }
}

static void ReadValues(const mwinWin32Hid* hid, const mwinHidPad* pad, Caps* caps)
{
    USHORT read = caps->valueCount;
    NTSTATUS status = hid->api.valueCaps(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, 0, caps->values,
                                         &read, pad->preparsed);
    caps->valueCount = CapsRead(status, read, caps->valueCount);
    mwinHidCap* plain = caps->plain + caps->buttonCount;
    for (USHORT i = 0; i < caps->valueCount; i++)
    {
        const HIDP_VALUE_CAPS* cap = &caps->values[i];
        plain[i] = (mwinHidCap){.page = cap->UsagePage,
                                .bits = cap->BitSize,
                                .minimum = cap->LogicalMin,
                                .maximum = cap->LogicalMax};
        UsagesOf(cap->IsRange, cap->NotRange.Usage, cap->Range.UsageMin, cap->Range.UsageMax,
                 &plain[i]);
    }
}

// Lays out the rooms the controls need, in the context's memory: false
// when it cannot be had.
MWIN_NODISCARD static bool MakeRooms(const mwinWin32Hid* hid, mwinHidPad* pad, mwinHidRooms rooms)
{
    mwinLayout layout = {0};
    size_t usages = mwinLayoutAdd(&layout, rooms.buttons, sizeof(uint16_t), alignof(max_align_t));
    size_t axes = mwinLayoutAdd(&layout, rooms.axes, sizeof(mwinHidValue), alignof(max_align_t));
    size_t hats = mwinLayoutAdd(&layout, rooms.hats, sizeof(mwinHidValue), alignof(max_align_t));
    size_t buttons = mwinLayoutAdd(&layout, rooms.buttons, sizeof(bool), alignof(max_align_t));
    size_t values = mwinLayoutAdd(&layout, rooms.axes, sizeof(float), alignof(max_align_t));
    size_t hatBits = mwinLayoutAdd(&layout, rooms.hats, sizeof(uint8_t), alignof(max_align_t));
    unsigned char* block =
        layout.overflow || layout.size == 0
            ? nullptr
            : mwinAllocate(&hid->context->allocator, layout.size, alignof(max_align_t));
    if (block == nullptr)
    {
        return false;
    }
    memset(block, 0, layout.size);
    pad->rooms = block;
    pad->roomBytes = layout.size;
    pad->hid = (mwinHidControls){.buttons = (uint16_t*)(block + usages),
                                 .axes = (mwinHidValue*)(block + axes),
                                 .hats = (mwinHidValue*)(block + hats),
                                 .rooms = rooms};
    pad->hid.controls.buttons = (bool*)(block + buttons);
    pad->hid.controls.axes = (float*)(block + values);
    pad->hid.controls.hats = block + hatBits;
    return true;
}

// The device's controls, in the numbering; false for a device with none,
// whose input report a raw input read cannot hold, or whose capabilities
// or rooms the context's memory cannot hold. The capabilities are read
// into memory of the context's for as long as the numbering takes.
MWIN_NODISCARD static bool ReadControls(const mwinWin32Hid* hid, mwinHidPad* pad)
{
    HIDP_CAPS report;
    if (hid->api.getCaps(pad->preparsed, &report) != HIDP_STATUS_SUCCESS ||
        offsetof(RAWINPUT, data.hid.bRawData) + report.InputReportByteLength >
            MWIN_WIN32_HID_INPUT_BYTES)
    {
        return false;
    }
    Caps caps = {.buttonCount = report.NumberInputButtonCaps,
                 .valueCount = report.NumberInputValueCaps};
    mwinLayout layout = {0};
    size_t buttons =
        mwinLayoutAdd(&layout, caps.buttonCount, sizeof(HIDP_BUTTON_CAPS), alignof(max_align_t));
    size_t values =
        mwinLayoutAdd(&layout, caps.valueCount, sizeof(HIDP_VALUE_CAPS), alignof(max_align_t));
    size_t plain = mwinLayoutAdd(&layout, (size_t)caps.buttonCount + caps.valueCount,
                                 sizeof(mwinHidCap), alignof(max_align_t));
    unsigned char* block =
        layout.overflow || layout.size == 0
            ? nullptr
            : mwinAllocate(&hid->context->allocator, layout.size, alignof(max_align_t));
    if (block == nullptr)
    {
        return false;
    }
    caps.buttons = (HIDP_BUTTON_CAPS*)(block + buttons);
    caps.values = (HIDP_VALUE_CAPS*)(block + values);
    caps.plain = (mwinHidCap*)(block + plain);
    ReadButtons(hid, pad, &caps);
    ReadValues(hid, pad, &caps);
    const mwinHidCap* valueCaps = caps.plain + caps.buttonCount;
    bool roomy = MakeRooms(
        hid, pad, mwinHidMeasure(caps.plain, caps.buttonCount, valueCaps, caps.valueCount));
    if (roomy)
    {
        mwinHidAddButtons(&pad->hid, caps.plain, caps.buttonCount);
        mwinHidAddValues(&pad->hid, valueCaps, caps.valueCount);
    }
    mwinRelease(&hid->context->allocator, block, layout.size, alignof(max_align_t));
    const mwinPadControls* controls = &pad->hid.controls;
    return roomy && controls->buttonCount + controls->axisCount + controls->hatCount > 0;
}

// The product's name as UTF-8, cut to the whole characters that fit, or
// a plain one where the device gives none.
static void NameOf(const mwinWin32Hid* hid, const wchar_t* path, mwinGamepadInfo* info)
{
    // A HID string holds at most 126 units, and its NUL.
    wchar_t name[127] = {0};
    HANDLE file = hid->api.openFile(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
    bool named = file != INVALID_HANDLE_VALUE &&
                 hid->api.productString(file, name, sizeof(name) - sizeof(wchar_t));
    if (file != INVALID_HANDLE_VALUE)
    {
        (void)hid->api.closeFile(file);
    }
    size_t bytes =
        named ? mwinCutUtf16((const uint16_t*)name, wcslen(name), info->name, sizeof(info->name))
              : 0;
    if (bytes == 0)
    {
        static const char plain[] = "HID gamepad";
        memcpy(info->name, plain, sizeof(plain) - 1);
        bytes = sizeof(plain) - 1;
    }
    info->nameLength = (uint32_t)bytes;
}

// The device's path, and whether it is one the backend reads: a
// joystick, gamepad or multi-axis controller that XInput does not.
MWIN_NODISCARD static bool IsPad(const mwinWin32Hid* hid, HANDLE device, RID_DEVICE_INFO* info,
                                 wchar_t path[PATH_UNITS])
{
    UINT size = sizeof(*info);
    info->cbSize = sizeof(*info);
    UINT units = PATH_UNITS;
    if (hid->api.deviceInfo(device, RIDI_DEVICEINFO, info, &size) == (UINT)-1 ||
        info->dwType != RIM_TYPEHID || info->hid.usUsagePage != HID_USAGE_PAGE_GENERIC ||
        (info->hid.usUsage != HID_USAGE_GENERIC_JOYSTICK &&
         info->hid.usUsage != HID_USAGE_GENERIC_GAMEPAD &&
         info->hid.usUsage != MWIN_HID_MULTI_AXIS) ||
        hid->api.deviceInfo(device, RIDI_DEVICENAME, path, &units) == (UINT)-1)
    {
        return false;
    }
    path[PATH_UNITS - 1] = L'\0';
    // XInput's own, which it reads.
    return wcsstr(path, L"IG_") == nullptr;
}

static void Release(mwinWin32Hid* hid, mwinHidPad* pad)
{
    if (pad->preparsed != nullptr)
    {
        mwinRelease(&hid->context->allocator, pad->preparsed, pad->preparsedBytes,
                    alignof(max_align_t));
    }
    if (pad->rooms != nullptr)
    {
        mwinRelease(&hid->context->allocator, pad->rooms, pad->roomBytes, alignof(max_align_t));
    }
    *pad = (mwinHidPad){0};
}

// Keeps the device's HID parser data: false where it gives none.
MWIN_NODISCARD static bool KeepParserData(mwinWin32Hid* hid, mwinHidPad* pad)
{
    UINT bytes = 0;
    if (hid->api.deviceInfo(pad->device, RIDI_PREPARSEDDATA, nullptr, &bytes) != 0 || bytes == 0)
    {
        return false;
    }
    pad->preparsed = mwinAllocate(&hid->context->allocator, bytes, alignof(max_align_t));
    pad->preparsedBytes = bytes;
    return pad->preparsed != nullptr &&
           hid->api.deviceInfo(pad->device, RIDI_PREPARSEDDATA, pad->preparsed, &bytes) ==
               pad->preparsedBytes;
}

void mwinWin32HidArrive(mwinWin32Hid* hid, HANDLE device, uint64_t timeNs)
{
    RID_DEVICE_INFO device_info;
    wchar_t path[PATH_UNITS];
    mwinHidPad* pad = Find(hid, nullptr);
    if (hid->api.getCaps == nullptr || device == nullptr || Find(hid, device) != nullptr ||
        !IsPad(hid, device, &device_info, path))
    {
        return;
    }
    if (pad == nullptr)
    {
        hid->refused = true;
        return;
    }
    pad->device = device;
    if (!KeepParserData(hid, pad) || !ReadControls(hid, pad))
    {
        Release(hid, pad);
        return;
    }
    const RID_DEVICE_INFO_HID* facts = &device_info.hid;
    const mwinPadDatabase* database = &mwinWindowsPadDatabase;
    const mwinPadMapping* mapping =
        mwinFindPadMapping(database, BUS_USB, (uint16_t)facts->dwVendorId,
                           (uint16_t)facts->dwProductId, (uint16_t)facts->dwVersionNumber);
    mwinPadControls* controls = &pad->hid.controls;
    controls->mapping = mapping;
    controls->halves = mapping != nullptr && mapping->halves != 0
                           ? database->halves[mapping->halves - 1]
                           : nullptr;
    uint32_t raw = controls->axisCount + 2 * controls->hatCount;
    mwinGamepadInfo info = {.vendor = (uint16_t)facts->dwVendorId,
                            .product = (uint16_t)facts->dwProductId,
                            .mapped = mapping != nullptr,
                            .rawButtonCount = controls->buttonCount,
                            .rawAxisCount = (uint32_t)raw,
                            .battery = -1};
    NameOf(hid, path, &info);
    int32_t slot = mwinAddGamepad(hid->context, &info, timeNs);
    if (slot < 0)
    {
        // Every slot is taken, or held by a pad whose removal the program
        // has not read.
        Release(hid, pad);
        hid->refused = true;
        return;
    }
    pad->slot = (uint32_t)slot;
}

void mwinWin32HidFind(mwinWin32Hid* hid, uint64_t timeNs)
{
    RAWINPUTDEVICELIST list[128];
    UINT count = sizeof(list) / sizeof(list[0]);
    UINT found = hid->api.deviceList != nullptr
                     ? hid->api.deviceList(list, &count, sizeof(RAWINPUTDEVICELIST))
                     : (UINT)-1;
    for (UINT i = 0; found != (UINT)-1 && i < found; i++)
    {
        if (list[i].dwType == RIM_TYPEHID)
        {
            mwinWin32HidArrive(hid, list[i].hDevice, timeNs);
        }
    }
}

void mwinWin32HidPump(mwinWin32Hid* hid, uint64_t timeNs)
{
    if (!hid->refused || Find(hid, nullptr) == nullptr)
    {
        return;
    }
    const mwinContext* context = hid->context;
    for (uint32_t i = 0; i < context->limits.gamepads; i++)
    {
        if (context->gamepads[i].status == mwin_slotFree)
        {
            hid->refused = false;
            mwinWin32HidFind(hid, timeNs);
            return;
        }
    }
}

void mwinWin32HidRemove(mwinWin32Hid* hid, HANDLE device, uint64_t timeNs)
{
    mwinHidPad* pad = device != nullptr ? Find(hid, device) : nullptr;
    if (pad != nullptr)
    {
        mwinRemoveGamepad(hid->context, pad->slot, timeNs);
        Release(hid, pad);
    }
}

// One input report: the buttons down, and each axis's and hat's value.
static void Parse(mwinWin32Hid* hid, mwinHidPad* pad, BYTE* report, ULONG length)
{
    const mwinHidApi* api = &hid->api;
    const mwinPadControls* controls = &pad->hid.controls;
    ULONG count = MWIN_WIN32_HID_DOWN;
    if (api->usages(HidP_Input, HID_USAGE_PAGE_BUTTON, 0, hid->down, &count, pad->preparsed,
                    (PCHAR)report, length) == HIDP_STATUS_SUCCESS)
    {
        mwinHidSetButtons(&pad->hid, hid->down,
                          count < MWIN_WIN32_HID_DOWN ? count : MWIN_WIN32_HID_DOWN);
    }
    for (uint32_t i = 0; i < (uint32_t)controls->axisCount + controls->hatCount; i++)
    {
        bool axis = i < controls->axisCount;
        USAGE usage = axis ? pad->hid.axes[i].usage : pad->hid.hats[i - controls->axisCount].usage;
        ULONG value = 0;
        if (api->usageValue(HidP_Input, HID_USAGE_PAGE_GENERIC, 0, usage, &value, pad->preparsed,
                            (PCHAR)report, length) == HIDP_STATUS_SUCCESS)
        {
            mwinHidSetValue(&pad->hid, i, value);
        }
    }
}

void mwinWin32HidInput(mwinWin32Hid* hid, HRAWINPUT input, uint64_t timeNs)
{
    union
    {
        RAWINPUT raw;
        BYTE bytes[MWIN_WIN32_HID_INPUT_BYTES];
    } data;
    UINT size = sizeof(data);
    if (hid->api.inputData == nullptr ||
        hid->api.inputData(input, RID_INPUT, &data, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1 ||
        data.raw.header.dwType != RIM_TYPEHID)
    {
        return;
    }
    mwinHidPad* pad = Find(hid, data.raw.header.hDevice);
    const RAWHID* reports = &data.raw.data.hid;
    size_t offset = offsetof(RAWINPUT, data.hid.bRawData);
    uint32_t count =
        mwinHidReports(size > offset ? size - offset : 0, reports->dwCount, reports->dwSizeHid);
    for (uint32_t i = 0; pad != nullptr && i < count; i++)
    {
        Parse(hid, pad, &data.bytes[offset + (size_t)i * reports->dwSizeHid], reports->dwSizeHid);
        mwinPostPadControls(hid->context, pad->slot, &pad->hid.controls, timeNs);
    }
}

void mwinWin32HidStop(mwinWin32Hid* hid)
{
    for (size_t i = 0; i < MWIN_WIN32_HID_PADS && hid->context != nullptr; i++)
    {
        Release(hid, &hid->pads[i]);
    }
    if (hid->api.library != nullptr)
    {
        (void)FreeLibrary(hid->api.library);
    }
    hid->api = (mwinHidApi){0};
}
