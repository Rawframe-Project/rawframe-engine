// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// A HID gamepad's controls and reports.

#include "hid_controls.h"

#include <string.h>

// Generic Desktop's usages: the six axes from X, the sliders, and the
// hat switch.
#define USAGE_X      0x30
#define USAGE_RZ     0x35
#define USAGE_SLIDER 0x36
#define USAGE_WHEEL  0x38
#define USAGE_HAT    0x39

// A hat's eight steps from up, clockwise, as direction bits.
static const uint8_t s_hatBits[8] = {1, 1 | 2, 2, 2 | 4, 4, 4 | 8, 8, 8 | 1};

// The axes DirectInput numbers: the six from X, then two sliders.
#define DIRECT_AXES (USAGE_RZ - USAGE_X + 3)

// The distinct usages of a page, and the 64-bit words a set of them
// takes.
#define PAGE_USAGES 65536u
#define SET_WORDS   (PAGE_USAGES / 64u)

// How many usages of first to last lie in low to high: a device's range
// may span its whole page, so it is never walked usage by usage.
static uint32_t Overlap(uint32_t first, uint32_t last, uint32_t low, uint32_t high)
{
    uint32_t from = first > low ? first : low;
    uint32_t to = last < high ? last : high;
    return from <= to ? to - from + 1 : 0;
}

mwinHidRooms mwinHidMeasure(const mwinHidCap* buttons, size_t buttonCount, const mwinHidCap* values,
                            size_t valueCount)
{
    mwinHidRooms rooms = {0, DIRECT_AXES, 0};
    uint64_t usages = 0;
    for (size_t i = 0; i < buttonCount; i++)
    {
        bool button =
            buttons[i].page == MWIN_HID_PAGE_BUTTON && buttons[i].first <= buttons[i].last;
        usages += button ? (uint64_t)buttons[i].last - buttons[i].first + 1 : 0;
    }
    rooms.buttons = usages < PAGE_USAGES ? (uint32_t)usages : PAGE_USAGES;
    for (size_t i = 0; i < valueCount; i++)
    {
        if (values[i].page == MWIN_HID_PAGE_GENERIC)
        {
            rooms.axes += Overlap(values[i].first, values[i].last, USAGE_SLIDER, USAGE_WHEEL);
            rooms.hats += Overlap(values[i].first, values[i].last, USAGE_HAT, USAGE_HAT);
        }
    }
    return rooms;
}

// Puts the usages first to last in a set, a word at a time.
static void Mark(uint64_t* set, uint32_t first, uint32_t last)
{
    for (uint32_t usage = first; usage <= last;)
    {
        uint32_t bit = usage % 64u;
        uint32_t end = last - usage < 63u - bit ? last - usage + bit : 63u;
        uint64_t span = end - bit == 63u ? ~0ull : ((1ull << (end - bit + 1u)) - 1u) << bit;
        set[usage / 64u] |= span;
        usage += end - bit + 1u;
    }
}

void mwinHidAddButtons(mwinHidControls* hid, const mwinHidCap* caps, size_t count)
{
    // The usages as a set, those numbered already among them; a device
    // may give thousands of capabilities, each over the whole page.
    uint64_t set[SET_WORDS] = {0};
    uint32_t* numbered = &hid->controls.buttonCount;
    for (uint32_t i = 0; i < *numbered; i++)
    {
        Mark(set, hid->buttons[i], hid->buttons[i]);
    }
    for (size_t i = 0; i < count; i++)
    {
        if (caps[i].page == MWIN_HID_PAGE_BUTTON && caps[i].first <= caps[i].last)
        {
            Mark(set, caps[i].first, caps[i].last);
        }
    }
    // In order, each once, as many as the room holds.
    *numbered = 0;
    for (uint32_t word = 0; word < SET_WORDS && *numbered < hid->rooms.buttons; word++)
    {
        for (uint32_t bit = 0; set[word] != 0 && bit < 64u && *numbered < hid->rooms.buttons; bit++)
        {
            if ((set[word] >> bit & 1u) != 0)
            {
                hid->buttons[(*numbered)++] = (uint16_t)(word * 64u + bit);
            }
        }
    }
}

// A value control of a capability: a range whose maximum reads as
// negative is the unsigned range of its bits.
static mwinHidValue ValueOf(const mwinHidCap* caps, uint16_t usage)
{
    mwinHidValue value = {usage, caps->bits, caps->minimum, caps->maximum};
    if (value.maximum < value.minimum && value.bits < 32)
    {
        value.minimum = 0;
        value.maximum = (int32_t)((1u << value.bits) - 1);
    }
    return value;
}

