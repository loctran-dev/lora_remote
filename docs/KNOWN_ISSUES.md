# Known issues

Open problems found in the code but not yet fixed. Read this before changing
motor/module handling, schedules, config storage or the screens listed below.

Source: code review of commits 467cf2c..b881d5f (2026-11-26, UTC+7), which moved
the remote from one motor per device to a shared motor pool (CFG3) and made the
control screen step through motors. Line numbers refer to b881d5f and may drift.

When an issue is fixed, move it to "Fixed" with the date and commit. Add new
issues under "Open" with the same fields.

## Open

### KI-14: config_store host test has not been run since CFG3

- Where: `tools/config_store_host/test_config.c` (`tools/test_config_store.py`).
- Problem: it needs Linux and gcc; on this Windows bench it is skipped. It was
  edited for the CFG3 layout and the removal of the old formats but never
  compiled or run.
- Effect: the power-loss-at-every-flash-operation coverage is unverified for
  CFG3 (the ARM tests in tools/test_config_load.py cover one interrupted save).
- Fix: run it on a Linux machine or in WSL with a distribution installed.

### KI-24: Only one remote per network

- Type: feature request (2026-11-27). Design: docs/MULTI_REMOTE.md.
- Problem: pairing a device with a second remote takes it away from the
  first; transaction ids of two remotes collide; Lock is checked on the
  remote only; two remotes with different clocks make the device clock jump.
- Decided: one main remote and secondary remotes paired like devices (type
  'R'); the main remote's configuration is pulled over LoRa by version;
  secondaries can view, switch, set timers and acknowledge alarms; the slave
  enforces Lock, set with the other settings in CMD_SET_CONFIG, which the
  slave then accepts while the motor is ON (Lock does not block timers or
  local buttons); changing the radio settings means pairing everything again.

Found 2026-11-27 analysing many slaves (and several remotes) on one channel.
Remote line numbers refer to df34658, slave (lora_device) ones to origin/main
fbf5aae. Airtime below: BW 125 kHz, CR 4/5, preamble 10, explicit header.

| Frame | SF7 | SF12 |
|---|---|---|
| Status, 1 motor (29 bytes) | ~70 ms | ~1.7 s |
| Status, 6 motors (94 bytes) | ~165 ms | ~3.8 s |

### KI-25: Slaves send periodic frames in lockstep, without random delay

- Where (slave): `Application/Core/Src/main.c:862` (auto status sent at boot,
  then every autoStatusSeconds), `:800-808` (alarm repeat every 15 s),
  `Application/Library/motor_history.c:58` (history every 10 s).
- Problem: every periodic transmission uses a fixed period and no random
  offset; the first auto status goes out right after boot. The LoRa driver
  has no channel-activity check before sending, and a node cannot receive
  while it transmits.
- Effect: after a mains power cut all slaves boot together and send their
  status at the same moment, then collide again every period for a long time
  (clocks drift slowly). Alarms raised by the same event (e.g. lost input
  power) collide every 15 s the same way. Even with random phases, 20 slaves
  with a 60 s auto status lose about 5 % of the frames at SF7 and about two
  thirds at SF12.
  Also: two slaves in pairing mode answer GET_FACTORY_INFO together and
  collide (pair one device at a time).
- Fix (proposed): add a random delay (e.g. +/-20 %) to every periodic send
  and a random first delay after boot, seeded from the serial number.

### KI-26: Every remote uses net 1 by default; neighbouring systems control each other

- Where: `Application/Library/config_store.c:286` (loadDefaults: netId 0x01,
  433 MHz), `findFreeNodeId()` (node ids from 1 up).
- Problem: after pairing, a command is addressed by net and node only; the
  serial number is not checked and there is no network key.
- Effect: two installations nearby with default settings use the same net and
  the same node ids, so remote A switches motor 1 of installation B and gets
  B's status and alarms. Every frame on the channel, including the
  neighbour's, also wakes a sleeping remote (the net is filtered after the
  wake-up), costing battery.
- Fix (proposed): choose a random netId on first boot (from the STM32 UID);
  later a network key.

### KI-28: High spreading factors do not scale to many slaves

- Where: radio settings (`Application/Library/screen_egss.c`, SF7..SF12).
- Problem: airtime grows about 25 times from SF7 to SF12 (table above).
- Effect: with many slaves at SF11/SF12 the channel is busy most of the
  time, frames are lost (KI-25) and the duty-cycle limit of the 433 MHz band
  (depends on the country) may be exceeded. With several remotes (KI-24) a
  configuration sync of about 1.5 KB needs about 6 large frames, 30 s or more
  of airtime at SF12, during which status and alarms are easily lost.
- Fix (proposed): recommend SF7..SF9 when more than a few slaves are paired
  and warn when a higher SF is chosen; sync only the changed configuration
  parts; check the local duty-cycle rule.

### KI-29: Detecting lost links is slow with many slaves

- Where: `Application/Library/link_monitor.c:323-410` (Link_Tick),
  LINK_CONFIRM_ATTEMPTS 3, LINK_REPLY_TIMEOUT_SECONDS 10.
