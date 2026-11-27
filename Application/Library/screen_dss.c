#include "lcd.h"
#include <stdio.h>
#include <string.h>
#include "screens.h"
#include "image_data.h"
#include "main.h"
#include "config_store.h"
#include "link_monitor.h"

#define ITEM_COUNT    8
/* Display order: device items first, then the motor's (editor item ids unchanged). */
static const uint8_t menuOrder[ITEM_COUNT] = {7, 6, 4, 5, 0, 1, 2, 3};
#define ROWS_PER_PAGE 4

extern SystemInfo_t systemInfo;

uint8_t indexOfSettingMenu;

static uint8_t menuIndex;

static void init(void);
static void render(void);
static void leftClicked(void);
static void rightClicked(void);
static void centerClicked(void);
static void rightPressed(void);
static void noAction(void);

Screen_t deviceSettingScreen = {
    0,
    init,
    render,
    leftClicked,
    rightClicked,
    centerClicked,
    noAction,
    noAction,
    noAction,
    rightPressed,
    noAction,
    noAction,
    noAction
};

/** @brief Select the first item next time the device setup menu opens. */
void ScrnDss_ResetSelection(void)
{
    menuIndex = 0;
}

static void init(void)
{
    /* Keep the row/page on editor return; reset only on fresh control entry. */
    char tag[16];

    ScrnCommon_SettingsMenuCreateStacked("");
    ScrnCommon_MotorTag(tag, sizeof(tag), systemInfo.curDevice, systemInfo.curModule);
    ScrnCommon_TitleSet("", tag, " Setup");
}

static void render(void)
{
    char *labels[] = {"Low-current alarm", "Alarm delay", "Lock", "Hide", "Delete device", "Motor name",
                      "Auto status interval", "Device name"};
    const MotorStorageData_t *module = ScrnCommon_CurrentMotor();
    uint8_t page = menuIndex / ROWS_PER_PAGE * ROWS_PER_PAGE;
    uint8_t item;
    uint8_t position;
    char value[32];

    ScrnCommon_SettingsMenuBegin(page);
    ScrnCommon_SettingsMenuPage(page, ITEM_COUNT);
    for (uint8_t row = 0; row < ROWS_PER_PAGE; row++)
    {
        position = page + row;
        value[0] = '\0';
        if (position >= ITEM_COUNT)
        {
            ScrnCommon_SettingsMenuRow(row, NULL, NULL, 0);
            continue;
        }
        item = menuOrder[position];
        switch (item)
        {
            case 0:
                sprintf(value, "%.2f A", module->alarmThreshold);
                break;
            case 1:
                sprintf(value, "%lu s", (unsigned long)module->alarmDelay);
                break;
            case 2:
                strcpy(value, module->locked ? "Yes" : "No");
                break;
            case 3:
                strcpy(value, module->hidden ? "Yes" : "No");
                break;
            case 4:
                strcpy(value, storageData.devices[systemInfo.curDevice].deleted ? "Yes" : "No");
                break;
            case 5:
                snprintf(value, sizeof(value), "%.19s", module->name);
                break;
            case 6:
                sprintf(value, "%u s", Link_GetAutoStatus(systemInfo.curDevice));
                break;
            case 7:
                snprintf(value, sizeof(value), "%.19s", ScrnCommon_DeviceName(systemInfo.curDevice));
                break;
            default:
                break;
        }
        ScrnCommon_SettingsMenuRow(row, labels[item], value, position == menuIndex);
    }
    ScrnCommon_SettingsMenuUpdate();
}

static void leftClicked(void)
{
    Main_SetBuzzerMode(eBuzzer_Mode_ShortBeep);
    if (menuIndex)
    {
        menuIndex--;
    }
}

static void rightClicked(void)
{
    Main_SetBuzzerMode(eBuzzer_Mode_ShortBeep);
    if (menuIndex + 1 < ITEM_COUNT)
    {
        menuIndex++;
    }
}

static void centerClicked(void)
{
    if (!ScrnEdss_CanEdit(menuOrder[menuIndex]))
    {
        Main_SetBuzzerMode(eBuzzer_Mode_LongBeep);
        return;
    }
    Main_SetBuzzerMode(eBuzzer_Mode_ShortBeep);
    indexOfSettingMenu = menuOrder[menuIndex];
    ScrnCommon_Switch(&editDeviceSettingScreen);
}

/* Long press on RIGHT returns to device control. */
static void rightPressed(void)
{
    Main_SetBuzzerMode(eBuzzer_Mode_ShortBeep);
    ScrnCommon_Switch(&deviceControlScreen);
}

static void noAction(void)
{
}
