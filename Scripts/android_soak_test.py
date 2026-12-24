import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import android_soak

MEMINFO = """Applications Memory Usage (in Kilobytes):
Uptime: 1234 Realtime: 1234

** MEMINFO in pid 4321 [dev.shalltear.game] **
                   Pss  Private  Private  SwapPss      Rss     Heap     Heap     Heap
                 Total    Dirty    Clean    Dirty    Total     Size    Alloc     Free
        TOTAL   183412   150000    20000        0   220000    32768    20000    12768

 App Summary
           TOTAL PSS:   183412            TOTAL RSS:   220000       TOTAL SWAP PSS:        0
"""

LOG = """I/Shalltear: started
E/Shalltear: shader 'x' failed to compile
W/Shalltear: a warning
E/AndroidRuntime: FATAL EXCEPTION: main
I/ActivityManager: ANR in dev.shalltear.game
E/OtherApp: not ours
F/libc: Fatal signal 11
"""


class FakeAdb:

	def __init__(self, pss=(100000, 100000), running=True, fail=None, log=""):
		self.calls = []
		self.pss = list(pss)
		self.alive = running
		self.fail = fail
		self.log = log

	def shell(self, command, timeout=60):
		self.calls.append(command)
		if self.fail and command.startswith(self.fail):
			return 1, "error: refused"
		if command.startswith("pidof"):
			return (0, "4321\n") if self.alive else (1, "")
		if command.startswith("dumpsys meminfo"):
			value = self.pss.pop(0) if len(self.pss) > 1 else self.pss[0]
			return 0, f"           TOTAL PSS:   {value}            TOTAL RSS:   1\n"
		return 0, ""

	def logcat(self, arguments, timeout=120):
		self.calls.append("logcat " + " ".join(arguments))
		return 0, self.log if arguments[:1] == ["-d"] else ""


def quiet_soak(adb, cycles, **extra):
	lines = []
	code = android_soak.soak(adb, "dev.shalltear.game", "dev.shalltear.player.PlayerActivity", cycles, say=lines.append, settle=0,
							 sleep=lambda seconds: None, **extra)
	return code, lines


class ParseTest(unittest.TestCase):

	def test_pss_comes_from_the_summary(self):
		self.assertEqual(android_soak.parse_pss_kb(MEMINFO), 183412)

	def test_pss_of_an_older_listing(self):
		self.assertEqual(android_soak.parse_pss_kb("        TOTAL    51234    40000\n"), 51234)

	def test_no_pss_is_none(self):
		self.assertIsNone(android_soak.parse_pss_kb("No process found for: dev.shalltear.game\n"))

	def test_error_lines_are_the_engine_crashes_and_anrs(self):
		found = android_soak.error_lines(LOG)
		self.assertEqual(found, [
			"E/Shalltear: shader 'x' failed to compile",
			"E/AndroidRuntime: FATAL EXCEPTION: main",
			"I/ActivityManager: ANR in dev.shalltear.game",
			"F/libc: Fatal signal 11",
		])

	def test_flat_memory_allows_a_floor_and_a_percentage(self):
		self.assertTrue(android_soak.memory_flat(100000, 100000 + 16 * 1024))
		self.assertFalse(android_soak.memory_flat(100000, 100000 + 16 * 1024 + 1))
		self.assertTrue(android_soak.memory_flat(400000, 460000))
		self.assertFalse(android_soak.memory_flat(400000, 460001))


class StepsTest(unittest.TestCase):

	def test_each_cycle_goes_home_rotates_resizes_and_trims(self):
		commands = [command for _, command in android_soak.cycle_steps(1, "dev.shalltear.game", "dev.shalltear.player.PlayerActivity")]
		self.assertEqual(commands, [
			"input keyevent KEYCODE_HOME",
			"am start -n dev.shalltear.game/dev.shalltear.player.PlayerActivity",
			"settings put system user_rotation 1",
			"wm size 900x1600",
			"wm size reset",
			"am send-trim-memory dev.shalltear.game RUNNING_CRITICAL",
		])

	def test_rotation_walks_each_turn(self):
		turns = [android_soak.cycle_steps(cycle, "p", "a")[2][1] for cycle in range(5)]
		self.assertEqual([turn.split()[-1] for turn in turns], ["0", "1", "2", "3", "0"])


