#!/usr/bin/env python3
"""Remux Opus audio from a CAF file (macOS `afconvert -d opus`) into Ogg Opus, without re-encoding.

Lets you make device sounds on a Mac without ffmpeg:
    say -v Paulina -o voz.aiff "Hola"
    afconvert -f WAVE -d LEI16@16000 -c 1 voz.aiff voz.wav
    afconvert -f caff -d opus -b 24000 voz.wav voz.caf
    python3 scripts/caf_opus_to_ogg.py voz.caf voz.ogg
"""
import struct
import sys


def ogg_crc(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7) if crc & 0x80000000 else (crc << 1)
            crc &= 0xFFFFFFFF
    return crc


def ogg_page(packets, granule, serial, seq, header_type=0) -> bytes:
    lacing = b""
    body = b""
    for p in packets:
        n = len(p)
        lacing += bytes([255] * (n // 255) + [n % 255])
        body += p
    assert len(lacing) <= 255
    head = struct.pack("<4sBBqIIIB", b"OggS", 0, header_type, granule, serial, seq, 0, len(lacing))
    page = bytearray(head + lacing + body)
    struct.pack_into("<I", page, 22, ogg_crc(bytes(page)))
    return bytes(page)


def read_caf(path):
    data = open(path, "rb").read()
    assert data[:4] == b"caff", "not a CAF file"
    pos = 8
    desc = pakt = audio = None
    while pos < len(data):
        ctype, size = struct.unpack(">4sq", data[pos:pos + 12])
        body = data[pos + 12:] if size == -1 else data[pos + 12:pos + 12 + size]
        if ctype == b"desc":
            desc = struct.unpack(">d4sIIIII", body[:32])
        elif ctype == b"pakt":
            pakt = body
        elif ctype == b"data":
            audio = body[4:]  # skip mEditCount
        if size == -1:
            break
        pos += 12 + size
    assert desc and desc[1] == b"opus", "CAF does not contain Opus"
    rate, frames_per_packet, channels = int(desc[0]), desc[4], desc[5]
    n_packets, valid_frames, priming, remainder = struct.unpack(">qqii", pakt[:24])
    sizes = []
    p = 24
    for _ in range(n_packets):
        v = 0
        while True:
            b = pakt[p]
            p += 1
            v = (v << 7) | (b & 0x7F)
            if not b & 0x80:
                break
        sizes.append(v)
    packets = []
    off = 0
    for s in sizes:
        packets.append(audio[off:off + s])
        off += s
    return rate, channels, frames_per_packet, priming, valid_frames, packets


def main(src, dst):
    rate, channels, fpp, priming, valid, packets = read_caf(src)
    scale = 48000 // rate  # Ogg Opus granule positions are always at 48 kHz
    pre_skip = priming * scale
    serial = 0x58494147
    head = struct.pack("<8sBBHIhB", b"OpusHead", 1, channels, pre_skip, rate, 0, 0)
    tags = b"OpusTags" + struct.pack("<I", 6) + b"xiaozh" + struct.pack("<I", 0)
    out = [ogg_page([head], 0, serial, 0, 0x02), ogg_page([tags], 0, serial, 1)]
    seq = 2
    granule = pre_skip
    total = pre_skip + valid * scale
    batch = []
    for i, pkt in enumerate(packets):
        batch.append(pkt)
        granule += fpp * scale
        last = i == len(packets) - 1
        if len(batch) == 50 or last:
            out.append(ogg_page(batch, min(granule, total) if last else granule, serial, seq,
                                0x04 if last else 0))
            seq += 1
            batch = []
    open(dst, "wb").write(b"".join(out))
    print(f"{dst}: {len(packets)} packets, {rate} Hz, {valid / rate:.2f} s")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
