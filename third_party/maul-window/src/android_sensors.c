// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Sirac Ozmen
//
// The device's motion on Android: the accelerometer, the gyroscope, the
// gravity sensor and the rotation vector, through the NDK's sensor
// manager. While a window asks (mwinFollowDeviceMotion, at every pump),
// an event queue on the main thread's looper takes their events between
// frames, and each is handed to the core as a reading of its one
// sensor. Android's sensors already use the contract's units and signs
// in the device's axes: m/s^2 with a device lying still reading +9.8 up,
// radians per second counter-clockwise, and a rotation vector that takes
// the device's axes to east, north and up. Their times count on the boot
// clock (elapsedRealtimeNanos), moved here onto CLOCK_MONOTONIC's. The
// display's rotation is read at every pump while they run. They stop
// when the activity stops, as no frame comes to stop them then.

#include "android.h"

#include <android/sensor.h>
#include <string.h>
#include <time.h>

// The period asked of each sensor: Android's game rate, 50 a second,
// which needs no permission.
#define PERIOD_US 20000

// The events taken at once from the queue.
#define BATCH 16

// The sensors read, in the order of their bits in mwinDeviceSensors.
static const int s_types[MWIN_ANDROID_SENSORS] = {
    ASENSOR_TYPE_ACCELEROMETER,
    ASENSOR_TYPE_GYROSCOPE,
    ASENSOR_TYPE_GRAVITY,
    ASENSOR_TYPE_ROTATION_VECTOR,
};

// The application's package, which the sensor manager asks for, as UTF-8
// in a buffer; empty when Java does not say.
static void PackageOf(mwinAndroidPlatform* platform, char* buffer, size_t capacity)
{
    buffer[0] = '\0';
    if (platform->activity == nullptr)
    {
        return;
    }
    JNIEnv* env = platform->java.env;
    jobject activity = platform->activity->clazz;
    jclass type = (*env)->GetObjectClass(env, activity);
    jmethodID method =
        type != nullptr ? (*env)->GetMethodID(env, type, "getPackageName", "()Ljava/lang/String;")
                        : nullptr;
    jstring name = method != nullptr ? (*env)->CallObjectMethod(env, activity, method) : nullptr;
    if (name != nullptr && !(*env)->ExceptionCheck(env))
    {
        jsize length = (*env)->GetStringUTFLength(env, name);
        if (length > 0 && (size_t)length < capacity)
        {
            (*env)->GetStringUTFRegion(env, name, 0, (*env)->GetStringLength(env, name), buffer);
            buffer[length] = '\0';
        }
    }
    (*env)->ExceptionClear(env);
    (*env)->DeleteLocalRef(env, name);
    (*env)->DeleteLocalRef(env, type);
}

// The sensor manager and the device's sensors, looked for once.
static void Find(mwinAndroidPlatform* platform)
{
    mwinAndroidSensors* sensors = &platform->sensors;
    if (sensors->looked)
    {
        return;
    }
    sensors->looked = true;
    char package[256];
    PackageOf(platform, package, sizeof package);
    sensors->manager = ASensorManager_getInstanceForPackage(package[0] != '\0' ? package : nullptr);
    for (int i = 0; i < MWIN_ANDROID_SENSORS && sensors->manager != nullptr; i++)
    {
        sensors->sensors[i] = ASensorManager_getDefaultSensor(sensors->manager, s_types[i]);
    }
}

MWIN_NODISCARD static bool HasAny(const mwinAndroidSensors* sensors)
{
    for (int i = 0; i < MWIN_ANDROID_SENSORS; i++)
    {
        if (sensors->sensors[i] != nullptr)
        {
            return true;
        }
    }
    return false;
}

mwinOutcome mwinAndroidSetDeviceMotion(mwinAndroidPlatform* platform, bool enabled)
{
    // Stopping needs nothing of the device; the pump stops the sensors.
    if (!enabled)
    {
        return mwin_outcomeDone;
    }
    Find(platform);
    return HasAny(&platform->sensors) ? mwin_outcomeDone : mwin_outcomeUnsupported;
}

