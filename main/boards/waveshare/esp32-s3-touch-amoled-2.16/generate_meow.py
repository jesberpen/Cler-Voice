"""Generate Cler's original, synthesized meow; no third-party recordings.

Run with Python 3 and libopus installed (or set OPUS_LIBRARY).
The checked-in mono Ogg/Opus clip needs no conversion during firmware builds.
"""

import ctypes
import ctypes.util
import math
import os
from pathlib import Path
import struct


def page(packet, sequence, flags=0, granule=0):
    laces = bytes([255] * (len(packet) // 255) + [len(packet) % 255])
    data = bytearray(struct.pack("<4sBBQIIIB", b"OggS", 0, flags, granule,
                                 0x434C4552, sequence, 0, len(laces)) + laces + packet)
    crc = 0
    for byte in data:
        crc ^= byte << 24
        for _ in range(8):
            crc = ((crc << 1) ^ (0x04C11DB7 if crc & 0x80000000 else 0)) & 0xFFFFFFFF
    struct.pack_into("<I", data, 22, crc)
    return data


def encode_ogg(samples, rate, output):
    library = os.environ.get("OPUS_LIBRARY") or ctypes.util.find_library("opus")
    if not library:
        raise RuntimeError("Install libopus or set OPUS_LIBRARY to its shared library path")
    opus = ctypes.CDLL(library)
    opus.opus_encoder_create.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                        ctypes.POINTER(ctypes.c_int)]
    opus.opus_encoder_create.restype = ctypes.c_void_p
    opus.opus_encoder_ctl.argtypes = [ctypes.c_void_p, ctypes.c_int]
    opus.opus_encode.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int16),
                                ctypes.c_int, ctypes.POINTER(ctypes.c_ubyte), ctypes.c_int]
    opus.opus_encoder_destroy.argtypes = [ctypes.c_void_p]
    error = ctypes.c_int()
    encoder = opus.opus_encoder_create(rate, 1, 2049, ctypes.byref(error))
    if error.value or not encoder:
        raise RuntimeError(f"Opus encoder creation failed: {error.value}")
    try:
        if opus.opus_encoder_ctl(encoder, 4002, ctypes.c_int(24000)) != 0:
            raise RuntimeError("Could not set Opus bitrate")
        lookahead = ctypes.c_int()
        if opus.opus_encoder_ctl(encoder, 4027, ctypes.byref(lookahead)) != 0:
            raise RuntimeError("Could not read Opus encoder delay")
        preskip = lookahead.value * (48000 // rate)
        head = b"OpusHead" + struct.pack("<BBHIhB", 1, 1, preskip, rate, 0, 0)
        vendor = b"Cler synthesized meow"
        tags = b"OpusTags" + struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", 0)
        stream = page(head, 0, 2) + page(tags, 1)
        frame_size = rate // 50  # 20 ms frames, supported by the device decoder.
        valid_samples = len(samples)
        padded = samples + [0] * (lookahead.value + frame_size)
        count = (valid_samples + lookahead.value + frame_size - 1) // frame_size
        for i in range(count):
            pcm = (ctypes.c_int16 * frame_size)(*padded[i * frame_size:(i + 1) * frame_size])
            packet = (ctypes.c_ubyte * 1024)()
            size = opus.opus_encode(encoder, pcm, frame_size, packet, len(packet))
            if size < 0:
                raise RuntimeError(f"Opus encoding failed: {size}")
            final = i == count - 1
            granule = ((valid_samples * 48000 // rate) + preskip if final
                       else (i + 1) * 960)
            stream += page(bytes(packet[:size]), i + 2, 4 if final else 0, granule)
        output.write_bytes(stream)
    finally:
        opus.opus_encoder_destroy(encoder)


def main():
    rate = 16000
    duration = 0.32
    phase = 0.0
    samples = []
    for i in range(round(rate * duration)):
        t = i / rate
        x = t / duration
        # Rising "mee" followed by a falling, rounded "ow".
        pitch = 460 + 240 * math.sin(math.pi * x) - 170 * x
        phase += 2 * math.pi * pitch / rate
        envelope = min(1, t / 0.025) * min(1, (duration - t) / 0.07)
        formant = 1500 - 750 * x
        value = 0.0
        for harmonic in range(1, 9):
            frequency = harmonic * pitch
            gain = (0.25 / harmonic + math.exp(-((frequency - formant) / 450) ** 2)
                    + 0.3 * math.exp(-((frequency - 2400) / 700) ** 2))
            value += gain * math.sin(harmonic * phase)
        samples.append(envelope * value)
    scale = 0.55 * 32767 / max(abs(v) for v in samples)
    output = Path(__file__).with_name("cler_meow.ogg")
    encode_ogg([round(v * scale) for v in samples], rate, output)
    print(f"Created {output.name}: {output.stat().st_size} bytes")


if __name__ == "__main__":
    main()