class SoakTest(unittest.TestCase):

	def test_clean_soak_passes(self):
		adb = FakeAdb()
		code, lines = quiet_soak(adb, 3)
		self.assertEqual(code, 0)
		self.assertEqual(adb.calls.count("input keyevent KEYCODE_HOME"), 3)
		self.assertIn("settings put system accelerometer_rotation 1", adb.calls)
		self.assertIn("wm size reset", adb.calls[-6:])
		self.assertTrue(any("0 error line(s) in 3 cycle(s)" in line for line in lines))

	def test_an_error_line_fails_the_soak(self):
		code, lines = quiet_soak(FakeAdb(log="E/Shalltear: lost\n"), 2)
		self.assertEqual(code, 1)
		self.assertIn("  E/Shalltear: lost", lines)

	def test_memory_growth_fails_the_soak(self):
		code, lines = quiet_soak(FakeAdb(pss=(100000, 200000)), 2)
		self.assertEqual(code, 1)
		self.assertTrue(any("memory grew" in line for line in lines))

	def test_a_dead_game_stops_the_soak_and_restores_the_display(self):
		adb = FakeAdb()
		original = adb.shell

		def dies_after_first_trim(command, timeout=60):
			if command.startswith("am send-trim-memory"):
				adb.alive = False
			return original(command, timeout)

		adb.shell = dies_after_first_trim
		with self.assertRaises(android_soak.SoakError) as raised:
			quiet_soak(adb, 5)
		self.assertIn("gone after cycle 1", str(raised.exception))
		self.assertEqual(adb.calls[-3:], ["wm size reset", "settings put system user_rotation 0",
										  "settings put system accelerometer_rotation 1"])

	def test_a_refused_command_names_itself(self):
		with self.assertRaises(android_soak.SoakError) as raised:
			quiet_soak(FakeAdb(fail="wm size 1080"), 1)
		self.assertIn("'wm size 1080x1920' failed", str(raised.exception))

	def test_a_stopped_game_is_started_first(self):
		adb = FakeAdb(running=False)
		original = adb.shell

		def starts(command, timeout=60):
			if command.startswith("am start -W"):
				adb.alive = True
			return original(command, timeout)

		adb.shell = starts
		code, _ = quiet_soak(adb, 1)
		self.assertEqual(code, 0)
		self.assertEqual(adb.calls[1], "am start -W -n dev.shalltear.game/dev.shalltear.player.PlayerActivity --es args '--frames 10000000'")

	def test_the_log_is_written_when_asked(self):
		with tempfile.TemporaryDirectory() as folder:
			path = Path(folder) / "soak.log"
			quiet_soak(FakeAdb(log=LOG), 1, log_path=str(path))
			self.assertEqual(path.read_text(encoding="utf-8"), LOG)


class MainTest(unittest.TestCase):

	def run_main(self, arguments):
		out = io.StringIO()
		with mock.patch.object(sys, "argv", ["android_soak.py"] + arguments), contextlib.redirect_stdout(out):
			code = android_soak.main()
		return code, out.getvalue()

	def test_cycles_must_be_positive(self):
		code, out = self.run_main(["emulator-5554", "0", "--package", "dev.shalltear.game"])
		self.assertEqual(code, 1)
		self.assertIn("cycles must be above 0", out)

	def test_missing_adb_names_the_fetch(self):
		with mock.patch.object(android_soak, "ANDROID_DIR", Path(tempfile.gettempdir()) / "no-android-here"):
			code, out = self.run_main(["emulator-5554", "2", "--package", "dev.shalltear.game"])
		self.assertEqual(code, 1)
		self.assertIn(android_soak.FETCH_HINT, out)


if __name__ == "__main__":
	unittest.main()