- Problem: devices are probed one at a time, up to 3 requests 10 s apart.
- Effect: if 20 devices lose power together it takes about 10 minutes until
  all are marked as lost, the last one waits longest, and the remote does not
  enter STOP while probing (Link_IsBusy), which costs battery. With several
  remotes each one detects the loss at its own pace.
- Fix (proposed): skip devices heard recently, shorten the wait between
  attempts when other devices are also silent, or probe the next device while
  waiting for a reply.

### KI-34: The slave measures every phase current as 0 A

- Found: 2026-11-28 while cleaning the slave code (lora_device c78af79).
- Where: lora_device `Application/Core/Src/main.c` Main_AdcConversionDone()
  (was ADC_endConversionIRQHandler) and `ADC2CurrentConst`.
- Problems:
  - `ADC2CurrentConst` is `int32_t` but its value is
    3.3 / (4096 * 3.0 * 50.0) * 1000 = 0.0054, so it is 0 and every
    phaseCurrent is 0 whatever the ADC reads.
  - The loop assigns `sumSqrt[n] = adc*adc - offset` instead of adding, so only
    the last sample counts; all three phases read the same sample
    (`phaseCurrentADC[i]`, not the interleaved channel), no mean is taken
    before the square root, and the result is not an RMS.
- Effect: STATUS and the remote always show 0.00 A; with a low-current
  threshold set, the alarm is raised whenever the motor is ON, even under
  load. On the bench this looked right only because no motor is connected.
- Fix (proposed): accumulate the squares of each phase's own samples (DMA
  order of the 3 channels), subtract the offset, average, then sqrt and scale
  with a float constant; calibrate against a clamp meter. Needs the real
  current transformer wiring (GAIN_AV, R_SHUNT, V_OFFSET) confirmed.

### KI-35: The slave answers CMD_SYNC_TIME with result 0 although it set the clock

- Found: 2026-11-28 while cleaning the slave code (lora_device command_handlers.c).
- Where: lora_device `Application/Library/command_handlers.c` handleSyncTime().
- Problem: `result` starts FALSE and is never set; the clock is set anyway.
- Effect: a remote that checks the reply sees "rejected". The remote today
  syncs the clock through CMD_GET_STATUS (syncTime) and CMD_SET_SCHEDULE, so
  nothing visible goes wrong yet.
- Fix (proposed): reply TRUE after Main_SetRtcDateTime() (and reject times
  outside the RTC range, as syncStatusTime() does).

## Fixed

### KI-18: Motor slots are not checked against the factory module count on load

- Fixed: 2026-11-28, commit "fix: motor slots follow the factory module count (KI-18)".
- How: on load sanitizeMotors() frees slots of modules the device does not
  have (module >= Config_ModuleCount(moduleCount)) and gives every missing
  motor of a paired device a slot with the defaults, not only module 0. A
  device with more than MAXIMUM_MODULE motors shows e.g. '8 (max 6)' when
  paired.
- Tested in test_config_load (stale M5 freed, lost M2 recreated; 8 modules
  capped at 6); bench config and pairing unchanged after the update.
- Where: `Application/Library/config_store.c:370-389` (sanitizeMotors),
  `Config_ModuleCount()`.
- Problem: sanitizeMotors frees only slots with `module >= MAXIMUM_MODULE`,
  not `>= factoryInfo.moduleCount`, and recreates only module 0 of a device.
  A device reporting more than 6 modules is silently limited to 6.
- Effect: a corrupted or old slot can show a motor that does not exist (e.g.
  M14 on a 2-motor device); a lost slot of module 1..n-1 removes that motor
  without notice; pairing shows "Modules 08" but only 6 can be used.
- Fix (proposed): free slots with `module >= Config_ModuleCount(moduleCount)`
  and recreate the missing ones in sanitizeMotors; tell the user at pairing
  when a device has more motors than MAXIMUM_MODULE.

### KI-20: Auto status is a device setting but appears in each motor's settings

- Fixed: 2026-11-28, commit "feat: device and motor groups in device setup (KI-20)".
- How: device setup (D1.M2 Setup) has two groups with a yellow heading that
  cannot be selected: D1 Device (Name, Auto status, Delete device), then
  D1.M2 Motor (Name, Low-current alarm, Alarm delay, Lock, Hide). LEFT/RIGHT
  skip the headings (ScrnCommon_SettingsMenuHeader); editor item ids unchanged.
- Tested in test_device_menu and test_screen_fixes; bench screenshots of pages 1-3.
- Where: `Application/Library/screen_edss.c:631-634` (isMotorItem,
  ITEM_AUTO_STATUS).
- Problem: the code treats ITEM_AUTO_STATUS as a device setting, but the item
  is listed in the settings of M11, M12, ...
- Effect: changing it on M12 also changes M11, and nothing on screen says so.
- Fix (proposed): label it as a device setting (e.g. "Device auto status") or
  move it to the device manager.

### KI-15: History can only be viewed per device, not per motor

- Fixed: 2026-11-28, commit "feat: motor history from the monitor (KI-15)".
- How: CENTER on the monitor opens ScrnHs_OpenMotorHistory(device, module):
  the list keeps that motor's events and the device's own events (link lost /
  restored) and drops other motors' events; it is titled D1.M2.<motor name>.
  History from the main menu (device picker) still lists the whole device.
