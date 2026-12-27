"""Sends this PC's load to the pet over USB, once a second. Leave it running.

    pip install pyserial psutil
    python pc_monitor.py [--port COM5]
"""
import argparse
import os
import subprocess
import time

import psutil
import serial
from serial.tools import list_ports

# Keep per-second subprocess calls from flashing a console window on Windows.
CREATE_NO_WINDOW = 0x08000000 if os.name == "nt" else 0


def gpu():
    """Read GPU utilisation (NVIDIA via nvidia-smi, AMD/other via Windows perf counters)."""
    # NVIDIA
    for smi in (r"C:\Windows\Sysnative\nvidia-smi.exe", r"C:\Windows\System32\nvidia-smi.exe", "nvidia-smi"):
        try:
            out = subprocess.run(
                [smi, "--query-gpu=utilization.gpu", "--format=csv,noheader,nounits"],
                capture_output=True,
                text=True,
                timeout=10,
                check=True,
                creationflags=CREATE_NO_WINDOW,
            ).stdout.strip()
            if out:
                return max(0, min(100, int(float(out.splitlines()[0]))))
        except Exception:
            continue

    # AMD / Intel / generic Windows GPU (sum 3D engine utilisation)
    if os.name == "nt":
        try:
            ps = (
                "$samples = (Get-Counter '\\GPU Engine(*engtype_3D)\\Utilization Percentage' -ErrorAction Stop).CounterSamples; "
                "$sum = ($samples | Measure-Object -Property CookedValue -Sum).Sum; "
                "[int][math]::Min(100, [math]::Round($sum))"
            )
            out = subprocess.run(
                ["powershell", "-NoProfile", "-Command", ps],
                capture_output=True,
                text=True,
                timeout=15,
                check=True,
                creationflags=CREATE_NO_WINDOW,
            ).stdout.strip()
            if out:
                return max(0, min(100, int(float(out))))
        except Exception as e:
            print("GPU detection error:", repr(e))
            return -1

    print("GPU detection error: no supported GPU monitor found")
    return -1

def main():
    args = argparse.ArgumentParser()
    args.add_argument("--port")
    args = args.parse_args()
    drive = os.environ.get("SystemDrive", "") + os.sep
    while True:
        name = args.port or next((p.device for p in list_ports.comports() if p.vid == 0x303A), None)
        if name:
            try:
                port = serial.Serial()
                port.port, port.baudrate, port.timeout, port.write_timeout = name, 115200, 0, 1
                port.dtr = port.rts = False  # so opening the port doesn't reset the pet
                port.open()
                with port:
                    print(f"Sending to the pet on {name}. Ctrl+C to stop.")
                    while True:
                        line = (f"mon {round(psutil.cpu_percent())} {round(psutil.virtual_memory().percent)} "
                                f"{round(psutil.disk_usage(drive).percent)} {gpu()}\n")
                        port.write(line.encode())
                        port.reset_input_buffer()  # the pet's log isn't needed here
                        time.sleep(1)
            except serial.SerialException as e:
                print("USB:", e)
        else:
            print("Pet not found. Is it plugged in?")
        time.sleep(3)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass



