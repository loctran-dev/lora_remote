"""Built ARM Device-settings navigation, values and non-destructive editor return."""
import struct
import unittest
import test_visibility as harness
from test_general_menu import MenuHarness


class DeviceMenuTests(MenuHarness):
    def setUp(self):
        super().setUp()
        self.mocks(["ScrnCommon_SettingsMenuCreateStacked", "ScrnCommon_SettingsMenuBegin",
                    "ScrnCommon_SettingsMenuPage", "ScrnCommon_SettingsMenuRow",
                    "ScrnCommon_SettingsMenuUpdate", "Main_SetBuzzerMode",
                    "UG_WindowHide", "UG_WindowDelete", "screen_edss.o:init", "screen_edss.o:render"])
        self.add(0)
        self.select(0)
        self.call("Link_Init", 0)
        # Mirror the numeric-locale initialization normally done by C startup.
        locale = self.call("__rt_locale")
        numeric = self.call("_get_lc_numeric", 0, 0)
        self.cpu.mem_write(locale + 12, struct.pack("<I", numeric))
        self.call("Link_SetAutoStatus", 0, 2)
        self.module = self.state_of(0)
        self.cpu.mem_write(self.mot(0, harness.MOT_NAME), b"ABCDEFGHIJKLMNOPQRS\0")
        self.cpu.mem_write(self.mot(0, harness.MOT_THRESHOLD), struct.pack("<fI", 12.34, 30))
        self.put(self.mot(0, harness.MOT_LOCK), 1)
        for screen, init, render in [("editDeviceSettingScreen", "screen_edss.o:init", "screen_edss.o:render"),
                                     ("deviceSettingScreen", "screen_dss.o:init", "screen_dss.o:render")]:
            self.cpu.mem_write(harness.symbol(screen)[0] + 4,
                               struct.pack("<II", harness.symbol(init)[0] | 1,
                                           harness.symbol(render)[0] | 1))
        self.call("ScrnDss_ResetSelection")
        self.call("screen_dss.o:init")

    def render(self):
        self.calls.clear()
        self.call("screen_dss.o:render")
        return [call for call in self.calls if call[0] == "ScrnCommon_SettingsMenuRow"]

    def advance(self, count):
        for _ in range(count):
            self.call("screen_dss.o:rightClicked")

    def test_first_page_device_group(self):
        # KI-20: a "D1 Device" heading, then the device's settings; the first item is selected.
        self.name_device(0, "Tu dien 1")
        rows = self.render()
        self.assertEqual([row[3][0] for row in rows], ["D1 Device", "Name", "Auto status", "Delete device"])
        self.assertEqual([row[3][1] for row in rows], ["", "Tu dien 1", "2 s", "No"])
        self.assertEqual([row[1][3] for row in rows], [0, 1, 0, 0])

    def test_motor_group_follows_and_headings_are_skipped(self):
        self.advance(3)                                             # Name, Auto, Delete -> motor Name
        rows = self.render()
        self.assertEqual([row[3][0] for row in rows], ["D1.M1 Motor", "Name", "Low-current alarm", "Alarm delay"])
        self.assertEqual([row[3][1] for row in rows], ["", "ABCDEFGHIJKLMNOPQRS", "12.34 A", "30 s"])
        self.assertEqual([row[1][3] for row in rows], [0, 1, 0, 0])
        self.assertIn((4, 10), [call[1][:2] for call in self.calls if call[0] == "ScrnCommon_SettingsMenuPage"])
        self.advance(3)
        rows = self.render()
        self.assertEqual([row[3][:2] for row in rows][:2], [("Lock", "Yes"), ("Hide", "No")])

    def test_all_eight_editors_keep_selection_on_actual_cancel_path(self):
        storage = bytes(self.cpu.mem_read(self.storage, harness.STORAGE_SIZE))
        device = bytes(self.cpu.mem_read(self.device, harness.DEVICE_STRIDE))
        for position, item in [(1, 7), (2, 6), (3, 4), (5, 5), (6, 0), (7, 1), (8, 2), (9, 3)]:
            self.call("screen_dss.o:centerClicked")
            self.assertEqual(self.get(harness.symbol("indexOfSettingMenu")[0]), item)
            self.call("screen_edss.o:rightPressed")
            rows = self.render()
            self.assertTrue(rows[position % 4][1][3])
            self.advance(1)
        self.assertEqual(bytes(self.cpu.mem_read(self.storage, harness.STORAGE_SIZE)), storage)
        self.assertEqual(bytes(self.cpu.mem_read(self.device, harness.DEVICE_STRIDE)), device)

    def test_bounds_and_new_control_entry_reset(self):
        self.advance(20)
        self.assertEqual([row[1][3] for row in self.render()], [0, 1, 0, 0])   # Hide, last of page 3
        self.call("ScrnDss_ResetSelection")
        self.call("screen_dss.o:init")
        self.assertTrue(self.render()[1][1][3])                     # first item, below the heading
        for _ in range(20):
            self.call("screen_dss.o:leftClicked")
        self.assertTrue(self.render()[1][1][3])                     # the heading is never selected

    def test_labels_and_maximum_length_name_fit_the_shared_layout(self):
        for _ in range(2):
            for row in self.render():
                self.assertLessEqual(len(row[3][0]) * 6, 122)
                self.assertLessEqual(len(row[3][1]) * 6, 122)
            self.advance(4)


if __name__ == "__main__":
    unittest.main(verbosity=2)