- Tested in test_history_ui (M2 list: link + M2 events only; menu: all four);
  bench: monitor -> history shows D1.M1.Default.
- Where: `Application/Library/screen_hs.c` (picker, list, ScrnHs_OpenDeviceHistory).
- Problem: the picker lists devices ("M1", "M2") and the list shows every
  event of the chosen device, all motors mixed. Opening history from the
  control screen while M12 is shown also opens the whole device's list.
  Since KI-12 each event records its motor (list prefix "M12 " on devices
  with several motors, detail title "M12 Event"), but nothing filters by it.
- Effect: on a device with several motors the user cannot see the history of
  one motor only.
- Fix (proposed): when opened from the control screen, show only the events
  of the motor on screen plus the device's link events; from the main menu
  keep the per-device view. Alternative: list motors ("M11", "M12", ...) in
  the picker instead of devices.

Found 2026-11-27 reviewing multi-motor handling at f70ff46; line numbers refer
to that commit.

### KI-27: Deleting a device does not tell the slave; its node id can be reused

- Fixed: 2026-11-28, commit "fix: tell a deleted device to leave, do not reuse its node id (KI-27)".
- How: deleting a device queues CMD_UNPAIR (0x0A; 0x09 is CMD_HISTORY) three
  times to its node. The slave (lora_device 000ec8f) acknowledges, switches
  the motor off and enters configuration mode; this is not stored, so after a
  reboot it uses its old address again. findFreeNodeId() therefore skips the
  ids kept in deleted slots and reuses one only when no other id is left.
- Tested in test_status_protocol (UnpairTests), test_pairing (deleted id not
  handed out) and lora_device test_unpair. Bench 2026-11-28 (slave flashed):
  deleting D1 put the slave in configuration mode (the pairing scan found it
  at once); re-paired as node 0x09, not the retired 0x01. See KI-33.
- Where: `Application/Library/screen_edss.c:616-620` (delete only sets
  `deleted` and frees the motor slots), `findFreeNodeId()`.
- Problem: the slave keeps its net and node id and still obeys commands for
  them. findFreeNodeId() hands the freed node id to the next paired device.
- Effect: a deleted but powered slave and a newly paired one share an
  address: both switch on the same command and both reply, so their replies
  collide.
- Fix (proposed): send an "unpair" command when deleting (slave returns to
  the configuration network), and/or do not reuse a freed node id until the
  pool of ids runs out.

### KI-21: USB BTN reply reports LOCK of module 0 only

- Fixed: 2026-11-28, commit "fix: device manager hides and shows each motor (KI-19)".
- How: the BTN reply on the device manager reports the selected motor:
  DEV=<n> MOT=<n> HIDE=<flag> LOCK=<flag> (ScrnDvm_SelectedMotor).
- Where: `Application/USB_DEVICE/App/usbd_cdc_if.c:380` (CDC_ButtonCommand,
  device manager reply).
- Problem: `LOCK=` is taken from Config_Motor(id, 0).
- Effect: on a device with several motors the test/USB tools see only M11's
  lock. No effect on the user interface.
- Fix (proposed): report the lock of every motor (e.g. `LOCK=01` per module)
  or say "any motor locked".

### KI-19: Device manager Hide/Show overwrites the per-motor Hide setting

- Fixed: 2026-11-28, commit "fix: device manager hides and shows each motor (KI-19)".
- How: the device manager lists every motor (D1.M2.<name> [Visible
Hidden],
  hidden ones greyed) and CENTER toggles only the selected motor's hidden flag;
  other motors keep theirs. A device still counts as hidden when all its motors
  are. Config_SetDeviceHidden() is removed.
- Tested in test_visibility (hide/show M2 keeps M1 hidden) and test_ui_consistency
  (one row per motor); bench: hide/show D1.M1 from the manager.
- Where: `Application/Library/screen_dvm.c:188`,
  `Application/Library/config_store.c:225` (Config_DeviceHidden,
  Config_SetDeviceHidden).
- Problem: a device counts as hidden only when every motor is hidden, and the
  toggle hides or shows every motor.
- Effect: with only M12 hidden the manager shows the device as "Visible";
  Hide then Show makes M12 visible again although the user hid it on purpose.
  There is no "partly hidden" state.
- Fix (proposed): show "Partly hidden" when some motors are hidden, and keep
  the per-motor flags (e.g. remember them, or only hide/show the whole device
  without touching motor flags).

### KI-16: Timers on two motors in a row lose the first request

- Fixed: 2026-11-28, commit "fix: track one timer request per motor (KI-16)".
- How: schedule.c keeps one request per motor (SCHEDULE_SLOTS = 8): a timer on
  another motor gets its own slot (same motor: replaced; all busy: the oldest).
  Resend, timeout, transmit filter, reply and status confirmation work per slot.
  Schedule_QueueFailed/GetRequestState refer to the latest request.
- Tested in test_schedule_transaction (two motors: both sent, resent and
  confirmed separately); bench auto-OFF check (check_schedule_hardware) passes.
- Where: `Application/Library/schedule.c` (single `scheduleRequest`,
  Schedule_Track, Schedule_ShouldTransmit:82, Schedule_HandleResponse).
