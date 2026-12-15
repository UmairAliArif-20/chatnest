#!/usr/bin/env python3
"""
Phase 5: ChatNest Automated Test Suite
Covers unit tests, integration tests, serial-vs-parallel equivalence, and bad-input/edge cases.
"""

import json
import os
import shutil
import socket
import subprocess
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RESULTS = []


def fnv1a_hex(data: str) -> str:
    h = 2166136261
    for ch in data.encode("utf-8"):
        h ^= ch
        h = (h * 16777619) & 0xFFFFFFFF
    return f"{h:08x}"


class RawClient:
    def __init__(self, port):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.f = self.sock.makefile("r", encoding="utf-8")

    def cmd(self, text):
        self.sock.sendall((text + "\n").encode("utf-8"))
        while True:
            line = self.f.readline()
            if not line:
                return ""
            line = line.rstrip("\r\n")
            if line.startswith("BROADCAST ") or line.startswith("PM_RECV "):
                continue
            return line

    def close(self):
        try:
            self.sock.sendall(b"QUIT\n")
        except OSError:
            pass
        self.sock.close()


def record(tc_id, category, name, passed, detail):
    RESULTS.append({
        "id": tc_id,
        "category": category,
        "name": name,
        "status": "PASS" if passed else "FAIL",
        "detail": detail,
    })
    print(f"[{tc_id}] {'PASS' if passed else 'FAIL'} - {name}: {detail}")


