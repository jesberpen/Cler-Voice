# Cler with Xiaozhi voice

This private project builds Xiaozhi for the Waveshare ESP32-S3-Touch-AMOLED-2.16. The original Arduino companion lives in the separate [Tamagotchi repository](https://github.com/jesberpen/Tamagotchi).

## Build and flash

Use ESP-IDF 6.1. From the repository root, with the ESP-IDF environment active:

```sh
python scripts/build.py waveshare/esp32-s3-touch-amoled-2.16 --name cler-voice-esp32-s3-touch-amoled-2.16
```

Back up the Arduino firmware and its NVS before switching projects. The Cler build keeps the default Arduino NVS region at `0x9000` with size `0x5000` and reads the same `cler/care-v1` save. Recovery of a previous save depends on the Arduino partition layout and an intact clock for time-based history.

Flash the individual partitions so the flash tool skips the existing NVS region. From the repo with a local build:

```sh
idf.py -p /dev/cu.usbmodem1101 flash
```

If you downloaded the **cler-voice-esp32s3** Actions artifact, run this from the extracted directory, replacing the port as needed:

```sh
esptool --chip esp32s3 --port /dev/cu.usbmodem1101 write-flash @flash_args
```

A merged image or an erase-flash operation exposes the saved state to erasure. Deploy Cler firmware over USB. Automatic server firmware upgrades are disabled for this variant.

## Use

1. Set up Wi-Fi and pair the board with a Xiaozhi-compatible service on the conversation screen. Set the assistant's name and personality to Cler in that service.
2. Tap **Cler** to open her home screen. If this is a fresh save, set the local time on the touchscreen.
3. Tap **Talk** to start a voice conversation. Ask about hunger, mood, weight, meals, or the most recent sleep. You can also explicitly ask for a meal or a treat. Voice and touch use the same care rules.
4. For offline care, open Cler directly from the conversation screen. On USB, press the GPIO18 side button to wake from sleep. On battery, use **PWR** after shutdown.

The voice connection sends audio to the configured service. Menu controls, games, clock, and save storage run on the board.

Cler's screens show a battery icon and percentage at the top right. A lightning
bolt means charging; the fill turns red at 20% or less. Readings refresh once a
second. The conversation screen keeps its existing battery indicator.

**Fed** shows fullness: 100% immediately after a meal, falling toward 0% as Cler
gets hungry. Its bar follows the same direction. Meal timing, treats and saved
care data are unchanged. Voice status includes `fed_percent` alongside the
existing `hunger_percent`.

A short recorded cat meow plays once at startup (including waking from deep sleep)
and on each enabled touchscreen button click. Playback uses the speaker's current
volume. The clip is embedded only in this board's firmware. Sleep waits briefly
for the meow to finish before powering down. The recording is **Cat Meow** by
qubodup, derived from Jofae's **Cat Call (Meow)**, released under CC0. Source and
conversion details are in the board's `MEOW_LICENSE.md`. To re-encode the included
PCM recording, install libopus and run
`python3 main/boards/waveshare/esp32-s3-touch-amoled-2.16/generate_meow.py`;
set `OPUS_LIBRARY` to the shared library path if it is not found automatically.
