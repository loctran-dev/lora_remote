/**
 * @file    alarm_monitor.h
 * @brief   Motor alarms: the queue behind the alarm screen and clearing (KI-17).
 *
 * A device reports an alarm with CMD_ALARM_MESSAGE and repeats it about every
 * 15 s while it lasts. A new alarm of a visible motor is queued; Alarm_Tick()
 * opens the alarm screen (alarmScreen) for the first queued alarm, unless an
 * editor or pairing is open, and keeps the buzzer sounding until the user
 * acknowledges it with CENTER. Queued alarms are shown one by one.
 *
 * An alarm stays active (MotorData_t.alarmReported, "ALARM" on the control
 * screen) until it is cleared:
 * - C: the device sends ALARM_CLEARED (0x80) for that module;
 * - A (fallback): no alarm message for that motor for ALARM_SILENCE_CLEAR_MS
 *   while its link is up. Keep this well above the device's 15 s repeat.
 * An alarm that returns within ALARM_RETURN_QUIET_MS after A cleared it only
 * sets "ALARM" again, without the screen or buzzer.
 *
 * A lost link of a visible device is queued the same way, as a device-level
 * entry (module ALARM_MODULE_LINK): same screen, buzzer and acknowledgement;
 * when the link returns first the entry is marked cleared ("LINK BACK").
 * After the acknowledgement device control shows "No link" until it returns.
 *
 * @defgroup alarm Alarm monitor
 * @{
 */
#ifndef ALARM_MONITOR_H
#define ALARM_MONITOR_H
#include <stdint.h>

#define ALARM_QUEUE_SIZE       8u       ///< Alarms waiting for acknowledgement.
#define ALARM_SILENCE_CLEAR_MS 75000u   ///< Fallback A: silence that clears an alarm [ms] (device repeats every 15 s).
#define ALARM_RETURN_QUIET_MS  300000u  ///< After A cleared an alarm, its return raises no screen for this long [ms].
#define ALARM_MODULE_LINK      0xFFu    ///< Alarm_Entry_t.module of a lost link (the whole device).

/** @brief One alarm waiting for acknowledgement. */
typedef struct
{
    uint8_t device;  ///< Device index.
    uint8_t module;  ///< Module index.
    uint8_t cleared; ///< The alarm cleared before it was acknowledged.
    uint32_t time;   ///< Lost link: remote time it was lost (motor alarms use alarmDevTime).
} Alarm_Entry_t;

/** @brief Counters shown on the USB console (ALARM command). */
typedef struct
{
    uint32_t raised;    ///< Alarms queued for the alarm screen.
    uint32_t clearedC;  ///< Cleared by ALARM_CLEARED from the device.
    uint32_t clearedA;  ///< Cleared by the silence fallback.
    uint8_t lastBy;     ///< 'C', 'A' or '-' for the last clear.
    uint8_t lastDevice; ///< Device of the last clear.
    uint8_t lastModule; ///< Module of the last clear.
    uint32_t linkLostCount; ///< Lost links queued for the alarm screen.
    uint32_t linkBackCount; ///< Of those, links that returned before the acknowledgement.
} Alarm_Stats_t;

extern Alarm_Stats_t alarmStats;

void Alarm_Report(uint8_t device, uint8_t module, uint8_t code, uint32_t devTime, uint32_t now);
void Alarm_Tick(uint32_t now);
void Alarm_ReportLinkLost(uint8_t device, uint32_t time);
void Alarm_ReportLinkBack(uint8_t device);
uint8_t Alarm_Count(void);
const Alarm_Entry_t *Alarm_Head(void);
uint8_t Alarm_Acknowledge(Alarm_Entry_t *acknowledged);

#endif
/** @} */
