#!/usr/bin/env python3
"""Record ESP32 Reef's USB screen feed to a Motion JPEG AVI file."""

import argparse
from pathlib import Path
import struct
import sys
import time
import zlib

import serial

REQUEST = b"ESP32VIEW?"
MAGIC = b"\x1bESPJPG\x01"
MAX_JPEG = 128 * 1024
WIDTH, HEIGHT = 512, 300


class ScreenReader:
    def __init__(self, port):
        self.port = port
        self.pending = bytearray()

    def next_frame(self, timeout=0.7):
        for _ in range(2):
            frame = self.request_frame(timeout)
            if frame is not None:
                return frame
        return None

    def request_frame(self, timeout):
        self.port.write(REQUEST)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            start = self.pending.find(MAGIC)
            if start < 0:
                del self.pending[:max(0, len(self.pending) - len(MAGIC) + 1)]
            else:
                del self.pending[:start]
                header_end = len(MAGIC) + 8
                if len(self.pending) >= header_end:
                    size, checksum = struct.unpack_from("<II", self.pending, len(MAGIC))
                    end = header_end + size
                    if not 4 <= size <= MAX_JPEG:
                        del self.pending[0]
                        continue
                    if len(self.pending) >= end:
                        frame = bytes(self.pending[header_end:end])
                        if zlib.crc32(frame) == checksum and frame.startswith(b"\xff\xd8"):
                            del self.pending[:end]
                            return frame
                        del self.pending[0]
                        continue
            self.pending.extend(self.port.read(min(4096, max(1, self.port.in_waiting))))
        self.pending.clear()
        return None


def chunk(tag, payload):
    return tag + struct.pack("<I", len(payload)) + payload + bytes(len(payload) % 2)


class AviWriter:
    def __init__(self, file, fps):
        self.file = file
        self.fps = fps
        self.index = bytearray()
        self.max_frame = 0
        file.write(self.header())
        self.movi = file.tell() - 4

    def header(self, riff_size=0, movi_size=0):
        count = len(self.index) // 16
        avih = struct.pack("<14I", round(1_000_000 / self.fps), self.max_frame * self.fps,
                           0, 0x10, count, 0, 1, self.max_frame, WIDTH, HEIGHT, 0, 0, 0, 0)
        strh = struct.pack("<4s4sIHH8I4h", b"vids", b"MJPG", 0, 0, 0,
                           0, 1, self.fps, 0, count, self.max_frame, 0xFFFFFFFF, 0,
                           0, 0, WIDTH, HEIGHT)
        strf = struct.pack("<IiiHH4sIiiII", 40, WIDTH, HEIGHT, 1, 24, b"MJPG",
                           self.max_frame, 0, 0, 0, 0)
        stream = chunk(b"LIST", b"strl" + chunk(b"strh", strh) + chunk(b"strf", strf))
        headers = chunk(b"LIST", b"hdrl" + chunk(b"avih", avih) + stream)
        return (b"RIFF" + struct.pack("<I", riff_size) + b"AVI " + headers +
                b"LIST" + struct.pack("<I", movi_size) + b"movi")

    @property
    def count(self):
        return len(self.index) // 16

    def append(self, frame):
        offset = self.file.tell() - self.movi
        self.index.extend(struct.pack("<4sIII", b"00dc", 0x10, offset, len(frame)))
        self.file.write(chunk(b"00dc", frame))
        self.max_frame = max(self.max_frame, len(frame))

    def finish(self):
        movi_size = self.file.tell() - self.movi
        self.file.write(chunk(b"idx1", self.index))
        riff_size = self.file.tell() - 8
        self.file.seek(0)
        self.file.write(self.header(riff_size, movi_size))
        return self.count


def record(port, output, seconds, fps):
    reader = ScreenReader(port)
    first = reader.next_frame(timeout=2.5)
    if first is None:
        raise RuntimeError("No screen frames received. Check the USB port and firmware.")

    with output.open("xb") as file:
        writer = AviWriter(file, fps)
        start = time.monotonic()
        writer.append(first)
        limit = round(seconds * fps)
        previous = first
        print(f"Recording for {seconds:g} seconds. Ctrl+C saves the video early.", flush=True)

        try:
            while writer.count < limit:
                time.sleep(max(0, start + writer.count / fps - time.monotonic()))
                frame = reader.next_frame()
                if frame is None:
                    print("Frame request timed out. Saving the video so far.", file=sys.stderr)
                    break
                position = min(limit - 1, max(writer.count, int((time.monotonic() - start) * fps)))
                while writer.count < position:
                    writer.append(previous)
                writer.append(frame)
                previous = frame
        except KeyboardInterrupt:
            pass
        finally:
            count = writer.finish()
    print(f"Saved {count} frames at {fps} fps to {output}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="USB serial device, e.g. /dev/cu.usbmodem2101")
    parser.add_argument("output", type=Path, help="new .avi file")
    parser.add_argument("--seconds", type=float, default=15)
    parser.add_argument("--fps", type=int, default=8)
    args = parser.parse_args()
    if not 1 <= args.seconds <= 600 or not 1 <= args.fps <= 15:
        parser.error("use a duration of 1–600 seconds and a rate of 1–15 fps")
    if args.output.suffix.lower() != ".avi":
        parser.error("the output filename must end in .avi")
    try:
        with serial.Serial(args.port, 115200, timeout=0.08, write_timeout=1,
                           exclusive=True) as port:
            port.reset_input_buffer()
            record(port, args.output, args.seconds, args.fps)
    except (OSError, RuntimeError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
