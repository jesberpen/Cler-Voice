"""Verify Cler's embedded meow with the firmware's actual Ogg parser."""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


class ClerSoundTest(unittest.TestCase):
    def test_embedded_meow_is_a_short_complete_mono_opus_stream(self):
        sound = ROOT / "main/boards/waveshare/esp32-s3-touch-amoled-2.16/cler_meow.ogg"
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / "esp_log.h").write_text(
                "#define ESP_LOGE(...) ((void)0)\n"
                "#define ESP_LOGW(...) ((void)0)\n"
                "#define ESP_LOGD(...) ((void)0)\n")
            driver = path / "driver.cc"
            driver.write_text(r'''
                #include "ogg_demuxer.h"
                #include <cassert>
                #include <fstream>
                #include <iterator>
                #include <vector>
                int main(int argc, char** argv) {
                    assert(argc == 2);
                    std::ifstream file(argv[1], std::ios::binary);
                    std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)), {});
                    assert(!data.empty());
                    OggDemuxer parser;
                    int packets = 0, duration = 0;
                    parser.OnPacket([&](const uint8_t*, int rate, int ms, size_t size) {
                        assert(rate == 16000 && ms == 60 && size > 0);
                        ++packets;
                        duration += ms;
                    });
                    assert(parser.Process(data.data(), data.size()) == data.size());
                    assert(parser.Finish() && !parser.HasError());
                    // Fits within the decode queue even before playback starts.
                    assert(packets <= 20 && duration >= 400 && duration <= 600);
                }
            ''')
            source = ROOT / "main/audio/demuxer"
            binary = path / "meow-check"
            subprocess.run(shlex.split(os.environ.get("CXX", "c++")) + [
                "-std=c++17", f"-I{path}", f"-I{source}", str(driver),
                str(source / "ogg_demuxer.cc"), "-o", str(binary)], check=True)
            subprocess.run([str(binary), str(sound)], check=True)
