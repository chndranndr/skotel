# Android test audio fixture

`sample-bank-test.mp3` is a short generated mono 440 Hz tone (about 0.26
seconds after MP3 decoding) used only by `SampleBankTestProvider` to exercise
MP3 sample-bank import. It is not included in the app assets or shown as an
available sample.

Regenerate it with FFmpeg and libmp3lame:

```powershell
ffmpeg -hide_banner -v error -f lavfi -i "sine=frequency=440:sample_rate=44100:duration=0.235" -ac 1 -codec:a libmp3lame -b:a 32k -write_xing 0 -id3v2_version 0 -y sample-bank-test.mp3
```

The fixture contains no third-party recording or personal audio.
