#include "link_monitor.h"
#include "lcd.h"
#include <stdio.h>
#include <string.h>
#include "screens.h"
#include "image_data.h"
#include "main.h"
#include "config_store.h"
#include "cmsis_os.h"

#define INFO_ITEMS   9   /* device rows first, then the motor's */
#define VISIBLE_ROWS 7   /* LEFT/RIGHT scroll through INFO_ITEMS */
#define ROW_PITCH    14

extern SystemInfo_t systemInfo;
extern DeviceInfo_t devicesInfo[MAXIMUM_DEVICE];

static void init(void);
static void render(void);
static void leftClicked(void);
static void rightClicked(void);
static void centerClicked(void);
static void leftPressed(void);
static void rightPressed(void);
static void noAction(void);
static void windowCallback(UG_MESSAGE *message);
static void createText(UG_TEXTBOX *box, uint8_t id, int x, int y, int xe, int ye, char *text);

static uint8_t firstItem; /* index of the item in the top row */

/* Read-only device and motor information. LEFT/RIGHT scroll, CENTER opens this
   device's history, hold RIGHT goes back. */
Screen_t deviceMonitorScreen = {
    0,
    init,
    render,
    leftClicked,
    rightClicked,
    centerClicked,
    noAction,
    noAction,
    leftPressed,
    rightPressed,
    noAction,
    noAction,
    noAction
};

static void init(void)
{
    UG_TEXTBOX *labels[] = {&textbox_7, &textbox_9, &textbox_11, &textbox_13, &textbox_15, &textbox_17,
                            &textbox_19};
    UG_TEXTBOX *values[] = {&textbox_8, &textbox_10, &textbox_12, &textbox_14, &textbox_16, &textbox_18,
                            &textbox_20};
    int y;

    firstItem = 0;

    /* Window, status bar and title. */
    UG_WindowCreate(&window_1, obj_buff_wnd_1, MAX_OBJECTS, windowCallback);
    UG_WindowSetStyle(&window_1, WND_STYLE_HIDE_TITLE);
    UG_WindowSetTitleHeight(&window_1, 0);
    UG_WindowSetBackColor(&window_1, C_BLACK);
    UG_WindowSetXStart(&window_1, 0);
    UG_WindowSetYStart(&window_1, 0);
    UG_WindowSetXEnd(&window_1, 127);
    UG_WindowSetYEnd(&window_1, 159);
    ScrnCommon_StatusBarCreate();
    createText(&textbox_6, 5, 0, 20, 127, 37, "Device info");
    UG_TextboxSetBackColor(&window_1, 5, C_DARK_SLATE_BLUE);
    UG_TextboxSetScrollEnabled(&window_1, 5, 1);

    /* Label/value rows. */
    for (uint8_t row = 0; row < VISIBLE_ROWS; row++)
    {
        y = 42 + row * ROW_PITCH;
        createText(labels[row], 6 + row * 2, 3, y, 55, y + 11, "");
        createText(values[row], 7 + row * 2, 57, y, 124, y + 11, "--");
        UG_TextboxSetAlignment(&window_1, 7 + row * 2, ALIGN_CENTER_RIGHT);
        UG_TextboxSetForeColor(&window_1, 7 + row * 2, C_CYAN);
        UG_TextboxSetScrollEnabled(&window_1, 7 + row * 2, 1); /* a long name scrolls */
    }

    /* Button labels. */
    createText(&textbox_3, 2, 0, 144, 35, 159, "Up");
    createText(&textbox_4, 3, 36, 144, 91, 159, "Hist");
    createText(&textbox_5, 4, 92, 144, 127, 159, "Down");
    for (uint8_t id = 2; id <= 4; id++)
    {
        UG_TextboxSetBackColor(&window_1, id, C_RED);
    }
    UG_TextboxSetAlignment(&window_1, 3, ALIGN_CENTER);
    UG_TextboxSetAlignment(&window_1, 4, ALIGN_CENTER_RIGHT);
    UG_WindowShow(&window_1);
}

