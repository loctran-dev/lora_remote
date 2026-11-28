#include "config_store.h"
#include "utility.h"
#include "lora.h"
#include <stddef.h>
#include <string.h>

#define CONFIG_MAGIC 0x33474643u /* "CFG3": SystemStorageData_t with the storageData.motors pool */
/* CFG3 written before the device names were appended (KI-22); still loaded. */
#define CONFIG_LENGTH_NO_NAMES offsetof(SystemStorageData_t, deviceNames)

/* Header at the start of each slot; the payload follows it. */
typedef struct
{
    uint32_t sequence;
    uint16_t length;
    uint16_t reserved;
    uint32_t crc;
    uint32_t magic;
} Config_SlotHeader_t;

typedef char Config_CheckSlotSize_t[(sizeof(Config_SlotHeader_t) + sizeof(SystemStorageData_t) <= CONFIG_SLOT_SIZE) ? 1 : -1];

SystemStorageData_t storageData;

static int8_t activeSlot = -1;
static uint32_t activeSequence;

static const Config_SlotHeader_t *slotHeader(uint8_t slot);
static uint8_t slotValid(uint8_t slot);
static int8_t newestSlot(void);
static void loadDefaults(void);
static MotorStorageData_t *takeMotorSlot(uint8_t device, uint8_t module);
static void freeMotorSlot(MotorStorageData_t *motor);
static void sanitize(void);
static void sanitizeMotors(void);
static void setDefaultDeviceName(uint8_t device);

/**
 * @brief  Fill storageData from flash.
 *
 * Takes the valid "CFG3" slot with the highest sequence number, else the
 * defaults, which are saved immediately. Blocks of older formats are not read.
 * Out-of-range settings and inconsistent motor slots are then corrected.
 *
 * @note   Call once from main() before the settings are used.
 */
void Config_Load(void)
{
    int8_t best = newestSlot();
    uint8_t useDefaults = 0;

    activeSlot = best;
    activeSequence = 0;
    if (best >= 0)
    {
        /* A block without device names leaves them empty; sanitize() names them "Default". */
        memset(&storageData, 0, sizeof(storageData));
        memcpy(&storageData, slotHeader(best) + 1, slotHeader(best)->length);
        activeSequence = slotHeader(best)->sequence;
    }
    else
    {
        loadDefaults();
        useDefaults = 1;
    }

    sanitize();
    if (useDefaults)
    {
        Config_Save();
    }
}

/**
 * @brief  Write storageData to the slot that does not hold the current copy.
 * @return 0 on success, a HAL flash error code, or CONFIG_ERROR_VERIFY. On
 *         failure the previous copy is still the one loaded at start-up.
 * @note   Called by systemTask when configSavePending is set; takes tens of ms.
 */
uint32_t Config_Save(void)
{
    Config_SlotHeader_t header;
    uint8_t target = activeSlot == 0 ? 1 : 0;
    uint32_t address = target ? CONFIG_SLOT_B : CONFIG_SLOT_A;
    uint32_t error;

    storageData.reserved = TRUE;
    header.sequence = activeSequence + 1;
    header.length = sizeof(storageData);
    header.reserved = 0xFFFFu;
    header.crc = Util_Crc32(&storageData, sizeof(storageData));
    header.magic = CONFIG_MAGIC;

    /* Payload first, then the header; the magic word makes the slot valid. */
    error = Flash_Erase(address, CONFIG_SLOT_SIZE);
    if (!error)
    {
        error = Flash_Program(address + sizeof(header), (const uint32_t *)&storageData, sizeof(storageData));
    }
    if (!error)
    {
        error = Flash_Program(address, (const uint32_t *)&header, offsetof(Config_SlotHeader_t, magic));
    }
    if (!error)
    {
        error = Flash_Program(address + offsetof(Config_SlotHeader_t, magic), &header.magic, sizeof(header.magic));
    }
    if (error)
    {
        return error;
    }
    if (!slotValid(target) || memcmp(slotHeader(target) + 1, &storageData, sizeof(storageData)))
    {
        return CONFIG_ERROR_VERIFY;
    }

    activeSlot = target;
    activeSequence = header.sequence;
    return 0;
}

/**
 * @brief  Settings slot of a motor.
 * @param  device  Index in storageData.devices.
 * @param  module  Module index on that device.
 * @return The slot, or NULL if the motor has none (not paired, or the pool was full).
 */
MotorStorageData_t *Config_Motor(uint8_t device, uint8_t module)
{
    int8_t slot = Config_MotorSlot(device, module);

    return slot < 0 ? NULL : &storageData.motors[slot];
}