void mwinHidAddValues(mwinHidControls* hid, const mwinHidCap* caps, size_t count)
{
    mwinHidValue axes[DIRECT_AXES] = {0};
    uint32_t sliders = 0;
    mwinPadControls* controls = &hid->controls;
    // DirectInput's eight first, then the sliders past its two: the
    // extra ones wait at the room's end, in order, until those are in.
    uint32_t extra = 0;
    uint32_t extraRoom = hid->rooms.axes > DIRECT_AXES ? hid->rooms.axes - DIRECT_AXES : 0;
    for (size_t i = 0; i < count; i++)
    {
        // Only X to the hat switch count: the range's overlap with them.
        uint32_t first = caps[i].first > USAGE_X ? caps[i].first : USAGE_X;
        uint32_t last = caps[i].last < USAGE_HAT ? caps[i].last : USAGE_HAT;
        for (uint32_t usage = first; caps[i].page == MWIN_HID_PAGE_GENERIC && usage <= last;
             usage++)
        {
            mwinHidValue value = ValueOf(&caps[i], (uint16_t)usage);
            if (usage >= USAGE_X && usage <= USAGE_RZ)
            {
                axes[usage - USAGE_X] = value;
            }
            else if (usage >= USAGE_SLIDER && usage <= USAGE_WHEEL && sliders < 2)
            {
                axes[USAGE_RZ - USAGE_X + 1 + sliders++] = value;
            }
            else if (usage >= USAGE_SLIDER && usage <= USAGE_WHEEL && extra < extraRoom)
            {
                hid->axes[hid->rooms.axes - extraRoom + extra++] = value;
            }
            else if (usage == USAGE_HAT && controls->hatCount < hid->rooms.hats)
            {
                hid->hats[controls->hatCount++] = value;
            }
        }
    }
    for (size_t i = 0; i < DIRECT_AXES && controls->axisCount < hid->rooms.axes; i++)
    {
        if (axes[i].usage != 0)
        {
            hid->axes[controls->axisCount++] = axes[i];
        }
    }
    // The extra ones moved down after DirectInput's, the room's end
    // having held them.
    memmove(&hid->axes[controls->axisCount], &hid->axes[hid->rooms.axes - extraRoom],
            extra * sizeof(mwinHidValue));
    controls->axisCount += extra;
}

void mwinHidSetButtons(mwinHidControls* hid, const uint16_t* down, size_t count)
{
    mwinPadControls* controls = &hid->controls;
    if (controls->buttonCount > 0)
    {
        memset(controls->buttons, 0, controls->buttonCount * sizeof(bool));
    }
    for (size_t i = 0; i < count; i++)
    {
        // The numbering keeps the usages in order: a report can list
        // thousands down.
        uint32_t low = 0;
        uint32_t high = controls->buttonCount;
        while (low < high)
        {
            uint32_t middle = low + (high - low) / 2;
            if (hid->buttons[middle] < down[i])
            {
                low = middle + 1;
            }
            else
            {
                high = middle;
            }
        }
        if (low < controls->buttonCount && hid->buttons[low] == down[i])
        {
            controls->buttons[low] = true;
        }
    }
}

// A value's bits as the signed number a range below 0 means.
static int32_t Extend(uint32_t bits, const mwinHidValue* control)
{
    if (control->minimum >= 0 || control->bits == 0 || control->bits >= 32)
    {
        return (int32_t)bits;
    }
    uint32_t sign = 1u << (control->bits - 1);
    bits &= (sign << 1) - 1;
    return (int32_t)(bits ^ sign) - (int32_t)sign;
}

static uint8_t HatBits(const mwinHidValue* hat, int32_t value)
{
    // In 64 bits: a device's logical range may span the whole of int32_t.
    int64_t steps = (int64_t)hat->maximum - hat->minimum + 1;
    if (value < hat->minimum || value > hat->maximum)
    {
        return 0;
    }
    return s_hatBits[((int64_t)value - hat->minimum) * 8 / steps];
}

void mwinHidSetValue(mwinHidControls* hid, uint32_t index, uint32_t bits)
{
    mwinPadControls* controls = &hid->controls;
    if (index < controls->axisCount)
    {
        const mwinHidValue* axis = &hid->axes[index];
        controls->axes[index] = mwinPadNormalize(Extend(bits, axis), axis->minimum, axis->maximum);
    }
    else if (index - controls->axisCount < controls->hatCount)
    {
        const mwinHidValue* hat = &hid->hats[index - controls->axisCount];
        controls->hats[index - controls->axisCount] = HatBits(hat, Extend(bits, hat));
    }
}

uint32_t mwinHidReports(size_t bytes, uint32_t count, uint32_t size)
{
    if (size == 0)
    {
        return 0;
    }
    size_t fit = bytes / size;
    return fit < count ? (uint32_t)fit : count;
}