- Problem: only one schedule request is tracked for the whole remote.
  Schedule_Track() replaces it, and Schedule_ShouldTransmit() drops every
  queued CMD_SET_SCHEDULE that is not the tracked one.
- Effect: set a timer on M11, step to M12 and set one there. If M11's request
  is still queued it is never sent; if it was sent, its reply is rejected, so
  there is no beep and no 3 s resend, and M11 only shows the timer after its
  next status. Rare with one motor per device, easy now on one device.
- Fix (proposed): track one request per motor (small array or queue), or
  refuse a new timer while Schedule_IsWaiting().

### KI-32: A lost link was only a 6 s notice; status was off by default

- Type: feature request (2026-11-28).
- Fixed: 2026-11-28, commit "feat: lost link on the alarm screen, auto status 15 s (KI-32)";
  slave defaults in lora_device "feat: auto status 15 s by default".
- Before: a failed probe beeped three times and showed "NO STATUS" for 6 s
  (ScrnDcs_ShowConnectionError); new pairings had auto status 0, so the
  remote learned changes only from its own probes.
- How: Alarm_ReportLinkLost() queues a device-level entry (module
  ALARM_MODULE_LINK) on the KI-17 alarm screen: `D2. <device name>`, "No link",
  "Since:" remote time, continuous buzzer, CENTER acknowledges, editors and
  pairing are not replaced, a hidden device raises nothing. A link that
  returns first marks the entry "LINK BACK" and stops the buzzer. After OK,
  device control shows "!Error" in the RSSI box, as before, until a status
  arrives; any packet from a lost device asks for its status at once.
- Defaults: auto status 15 s for a new pairing and for invalid link
  settings (LINK_DEFAULT_AUTO_STATUS_SECONDS, slave AUTO_STATUS_DEFAULT_SECONDS
  also at boot without a record and for records older than the field);
  link timeout 45 s for invalid settings (three statuses). Stored settings
  are not changed; existing pairings keep their values.
- USB: ALARM shows LINK_LOST/LINK_BACK, SCREEN reports ALARM, DIAG shows
  RESET=<RCC_CSR flags of this boot> (see KI-31).
- Tested in test_alarm, test_link_monitor, test_ui_consistency, test_pairing;
  bench: slave in configuration mode -> alarm screen after the probes, OK ->
  CONTROL with "!Error", slave back -> link and status restored.

### KI-30: Device control keeps the old ON/OFF state after a power command

- Fixed: 2026-11-27, commit "fix: show the motor state after a power command (KI-30)".
- How: Main_SetMotorPower() records the request (CmdHandler_TrackPowerRequest:
  node, module, transaction, state) before queueing it. A reply with the
  same transaction and node sets that motor's pwrState when result is 1
  (the slave answers moduleIndex 0, so the module comes from the request),
  and in every case asks Link_RequestDeviceStatus() for a status probe of
  that device, which confirms the real state and the currents. The request
  flag is one byte per device, merged into syncPending by Link_Tick(), so the
  RX task and systemTask share no read-modify-write.
- Bench: ON/OFF shown on the remote 0.3-0.4 s after the long press; the
  status probe after OFF needed its second try (the slave is sending its
  reply, history and ALARM_CLEARED at that moment) and arrived within 5 s.
  Tested in test_status_protocol (accepted, refused, unrelated, duplicate
  replies; probe sent).
- Found: 2026-11-27 on the bench (alarm test, KI-17/KI-23).
- Where: `Application/Library/command_handlers.c` handleControlPower(),
  `Application/Core/Src/main.c` Main_SetMotorPower().
- Problem: the CMD_CONTROL_POWER reply (PayloadCommonResponse_t, result only)
  is only counted as link activity; `motorsData[].pwrState` is not changed.
  The state is updated only by CMD_GET_STATUS, which comes from the
  slave auto status (0 = off after pairing, KI-10 defaults) or a link probe
  after LOST (180 s) of silence. Alarm repeats and history messages keep the
  link "alive", so no probe is sent either.
- Effect: OFF LONG on the remote switched the bench slave off (slave
  STATUS PWR=2, history OFF source remote, ALARM_CLEARED received), but the
  remote still showed ON (TIMER PWR=1) for minutes. ON is not shown either
  until the next status.
- Fix options: remember the requested state of the power request (node,
  module, transaction) and apply it when the matching reply has result 1;
  and/or request a status sync of that device after the reply.

### KI-23: Slave (lora_device) changes needed for alarms

- Fixed: 2026-11-27, lora_device commit 2289931 "feat: alarm code, start
  time and ALARM_CLEARED (remote KI-23)"; the remote side (ALARM_CLEARED in
  Alarm_Name_e) is in "feat: alarm screen and alarm clearing (KI-17)".
- How: Motor_AlarmTick() in the slave sets alarmCode = ALARM_LOW_CURRENT (4)
  and alarmTime = the device time at raise, repeats every 15 s with that
  start time, and on clear (current back or motor off) sends ALARM_CLEARED
  (0x80) three times 5 s apart. moduleIndex stays 0 until the slave drives
  several motors. Tested in lora_device test_current_alarm
  (AlarmMessageTests); flashed on the bench slave (link OK afterwards).
  A live low-current alarm on hardware is still to be checked.
