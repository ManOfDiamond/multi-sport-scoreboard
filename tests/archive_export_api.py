import concurrent.futures
import csv
import io
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unittest

from pathlib import Path
from urllib.error import HTTPError
from urllib.parse import urlencode
from urllib.request import Request, urlopen

BASE = "http://127.0.0.1:8080"


def raw_request(path, method="GET", params=None):
    body = urlencode(params or {}).encode() if method == "POST" else None
    req = Request(BASE + path, data=body, method=method)
    with urlopen(req, timeout=5) as response:
        return response.status, dict(response.headers), response.read().decode("utf-8")


def request_json(path, method="GET", params=None):
    status, headers, text = raw_request(path, method=method, params=params)
    return status, headers, json.loads(text)


class ArchiveAndExportApiTests(unittest.TestCase):

    def test_01_empty_archive_and_exports(self):
        status, _, data = request_json("/history")
        self.assertEqual(status, 200)
        self.assertEqual(data, [])

        status, headers, text = raw_request("/history/export?format=json")
        self.assertEqual(status, 200)
        self.assertIn("application/json", headers.get("Content-Type", ""))
        self.assertIn("attachment", headers.get("Content-Disposition", ""))
        self.assertEqual(json.loads(text), [])

        status, headers, text = raw_request("/history/export?format=csv")
        self.assertEqual(status, 200)
        self.assertIn("text/csv", headers.get("Content-Type", ""))
        self.assertIn("attachment", headers.get("Content-Disposition", ""))
        rows = list(csv.reader(io.StringIO(text)))
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0], ["ID", "Sport", "Team 1", "Score 1", "Team 2", "Score 2", "Result"])

    def test_02_archive_matches_filter_details_and_exports(self):
        # Match 1: Football with special characters (comma, ampersand) in team names
        request_json("/start", "POST", {
            "sport": "Football",
            "team1": "Lions, FC",
            "team2": "Tigers & Co"
        })
        for _ in range(5):
            request_json("/update", "POST", {"team": "Lions, FC", "points": 1})

        # Match 2: Basketball abandoned
        request_json("/start", "POST", {
            "sport": "Basketball",
            "team1": "Alpha",
            "team2": "Beta"
        })
        request_json("/update", "POST", {"team": "Alpha", "points": 3})
        request_json("/abandon", "GET")

        # Verify full history
        status, _, all_matches = request_json("/history")
        self.assertEqual(status, 200)
        self.assertEqual(len(all_matches), 2)
        self.assertEqual(all_matches[0]["id"], 1)
        self.assertEqual(all_matches[0]["sport"], "Football")
        self.assertEqual(all_matches[0]["team1"], "Lions, FC")
        self.assertEqual(all_matches[0]["score1"], 5)
        self.assertEqual(all_matches[1]["id"], 2)
        self.assertEqual(all_matches[1]["remark"], "Abandoned")

        # Sport filtering
        status, _, football = request_json("/history?sport=Football")
        self.assertEqual(status, 200)
        self.assertEqual(len(football), 1)
        self.assertEqual(football[0]["sport"], "Football")

        status, _, cricket = request_json("/history?sport=Cricket")
        self.assertEqual(status, 200)
        self.assertEqual(cricket, [])

        # Invalid sport filter -> 400
        with self.assertRaises(HTTPError) as err:
            raw_request("/history?sport=Hockey")
        self.assertEqual(err.exception.code, 400)
        err.exception.close()

        # Individual match retrieval
        status, _, match1 = request_json("/history/1")
        self.assertEqual(status, 200)
        self.assertEqual(match1["id"], 1)
        self.assertEqual(match1["team1"], "Lions, FC")

        # Nonexistent match -> 404
        with self.assertRaises(HTTPError) as err:
            raw_request("/history/999")
        self.assertEqual(err.exception.code, 404)
        err.exception.close()

        # Malformed ID -> 400
        with self.assertRaises(HTTPError) as err:
            raw_request("/history/not-an-id")
        self.assertEqual(err.exception.code, 400)
        err.exception.close()

        # Full archive JSON export
        status, headers, json_text = raw_request("/history/export?format=json")
        self.assertEqual(status, 200)
        self.assertIn("application/json", headers.get("Content-Type", ""))
        self.assertIn('filename="match_history.json"', headers.get("Content-Disposition", ""))
        exported_json = json.loads(json_text)
        self.assertEqual(len(exported_json), 2)

        # Full archive CSV export (verify RFC 4180 escaping)
        status, headers, csv_text = raw_request("/history/export?format=csv")
        self.assertEqual(status, 200)
        self.assertIn("text/csv", headers.get("Content-Type", ""))
        self.assertIn('filename="match_history.csv"', headers.get("Content-Disposition", ""))
        rows = list(csv.reader(io.StringIO(csv_text)))
        self.assertEqual(len(rows), 3)
        self.assertEqual(rows[1][2], "Lions, FC")
        self.assertEqual(rows[1][4], "Tigers & Co")

        # Individual match exports
        status, headers, single_json = raw_request("/history/1/export?format=json")
        self.assertEqual(status, 200)
        self.assertIn('filename="match_1.json"', headers.get("Content-Disposition", ""))
        self.assertEqual(json.loads(single_json)["id"], 1)

        status, headers, single_csv = raw_request("/history/1/export?format=csv")
        self.assertEqual(status, 200)
        self.assertIn('filename="match_1.csv"', headers.get("Content-Disposition", ""))
        single_rows = list(csv.reader(io.StringIO(single_csv)))
        self.assertEqual(len(single_rows), 2)
        self.assertEqual(single_rows[1][2], "Lions, FC")

        # Nonexistent match export -> 404
        with self.assertRaises(HTTPError) as err:
            raw_request("/history/999/export?format=json")
        self.assertEqual(err.exception.code, 404)
        err.exception.close()

    def test_03_concurrent_history_and_export_requests(self):
        paths = [
            "/history",
            "/history?sport=Football",
            "/history/1",
            "/history/export?format=json",
            "/history/export?format=csv",
            "/history/1/export?format=csv",
        ]

        def fetch(path):
            status, _, body = raw_request(path)
            return status, body

        with concurrent.futures.ThreadPoolExecutor(max_workers=12) as pool:
            futures = [pool.submit(fetch, paths[i % len(paths)]) for i in range(36)]
            for fut in concurrent.futures.as_completed(futures):
                status, body = fut.result()
                self.assertEqual(status, 200)
                self.assertTrue(len(body) > 0)


def main():
    executable = Path(sys.argv[1]).resolve()

    with socket.socket() as sock:
        sock.settimeout(0.5)
        if sock.connect_ex(("127.0.0.1", 8080)) == 0:
            raise RuntimeError("Stop the existing scoreboard server first.")

    with tempfile.TemporaryDirectory() as directory:
        folder = Path(directory)
        test_exe = folder / executable.name

        shutil.copy2(executable, test_exe)
        shutil.copytree(executable.parent / "public", folder / "public")

        server = subprocess.Popen([str(test_exe)], cwd=folder)

        try:
            deadline = time.monotonic() + 15
            while time.monotonic() < deadline:
                if server.poll() is not None:
                    raise RuntimeError("Server stopped unexpectedly.")
                try:
                    raw_request("/scores")
                    break
                except OSError:
                    time.sleep(0.2)
            else:
                raise RuntimeError("Server failed to start.")

            suite = unittest.defaultTestLoader.loadTestsFromTestCase(ArchiveAndExportApiTests)
            result = unittest.TextTestRunner(verbosity=2).run(suite)
            return 0 if result.wasSuccessful() else 1
        finally:
            server.terminate()
            try:
                server.wait(timeout=5)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()


if __name__ == "__main__":
    sys.exit(main())