/**
 * @brief  Pool index of a motor; motorsData uses the same index for its runtime state.
 * @param  device  Index in storageData.devices.
 * @param  module  Module index on that device.
 * @return 0 .. MAXIMUM_MOTOR-1, or -1 if the motor has no slot.
 */
int8_t Config_MotorSlot(uint8_t device, uint8_t module)
{
    for (int8_t slot = 0; slot < MAXIMUM_MOTOR; slot++)
    {
        if (storageData.motors[slot].device == device && storageData.motors[slot].module == module)
        {
            return slot;
        }
    }
    return -1;
}

/**
 * @brief  Number of motors to allocate for a device reporting numberOfModule modules.
 * @return numberOfModule limited to 1 .. MAXIMUM_MODULE.
 */
uint8_t Config_ModuleCount(uint8_t numberOfModule)
{
    if (numberOfModule == 0)
    {
        return 1;
    }
    return numberOfModule > MAXIMUM_MODULE ? MAXIMUM_MODULE : numberOfModule;
}

/**
 * @brief  Whether a device could get count motor slots, reusing the slots it holds.
 * @param  device  Index in storageData.devices.
 * @param  count   Motors needed.
 */
uint8_t Config_CanAllocateMotors(uint8_t device, uint8_t count)
{
    uint8_t available = 0;

    for (uint8_t slot = 0; slot < MAXIMUM_MOTOR; slot++)
    {
        if (storageData.motors[slot].device == MOTOR_SLOT_FREE ||
            storageData.motors[slot].device == device)
        {
            available++;
        }
    }
    return available >= count;
}

/**
 * @brief  Give a device count motor slots (modules 0 .. count-1) with the default settings.
 *
 * The slots the device held before are released first. Nothing changes if the
 * pool cannot hold count motors.
 *
 * @param  device  Index in storageData.devices.
 * @param  count   Motors, 1 .. MAXIMUM_MODULE.
 * @return TRUE on success, FALSE if the pool is too full.
 * @note   Flash is written later by systemTask (configSavePending); the caller sets it.
 */
uint8_t Config_AllocateMotors(uint8_t device, uint8_t count)
{
    if (device >= MAXIMUM_DEVICE || count > MAXIMUM_MODULE || !Config_CanAllocateMotors(device, count))
    {
        return FALSE;
    }
    Config_FreeMotors(device);
    setDefaultDeviceName(device);
    for (uint8_t module = 0; module < count; module++)
    {
        takeMotorSlot(device, module);
    }
    return TRUE;
}

/**
 * @brief  Display name of a device.
 * @param  device  Index in storageData.devices.
 * @return Its name (editable, 19 characters), or NULL for a bad index.
 * @note   Pairing (Config_AllocateMotors) resets it to "Default".
 */
char *Config_DeviceName(uint8_t device)
{
    return device < MAXIMUM_DEVICE ? storageData.deviceNames[device] : NULL;
}

/**
 * @brief  Release every motor slot of a device (unpairing).
 * @param  device  Index in storageData.devices.
 */
void Config_FreeMotors(uint8_t device)
{
    for (uint8_t slot = 0; slot < MAXIMUM_MOTOR; slot++)
    {
        if (storageData.motors[slot].device == device)
        {
            freeMotorSlot(&storageData.motors[slot]);
        }
    }
}

/**
 * @brief  Whether a device has no visible motor (all hidden, or none allocated).
 * @param  device  Index in storageData.devices.
 */
uint8_t Config_DeviceHidden(uint8_t device)
{
    for (uint8_t slot = 0; slot < MAXIMUM_MOTOR; slot++)
    {
        if (storageData.motors[slot].device == device && !storageData.motors[slot].hidden)
        {
            return FALSE;
        }
    }
    return TRUE;
}

static const Config_SlotHeader_t *slotHeader(uint8_t slot)
{
    return (const Config_SlotHeader_t *)(slot ? CONFIG_SLOT_B : CONFIG_SLOT_A);
}

/* A slot is valid when it has the CFG3 magic and length (with or without device names)
   and the payload matches its CRC. */
static uint8_t slotValid(uint8_t slot)
{
    const Config_SlotHeader_t *header = slotHeader(slot);

    return header->magic == CONFIG_MAGIC &&
        (header->length == sizeof(SystemStorageData_t) || header->length == CONFIG_LENGTH_NO_NAMES) &&
        header->crc == Util_Crc32(header + 1, header->length);
}

/* Valid slot with the highest sequence number (wrap-around safe), or -1. */
static int8_t newestSlot(void)
{
    int8_t best = -1;

    for (uint8_t slot = 0; slot < 2; slot++)
    {
        if (slotValid(slot) &&
            (best < 0 || (int32_t)(slotHeader(slot)->sequence - slotHeader(best)->sequence) > 0))
        {
            best = slot;
        }
    }
    return best;
}

