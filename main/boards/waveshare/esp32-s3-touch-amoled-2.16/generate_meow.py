"""Encode Cler's CC0 cat recording as a mono Ogg/Opus cue.

Run with Python 3 and libopus installed (or set OPUS_LIBRARY).
The checked-in mono Ogg/Opus clip needs no conversion during firmware builds.
"""

import ctypes
import ctypes.util
import os
from pathlib import Path
import struct
import wave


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
        vendor = b"Cler Cat Meow - qubodup/Jofae CC0"
        tags = b"OpusTags" + struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", 0)
        stream = page(head, 0, 2) + page(tags, 1)
        frame_size = rate * 60 // 1000  # 60 ms frames keep the full cue below 20 packets.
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
                       else (i + 1) * frame_size * (48000 // rate))
            stream += page(bytes(packet[:size]), i + 2, 4 if final else 0, granule)
        output.write_bytes(stream)
    finally:
        opus.opus_encoder_destroy(encoder)


def main():
    source = Path(__file__).with_name("cler_meow_source.wav")
    output = source.with_name("cler_meow.ogg")
    with wave.open(str(source), "rb") as audio:
        if (audio.getnchannels(), audio.getsampwidth(), audio.getframerate()) != (1, 2, 16000):
            raise ValueError("The source must be mono, 16-bit PCM at 16000 Hz")
        samples = struct.unpack("<" + "h" * audio.getnframes(),
                                audio.readframes(audio.getnframes()))
    if not samples or len(samples) > 16000:
        raise ValueError("Keep the cue between zero and one second")
    peak = max(abs(value) for value in samples)
    if not peak:
        raise ValueError("The recording is silent")
    scale = 0.55 * 32767 / peak
    encode_ogg([round(value * scale) for value in samples], 16000, output)
    print(f"Created {output.name}: {output.stat().st_size} bytes, {len(samples)/16000:.3f}s source")


if __name__ == "__main__":
    main()
