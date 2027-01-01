#!/usr/bin/env python3
"""Converts a raw I/Q recording of the Universal Weather Node (.uwniq, /api/rf/iq/file) into
complex float32 samples (.cf32, interleaved I Q) with a SigMF description (.sigmf-meta), e.g. for
Inspectrum, Universal Radio Hacker or GNU Radio. Standard library only.

The recording holds one bit of I and one bit of Q per sample (the sign; no level): each sample
becomes (+-1, +-1) / sqrt(2). Good enough to see the modulation, the deviation, the bit timing and
the bits themselves; not for level measurements.

  python3 uwn_iq.py capture.uwniq              -> capture.cf32 + capture.sigmf-meta, summary
  python3 uwn_iq.py capture.uwniq --info       -> summary only
  python3 uwn_iq.py capture.uwniq -o out       -> out.cf32 + out.sigmf-meta

A recording with "signal parts only" holds just the parts with a signal, one after the other; the
SigMF description has one capture per part, with its time.
"""
import argparse
import datetime
import json
import math
import os
import struct
import sys

HEADER_BYTES = 80
SEGMENT_BYTES = 12
MAGIC = b"UWNIQ"


class FormatError(ValueError):
    pass


def parse_header(b):
    """The 80-byte header (little-endian, rf_iq.cpp rfIqPackHeader), then the segment table (signal trigger)."""
    if len(b) < 44 or b[:5] != MAGIC:
        raise FormatError("not a UWN I/Q recording (no UWNIQ header)")
    if b[5] != 1 or b[43] != HEADER_BYTES:
        raise FormatError("this file's format is not supported by this tool: get the uwn_iq.py of the node's firmware version")
    if len(b) < HEADER_BYTES:
        raise FormatError("the file is cut short (no complete header)")
    centre, rate, bw, samples, filled, gaps, t = struct.unpack_from("<7I", b, 8)
    segments, threshold = struct.unpack_from("<2H", b, 36)
    stream, pre, post = struct.unpack_from("<I2H", b, 64)
    fw = b[44:63].split(b"\0", 1)[0].decode("ascii", "replace")
    h = {
        "filter": "wide" if b[6] else "narrow",
        "trigger": "signal" if b[7] == 1 else "now",
        "centre_hz": centre, "sample_rate": rate, "bw_hz": bw, "samples": samples,
        "filled": filled, "gaps": gaps, "unix_time": t,
        "threshold": threshold / 1000.0, "pre_ms": pre, "post_ms": post, "stream_samples": stream,
        "mux_old": b[40], "mux_new": b[41], "layout": b[42], "firmware": fw,
        "segments": [],
    }
    if h["trigger"] == "signal":
        if len(b) < HEADER_BYTES + segments * SEGMENT_BYTES:
            raise FormatError("the file is cut short (segment table)")
        for k in range(segments):
            ds, ln, ss = struct.unpack_from("<3I", b, HEADER_BYTES + k * SEGMENT_BYTES)
            h["segments"].append({"data_start": ds, "length": ln, "stream_start": ss})
    return h


def data_offset(h):
    return HEADER_BYTES + len(h["segments"]) * SEGMENT_BYTES


def samples(data, count):
    """(i, q) in {-1, +1} for each sample; bit 0 = I, bit 1 = Q, 1 = +1, first sample in the low bits."""
    for n in range(count):
        v = (data[n >> 2] >> ((n & 3) * 2)) & 3
        yield (1 if v & 1 else -1), (1 if v & 2 else -1)


def to_cf32(data, count):
    a = 1.0 / math.sqrt(2.0)
    lut = [struct.pack("<2f", (a if v & 1 else -a), (a if v & 2 else -a)) for v in range(4)]
    out = bytearray()
    for n in range(count):
        out += lut[(data[n >> 2] >> ((n & 3) * 2)) & 3]
    return bytes(out)


