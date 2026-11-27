"""Built-ARM checks of the alarm screen and alarm clearing (KI-17). No board access."""
import struct
import unittest

import test_visibility as h
from test_visibility import MOT_DEVICE, MOT_HIDE, MOT_MODULE, ST_ALARM, ST_ALARM_TIME
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_SP,
                              UC_ARM_REG_PC, UC_ARM_REG_LR)

OFF, SHORT, ALARM_TONE = 0, 1, 5           # eBuzzer_Mode_...
LOW_CURRENT, CLEARED = 4, 0x80              # eAlarm_Name_...
RUN_ALARM = 3                               # eSystem_RunMode_Alarm
SILENCE, QUIET = 75000, 300000              # ALARM_SILENCE_CLEAR_MS, ALARM_RETURN_QUIET_MS
LINK_LOST = h.DEV_CONNECTION_ERROR


class AlarmTests(h.FirmwareHarness):
    def setUp(self):
        super().setUp()
        self.add(0)                                                  # D1 M1 in pool slot 0
        self.put(self.mot(20, MOT_DEVICE), 0)                        # D1 M2 in pool slot 20
        self.put(self.mot(20, MOT_MODULE), 1)
        self.add(1)                                                  # D2 M1 in pool slot 1
        self.select(0)
        self.buzzer, self.switches, self.texts = [], [], {}
        self.current = h.symbol("currentScreen")[0]
        self.show("deviceControlScreen")
        names = ["Main_SetBuzzerMode", "ScrnCommon_Switch", "Power_WakeForError", "UG_TextboxSetText",
                 "UG_TextboxSetForeColor", "ScrnCommon_UpdateBattery", "UG_Update"]
        hooks = {h.symbol(n)[0] & ~1: n for n in names}

        def intercept(cpu, address, size, data):
            name = hooks.get(address)
            if name is None:
                return
            if name == "Main_SetBuzzerMode":
                self.buzzer.append(cpu.reg_read(UC_ARM_REG_R0))
            elif name == "ScrnCommon_Switch":
                target = cpu.reg_read(UC_ARM_REG_R0)
                self.switches.append(target)
                cpu.mem_write(self.current, struct.pack("<I", target))
            elif name == "Power_WakeForError":
                self.put(self.system + 68, RUN_ALARM)
            elif name == "UG_TextboxSetText":
                self.texts[cpu.reg_read(UC_ARM_REG_R1)] = bytes(cpu.mem_read(cpu.reg_read(UC_ARM_REG_R2), 16)) \
                    .split(b"\0")[0].decode()
            cpu.reg_write(UC_ARM_REG_R0, 0)
            cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))
        self.cpu.hook_add(UC_HOOK_CODE, intercept)

    # Helpers -------------------------------------------------------------
    def screen(self, name):
        return h.symbol(name)[0]

    def show(self, name):
        self.cpu.mem_write(self.current, struct.pack("<I", self.screen(name)))

    def on_screen(self):
        return struct.unpack("<I", bytes(self.cpu.mem_read(self.current, 4)))[0]

    def report(self, device, module, code=LOW_CURRENT, dev_time=1800000000, now=1000):
        # Alarm_Report has five arguments; the fifth goes on the stack.
        sp, stop = 0x2000F000, 0x0807FFF0
        self.cpu.mem_write(sp, struct.pack("<I", now))
        for reg, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3),
                              (device, module, code, dev_time)):
            self.cpu.reg_write(reg, value)
        self.cpu.reg_write(UC_ARM_REG_SP, sp)
        self.cpu.reg_write(UC_ARM_REG_LR, stop | 1)
        self.cpu.emu_start(h.symbol("Alarm_Report")[0] | 1, stop, count=50000)
        self.assertEqual(self.cpu.reg_read(UC_ARM_REG_PC), stop)

    def tick(self, now):
        self.call("Alarm_Tick", now, count=100000)

    def count(self):
        return self.call("Alarm_Count") & 0xFF

    def active(self, slot):
        return self.get(self.state_of(slot, ST_ALARM))

    def acknowledge(self):
        self.call("screen_as.o:centerClicked", count=100000)

    def stats(self):
        raised, c, a = struct.unpack("<III", bytes(self.cpu.mem_read(h.symbol("alarmStats")[0], 12)))
        return raised, c, a, chr(self.get(h.symbol("alarmStats")[0] + 12))

    # Raising -------------------------------------------------------------
    def test_new_alarm_opens_the_alarm_screen_and_sounds(self):
        self.report(0, 1)
        self.tick(1100)
        self.assertEqual(self.on_screen(), self.screen("alarmScreen"))
        self.assertEqual(self.buzzer[-1], ALARM_TONE)
        self.assertEqual(self.get(self.system + 68), RUN_ALARM)
        self.assertEqual(self.active(20), 1)

    def test_repeats_keep_one_entry_and_the_start_time(self):
        self.report(0, 1, dev_time=1800000000, now=1000)
        self.report(0, 1, dev_time=1800000015, now=16000)
        self.assertEqual(self.count(), 1)
        self.assertEqual(struct.unpack("<I", bytes(self.cpu.mem_read(self.state_of(20, ST_ALARM_TIME), 4)))[0],
                         1800000000)

    def test_code_zero_from_an_old_slave_is_an_alarm(self):
        self.report(0, 0, code=0)
        self.assertEqual(self.count(), 1)
        self.assertEqual(self.active(0), 1)

    def test_hidden_motor_raises_nothing(self):
        self.put(self.mot(20, MOT_HIDE), 1)
        self.report(0, 1)
        self.tick(1100)
        self.assertEqual((self.count(), self.buzzer, self.switches), (0, [], []))
        self.assertEqual(self.active(20), 1)                          # recorded, not shown

    # Acknowledging -------------------------------------------------------
    def test_center_acknowledges_and_control_shows_the_alarmed_motor(self):
        self.report(0, 1)
        self.tick(1100)
        self.acknowledge()
        self.assertEqual(self.count(), 0)
        self.assertEqual(self.on_screen(), self.screen("deviceControlScreen"))
        self.assertEqual((self.get(self.system + 60), self.get(self.system + 61)), (0, 1))
        self.assertIn(OFF, self.buzzer)
        self.assertEqual(self.active(20), 1)                          # "ALARM" stays until the device clears it

    def test_several_alarms_are_shown_one_by_one(self):
        self.report(0, 1)
        self.report(1, 0)
        self.tick(1100)
        self.acknowledge()
        self.assertEqual(self.count(), 1)
        self.assertEqual(self.on_screen(), self.screen("alarmScreen"))
        self.acknowledge()
        self.assertEqual(self.count(), 0)
        self.assertEqual((self.get(self.system + 60), self.get(self.system + 61)), (1, 0))

    def test_other_screens_are_restored_unchanged(self):
        self.show("mainMenuScreen")
        self.report(0, 1)
        self.tick(1100)
        self.acknowledge()
        self.assertEqual(self.on_screen(), self.screen("mainMenuScreen"))
        self.assertEqual((self.get(self.system + 60), self.get(self.system + 61)), (0, 0))

    def test_editor_is_not_replaced_but_the_buzzer_sounds(self):
        self.show("editDeviceSettingScreen")
        self.report(0, 1)
        self.tick(1100)
        self.assertEqual(self.switches, [])
        self.assertEqual(self.buzzer[-1], ALARM_TONE)
        self.call("ScrnCommon_StatusBarUpdate")
        self.assertEqual(self.texts.get(0), "ALARM")
        self.show("deviceSettingScreen")                              # user left the editor
        self.tick(1200)
        self.assertEqual(self.on_screen(), self.screen("alarmScreen"))

    # Clearing ------------------------------------------------------------
    def test_device_clear_keeps_the_screen_marked_cleared_and_silent(self):
        self.report(0, 1)
        self.tick(1100)
        self.report(0, 1, code=CLEARED, now=5000)
        self.tick(5100)
        self.assertEqual(self.active(20), 0)
        self.assertEqual(self.on_screen(), self.screen("alarmScreen"))
        self.assertEqual(self.count(), 1)                             # still waits for CENTER
        self.assertEqual(self.buzzer[-1], OFF)
        self.assertEqual(self.stats()[1:], (1, 0, "C"))

    def test_silence_fallback_clears_while_the_link_is_up(self):
        self.report(0, 1, now=1000)
        self.tick(1000 + SILENCE - 1)
        self.assertEqual(self.active(20), 1)
        self.tick(1000 + SILENCE)
        self.assertEqual(self.active(20), 0)
        self.assertEqual(self.stats()[1:], (0, 1, "A"))

    def test_silence_fallback_waits_while_the_link_is_lost(self):
        self.put(self.dev(0, LINK_LOST), 1)
        self.report(0, 1, now=1000)
        self.tick(1000 + 10 * SILENCE)
        self.assertEqual(self.active(20), 1)

    def test_alarm_back_soon_after_the_fallback_only_sets_alarm(self):
        self.report(0, 1, now=1000)
        self.tick(1100)
        self.acknowledge()
        self.tick(1000 + SILENCE)                                     # A clears it
        self.buzzer.clear()
        self.report(0, 1, now=1000 + SILENCE + 20000)                 # back within the quiet window
        self.assertEqual(self.active(20), 1)
        self.assertEqual(self.count(), 0)
        self.report(1, 0, now=1000 + SILENCE + 20000)                 # other motors still raise
        self.assertEqual(self.count(), 1)

    def test_alarm_back_after_the_quiet_window_raises_again(self):
        self.report(0, 1, now=1000)
        self.tick(1100)
        self.acknowledge()
        self.tick(1000 + SILENCE)
        self.report(0, 1, now=1000 + SILENCE + QUIET + 1)
        self.assertEqual(self.count(), 1)


    # Lost link (same screen and buzzer) ------------------------------------
    def link_lost(self, device=1, time=1800000000):
        self.put(self.dev(device, LINK_LOST), 1)
        self.call("Alarm_ReportLinkLost", device, time)

    def render_alarm(self):
        self.call("screen_as.o:render", count=100000)

    def test_lost_link_opens_the_alarm_screen_and_sounds(self):
        self.link_lost(1)
        self.tick(1100)
        self.render_alarm()
        self.assertEqual(self.on_screen(), self.screen("alarmScreen"))
        self.assertEqual(self.buzzer[-1], ALARM_TONE)
        self.assertEqual(self.get(self.system + 68), RUN_ALARM)
        self.assertEqual(self.texts.get(8), "No link")
        self.assertEqual((self.texts.get(26), self.texts.get(27)), ("D2.", ""))  # device tag, no motor
        self.assertEqual(self.texts.get(9), "Since:")

    def test_ok_returns_to_the_device_which_shows_no_link(self):
        self.link_lost(1)
        self.tick(1100)
        self.acknowledge()
        self.assertEqual(self.on_screen(), self.screen("deviceControlScreen"))
        self.assertEqual((self.get(self.system + 60), self.get(self.system + 61)), (1, 0))
        self.assertIn(OFF, self.buzzer)                               # "!Error" there: test_ui_consistency

    def test_link_back_before_ok_marks_it_and_stops_the_buzzer(self):
        self.link_lost(1)
        self.tick(1100)
        self.put(self.dev(1, LINK_LOST), 0)
        self.call("Alarm_ReportLinkBack", 1)
        self.tick(1200)
        self.assertEqual(self.on_screen(), self.screen("alarmScreen"))
        self.assertEqual(self.buzzer[-1], OFF)
        self.render_alarm()
        self.assertEqual(self.texts.get(11), "LINK BACK")
        self.assertEqual(self.count(), 1)                             # still waits for OK

    def test_hidden_device_raises_no_link_alarm(self):
        self.put(self.mot(1, MOT_HIDE), 1)
        self.link_lost(1)
        self.tick(1100)
        self.assertEqual((self.count(), self.buzzer, self.switches), (0, [], []))

    def test_link_and_motor_alarms_queue_together(self):
        self.report(0, 1)
        self.link_lost(1)
        self.link_lost(1)                                             # repeated loss: one entry
        self.assertEqual(self.count(), 2)
        self.tick(1100)
        self.acknowledge()
        self.render_alarm()
        self.assertEqual(self.texts.get(8), "No link")                # next on screen


if __name__ == "__main__":
    unittest.main(verbosity=2)
