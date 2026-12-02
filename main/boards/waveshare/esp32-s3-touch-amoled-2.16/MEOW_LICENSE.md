# Cler's recorded meow

- Recording: [Cat Meow](https://freesound.org/people/qubodup/sounds/813119/)
  by qubodup, published June 22, 2025.
- Original recording: [Cat Call (Meow)](https://freesound.org/people/Jofae/sounds/362953/)
  by Jofae. qubodup selected one channel, cut, normalized and faded the recording.
- License: [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/).
  The license applies to this sound asset; it does not change the firmware's license.
- Downloaded original: `813119__qubodup__cat-meow.flac`, mono, 44,100 Hz,
  16-bit, 20,070 samples (0.455102 seconds). Lossless PCM MD5:
  `35197cb883967b171190cc8b0e9fda5b`.

`cler_meow_source.wav` contains the complete recording resampled to mono,
16-bit PCM at 16,000 Hz. Its duration is 0.455125 seconds. Pitch and playback
speed are unchanged. Resampling uses a polyphase anti-aliasing filter, with peak
scaling to leave headroom.

`generate_meow.py` normalizes the source peak to 55% of full scale and encodes
`cler_meow.ogg` as 24 kbps mono Opus with 60 ms frames. This keeps the complete
cue below the audio player's decode-queue capacity. The WAV and this document
are source assets; only the Ogg clip is embedded in the board firmware.
