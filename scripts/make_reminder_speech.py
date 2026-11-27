#!/usr/bin/env python3
"""Genera la frase que el cubo le "dice" al servidor para que el asistente avise de una reunión.

Mac sin ffmpeg: `say` (voz) -> `afconvert` (Opus SILK 20 ms en CAF) -> se juntan de a 3 en
paquetes de 60 ms (código 3 de Opus, RFC 6716 §3.2.5), que es lo que manda el micrófono.
Sale un header C++ con los paquetes, prefijados con su largo (uint16 LE).

    python3 scripts/make_reminder_speech.py "¿Cuál es mi recordatorio de reunión?" \
        main/boards/waveshare/esp32-s3-touch-lcd-1.54/reminder_speech.h
"""
import os
import subprocess
import sys
import tempfile
import wave

sys.path.insert(0, os.path.dirname(__file__))
from caf_opus_to_ogg import read_caf  # noqa: E402

SILENCE_S = 0.9  # silencio al final, para que el servidor detecte el fin de la frase


def merge3(frames):
    toc = frames[0][0]
    assert all(f[0] == toc and toc & 3 == 0 for f in frames), "paquetes de distinto tipo"
    body = [f[1:] for f in frames]

    def length(n):
        return bytes([n]) if n < 252 else bytes([252 + (n & 3), (n - 252 - (n & 3)) // 4])

    return bytes([(toc & 0xFC) | 3, 0x80 | 3]) + length(len(body[0])) + length(len(body[1])) + b"".join(body)


def main(text, out, voice="Paulina"):
    with tempfile.TemporaryDirectory() as tmp:
        aiff, wav, caf = (os.path.join(tmp, n) for n in ("v.aiff", "v.wav", "v.caf"))
        subprocess.run(["say", "-v", voice, "-r", "170", "-o", aiff, text], check=True)
        subprocess.run(["afconvert", "-f", "WAVE", "-d", "LEI16@16000", "-c", "1", aiff, wav], check=True)
        with wave.open(wav, "rb") as w:
            params, data = w.getparams(), w.readframes(w.getnframes())
        with wave.open(wav, "wb") as w:
            w.setparams(params)
            w.writeframes(data + b"\0\0" * int(16000 * SILENCE_S))
        subprocess.run(["afconvert", "-f", "caff", "-d", "opus", "-b", "24000", wav, caf], check=True)
        rate, channels, fpp, _, _, packets = read_caf(caf)
    assert rate == 16000 and channels == 1 and fpp == 320, (rate, channels, fpp)
    merged = [merge3(packets[i:i + 3]) for i in range(0, len(packets) - 2, 3)]
    blob = b"".join(len(p).to_bytes(2, "little") + p for p in merged)
    rows = [", ".join(f"0x{b:02x}" for b in blob[i:i + 16]) for i in range(0, len(blob), 16)]
    with open(out, "w") as f:
        f.write("// Generado por scripts/make_reminder_speech.py: no editar a mano.\n")
        f.write(f"// Frase: {text}\n// {len(merged)} paquetes Opus de 60 ms (16 kHz mono), cada uno\n")
        f.write("// precedido por su largo en 2 bytes (little endian).\n#pragma once\n#include <cstdint>\n\n")
        f.write("static const uint8_t kReminderSpeech[] = {\n    " + ",\n    ".join(rows) + "\n};\n")
    print(f"{out}: {len(merged)} paquetes, {len(blob)} bytes")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