- Type: work in the slave repo `lora_device`, needed by KI-17. Line numbers
  refer to lora_device origin/main fbf5aae.
- Where: `Application/Core/Src/main.c:672-680` (Motor_SendCurrentAlarm),
  `:790-808` (raise/clear/repeat), `Application/Core/Inc/define.h:17-20`
  (alarm codes), `Application/Library/communicationLora.h` (alarm payload).
- Problems found:
  - `sysInfo.alarmCode` is never assigned, so every CMD_ALARM_MESSAGE carries
    code 0 (ALARM_NONE). The only alarm the slave detects is low current
    (HIST_ERROR_LOW_CURRENT), and there is no code for it.
  - `alarmTime` is set to the current time on every 15 s repeat, so the
    remote cannot show when the alarm started.
  - Nothing is sent when the alarm clears; only a HIST_CLEAR history record.
  - `moduleIndex` is always 0 (fine while the slave drives one motor).
- Fix (decided 2026-11-27, with KI-17 option A+C):
  - Add ALARM_LOW_CURRENT and set `alarmCode` before sending; add
    ALARM_CLEARED = 0x80 on both sides (remote Alarm_Name_e too).
  - Keep the alarm start time and send it in every repeat.
  - On clear, send CMD_ALARM_MESSAGE with ALARM_CLEARED for the module,
    three times a few seconds apart (the message has no acknowledgement).
  - Send the real module index once the slave drives several motors.
  - Update the slave before the remote.

### KI-22: Device control should show the device name and the motor name on separate rows

- Fixed: 2026-11-27, commit "feat: device names and D/M labels (KI-22)".
- Changed 2026-11-28 (user review of the two-row title on the bench: first
  letter clipped, device name ran into the RSSI): device control is back to one
  title row, " D1/M2 <motor name>"; for 4 s of every 11 s it shows
  " D1. <device name>" (the cycle restarts on another motor); long names
  scroll. The device setup menu is titled " D1/M2 Setup". Commit
  "fix: one-line D/M title on device control (KI-22)".
- Changed again 2026-11-28 (user review): the separator is "|" (" D1|M2"); the
  prefix (" D1|M2" or " D1.") no longer scrolls, only the name after it
  (UG_TextboxSetXRange sizes the prefix box). Device setup (" D1|M2 Setup") and
  the monitor (" D1|M2 Info") list the device first, then the motor: setup
  Device name, Auto status, Delete device, Motor name, alarm, delay, lock, hide
  (menuOrder; editor item ids unchanged); monitor Device (name), Serial, Node,
  Type, Modules, RSSI, Last RX, Motor (name), Module.
- The monitor shows 7 of those 9 rows and scrolls (2026-11-28): LEFT up,
  RIGHT down, CENTER opens the device history, hold RIGHT goes back; buttons
  "Up / Hist / Down".
- Labels changed again 2026-11-28 (user review): no spaces, dot separated, the
  tag in yellow (ScrnCommon_TitleCreate/TitleSet: lead, tag, rest boxes, only
  the rest scrolls, 2 px left inset instead of a leading space):
  control "D1.M2.<motor>" / "D1.<device>", timer "D1.M2 Timer", setup
  "D1.M2 Setup", monitor "D1.M2 Info", editor "D1.M2.<motor>" (motor items)
  or "D1.<device>" (device items), alarm screen "D1.M2.<motor>" / "D1.<device>",
  history list "D1.<device>", detail "Event - D1.M2" / "Event - D1", picker
  "D1" in yellow, device manager "D1.<name> [Visible]". Every motor event in
  the history list shows "M<n>" at the right of its first line, also on
  one-motor devices.
- How: `storageData.deviceNames[20][20]` is appended after linkCrc (outside
  the link CRC). Config_Load still accepts a CFG3 slot of the old length
  (offsetof deviceNames) and names every device "Default"; the next save
  writes the full block. An older firmware rejects the longer block and
  loads defaults, so do not downgrade after saving. Pairing
  (Config_AllocateMotors) resets the name to "Default".
- Device setup: item 5 is captioned "Motor name", new item 7 "Device name"
  (same character editor, a device item so it works without a motor slot).
- Device control: device row `D1. <name>` with the RSSI (y 18..30), motor
  row `M2. <name>` (y 31..43); lock / lost-link notices still use the
  device row. Labels on the other screens follow the table below
  (ScrnCommon_DeviceLabel / ScrnCommon_MotorLabel). History detail of a
  link event reads `D1 Event`.
- Tested in test_config_load (old CFG3 keeps pairings, names survive a
  reboot, pairing resets), test_screen_fixes (both name editors),
  test_ui_consistency, test_history_ui, test_device_menu; flashed on the
  bench remote over a stored old CFG3 (config and link unchanged).
- Type: feature request (2026-11-27).
- Where: `Application/Library/screen_dcs.c:191-199` (title row),
  `Application/Core/Inc/define.h` (DeviceStorageData_t, MotorStorageData_t),
  `Application/Library/screen_edss.c` (ITEM_NAME, captioned "Device name").
