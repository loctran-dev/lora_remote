#include "alarm_monitor.h"
#include "config_store.h"
#include "main.h"
#include "power_sleep.h"
#include "screens.h"
#include <string.h>

extern DeviceInfo_t devicesInfo[MAXIMUM_DEVICE];
extern MotorData_t motorsData[MAXIMUM_MOTOR];

#define BUZZER_REFRESH_MS 1000u /* re-assert the alarm tone; a button beep stops it */

Alarm_Stats_t alarmStats = {0, 0, 0, '-', 0, 0};

static Alarm_Entry_t queue[ALARM_QUEUE_SIZE];
static uint8_t queued;
static uint8_t sounding;
static uint32_t soundTick;

static void enqueue(uint8_t device, uint8_t module);
static void markCleared(uint8_t device, uint8_t module);
static void clearAlarm(uint8_t device, uint8_t module, MotorData_t *motor, uint8_t by);
static uint8_t screenLocked(void);
static void sound(uint8_t on, uint32_t now);

/**
 * @brief  Handle a CMD_ALARM_MESSAGE for one motor.
 *
 * ALARM_CLEARED clears an active alarm (C). Any other code (0 = unknown, from
 * older devices) raises the alarm if it is not active yet; repeats of an active
 * alarm only refresh the silence timer. A hidden motor's alarm is recorded but
 * raises nothing.
 *
 * @param  device   Device index.
 * @param  module   Module index.
 * @param  code     Alarm_Name_e value from the device.
 * @param  devTime  Device time of the alarm start.
 * @param  now      RTOS tick [ms].
 */
void Alarm_Report(uint8_t device, uint8_t module, uint8_t code, uint32_t devTime, uint32_t now)
{
    MotorData_t *motor = Main_MotorState(device, module);
    const MotorStorageData_t *config = Config_Motor(device, module);

    if (motor == NULL || config == NULL)
    {
        return;
    }
    if (code == eAlarm_Name_Cleared)
    {
        if (motor->alarmReported)
        {
            clearAlarm(device, module, motor, 'C');
        }
        return;
    }
    motor->alarmRxTick = now;
    if (motor->alarmReported)
    {
        return; /* a repeat: keep the start code and time */
    }
    motor->alarmReported = 1;
    motor->alarmCode = (Alarm_Name_e)code;
    motor->alarmDevTime = devTime;
    if (config->hidden)
    {
        return;
    }
    if (motor->alarmAutoClearTick && (uint32_t)(now - motor->alarmAutoClearTick) < ALARM_RETURN_QUIET_MS)
    {
        return; /* returned soon after the fallback cleared it: probably lost repeats */
    }
    enqueue(device, module);
    Power_WakeForError();
}

/**
 * @brief  Run the silence fallback and drive the alarm screen and buzzer.
 * @param  now  RTOS tick [ms].
 * @note   Called by systemTask after the buttons are handled.
 */
void Alarm_Tick(uint32_t now)
{
    for (uint8_t slot = 0; slot < MAXIMUM_MOTOR; slot++)
    {
        const MotorStorageData_t *config = &storageData.motors[slot];
        MotorData_t *motor = &motorsData[slot];

        if (config->device == MOTOR_SLOT_FREE || !motor->alarmReported ||
            devicesInfo[config->device].linkLost)
        {
            continue;
        }
        if ((uint32_t)(now - motor->alarmRxTick) >= ALARM_SILENCE_CLEAR_MS)
        {
            clearAlarm(config->device, config->module, motor, 'A');
            motor->alarmAutoClearTick = now ? now : 1;
        }
    }

    /* Drop alarms whose motor is gone (device deleted). */
    while (queued && Config_Motor(queue[0].device, queue[0].module) == NULL)
    {
        Alarm_Acknowledge(NULL);
    }
    if (!queued)
    {
        sound(0, now);
        return;
    }
    if (currentScreen != &alarmScreen && !screenLocked())
    {
        ScrnAs_Open();
    }
    sound(!queue[0].cleared, now);
}

/** @brief Alarms waiting for acknowledgement. */
uint8_t Alarm_Count(void)
{
    return queued;
}

/** @brief The alarm to show, or NULL if none is waiting. */
const Alarm_Entry_t *Alarm_Head(void)
{
    return queued ? &queue[0] : NULL;
}

/**
 * @brief  Acknowledge the alarm on screen and move to the next one.
 * @param  acknowledged  Receives the acknowledged alarm; may be NULL.
 * @return 1 if an alarm was acknowledged, 0 if none was waiting.
 * @note   Does not clear MotorData_t.alarmReported: that waits for the device.
 */
uint8_t Alarm_Acknowledge(Alarm_Entry_t *acknowledged)
{
    if (!queued)
    {
        return 0;
    }
    if (acknowledged)
    {
        *acknowledged = queue[0];
    }
    memmove(&queue[0], &queue[1], (queued - 1) * sizeof(queue[0]));
    queued--;
    if (!queued || queue[0].cleared)
    {
        sound(0, 0);
    }
    return 1;
}

static void enqueue(uint8_t device, uint8_t module)
{
    for (uint8_t i = 0; i < queued; i++)
    {
        if (queue[i].device == device && queue[i].module == module)
        {
            queue[i].cleared = 0; /* raised again before it was acknowledged */
            return;
        }
    }
    if (queued < ALARM_QUEUE_SIZE)
    {
        queue[queued].device = device;
        queue[queued].module = module;
        queue[queued].cleared = 0;
        queued++;
        alarmStats.raised++;
    }
}

static void markCleared(uint8_t device, uint8_t module)
{
    for (uint8_t i = 0; i < queued; i++)
    {
        if (queue[i].device == device && queue[i].module == module)
        {
            queue[i].cleared = 1;
        }
    }
}

/* End an active alarm; the queued screen stays until acknowledged, marked "Cleared". */
static void clearAlarm(uint8_t device, uint8_t module, MotorData_t *motor, uint8_t by)
{
    motor->alarmReported = 0;
    markCleared(device, module);
    if (by == 'C')
    {
        alarmStats.clearedC++;
    }
    else
    {
        alarmStats.clearedA++;
    }
    alarmStats.lastBy = by;
    alarmStats.lastDevice = device;
    alarmStats.lastModule = module;
}

/* An editor, pairing or a timer edit is open: do not switch screens under the user. */
static uint8_t screenLocked(void)
{
    return currentScreen == &editDeviceSettingScreen || currentScreen == &editGeneralSettingScreen ||
        currentScreen == &dateTimeScreen || currentScreen == &devicePairingScreen ||
        ScrnDcs_IsScheduleEditing();
}

/* Continuous alarm tone on/off; re-asserted every BUZZER_REFRESH_MS while on. */
static void sound(uint8_t on, uint32_t now)
{
    if (on)
    {
        if (!sounding || (uint32_t)(now - soundTick) >= BUZZER_REFRESH_MS)
        {
            Main_SetBuzzerMode(eBuzzer_Mode_AlarmLong);
            sounding = 1;
            soundTick = now;
        }
    }
    else if (sounding)
    {
        Main_SetBuzzerMode(eBuzzer_Mode_Off);
        sounding = 0;
    }
}
