// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The system's preferences and facts, the preferred locales and the
// time zone, as the backend reports them.

#include "maul-window/system.h"

#include "core.h"

#include "maul-unicode/encoding.h"

#include <string.h>

static void PostGlobalType(mwinContext* context, mwinEventKind type, uint64_t timeNs)
{
    mwinEvent event = {0};
    event.kind = type;
    event.timeNs = timeNs;
    mwinPostGlobal(context, &event);
}

void mwinSetSystemFacts(mwinContext* context, const mwinSystemFacts* facts, uint64_t timeNs)
{
    const mwinSystemFacts* old = &context->facts;
    bool look = old->theme != facts->theme || old->hasAccent != facts->hasAccent ||
                (facts->hasAccent && old->accent != facts->accent) ||
                old->reducedMotion != facts->reducedMotion || old->textScale != facts->textScale;
    bool power = old->onBattery != facts->onBattery || old->lowPower != facts->lowPower;
    context->facts = *facts;
    if (look)
    {
        PostGlobalType(context, mwin_eventThemeChanged, timeNs);
    }
    if (power)
    {
        PostGlobalType(context, mwin_eventPowerChanged, timeNs);
    }
}

bool mwinSetLocales(mwinContext* context, const char* locales, size_t length, uint64_t timeNs)
{
    if (locales == nullptr && length != 0)
    {
        return false;
    }
    // A list past the limit keeps its leading tags that fit: up to the
    // last comma within the limit's bytes and one more.
    if (length > context->limits.localeBytes)
    {
        length = context->limits.localeBytes;
        while (length > 0 && locales[length] != ',')
        {
            length--;
        }
    }
    if (muniValidateUtf8(locales, length).status != muni_success)
    {
        return false;
    }
    if (length == context->localeLength &&
        (length == 0 || memcmp(context->locales, locales, length) == 0))
    {
        return true;
    }
    if (length > 0)
    {
        memcpy(context->locales, locales, length);
    }
    context->localeLength = (uint16_t)length;
    PostGlobalType(context, mwin_eventLocaleChanged, timeNs);
    return true;
}

// A part of an id begins with a letter, as every name of the time zone
// database does: "Etc/GMT+3", never "+3" or "..".
bool mwinIsTimeZoneId(const char* id, size_t length)
{
    if (id == nullptr || length == 0 || length > MWIN_TIME_ZONE_BYTES)
    {
        return false;
    }
    bool partBegins = true;
    for (size_t i = 0; i < length; i++)
    {
        char c = id[i];
        bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        bool other = (c >= '0' && c <= '9') || c == '_' || c == '+' || c == '-';
        if (c == '/' && !partBegins)
        {
            partBegins = true;
            continue;
        }
        if (!(letter || (other && !partBegins)))
        {
            return false;
        }
        partBegins = false;
    }
    return !partBegins;
}

void mwinSetTimeZone(mwinContext* context, const char* id, size_t length, uint64_t timeNs)
{
    if (!mwinIsTimeZoneId(id, length))
    {
        length = 0;
    }
    if (length == context->timeZoneLength &&
        (length == 0 || memcmp(context->timeZone, id, length) == 0))
    {
        return;
    }
    if (length > 0)
    {
        memcpy(context->timeZone, id, length);
    }
    context->timeZoneLength = (uint8_t)length;
    PostGlobalType(context, mwin_eventTimeZoneChanged, timeNs);
}

mwinResult mwinContext_GetSystemFacts(const mwinContext* context, mwinSystemFacts* factsOut)
{
    mwinClearOut(factsOut, sizeof *factsOut);
    if (context == nullptr || factsOut == nullptr)
    {
        return mwinMisuse(context);
    }
    *factsOut = context->facts;
    return mwin_success;
}

mwinResult mwinContext_GetPreferredLocales(const mwinContext* context, char* bufferOut,
                                           size_t capacity, size_t* lengthOut)
{
    mwinClearOut(lengthOut, sizeof *lengthOut);
    if (context == nullptr || lengthOut == nullptr || (bufferOut == nullptr && capacity != 0))
    {
        return mwinClearOnFailure(mwinMisuse(context), bufferOut, capacity);
    }
    size_t length = context->localeLength;
    return mwinClearOnFailure(
        mwinGiveBytes(context->locales, length, bufferOut, capacity, lengthOut), bufferOut,
        capacity);
}

mwinResult mwinContext_GetTimeZone(const mwinContext* context, char* bufferOut, size_t capacity,
                                   size_t* lengthOut)
{
    mwinClearOut(lengthOut, sizeof *lengthOut);
    if (context == nullptr || lengthOut == nullptr || (bufferOut == nullptr && capacity != 0))
    {
        return mwinClearOnFailure(mwinMisuse(context), bufferOut, capacity);
    }
    return mwinClearOnFailure(
        mwinGiveBytes(context->timeZone, context->timeZoneLength, bufferOut, capacity, lengthOut),
        bufferOut, capacity);
}