static void render(void)
{
    static const char *const names[INFO_ITEMS] = {"Device", "Serial", "Node", "Type", "Modules", "RSSI", "Last RX",
                                            "Motor", "Module"};
    char values[INFO_ITEMS][24];
    char text[40];
    uint8_t id = systemInfo.curDevice;
    DeviceInfo_t *device;
    uint8_t module;
    uint32_t seconds;

    ScrnCommon_StatusBarUpdate();
    if (id >= MAXIMUM_DEVICE || storageData.devices[id].deleted)
    {
        UG_TextboxSetText(&window_1, 5, "No paired device");
        for (uint8_t row = 0; row < VISIBLE_ROWS; row++)
        {
            UG_TextboxSetText(&window_1, 6 + row * 2, (char *)names[firstItem + row]);
            UG_TextboxSetText(&window_1, 7 + row * 2, "--");
        }
        UG_Update();
        return;
    }

    /* Title and identity. */
    device = &devicesInfo[id];
    module = systemInfo.curModule;
    if (module >= MAXIMUM_MODULE)
    {
        module = 0;
    }
    snprintf(text, sizeof(text), " D%u|M%u Info", device->index + 1, module + 1);
    UG_TextboxSetText(&window_1, 5, text);
    /* Device. */
    snprintf(values[0], sizeof(values[0]), "%.19s", ScrnCommon_DeviceName(id));
    snprintf(values[1], sizeof(values[1]), "0x%08lX", (unsigned long)storageData.devices[id].factoryInfo.serial);
    snprintf(values[2], sizeof(values[2]), "0x%02X", storageData.devices[id].nodeId);
    snprintf(values[3], sizeof(values[3]), "%c", storageData.devices[id].factoryInfo.typeChar);
    snprintf(values[4], sizeof(values[4]), "%u", storageData.devices[id].factoryInfo.moduleCount);
    snprintf(values[5], sizeof(values[5]), "%d dBm", device->rssi);
    /* Motor. */
    snprintf(values[7], sizeof(values[7]), "%.19s", ScrnCommon_MotorName(id, module));
    snprintf(values[8], sizeof(values[8]), "%u", module + 1);

    /* Age of the last packet. RTC can be edited; the link supervisor's monotonic age cannot underflow. */
    seconds = Link_Now() - linkDevices[id].lastRx;
    if (seconds < 100)
    {
        snprintf(text, sizeof(text), "%lu s", (unsigned long)seconds);
    }
    else if (seconds / 60 < 100)
    {
        snprintf(text, sizeof(text), "%lu min", (unsigned long)(seconds / 60));
    }
    else if (seconds / 3600 < 100)
    {
        snprintf(text, sizeof(text), "%lu h", (unsigned long)(seconds / 3600));
    }
    else
    {
        snprintf(text, sizeof(text), "%lu d", (unsigned long)(seconds / 86400));
    }
    snprintf(values[6], sizeof(values[6]), "%s", text);

    /* The visible window of the list. */
    for (uint8_t row = 0; row < VISIBLE_ROWS; row++)
    {
        UG_TextboxSetText(&window_1, 6 + row * 2, (char *)names[firstItem + row]);
        UG_TextboxSetText(&window_1, 7 + row * 2, values[firstItem + row]);
    }
    UG_Update();
}

/* Scroll up one row. */
static void leftClicked(void)
{
    Main_SetBuzzerMode(eBuzzer_Mode_ShortBeep);
    if (firstItem)
    {
        firstItem--;
    }
}

/* Scroll down one row. */
static void rightClicked(void)
{
    Main_SetBuzzerMode(eBuzzer_Mode_ShortBeep);
    if (firstItem + VISIBLE_ROWS < INFO_ITEMS)
    {
        firstItem++;
    }
}

/* Open this device's history list; long beep and stay here if it has none. */
static void centerClicked(void)
{
    if (!ScrnHs_OpenDeviceHistory(systemInfo.curDevice))
    {
        Main_SetBuzzerMode(eBuzzer_Mode_LongBeep);
        return;
    }
    Main_SetBuzzerMode(eBuzzer_Mode_ShortBeep);
}

static void leftPressed(void)
{
    Main_SetBuzzerMode(eBuzzer_Mode_ShortBeep);
}

/* Back to device control. */
static void rightPressed(void)
{
    Main_SetBuzzerMode(eBuzzer_Mode_ShortBeep);
    ScrnCommon_Switch(&deviceControlScreen);
}

static void noAction(void)
{
}

static void windowCallback(UG_MESSAGE *message)
{
    (void)message;
}

static void createText(UG_TEXTBOX *box, uint8_t id, int x, int y, int xe, int ye, char *text)
{
    UG_TextboxCreate(&window_1, box, id, x, y, xe, ye);
    UG_TextboxSetFont(&window_1, id, DEFAULT_FONT);
    UG_TextboxSetText(&window_1, id, text);
    UG_TextboxSetBackColor(&window_1, id, C_BLACK);
    UG_TextboxSetForeColor(&window_1, id, C_WHITE);
    UG_TextboxSetAlignment(&window_1, id, ALIGN_CENTER_LEFT);
    UG_TextboxSetScrollEnabled(&window_1, id, 0);
}
