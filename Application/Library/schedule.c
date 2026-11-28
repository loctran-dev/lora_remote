#include "schedule.h"
#include "cmsis_os.h"
#include "define.h"
#include "main.h"
#include "string.h"
#include "utility.h"

extern osMessageQueueId_t txMsgQueueHandle;
extern SystemInfo_t systemInfo;

/* One tracked request per motor (KI-16): a timer on another motor no longer
   replaces a request that is still waiting. */
static volatile Schedule_RequestState_t requests[SCHEDULE_SLOTS];
static volatile uint32_t trackedAt[SCHEDULE_SLOTS]; /* HAL_GetTick() of Schedule_Track(), picks the oldest slot */
static volatile uint8_t lastSlot;                   /* most recent Schedule_Track() */

static int8_t slotOfMotor(uint8_t node, uint8_t module);
static int8_t slotOfPacket(const LoraPackage_t *packet);
static uint8_t freeSlot(uint8_t node, uint8_t module);
static void resend(volatile Schedule_RequestState_t *request);

/**
 * @brief  Start tracking a schedule request that is about to be queued.
 *
 * Replaces an earlier request of the same motor; other motors keep theirs. The
 * first resend is due 3 s later.
 *
 * @param  packet   The CMD_SET_SCHEDULE frame; its transaction id is reused.
 * @param  payload  Its payload.
 */
void Schedule_Track(const LoraPackage_t *packet, const PayloadRequestSetSchedule_t *payload)
{
    uint8_t slot = freeSlot(packet->nodeId, payload->moduleIndex);
    volatile Schedule_RequestState_t *request = &requests[slot];

    request->state = eSchedule_State_Idle;
    request->syncTime = payload->syncTime;
    request->deadline = payload->scheduleTime;
    request->transaction = packet->transactionID;
    request->net = packet->netId;
    request->node = packet->nodeId;
    request->module = payload->moduleIndex;
    request->attempts = 1;
    request->txOk = 0;
    request->retryAt = HAL_GetTick() + 3000u;
    trackedAt[slot] = HAL_GetTick();
    lastSlot = slot;
    request->state = eSchedule_State_Waiting;
}

/** @brief Mark the request just tracked as not queued (eSchedule_State_QueueError). */
void Schedule_QueueFailed(void)
{
    if (requests[lastSlot].state == eSchedule_State_Waiting)
    {
        requests[lastSlot].state = eSchedule_State_QueueError;
    }
}

/**
 * @brief  Stop tracking the request for one motor.
 * @param  node    Node id of its device.
 * @param  module  Module index; requests of other motors are kept.
 * @note   Called before a power command, which replaces that motor's schedule.
 */
void Schedule_CancelForMotor(uint8_t node, uint8_t module)
{
    int8_t slot = slotOfMotor(node, module);

    if (slot >= 0)
    {
        requests[slot].state = eSchedule_State_Idle;
    }
}

/**
 * @brief  State of the request for one motor.
 * @param  node    Node id of its device.
 * @param  module  Module index.
 * @return Its state, or eSchedule_State_Idle if none is tracked.
 */
Schedule_State_e Schedule_GetStateForMotor(uint8_t node, uint8_t module)
{
    int8_t slot = slotOfMotor(node, module);

    return slot >= 0 ? requests[slot].state : eSchedule_State_Idle;
}

/**
 * @brief  Filter stale CMD_SET_SCHEDULE requests before they are sent.
 * @param  packet  Packet taken from txMsgQueue.
 * @return TRUE to send it: every packet except a schedule request that no
 *         waiting request owns (replaced or answered meanwhile).
 * @note   Called by loraSendTask.
 */
uint8_t Schedule_ShouldTransmit(const LoraPackage_t *packet)
{
    int8_t slot;

    if (packet->code != CMD_SET_SCHEDULE || packet->type != LORA_PACKAGE_TYPE_REQUEST)
    {
        return TRUE;
    }
    slot = slotOfPacket(packet);
    return slot >= 0 && requests[slot].state == eSchedule_State_Waiting;
}

/**
 * @brief  Count a sent schedule request and restart its 3 s resend timer.
 * @param  packet   Packet just transmitted.
 * @param  success  Radio result.
 * @note   Called by loraSendTask.
 */
void Schedule_TxFinished(const LoraPackage_t *packet, uint8_t success)
{
    int8_t slot;

    if (packet->code != CMD_SET_SCHEDULE || !Schedule_ShouldTransmit(packet))
    {
        return;
    }
    slot = slotOfPacket(packet);
    if (success)
    {
        requests[slot].txOk++;
    }
    requests[slot].retryAt = HAL_GetTick() + 3000u;
}

/**
 * @brief  Resend each waiting request when due, or time it out.
 * @note   Call from systemTask. A timeout gives a long beep.
 */
void Schedule_Tick(void)
{
    for (uint8_t slot = 0; slot < SCHEDULE_SLOTS; slot++)
    {
        volatile Schedule_RequestState_t *request = &requests[slot];

        if (request->state != eSchedule_State_Waiting || (int32_t)(HAL_GetTick() - request->retryAt) < 0)
        {
            continue;
        }
        if (request->attempts >= 3 || (request->deadline && systemInfo.currentTime >= request->deadline))
        {
            request->state = eSchedule_State_Timeout;
            Main_SetBuzzerMode(eBuzzer_Mode_LongBeep);
            continue;
        }
        resend(request);
    }
}