def main():
    # Clean temporary test directories
    d_par = ROOT / "data_test_par"
    d_ser = ROOT / "data_test_ser"
    for d in (d_par, d_ser):
        if d.exists():
            shutil.rmtree(d)

    # Start parallel server (4 OpenMP threads) and serial server
    par_proc = subprocess.Popen(
        [str(ROOT / "engine/chatnest_server"), "19090", "4", str(d_par)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE
    )
    ser_proc = subprocess.Popen(
        [str(ROOT / "engine/serial_server"), "19091", str(d_ser)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE
    )
    web_proc = subprocess.Popen(
        ["python3", str(ROOT / "client/web_client.py"), "19090", "18080"],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE
    )
    time.sleep(0.7)

    try:
        # TC-01: Unit Test - FNV-1a Checksum Determinism
        h1 = fnv1a_hex("ChatNest-Chunk-01")
        h2 = fnv1a_hex("ChatNest-Chunk-01")
        h3 = fnv1a_hex("ChatNest-Chunk-02")
        record("TC-01", "Unit", "FNV-1a Checksum Determinism", h1 == h2 and h1 != h3, f"hash={h1}")

        # TC-02: Integration - User Signup & Login
        c1 = RawClient(19090)
        r1 = c1.cmd("SIGNUP umair pass123")
        r2 = c1.cmd("LOGIN umair pass123")
        record("TC-02", "Integration", "Signup and Login", r1.startswith("OK") and r2.startswith("OK"), f"{r1} | {r2}")

        # TC-03: Integration - Room Join, Broadcast, and Server History Persistence
        c2 = RawClient(19090)
        c2.cmd("SIGNUP iqtedar pass456")
        c2.cmd("LOGIN iqtedar pass456")
        c1.cmd("JOIN pdc-lab")
        c2.cmd("JOIN pdc-lab")
        r_msg = c1.cmd("MSG pdc-lab Hello from Umair")
        hist = c2.cmd("HISTORY pdc-lab")
        record("TC-03", "Integration", "Room Messaging & History",
               r_msg.startswith("OK") and "Hello from Umair" in hist,
               f"history contains message ({r_msg})")

        # TC-04: Integration - Online Users List & Private Messaging
        online = c1.cmd("ONLINE")
        pm_rep = c1.cmd("PM iqtedar Meet at lab 2")
        poll_rep = c2.cmd("POLL")
        record("TC-04", "Integration", "Online List & Private Messages",
               "umair" in online and "iqtedar" in online and pm_rep.startswith("OK") and "Meet at lab 2" in poll_rep,
               f"online='{online}', pm='{pm_rep}'")

        # TC-05: Integration - Chunked File Upload with Disconnect & Resume
        chunks = ["CHUNK_ZERO_DATA_", "CHUNK_ONE_DATA__", "CHUNK_TWO_DATA__"]
        c1.cmd("FILE_START doc1 notes.txt 3 pdc-lab")
        a0 = c1.cmd(f"FILE_CHUNK doc1 0 {fnv1a_hex(chunks[0])} {chunks[0]}")
        # Simulate broken connection by closing socket and opening a fresh connection
        c1.close()
        c1 = RawClient(19090)
        c1.cmd("LOGIN umair pass123")
        st = c1.cmd("FILE_STATUS doc1")
        next_idx = int(st.split()[2])
        a1 = c1.cmd(f"FILE_CHUNK doc1 1 {fnv1a_hex(chunks[1])} {chunks[1]}")
        a2 = c1.cmd(f"FILE_CHUNK doc1 2 {fnv1a_hex(chunks[2])} {chunks[2]}")
        downloaded = c1.cmd("FILE_GET doc1")
        expected_body = "".join(chunks)
        record("TC-05", "Integration", "Chunked File Resume After Disconnect",
               next_idx == 1 and a0.startswith("OK") and a1.startswith("OK") and a2.startswith("OK")
               and downloaded == f"FILE_DATA {expected_body}",
               f"resumed at chunk {next_idx}, verified exact 48-byte reassembly")

        # TC-06: Equivalence - Serial Prototype vs Parallel OpenMP Engine
        sc = RawClient(19091)
        sc.cmd("SIGNUP umair pass123")
        sc.cmd("LOGIN umair pass123")
        sc.cmd("JOIN pdc-lab")
        sc.cmd("MSG pdc-lab Hello from Umair")
        sc.cmd("FILE_START doc1 notes.txt 3 pdc-lab")
        for i, ch in enumerate(chunks):
            sc.cmd(f"FILE_CHUNK doc1 {i} {fnv1a_hex(ch)} {ch}")
        sc.close()
        ser_hist = (d_ser / "history_pdc-lab.txt").read_text()
        par_hist = (d_par / "history_pdc-lab.txt").read_text()
        ser_file = (d_ser / "uploads/doc1_notes.txt").read_text()
        par_file = (d_par / "uploads/doc1_notes.txt").read_text()
        record("TC-06", "Equivalence", "Serial vs Parallel Output Match",
               ser_hist == par_hist and ser_file == par_file,
               "history and uploaded file match byte-for-byte")

        # TC-07: Edge Case - Duplicate Signup, Wrong Password, Unauthenticated Command
        c3 = RawClient(19090)
        e_unauth = c3.cmd("ROOMS")
        e_dup = c3.cmd("SIGNUP umair anotherpass")
        e_badpw = c3.cmd("LOGIN umair wrongpass")
        record("TC-07", "Edge Case", "Auth & Duplicate Input Validation",
               e_unauth.startswith("ERR") and e_dup.startswith("ERR") and e_badpw.startswith("ERR"),
               f"{e_unauth} | {e_dup} | {e_badpw}")

        # TC-08: Edge Case - Corrupted Chunk Checksum & Unknown Command
        c3.cmd("SIGNUP rafiah pass789")
        c3.cmd("LOGIN rafiah pass789")
        c3.cmd("FILE_START bad1 bad.txt 1 general")
        e_csum = c3.cmd("FILE_CHUNK bad1 0 deadbeef corrupted_payload")
        e_cmd = c3.cmd("FOOBAR 123")
        record("TC-08", "Edge Case", "Corrupted Checksum & Invalid Command",
               "Checksum mismatch" in e_csum and "Unknown command" in e_cmd,
               f"{e_csum} | {e_cmd}")

        # TC-09: Edge Case - Non-Blocking Broadcast with Slow Client
        # c2 stops reading; c1 sends 30 messages rapidly and must complete in < 1.0s
        t0 = time.perf_counter()
        ok_all = True
        for i in range(30):
            if not c1.cmd(f"MSG pdc-lab Burst message {i}").startswith("OK"):
                ok_all = False
        elapsed = time.perf_counter() - t0
        record("TC-09", "Edge Case", "Non-Blocking Broadcast Under Slow Client",
               ok_all and elapsed < 1.0,
               f"30 broadcasts completed in {elapsed*1000:.1f} ms without stalling")

        # TC-10: Integration - Python Web Client HTTP API Bridge
        req = urllib.request.Request(
            "http://127.0.0.1:18080/api/cmd",
            data=json.dumps({"cmd": "LOGIN rafiah pass789"}).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        with urllib.request.urlopen(req, timeout=5) as resp:
            body = json.loads(resp.read().decode("utf-8"))
        record("TC-10", "Integration", "Web Client HTTP-to-Socket Bridge",
               body.get("reply", "").startswith("OK Logged in as rafiah"),
               body.get("reply", ""))

        c1.close()
        c2.close()
        c3.close()

    finally:
        for p in (web_proc, par_proc, ser_proc):
            p.terminate()
            try:
                p.wait(timeout=2)
            except subprocess.TimeoutExpired:
                p.kill()
        for d in (d_par, d_ser):
            if d.exists():
                shutil.rmtree(d)

    out_path = ROOT / "tests/test_results.json"
    out_path.write_text(json.dumps(RESULTS, indent=2))
    passed = sum(1 for r in RESULTS if r["status"] == "PASS")
    print(f"\nTest Summary: {passed}/{len(RESULTS)} PASSED")
    assert passed == len(RESULTS), "Some tests failed!"


if __name__ == "__main__":
    main()
