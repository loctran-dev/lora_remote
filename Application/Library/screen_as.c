#include "alarm_monitor.h"
#include "config_store.h"
#include "lcd.h"
#include "main.h"
#include "screens.h"
#include "utility.h"
#include <stdio.h>
#include <string.h>

extern SystemInfo_t systemInfo;

static Screen_t *returnScreen;

static void init(void);
static void render(void);
static void centerClicked(void);
static void noAction(void);
static void windowCallback(UG_MESSAGE *message);
static void createText(UG_TEXTBOX *box, uint8_t id, int x, int y, int xe, int ye, char *text, UG_COLOR bg);
static const char *alarmName(uint8_t code);

/* The first queued alarm (alarm_monitor.c); CENTER acknowledges it and shows the next. */
Screen_t alarmScreen = {
    0,
    init,
    render,
    noAction,
    noAction,
    centerClicked,
    noAction,
    noAction,
    noAction,
    noAction,
    noAction,
    noAction,
    noAction
};

/**
 * @brief  Show the first queued alarm over the current screen.
 * @note   Called by Alarm_Tick(); the screen it replaces is restored after the
 *         last alarm is acknowledged (device control then shows that motor).
 */
void ScrnAs_Open(void)
{
    if (currentScreen != &alarmScreen)
    {
        returnScreen = currentScreen;
    }
    ScrnCommon_Switch(&alarmScreen);
}

static void init(void)
{
    UG_WindowCreate(&window_1, obj_buff_wnd_1, MAX_OBJECTS, windowCallback);
    UG_WindowSetStyle(&window_1, WND_STYLE_HIDE_TITLE);
    UG_WindowSetTitleHeight(&window_1, 0);
    UG_WindowSetBackColor(&window_1, C_BLACK);
    UG_WindowSetXStart(&window_1, 0);
    UG_WindowSetYStart(&window_1, 0);
    UG_WindowSetXEnd(&window_1, 127);
    UG_WindowSetYEnd(&window_1, 159);
    ScrnCommon_StatusBarCreate();

    createText(&textbox_6, TXB_ID_5, 0, 20, 87, 37, " ALARM", C_RED);
    createText(&textbox_7, TXB_ID_6, 88, 20, 127, 37, "", C_RED);
    UG_TextboxSetAlignment(&window_1, TXB_ID_6, ALIGN_CENTER_RIGHT);
    ScrnCommon_TitleCreate(0, 44, 125, 55, C_BLACK);                        /* D1.M2.<motor> */
    createText(&textbox_9, TXB_ID_8, 2, 62, 125, 73, "", C_BLACK);         /* alarm type */
    UG_TextboxSetForeColor(&window_1, TXB_ID_8, C_YELLOW);
    createText(&textbox_10, TXB_ID_9, 2, 82, 125, 93, "Started:", C_BLACK);
    createText(&textbox_11, TXB_ID_10, 2, 96, 125, 107, "", C_BLACK);      /* start time */
    UG_TextboxSetForeColor(&window_1, TXB_ID_10, C_CYAN);
    createText(&textbox_12, 11, 2, 116, 125, 127, "", C_BLACK);            /* "CLEARED" */
    UG_TextboxSetForeColor(&window_1, 11, C_GREEN);

    createText(&textbox_3, TXB_ID_2, 0, 144, 43, 159, "", C_RED);
    createText(&textbox_4, TXB_ID_3, 44, 144, 83, 159, "OK", C_RED);
    UG_TextboxSetAlignment(&window_1, TXB_ID_3, ALIGN_CENTER);
    createText(&textbox_5, TXB_ID_4, 84, 144, 127, 159, "", C_RED);
    UG_WindowShow(&window_1);
    render();
}

