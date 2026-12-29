#!/usr/bin/env python3
"""Flash every board of a FRAME from one build: the master over USB, then each CAN node through it.

    tools/build_frame_images.sh
    python tools/flash_frame.py build/fw-images [--port /dev/ttyUSB0] [--nodes 30 60] [--no-master]

or with the images that GitHub has built for a pull request:

    gh run download RUN -p 'firmware-images-*'
    python tools/flash_frame.py firmware-images-*

Stop ImSwitch first, the port has one owner. Needs pyserial and esptool; the Python environment of
ImSwitch has both.

It uses nothing of the motion protocol, so it also brings a FRAME over to firmware that speaks
another one. The master goes first: it is flashed over USB in any state, and its /ota_start lines
stay the same between firmware versions. Do not interrupt that step, the master has no second app
slot. Each node gets the image of the role it reports, and is done when the bus scan shows it with
the version of the build. The script stops at the first board that fails; start it again with
--no-master --nodes for the rest.
"""
import argparse
import hashlib
import json
import re
import subprocess
import sys
import time
from pathlib import Path

import serial
import serial.tools.list_ports

sys.path.insert(0, str(Path(__file__).parent / "ota"))
from canopen_ota_serial import flash_through  # noqa: E402

BAUD = 921600
MASTER_IMAGE = "esp32_UC2_canopen_master_release.bin"
AXES = {10: "A", 11: "X", 12: "Y", 13: "Z"}


def image_for(node, reported):
    """File of the build for a node that says it runs *reported*. Motor images go by the node id."""
    role = re.sub(r"(_release|_debug)?(_mot[AXYZ])?\.bin$", "", reported)
    axis = f"_mot{AXES[node]}" if role.endswith("_slave_motor") and node in AXES else ""
    return f"{role}_release{axis}.bin"


class Master:
    def __init__(self, port):
        self.ser = serial.Serial(port, BAUD, timeout=0.2)

    def ask(self, request, key, timeout):
        """The first JSON line with *key* after a request, or None."""
        self.ser.reset_input_buffer()
        self.ser.write((json.dumps(request) + "\n").encode())
        deadline = time.time() + timeout
        line = b""
        while time.time() < deadline:
            line += self.ser.readline()
            if not line.endswith(b"\n"):
                continue  # the timeout cut it, the rest follows
            text, line = line.strip(b"\0\r\n "), b""
            try:
                reply = json.loads(text)
            except ValueError:
                continue
            if isinstance(reply, dict) and key in reply:
                return reply
        return None

    def version(self):
        reply = self.ask({"task": "/state_get", "qid": 1}, "firmware", 2)
        return reply and reply["firmware"]

    def nodes(self):
        """{node id: (version, image)} of every board on the bus."""
        reply = self.ask({"task": "/can_act", "scan": True, "qid": 1}, "scan", 30)
        return {d["canId"]: (d.get("fwVersion"), d.get("fwImage"))
                for d in (reply or {}).get("scan", []) if d.get("status") == 0}


def wait_for(what, get, want, timeout):
    deadline = time.time() + timeout
    while (got := get()) != want:
        if time.time() > deadline:
            sys.exit(f"{what}: reports {got}, not {want}")
        time.sleep(1)
    print(f"{what}: runs {want}")


def port_users(port):
    """Processes that have the port open (Linux, own processes only)."""
    target = Path(port).resolve()
    users = set()
    for fd in Path("/proc").glob("[0-9]*/fd/*"):
        try:
            if fd.resolve() == target:
                users.add(fd.parts[2])
        except OSError:
            pass
    return sorted(users)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("folder", type=Path, nargs="+",
                   help="build/fw-images of tools/build_frame_images.sh, or all firmware-images-* folders of one "
                        "build on GitHub (gh run download)")
    p.add_argument("--port", help="serial port of the master (default: the only USB serial port)")
    p.add_argument("--nodes", type=int, nargs="*", help="only these CAN nodes")
    p.add_argument("--no-master", action="store_true", help="the master already runs this build")
    a = p.parse_args()

    manifests = {folder: json.loads((folder / "version.json").read_text()) for folder in a.folder}
    versions = {m["version"] for m in manifests.values()}
    if len(versions) != 1:
        sys.exit(f"the folders are of different builds: {sorted(versions)}")
    version = versions.pop()

    def image(name):
        folder = next((f for f, m in manifests.items() if name in m["files"]), None)
        if folder is None:
            sys.exit(f"{name} is not part of this build")
        data = (folder / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != manifests[folder]["files"][name]["sha256"]:
            sys.exit(f"{name} is not the file version.json describes")
        return data

    ports = [a.port] if a.port else [c.device for c in serial.tools.list_ports.comports() if c.vid]
    if len(ports) != 1:
        sys.exit(f"name the master's port with --port, found: {ports}")
    if users := port_users(ports[0]):
        sys.exit(f"{ports[0]} is in use by process {', '.join(users)}: stop ImSwitch first")
    print(f"{version} -> {ports[0]}")

    if not a.no_master:
        image(MASTER_IMAGE)
        file = next(f / MASTER_IMAGE for f, m in manifests.items() if MASTER_IMAGE in m["files"])
        subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32", "--port", ports[0],
                        "--baud", str(BAUD), "write_flash", "0x10000", str(file)], check=True)

    master = Master(ports[0])
    wait_for("master", master.version, version, 30)
    time.sleep(3)  # a node counts as present once its heartbeat was heard (1 s)

    found = master.nodes()
    todo = sorted(found if a.nodes is None else a.nodes, key=lambda n: (n in AXES, n))  # motors last
    files = {}
    for node in todo:
        if not (found.get(node) or (None, None))[1]:
            sys.exit(f"node {node} is not on the bus or does not say which image it runs: {found.get(node)}")
        files[node] = image_for(node, found[node][1])
        image(files[node])  # every file is there before the first node is touched
        print(f"node {node}: {found[node][0]} -> {files[node]}")

    for node in todo:
        start = time.time()
        if not flash_through(master.ser, node, image(files[node])):
            sys.exit(f"node {node}: not updated")
        time.sleep(4)  # it restarts after 2 s; until then the image from before would answer
        wait_for(f"node {node}", lambda: master.nodes().get(node, (None,))[0], version, 60)
        print(f"node {node}: {time.time() - start:.0f} s")

    now = master.nodes()
    behind = {n: now.get(n, ("no answer",))[0] for n in {*found, *now}}
    behind = {n: v for n, v in sorted(behind.items()) if v != version}
    if behind:
        sys.exit(f"not on {version}: {behind}")
    print(f"every board runs {version}")


if __name__ == "__main__":
    main()