- Now: one title row, `" %c%u%u.%.19s"`, e.g. "M12.Default": device type
  letter, device number, module number and the motor name. Only motors have a
  name (`MotorStorageData_t.name[20]`); the editor that changes it is captioned
  "Device name".
- Wanted:
  - Top row: the device, `D<device number>. <device name>`, e.g. "D1. Tu dien 1".
  - Row below: the motor, `M<module number>. <motor name>`, e.g.
    "M1. Motor nuoc". The motor number restarts at 1 on every device
    (M + module index + 1), it is not the old "M12".
  - Both names can be edited by the user.
- Work needed:
  - Add a device name to the stored settings. DeviceStorageData_t is part of
    the packed CFG3 flash layout, so the name must be appended at the end of
    SystemStorageData_t (e.g. `char deviceNames[MAXIMUM_DEVICE][20]`) or the
    format bumped to CFG4 with a conversion; default "Default" or empty.
  - A device name editor (device manager or device settings), and recaption the
    current motor name editor as "Motor name".
  - Rework the control screen layout (128x160): status bar 0..15, title now
    20..37, currents from 47; two rows need about 2 x 14 px, so the rows below
    move down or the RSSI moves into a row.
  - Switch every other screen to the same labels (decided 2026-11-27): `D<n>`
    for a device, `M<n>` for a motor (module index + 1), the type letter
    ('M', 'P', 'E') is dropped from labels (pairing still shows "Type"):

    | Screen | Now | New |
    |---|---|---|
    | Device settings title, screen_edss.c:106 | ` M12.Default-Set.` | `D1 M2. Motor nuoc` (or two rows like the control screen) |
    | Timer title, screen_dcs.c:702 | `M12 Timer` | `D1 M2 Timer` |
    | Lost-link notice, screen_dcs.c:289/304 | `M2` (the device number) | `D2` |
    | Monitor title, screen_dms.c:112 | `M12 Info: Default` | `D1 M2 Info: Motor nuoc` |
    | Device manager row, screen_dvm.c:129-136 | `M1 [Visible] 3 motors` / `M1 [Visible] Default` (motor 1's name) | `D1. Tu dien 1 [Visible] 3 motors` |
    | History picker, screen_hs.c:314-317 | `M1` / `Default` (motor 1's name) | `D1` / `Tu dien 1` |
    | History list title, screen_hs.c:178 | `M1 Default` | `D1. Tu dien 1` |
    | History list row, screen_hs.c:376 | `M12 ON Off > On` | `M2 ON Off > On` |
    | History detail title, screen_hs.c:173 | `M12 Event` | `D1 M2 Event` |

    Today the labels are mixed: some use the type letter, the lost-link notice
    and history hard-code 'M', and the device manager and history show motor 1's
    name where a device name belongs (ScrnCommon_MotorName(id, 0)).
  - Tests that check label text (tools/test_*ui*.py, test_motor_navigation.py,
    test_history_ui.py, test_device_menu.py).

### KI-17: Alarms are easy to miss and show no details (needs an alarm screen)

- Fixed: 2026-11-27, commit "feat: alarm screen and alarm clearing (KI-17)".
- How: `Library/alarm_monitor.c` keeps the alarm queue (Alarm_Report from
  handleAlarmMessage, Alarm_Tick from systemTask) and `Library/screen_as.c`
  is the alarm screen. MotorData_t gained alarmRxTick/alarmAutoClearTick
  (36 bytes). Fallback A clears after 75 s without a repeat (slave period
  15 s); a return within 300 s after A only sets ALARM. USB `ALARM` shows
  the queue and C/A counts. Tested in test_alarm (emulator); the full
  alarm/clear path on hardware waits for KI-23 on the slave.
- Where: `Application/Library/command_handlers.c:395-404` (handleAlarmMessage),
  `Application/Library/power_sleep.c:86` (Power_WakeForError).
- Problem: the alarm only turns the backlight on; the control screen keeps
  the selected motor and shows no notice. A lost link has
  ScrnDcs_ShowConnectionError(), an alarm has nothing similar.
  `alarmReported` is set TRUE and never cleared.
- Effect: while M11 is shown, an alarm on M12 lights the display with nothing
  to say why. Once a motor reported an alarm it shows the alarm until reboot.
  The control screen only shows "ALARM" and a triangle: `alarmCode` and
  `alarmDevTime` are stored (command_handlers.c:403-404) but never displayed,
  and there is no way to acknowledge an alarm.
- Fix (decided 2026-11-27): an alarm screen.
  - When a motor reports an alarm, open an alarm screen over the current one
    with the details: the motor (`D1 M2. Motor nuoc`, see KI-22), the alarm
    (lost input power / lost motor power / phase currents differ, from
    `alarmCode`) and when it happened (`alarmDevTime`, device clock).
  - The buzzer sounds continuously (`eBuzzer_Mode_AlarmLong`) while the
    screen is open.
  - CENTER acknowledges: buzzer off, the alarm screen closes.
  - If the remote was on device control, it comes back showing the alarmed
    motor (curDevice/curModule set to it); otherwise it returns to the
    screen it was on.
  - Several alarms: queue them and show them one by one; each CENTER
    acknowledges the one on screen and opens the next.
  - While an editor or pairing is open the remote does not switch screens:
    the status bar shows "ALARM" and the buzzer sounds; the queued alarm
    screen opens by itself once the user leaves the editor/pairing.
  - Acknowledging only silences and closes the screen. `alarmReported` (the
    "ALARM" status on the control screen) stays until the device reports the
    alarm cleared.
  - A hidden motor raises nothing: no screen, no buzzer, no status-bar text.
  - Clearing `alarmReported` (decided 2026-11-27, option A+C):
    - C (main): the slave sends CMD_ALARM_MESSAGE with the new code
      ALARM_CLEARED (0x80) for that module when the alarm clears; the remote
      clears `alarmReported` on it. Code 0 (ALARM_NONE) is never treated as
      a clear: today's slave sends 0 for real alarms (see KI-23), so a
      remote that read 0 as "cleared" would never show their alarms.
    - A (fallback): the slave repeats an active alarm every 15 s. If no
      CMD_ALARM_MESSAGE for that motor arrives for 60..90 s while the link is
      up, the remote clears `alarmReported` itself. Never while `linkLost`.
      This timeout depends on the slave's 15 s period; keep it well above it
      and note the coupling in both repos.
    - An alarm that comes back soon after A cleared it (weak signal, three
      repeats lost) only sets "ALARM" again: no alarm screen, no buzzer.
    - Log on the USB console whether C or A cleared an alarm.
    - Compatibility: new remote + old slave still shows alarms (code 0,
      type unknown) and A clears them; old remote + new slave shows
      ALARM_CLEARED as an alarm, so update the slave first (as KI-11).
    - Cleared before acknowledgement (decided 2026-11-27): the alarm screen
      stays until CENTER, shows "CLEARED" and the buzzer stops.
  - Slave changes needed: KI-23.

### KI-9: USB console stops reading until the remote is woken or replugged

- Fixed: 2026-11-27, commit "fix: no STOP mode on external power (KI-9)".
  Root cause inferred from the code; the stall could not be reproduced on
  demand (100 s idle with COM6 closed did not trigger it). Reopen if it
  happens again with this firmware.
- Cause: usbActive() needs SOF within 2 s. When Windows suspends the idle USB
  device (USB selective suspend is enabled on the bench PC), SOF stops, the
  remote goes to SLEEP after IDLE and Power_TryStop() enters STOP. STOP wakes
  only on LoRa DIO, buttons and the RTC (no USB wake-up line), so the host's
  resume and writes go unanswered until a button press.
- How: Power_TryStop() never enters STOP while the charger reports external
  power (CHRG or STDBY active). SLEEP (backlight off, slow scans) still
  applies; on battery STOP is unchanged. Tested in test_power_policy (same
  idle setup: battery enters STOP, charging or full does not).

### KI-12: History events do not record the motor

- Fixed: 2026-11-27, commit "fix: record the motor of each history event (KI-12)".
- How: HistoryEvent.flags bits 1..3 (HIST_MODULE_MASK) carry the module of a
  motor event (ON, OFF, ALARM, CLEAR). The record size, field order and CRC are
  unchanged, and records written before have the bits clear, which reads as
  module 0 (single-motor devices), so stored journals need no conversion. The
  remote accepts modules 0..5 and still rejects other flag bits. The event
  detail title names the motor ("M12 Event"); list rows add "M<d><m>" only for
  devices with several motors. Link events stay device-level ("M1 Event").
  The slave's header defines the same bits; SingleMotor leaves them 0.

### KI-4: Editing a motor without a storageData.motors slot is lost silently

- Fixed: 2026-11-27, commit "fix: small screen issues KI-4..KI-8". Not reachable from the UI since b881d5f
  (the control screen only opens Device setting for a visible motor); fixed
  defensively.
- How: ScrnEdss_CanEdit(item) refuses motor items (threshold, delay, lock,
  hide, name) when the motor has no slot. Device setting gives a long beep
  instead of opening the editor, and the editor refuses to store (long beep,
  no flash write). Delete and auto-status stay editable (device settings).

### KI-5: History picker shows deleted devices as "[Hidden]"

- Fixed: 2026-11-27, commit "fix: small screen issues KI-4..KI-8".
- How: "[Hidden]" only for a device that is not deleted.

### KI-6: Labels hard-code module 1

- Fixed: 2026-11-27, commit "fix: small screen issues KI-4..KI-8".
- How: rule "M<device>" for device-level labels, "M<device><module>" for one
  motor. The connection-lost notice, history title and picker show "M<device>";
  device manager rows show "M<device>" with the motor's name, or "<n> motors"
  when the device has several.

### KI-7: Lock/Hide confirm always rewrites flash

- Fixed: 2026-11-27, commit "fix: small screen issues KI-4..KI-8".
- How: applySelection() returns whether Lock, Hide or Delete changed; the
  configuration is saved only then (both the click and the long-press paths).

### KI-8: Pairing screen redraws twice when the motor pool is full

- Fixed: 2026-11-27, commit "fix: small screen issues KI-4..KI-8".
- How: connect() calls Main_ConnectToDevice() first and draws the screen once
  with CONNECTING or NO_ROOM.

### KI-13: Flash_WriteData is dead code

- Fixed: 2026-11-27, commit "refactor: remove dead Flash_WriteData (KI-13)".
- How: removed from flash.c/flash.h. The linker already dropped it, so the
  application binary is unchanged (CRC32 E80B8C75).

### KI-10: Pairing resets motor settings on the remote but not on the slave

- Fixed: 2026-11-27, Lora_device commit 1ef8f76 (pairing reset) and remote
  commit 41032bc (interim sync removed).
- How: the slave sets threshold, delay and auto-status to 0 when it accepts
  CMD_CONFIG_CONNECTION, in the same flash record as the new radio settings.
  The remote already gives every motor these defaults in storePairedDevice, so
  no CMD_SET_CONFIG is needed. Bench: slave A=2 -> A=0 at CONFIRM, remote AUTO=0.
- History: 926d09a first fixed it on the remote by sending CMD_SET_CONFIG once
  the slave was heard on its new node; replaced because that sync was lost on a
  remote restart, needed retries (motor ON) and extra radio traffic.

### KI-1: Modules other than 0 never receive status or alarms

- Fixed: 2026-11-26, commit 59abdc6 (slave: Lora_device c52194c).
- How: the link monitor probes with moduleIndex 0xFF and the slave answers
  with one record per motor (docs/STATUS_ALL.md); handleGetStatus applies
  each record to `Main_MotorState(devNo, module)`; alarms are accepted for
  modules 0..5. Rather than probing every module, one frame carries all.

### KI-2: Schedule tracking is per device, commands are per motor

- Fixed: 2026-11-26, commit 59abdc6.
- How: `Schedule_CancelForMotor` / `Schedule_GetStateForMotor` take
  (node, module), and `Schedule_HandleStatus` matches the tracked module.
  Covered by tools/test_status_protocol.py.

## Closed (not fixed)

### KI-33: After pairing the slave stays in configuration mode until CONFIRM

- Closed: 2026-11-28, won't fix (owner decision). Pairing keeps the
  confirmation on the slave: hold CONFIRM (or restart it) after "Connected!".
- Found: 2026-11-28 on the bench (KI-27 test).
- Where: lora_device `Core/Src/main.c` (only a long CONFIRM press or a reboot
  sets SYSSTATE_RUNNING), `Library/commandHandlers.c` handleConfigConnection.
- Problem: CMD_CONFIG_CONNECTION stores the new address, but the slave keeps
  listening on the configuration network until someone holds CONFIRM on it
  (or it restarts). The remote shows "Connected!" meanwhile.
- Effect: after re-pairing (also after CMD_UNPAIR) the device sends no status
  and the remote reports a lost link after LOST seconds unless the user goes
  to the slave. On the bench a SWD reset brought it up with the new address
  and status every 15 s.
- Fix (proposed): switch to RUNNING with the new address shortly (e.g. 500 ms)
  after a successful CONFIG_CONNECTION reply, as CMD_UNPAIR does the other way.

### KI-31: Remote restarted once during an alarm (cause unknown)

- Closed: 2026-11-27, not a firmware fault; the user touched the remote, which
  restarted it. Kept for the reset-cause idea below.
- Found: 2026-11-27 on the bench, firmware CRC 65850F42 (KI-17 + KI-22).
- Seen: uptime (LINK NOW) shows a restart about 18 s after a low-current
  alarm opened the alarm screen, near the slave's first 15 s repeat. The
  remote was on USB power (no STOP). Not reproduced: 50 s of repeats,
  acknowledge with CENTER and OFF afterwards did not restart it.
- Notes: HardFault/Error_Handler loop forever (no reset), there is no
  watchdog; the only software resets are STOP clock recovery (not used on
  USB power) and the USB BOOTLOADER command. A reset-cause readout
  (RCC->CSR at boot, shown in DIAG) would tell a pin/power reset from a
  software one next time.
- 2026-11-28: DIAG now shows RESET=<flags> (0x04 pin, 0x08 power-on/brown-out,
  0x10 software, 0x20/0x40 watchdog, 0x80 low power); flags are cleared at boot.

### KI-3: Firmware upgrade wipes all pairings and settings

- Where: `Application/Library/config_store.c:46` (Config_Load); commit 129df91
  removed the CFG2/raw load paths.
- Problem: only "CFG3" slots of size `sizeof(SystemStorageData_t)` are accepted;
  anything else falls back to loadDefaults() and is saved immediately.
- Effect: a unit on CFG2 firmware loses all paired devices and radio settings
  after the update.
- Closed: 2026-11-27, intended (owner decision). There is only one remote and
  it already converted to CFG3 with firmware 55588a5, so the conversion was
  removed on purpose (129df91). Older blocks are not read.

### KI-11: New remote with an old slave reports the link as lost

- Where: `Application/Library/link_monitor.c` sendProbe (moduleIndex 0xFF);
  slaves older than Lora_device c52194c ignore moduleIndex != 0.
- Problem: probes for every module go unanswered by an old slave.
- Effect: after a remote-only update the device shows "NO LINK" although it
  works. Documented in docs/STATUS_ALL.md: update the slave first.
- Closed: 2026-11-27, won't fix (owner decision). Always update the slave
  before the remote.
- Fix (if ever needed): after a probe gets no answer, retry with moduleIndex 0
  and remember that the device needs single-module requests.
