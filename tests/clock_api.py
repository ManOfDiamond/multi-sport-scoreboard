import json
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import urlopen

from undo_redo_api import BASE, request


def start(sport, **setup):
    request("/start", "POST", {"sport": sport, "team1": "A", "team2": "B", **setup})


def next_event(stream):
    while True:
        line = stream.readline().decode()
        if line.startswith("data: "):
            return json.loads(line[6:])


class ClockTests(unittest.TestCase):
    def test_period_selection(self):
        start("Basketball", periods=2, periodMinutes=20, extraMinutes=3, shotSeconds=30)
        state = request("/scores")
        self.assertEqual((state["periods"], state["periodMs"], state["shotMs"]), (2, 1200000, 30000))
        request("/clock", "POST", {"action": "next"})
        state = request("/clock", "POST", {"action": "next"})
        self.assertEqual((state["period"], state["periodMs"]), (3, 180000))

        with self.assertRaises(HTTPError) as error:
            start("Football", periodMinutes=999)
        self.assertEqual(error.exception.code, 400)
        error.exception.close()

    def test_two_viewers_stay_in_sync(self):
        start("Basketball")
        with urlopen(BASE + "/events", timeout=5) as one, urlopen(BASE + "/events", timeout=5) as two:
            next_event(one), next_event(two)
            for path, params, key in [
                ("/clock", {"action": "start"}, "running"),
                ("/shotclock", {"action": "start"}, "shotRunning"),
            ]:
                began = time.monotonic()
                request(path, "POST", params)
                first, second = next_event(one), next_event(two)
                self.assertTrue(first[key] and second[key])
                self.assertLess(time.monotonic() - began, 1.0)


if __name__ == "__main__":
    executable = Path(sys.argv.pop(1)).resolve()
    with tempfile.TemporaryDirectory() as folder:
        # Run a copy so test matches never touch the real scores.csv
        copy = Path(folder) / executable.name
        shutil.copy2(executable, copy)
        shutil.copytree(Path(__file__).resolve().parent.parent / "public", Path(folder) / "public")
        server = subprocess.Popen([str(copy)], stdout=subprocess.DEVNULL)
        try:
            for _ in range(50):
                try:
                    request("/scores")
                    break
                except OSError:
                    time.sleep(0.1)
            result = unittest.main(exit=False).result
        finally:
            server.terminate()
            server.wait()
    sys.exit(not result.wasSuccessful())