static uint64_t Clock(clockid_t clock)
{
    struct timespec now;
    (void)clock_gettime(clock, &now);
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

// An event of a sensor read, as a reading of that one sensor.
static void Hand(mwinAndroidPlatform* platform, const ASensorEvent* event, uint64_t bootLead)
{
    mwinAndroidSensors* sensors = &platform->sensors;
    mwinMotionSample sample = {.quarterTurns = sensors->quarterTurns};
    switch (event->type)
    {
    case ASENSOR_TYPE_ACCELEROMETER:
        sample.sensors = mwin_sensorAcceleration;
        memcpy(sample.acceleration, event->data, sizeof sample.acceleration);
        break;
    case ASENSOR_TYPE_GYROSCOPE:
        sample.sensors = mwin_sensorRotationRate;
        memcpy(sample.rotationRate, event->data, sizeof sample.rotationRate);
        break;
    case ASENSOR_TYPE_GRAVITY:
        sample.sensors = mwin_sensorGravity;
        memcpy(sample.gravity, event->data, sizeof sample.gravity);
        break;
    case ASENSOR_TYPE_ROTATION_VECTOR:
        // x, y and z times the half angle's sine, and its cosine.
        sample.sensors = mwin_sensorAttitude;
        memcpy(sample.attitude, event->data, sizeof sample.attitude);
        break;
    default:
        return;
    }
    // The boot clock runs ahead of the monotonic one by the time asleep.
    uint64_t stamp = event->timestamp > 0 ? (uint64_t)event->timestamp : 0;
    sample.timeNs = stamp > bootLead ? stamp - bootLead : mwinAndroidNow();
    mwinPostDeviceMotion(platform->context, &sample);
}

// The queue has events: all of them taken, between frames.
static int OnSensors(int fd, int events, void* data)
{
    (void)fd;
    (void)events;
    mwinAndroidPlatform* platform = data;
    mwinAndroidSensors* sensors = &platform->sensors;
    if (sensors->queue == nullptr)
    {
        return 0;
    }
    uint64_t monotonic = Clock(CLOCK_MONOTONIC);
    uint64_t boot = Clock(CLOCK_BOOTTIME);
    uint64_t bootLead = boot > monotonic ? boot - monotonic : 0;
    ASensorEvent batch[BATCH];
    ssize_t count;
    while ((count = ASensorEventQueue_getEvents(sensors->queue, batch, BATCH)) > 0)
    {
        for (ssize_t i = 0; i < count; i++)
        {
            Hand(platform, &batch[i], bootLead);
        }
    }
    return 1;
}

static void Start(mwinAndroidPlatform* platform)
{
    mwinAndroidSensors* sensors = &platform->sensors;
    if (sensors->manager == nullptr || !HasAny(sensors))
    {
        return;
    }
    sensors->queue = ASensorManager_createEventQueue(sensors->manager, platform->looper,
                                                     ALOOPER_POLL_CALLBACK, OnSensors, platform);
    for (int i = 0; i < MWIN_ANDROID_SENSORS && sensors->queue != nullptr; i++)
    {
        const ASensor* sensor = sensors->sensors[i];
        if (sensor == nullptr)
        {
            continue;
        }
        int32_t least = ASensor_getMinDelay(sensor);
        int32_t period = least > PERIOD_US ? least : PERIOD_US;
        // A sensor that refuses is left out; the others still run.
        (void)ASensorEventQueue_registerSensor(sensors->queue, sensor, period, 0);
    }
}

void mwinAndroidStopSensors(mwinAndroidPlatform* platform)
{
    mwinAndroidSensors* sensors = &platform->sensors;
    if (sensors->queue != nullptr)
    {
        // Destroying the queue takes its sensors off it and its callback
        // off the looper.
        (void)ASensorManager_destroyEventQueue(sensors->manager, sensors->queue);
        sensors->queue = nullptr;
    }
}

void mwinAndroidPumpSensors(mwinAndroidPlatform* platform)
{
    bool wanted = mwinFollowDeviceMotion(platform->context) && platform->started;
    mwinAndroidSensors* sensors = &platform->sensors;
    if (wanted)
    {
        sensors->quarterTurns = mwinAndroidReadRotation(platform);
        if (sensors->queue == nullptr)
        {
            Start(platform);
        }
    }
    else
    {
        mwinAndroidStopSensors(platform);
    }
}