/**
 * @brief  Confirm a request when a status report of the same motor shows the same schedule.
 * @param  packet   Received CMD_GET_STATUS response.
 * @param  payload  Its payload.
 */
void Schedule_HandleStatus(const LoraPackage_t *packet, const PayloadResponseGetStatus_t *payload)
{
    int8_t slot = slotOfMotor(packet->nodeId, payload->moduleIndex);
    volatile Schedule_RequestState_t *request;

    if (slot < 0)
    {
        return;
    }
    request = &requests[slot];
    if ((request->state != eSchedule_State_Waiting && request->state != eSchedule_State_Timeout) ||
        payload->scheduleTime != request->deadline ||
        (request->deadline && payload->powerState != eMotor_PowerState_On))
    {
        return;
    }
    request->state = eSchedule_State_Confirmed;
}

/**
 * @brief  Apply the device's answer to the request it belongs to.
 * @param  packet    Received CMD_SET_SCHEDULE response.
 * @param  payload   Its payload.
 * @param  deadline  Set to the requested switch-off time when the answer matches; may be NULL.
 * @return TRUE if the answer belongs to a tracked request.
 */
uint8_t Schedule_HandleResponse(const LoraPackage_t *packet, const PayloadCommonResponse_t *payload,
    uint32_t *deadline)
{
    int8_t slot = slotOfPacket(packet);
    volatile Schedule_RequestState_t *request;

    if (slot < 0)
    {
        return FALSE;
    }
    request = &requests[slot];
    if ((request->state != eSchedule_State_Waiting && request->state != eSchedule_State_Timeout) ||
        payload->moduleIndex != request->module)
    {
        return FALSE;
    }
    request->state = payload->result == TRUE ? eSchedule_State_Confirmed : eSchedule_State_Rejected;
    if (deadline != NULL)
    {
        *deadline = request->deadline;
    }
    return TRUE;
}

/**
 * @brief  Whether any request is still waiting for its device.
 * @return TRUE while waiting; the remote does not sleep then.
 */
uint8_t Schedule_IsWaiting(void)
{
    for (uint8_t slot = 0; slot < SCHEDULE_SLOTS; slot++)
    {
        if (requests[slot].state == eSchedule_State_Waiting)
        {
            return TRUE;
        }
    }
    return FALSE;
}

/**
 * @brief  Copy the most recently tracked request, for diagnostics.
 * @param  state  Destination; ignored if NULL.
 */
void Schedule_GetRequestState(Schedule_RequestState_t *state)
{
    if (state == NULL)
    {
        return;
    }
    *state = requests[lastSlot];
}

/* Slot tracking (node, module), or -1. A slot that never tracked anything is Idle with node 0. */
static int8_t slotOfMotor(uint8_t node, uint8_t module)
{
    for (uint8_t slot = 0; slot < SCHEDULE_SLOTS; slot++)
    {
        if (requests[slot].attempts && requests[slot].node == node && requests[slot].module == module)
        {
            return slot;
        }
    }
    return -1;
}

/* Slot whose request is this frame (net, node, transaction), or -1. */
static int8_t slotOfPacket(const LoraPackage_t *packet)
{
    for (uint8_t slot = 0; slot < SCHEDULE_SLOTS; slot++)
    {
        if (requests[slot].attempts && requests[slot].net == packet->netId &&
            requests[slot].node == packet->nodeId && requests[slot].transaction == packet->transactionID)
        {
            return slot;
        }
    }
    return -1;
}

/* The motor's own slot, else an unused or finished one, else the oldest. */
static uint8_t freeSlot(uint8_t node, uint8_t module)
{
    int8_t slot = slotOfMotor(node, module);
    uint8_t oldest = 0;

    if (slot >= 0)
    {
        return slot;
    }
    for (slot = 0; slot < SCHEDULE_SLOTS; slot++)
    {
        if (requests[slot].state != eSchedule_State_Waiting)
        {
            return slot;
        }
        if ((int32_t)(trackedAt[slot] - trackedAt[oldest]) < 0)
        {
            oldest = slot;
        }
    }
    return oldest;
}

static void resend(volatile Schedule_RequestState_t *request)
{
    PayloadRequestSetSchedule_t payload;
    LoraPackage_t packet;

    payload.moduleIndex = request->module;
    payload.syncTime = request->syncTime;
    payload.scheduleTime = request->deadline;
    packet = Comm_CreateReqSetSchedule(request->net, request->node, payload);
    packet.transactionID = request->transaction;
    memcpy(packet.rawData + 6, &packet.transactionID, sizeof(packet.transactionID));
    packet.checkSum = Util_CalculateCRC(packet.rawData, packet.length);
    packet.rawData[packet.byteCount - 1] = packet.checkSum;

    request->attempts++;
    request->retryAt = HAL_GetTick() + 3000u;
    if (osMessageQueuePut(txMsgQueueHandle, &packet, 0, 0) != osOK && request->state == eSchedule_State_Waiting)
    {
        request->state = eSchedule_State_QueueError;
    }
}