static void loadDefaults(void)
{
    memset(&storageData, 0, sizeof(storageData));
    storageData.netId = 0x01;
    storageData.freqMhz = 433;
    storageData.spreadFactor = SF_7;
    storageData.reserved = TRUE;
    for (uint8_t id = 0; id < MAXIMUM_DEVICE; id++)
    {
        storageData.devices[id].deleted = TRUE;
    }
    for (uint8_t slot = 0; slot < MAXIMUM_MOTOR; slot++)
    {
        freeMotorSlot(&storageData.motors[slot]);
    }
    for (uint8_t id = 0; id < MAXIMUM_DEVICE; id++)
    {
        setDefaultDeviceName(id);
    }
}

static void setDefaultDeviceName(uint8_t device)
{
    memset(storageData.deviceNames[device], 0, sizeof(storageData.deviceNames[device]));
    strcpy(storageData.deviceNames[device], "Default");
}

/* Claim a free slot for (device, module) with the default settings; NULL if the pool is full. */
static MotorStorageData_t *takeMotorSlot(uint8_t device, uint8_t module)
{
    for (uint8_t slot = 0; slot < MAXIMUM_MOTOR; slot++)
    {
        MotorStorageData_t *motor = &storageData.motors[slot];

        if (motor->device == MOTOR_SLOT_FREE)
        {
            memset(motor, 0, sizeof(*motor));
            motor->device = device;
            motor->module = module;
            strcpy(motor->name, "Default");
            return motor;
        }
    }
    return NULL;
}

static void freeMotorSlot(MotorStorageData_t *motor)
{
    memset(motor, 0, sizeof(*motor));
    motor->device = MOTOR_SLOT_FREE;
}

static void sanitize(void)
{
    if (storageData.netId == 0 || storageData.netId == 255)
    {
        storageData.netId = 1;
    }
    if (storageData.freqMhz < 137 || storageData.freqMhz > 1020)
    {
        storageData.freqMhz = 433;
    }
    if (storageData.spreadFactor < SF_7 || storageData.spreadFactor > SF_12)
    {
        storageData.spreadFactor = SF_7;
    }
    storageData.sleepEnabled = storageData.sleepEnabled == TRUE;
    if (storageData.scanPeriod < 1 || storageData.scanPeriod > 9999)
    {
        storageData.scanPeriod = 5;
    }
    if (storageData.sleepScanPeriod < 1 || storageData.sleepScanPeriod > 9999)
    {
        storageData.sleepScanPeriod = 300;
    }
    for (uint8_t id = 0; id < MAXIMUM_DEVICE; id++)
    {
        storageData.devices[id].deleted = storageData.devices[id].deleted != FALSE;
        storageData.deviceNames[id][sizeof(storageData.deviceNames[id]) - 1] = '\0';
        if (storageData.deviceNames[id][0] == '\0')
        {
            setDefaultDeviceName(id);
        }
    }
    sanitizeMotors();
}

/*
 * Keep the pool consistent: release slots of unknown or deleted devices, of
 * modules the device does not have and duplicates; normalise flags and names;
 * give every missing motor of a paired device a slot with the defaults if the
 * pool allows.
 */
static void sanitizeMotors(void)
{
    for (uint8_t slot = 0; slot < MAXIMUM_MOTOR; slot++)
    {
        MotorStorageData_t *motor = &storageData.motors[slot];

        if (motor->device == MOTOR_SLOT_FREE)
        {
            continue;
        }
        /* A module the device does not have (KI-18), e.g. M4 of a 2-motor device, is freed too. */
        if (motor->device >= MAXIMUM_DEVICE || storageData.devices[motor->device].deleted ||
            motor->module >= Config_ModuleCount(storageData.devices[motor->device].factoryInfo.moduleCount) ||
            Config_Motor(motor->device, motor->module) != motor)
        {
            freeMotorSlot(motor);
            continue;
        }
        motor->locked = motor->locked == TRUE;
        motor->hidden = motor->hidden == TRUE;
        motor->name[sizeof(motor->name) - 1] = '\0';
        if (motor->name[0] == '\0')
        {
            strcpy(motor->name, "Default");
        }
    }
    /* Every motor of a paired device gets a slot again if one was lost (KI-18), as far as the pool allows. */
    for (uint8_t id = 0; id < MAXIMUM_DEVICE; id++)
    {
        uint8_t count = Config_ModuleCount(storageData.devices[id].factoryInfo.moduleCount);

        for (uint8_t module = 0; module < count && !storageData.devices[id].deleted; module++)
        {
            if (Config_Motor(id, module) == NULL)
            {
                takeMotorSlot(id, module);
            }
        }
    }
}