def sigmf_meta(h, name):
    g = {
        "core:datatype": "cf32_le",
        "core:sample_rate": h["sample_rate"],
        "core:version": "1.0.0",
        "core:recorder": "Universal Weather Node " + h["firmware"],
        "core:description": "SX1262 raw I/Q signs (1 bit I, 1 bit Q), filter %.1f kHz, %s"
                            % (h["bw_hz"] / 1000.0, "signal parts only" if h["segments"] else "continuous"),
        "core:hw": "Heltec WiFi LoRa 32 V4 (SX1262)",
    }
    parts = h["segments"] or [{"data_start": 0, "length": h["samples"], "stream_start": 0}]
    if h["segments"]:
        g["core:extensions"] = [{"name": "uwn", "version": "1.0.0", "optional": True}]
    caps = []
    rate = h["sample_rate"] or 1
    for p in parts:
        c = {"core:sample_start": p["data_start"], "core:frequency": h["centre_hz"]}
        if h["unix_time"]:
            us = p["stream_start"] * 1000000 // rate
            when = datetime.datetime.fromtimestamp(h["unix_time"] + us // 1000000, datetime.timezone.utc)
            c["core:datetime"] = when.strftime("%Y-%m-%dT%H:%M:%S") + ".%06dZ" % (us % 1000000)
        if h["segments"]:
            c["uwn:offset_s"] = round(p["stream_start"] / rate, 6)
        caps.append(c)
    return {"global": g, "captures": caps, "annotations": []}


def summary(h, data):
    rate = h["sample_rate"] or 1
    lines = [
        "centre      %.3f MHz, filter %.1f kHz (%s), %d samples/s" % (h["centre_hz"] / 1e6, h["bw_hz"] / 1000.0, h["filter"], h["sample_rate"]),
        "length      %d samples = %.3f s" % (h["samples"], h["samples"] / rate),
        "gaps        %d, %d samples filled (%.3f %% of the %s)" % (h["gaps"], h["filled"],
                     100.0 * h["filled"] / max(h["stream_samples"] if h["segments"] else h["samples"], 1),
                     "listening time" if h["segments"] else "recording"),
        "trigger     " + ("signal parts only: threshold %.2f, %d ms before, %d ms after; %d parts kept from %.2f s of listening"
                            % (h["threshold"], h["pre_ms"], h["post_ms"], len(h["segments"]), h["stream_samples"] / rate)
                            if h["trigger"] == "signal" else "at once"),
        "recorded    " + (datetime.datetime.fromtimestamp(h["unix_time"], datetime.timezone.utc).strftime("%Y-%m-%d %H:%M:%S UTC") if h["unix_time"] else "(clock not set)"),
        "firmware    %s, register 0x0587 0x%02X -> 0x%02X, layout %d" % (h["firmware"], h["mux_old"], h["mux_new"], h["layout"]),
    ]
    # how busy the channel was: a steady carrier turns the (I, Q) signs round the quadrants in order,
    # noise jumps at random. Share of steps to a neighbouring quadrant (or none) per 1 ms.
    n = min(h["samples"], len(data) * 4)
    if n > 2:
        quad = {(1, 1): 0, (-1, 1): 1, (-1, -1): 2, (1, -1): 3}
        prev, smooth = None, 0
        for i, q in samples(data, n):
            k = quad[(i, q)]
            if prev is not None and (k - prev) % 4 != 2:
                smooth += 1
            prev = k
        lines.append("smoothness  %.1f %% of the steps go to the same or a neighbouring quadrant (noise ~75 %%, a clean signal ~100 %%)"
                     % (100.0 * smooth / (n - 1)))
    for k, p in enumerate(h["segments"]):
        lines.append("part %-4d   at %.4f s, %.2f ms (samples %d..%d of the file)"
                     % (k, p["stream_start"] / rate, 1000.0 * p["length"] / rate, p["data_start"], p["data_start"] + p["length"]))
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Convert a UWN raw I/Q recording (.uwniq) to .cf32 + SigMF.")
    ap.add_argument("file", help="the .uwniq file (download from the Spectrum page)")
    ap.add_argument("-o", "--out", help="output name without extension (default: the input's)")
    ap.add_argument("--info", action="store_true", help="print the summary only, write nothing")
    a = ap.parse_args(argv)
    with open(a.file, "rb") as f:
        b = f.read()
    try:
        h = parse_header(b)
    except FormatError as e:
        print("%s: %s" % (a.file, e), file=sys.stderr)
        return 2
    data = b[data_offset(h):]
    count = min(h["samples"], len(data) * 4)
    if count < h["samples"]:
        print("warning: the file is cut short: %d of %d samples" % (count, h["samples"]), file=sys.stderr)
    print(summary(h, data))
    if a.info:
        return 0
    base = a.out or os.path.splitext(a.file)[0]
    with open(base + ".cf32", "wb") as f:
        f.write(to_cf32(data, count))
    with open(base + ".sigmf-meta", "w") as f:
        json.dump(sigmf_meta(h, os.path.basename(base)), f, indent=2)
        f.write("\n")
    print("wrote       %s.cf32 (%d bytes) and %s.sigmf-meta" % (base, count * 8, base))
    return 0


if __name__ == "__main__":
    sys.exit(main())