static void render(void)
{
    const Alarm_Entry_t *entry = Alarm_Head();
    const MotorData_t *motor;
    uint8_t link;
    uint32_t start;
    RTC_TimeTypeDef time;
    RTC_DateTypeDef date;
    char text[48];

    ScrnCommon_StatusBarUpdate();
    if (entry == NULL)
    {
        return;
    }
    link = entry->module == ALARM_MODULE_LINK;
    motor = link ? NULL : Main_MotorState(entry->device, entry->module);
    start = link ? entry->time : motor ? motor->alarmDevTime : 0;

    snprintf(text, sizeof(text), Alarm_Count() > 1 ? "1/%u " : "", Alarm_Count());
    UG_TextboxSetText(&window_1, TXB_ID_6, text);
    if (link)
    {
        ScrnCommon_DeviceTag(text, sizeof(text), entry->device);
        strcat(text, ".");
        ScrnCommon_TitleSet("", text, ScrnCommon_DeviceName(entry->device));
    }
    else
    {
        ScrnCommon_MotorTag(text, sizeof(text), entry->device, entry->module);
        strcat(text, ".");
        ScrnCommon_TitleSet("", text, ScrnCommon_MotorName(entry->device, entry->module));
    }
    UG_TextboxSetText(&window_1, TXB_ID_8, link ? "No link" : (char *)alarmName(motor ? motor->alarmCode : 0));
    UG_TextboxSetText(&window_1, TXB_ID_9, link ? "Since:" : "Started:");
    if (start < 1704067200u)
    {
        strcpy(text, "Time unknown");
    }
    else
    {
        Util_ConvertTimestampToRTC(start, &time, &date);
        snprintf(text, sizeof(text), "%02u/%02u/%02u %02u:%02u:%02u", date.Date, date.Month, date.Year,
            time.Hours, time.Minutes, time.Seconds);
    }
    UG_TextboxSetText(&window_1, TXB_ID_10, text);
    UG_TextboxSetText(&window_1, 11, !entry->cleared ? "" : link ? "LINK BACK" : "CLEARED");
    UG_Update();
}

/* Acknowledge: show the next alarm, or go back (device control shows the alarmed motor). */
static void centerClicked(void)
{
    Alarm_Entry_t acknowledged;

    Main_SetBuzzerMode(eBuzzer_Mode_ShortBeep);
    if (!Alarm_Acknowledge(&acknowledged))
    {
        ScrnCommon_Switch(returnScreen ? returnScreen : &deviceControlScreen);
        return;
    }
    if (Alarm_Count())
    {
        ScrnCommon_Switch(&alarmScreen);
        return;
    }
    if (returnScreen == NULL || returnScreen == &deviceControlScreen)
    {
        /* A lost link names no motor: keep the motor if it is already that device's. */
        if (acknowledged.module != ALARM_MODULE_LINK)
        {
            systemInfo.curModule = acknowledged.module;
        }
        else if (systemInfo.curDevice != acknowledged.device)
        {
            systemInfo.curModule = 0;
        }
        systemInfo.curDevice = acknowledged.device;
        ScrnCommon_EnsureVisibleDevice();
        returnScreen = &deviceControlScreen;
    }
    ScrnCommon_Switch(returnScreen);
}

static void noAction(void)
{
}

static void windowCallback(UG_MESSAGE *message)
{
    (void)message;
}

static void createText(UG_TEXTBOX *box, uint8_t id, int x, int y, int xe, int ye, char *text, UG_COLOR bg)
{
    UG_TextboxCreate(&window_1, box, id, x, y, xe, ye);
    UG_TextboxSetFont(&window_1, id, DEFAULT_FONT);
    UG_TextboxSetText(&window_1, id, text);
    UG_TextboxSetBackColor(&window_1, id, bg);
    UG_TextboxSetForeColor(&window_1, id, C_WHITE);
    UG_TextboxSetAlignment(&window_1, id, ALIGN_CENTER_LEFT);
}

static const char *alarmName(uint8_t code)
{
    switch (code)
    {
        case eAlarm_Name_LostInputPower:
            return "Lost input power";
        case eAlarm_Name_LostMotorPower:
            return "Lost motor power";
        case eAlarm_Name_DiffMotorCurrentPhase:
            return "Phase currents differ";
        case eAlarm_Name_LowCurrent:
            return "Low current";
        default:
            return "Alarm (type unknown)";
    }
}
