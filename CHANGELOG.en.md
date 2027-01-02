# Changelog

[简体中文](CHANGELOG.md)

## v0.1.3

**Stereo and binaural decoding now continue when an A-SPX envelope index goes out of range.** The decoder preserves the core audio and skips high-frequency extension only during the affected intervals. Truncated frames and invalid syntax still cause decoding to fail.

- With independently coded channels, high-frequency extension continues on the unaffected channel. With balance coding, it stops and resumes on both channels together.
- The decoder tracks signal and noise references separately. A valid frequency-differential envelope can restore a lost reference, allowing high-frequency extension to resume within the same frame.

## v0.1.2

**Binaural decoding now continues when frames omit IMS spatial parameter updates.** The renderer preserves the original stereo pair until the first update. During later gaps, it finishes the current interpolation and holds the resulting mix until the next update.

- Corrected the random sequence and gain calculation for ASF spectral noise filling. Accumulated deltas could drive the noise level too high or too low.
- The A-SPX decoder now rejects out-of-range level and balance indices for both signal and noise before dequantization.

## v0.1.1

**Stereo and binaural output now support Dolby Dialnorm.** It is off by default. When enabled, the decoder adjusts gain using the dialogue reference level in the presentation substream.

- Use `--dialnorm` to enable the default target of −31 dBFS. Use `--ac-4-target-level` to set an integer target from −31 to −1 dBFS. Without `--dialnorm`, the CLI warns and ignores the target.
- In C++, set `Options::target_level` or `FileOptions::target_level` to the desired level in dBFS. Set it to `0` to disable Dialnorm.

## v0.1.0

**AC-4-IMS-Deko decodes AC-4 Immersive Stereo (IMS) to stereo or binaural audio.** The `ac4ims` command-line tool and C++20 static library are available for Windows, Linux and macOS.

### File input and binaural rendering

- The decoder reads raw AC40 and AC41 streams and MP4, M4A and MOV files with a single unencrypted AC-4 track. Fragmented MP4 files must contain both the initialization segment and the media fragments.
- The decoder supports SIMPLE and A-SPX modes for single-presentation IMS streams at 48 kHz with 2,048 samples per channel per frame. Demuxing and decoding require neither Python nor FFmpeg.
- Stereo is the default. Use `--headphones` with your own `.personalized_headphone` profile for binaural output. The renderer supports mode 0 IMS parameter updates spanning one or two frames without extra gain.
- IMS streams with dialogue enhancement metadata are supported. The decoder leaves dialogue gain unchanged.

### WAV output and sample peaks

- The CLI writes stereo `float32` WAV files by default. Use `--format int24` for 24-bit integer PCM.
- The CLI reports the sample peak, its level in dBFS and the number of sample frames above full scale. It applies no automatic attenuation or limiting. To reduce the level, rerun the export with a negative `--gain-db` value.
- If `int24` output would clip, the default `--clip-action ask` prompts you in a terminal and cancels the export in non-interactive runs. Choose `abort` to cancel, `float32` to switch to floating-point output or `continue` to allow clipping.

### Streaming output and C++ APIs

- Use `--stream` to send IMSF v1 audio to standard output. With a headphone profile loaded, add `--paired` to obtain sample-aligned stereo and binaural audio in a single pass.
- `FileDecoder` supports block reads and sample-accurate seeking. It compensates for decoder delay and trims the output to the container’s edit list. Applications with their own demuxer can pass AC-4 frames directly to `Decoder`.
