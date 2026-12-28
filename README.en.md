# AC-4-IMS-Deko

[简体中文](README.md) · [Mathematics of decoding and binaural rendering](docs/ac4-ims-math.en.md) · [Player integration](#player-integration) · [Releases](https://github.com/TheM14/AC-4-IMS-Deko/releases) · [C++ API](include/ac4ims/decoder.h)

AC-4-IMS-Deko is a C++20 audio decoder for **AC-4 Immersive Stereo (IMS)**. It reconstructs the stereo signal and can render **binaural audio for headphones** using spatial parameters from the bitstream and a room model from the listener’s profile. Both outputs use 48 kHz two-channel PCM.

The command-line tool writes WAV files or streams audio to standard output. Players can link the static library and use [`FileDecoder`](include/ac4ims/decoder.h) for sample-accurate seeking. A single pass can produce time-aligned stereo and binaural signals so the player can switch between them during playback.

## Build and run

Once a release is available, download `ac4ims_v<version>_<platform>.zip` from GitHub Releases for `windows`, `linux` or `macos`. Extract the archive and run `ac4ims` (`ac4ims.exe` on Windows) from its root. To link the static library in `lib/`, use the public headers in [`include/ac4ims/`](include/ac4ims) from the matching source revision. The Windows build links the static runtime (`/MT`). Its `ac4ims.exe` can replace the backend in the C++ web player directory.

[CI](.github/workflows/ci.yml) builds all three platforms on pushes, pull requests and manual runs. It tests the decoder and packaged CLI with synthetic streams, then builds an external player test against the packaged library and the headers staged by the same build. A pushed `v<version>` tag must match [`version.h`](include/ac4ims/version.h) and pass all tests to publish the three ZIP files, `SHA256SUMS` and release notes.

### Building from source

You need CMake 3.20 or later and a C++20 compiler. Run the commands from the repository root using either Ninja or Visual Studio. Reuse the original generator for an existing build directory. On Windows, you can use the x64 Developer PowerShell for Visual Studio 2022.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/ac4ims --help
./build/ac4ims --version
```

After a Ninja build on Windows, run `.\build\ac4ims.exe`. With the Visual Studio generator below, both `ac4ims.exe` and `seek_check.exe` are in `build\Release`.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

CMake and the `--version` option both read `ac4ims::version` from [`<ac4ims/version.h>`](include/ac4ims/version.h).

- **Input** can be a raw AC40 or AC41 sync stream, or an MP4, M4A or MOV file with one unencrypted AC-4 track. Fragmented files must include their initialization data. The track must have a continuous timeline and at most one edit at normal speed.
- **Decoding** covers single-presentation IMS at 48 kHz with 2,048 samples per frame, in SIMPLE and A-SPX modes. Binaural rendering supports mode 0 updates spanning one or two frames without extra gain. Demultiplexing and decoding require no Python, FFmpeg or external table files.
- **Binaural rendering** requires your own `.personalized_headphone` file. You can scan and export a profile with [Dolby Headphone Personalization in SoundID Tools](https://support.sonarworks.com/hc/en-us/articles/32518763134354-Dolby-Headphone-Personalization-with-SoundID-Tools). Stereo decoding works without a profile.
- **Tests** use [synthetic bitstreams and a generated profile](#verifying-seeks). Configure with `-DBUILD_TESTING=OFF` to omit test targets. Prebuilt packages omit the optional zlib dependency, which is used only for compressed `.npz` test profiles.

## Command-line usage

The following examples decode stereo, render binaural audio and decode the first 75 frames (3.2 seconds) of a raw stream. Each command runs independently.

```sh
./build/ac4ims input.m4a stereo.wav
./build/ac4ims input.m4a headphones.wav --headphones "listener.personalized_headphone"
./build/ac4ims input.ac4 preview.wav --limit 75
```

**WAV output defaults to 48 kHz stereo IEEE float32.** Use `--format int24` for 24-bit integer PCM. Choose a new `.wav` path. Each WAV is subject to the 4 GiB RIFF size limit. All `N` values in the table are positive integers.

| Option | Effect |
|---|---|
| `--headphones PATH` | Load a listener profile and render binaural audio from IMS parameters. |
| `--format F` | Choose `float32` or `int24` for WAV output. The mode-specific alternatives are `--speaker-format F` and `--binaural-format F`. Use one format option per invocation. |
| `--gain-db X` | Apply −200 to +200 dB of output gain. The default is 0 dB. Negative values attenuate. |
| `--clip-action A` | On int24 overload, choose `ask` (default), `abort`, `float32` or `continue`. |
| `--bands N` | Keep the lowest N QMF bands, from 1 to 64. The default is 64. The sample rate stays the same. |
| `--limit N` | Decode the first N coded frames, including any pre-roll hidden by the edit list, then trim to the presentation interval. |
| `--max-frames N` | Reject inputs longer than N frames during indexing, even when `--limit` is set. |
| `--stream` | Write an IMSF stream to standard output. Omit the WAV path. |
| `--paired` | Emit both stereo and binaural audio. Requires `--stream` and `--headphones`. |

### Sample peaks and int24 output

The decoder applies no automatic attenuation, normalization or limiting. `peak` gives the largest absolute sample after gain and before integer conversion. `peak level` expresses the same value in dBFS. A sample frame counts once if either or both channels exceed 1 in absolute value.

If int24 would clip, `ask` prompts you to switch to float32 (Enter), clip to full scale (`i`) or cancel (`a`). Without a terminal, both `ask` and `abort` report the peak and remove the incomplete file. The `float32` action switches formats only on overload. The `continue` action explicitly permits clipping.

Use `abort` to check the whole track. For example, if the decoder reports +3.342 dBFS and suggests `--gain-db -3.45`, the second command leaves about 0.1 dB of headroom. The suggestion is the total gain for the next run. It takes effect only when you specify it.

```sh
./build/ac4ims input.m4a stereo24.wav --format int24 --clip-action abort
./build/ac4ims input.m4a stereo24.wav --format int24 --gain-db -3.45
```

### Reading audio from standard output

A web player can launch the decoder as a subprocess and read its binary output directly. This example captures both signals in one file. On Windows, use `cmd.exe` for redirection to avoid text conversion.

```sh
./build/ac4ims input.m4a --stream --headphones "listener.personalized_headphone" --paired > output.imsf
```

An IMSF v1 stream starts with a 24-byte header. Integers and the interleaved `float32` PCM that follows are little-endian. The same `--gain-db` applies to both pairs. Peak reports go to standard error, with separate readings for stereo and binaural in paired mode.

| Byte offset | Type | Value |
|---:|---|---|
| 0 | ASCII | `IMSF` |
| 4 | `uint32` | Version 1 |
| 8 | `uint32` | Sample rate 48000 |
| 12 | `uint32` | Channel count C, either 2 or 4 |
| 16 | `uint64` | Sample count N per channel |

A single pair is ordered left, right. Paired output is **stereo left, stereo right, binaural left, binaural right**. The entire stream occupies `24 + 4 × C × N` bytes. Diagnostics go to standard error. Check both the byte count and the process exit code.

## Modules and data flow

Both outputs share spectral decoding, QMF analysis and high-frequency reconstruction. The IMS bitstream supplies the mix coefficients for the direct sound at each ear and the room send. The renderer reads the 48 kHz room model from Table A of the pHRTF profile. The directional responses in Table B do not enter the direct mix.

```mermaid
flowchart TB
    A["AC-4 / MP4 / M4A / MOV"] --> B["Sync frame and substream parsing"]
    B --> C["ASF spectral decoding and IMDCT"]
    C --> D["QMF analysis, companding and A-SPX"]
    D --> S["QMF synthesis and stereo output"]
    B --> E["IMS parameters in EMDF"]
    E --> F["Two-input, three-output mix and low-band splitting"]
    D --> F
    F -->|Direct sound at each ear| H["Binaural mix and band merging"]
    F -->|Room send| R["All-pass filters and feedback delay network"]
    P["pHRTF Table A"] --> R
    R -->|Room return at each ear| H
    H --> T["QMF synthesis and binaural output"]
```

| Stage | Implementation |
|---|---|
| Input and timing | [File indexing and seeking](src/media.cpp), [MP4 demultiplexing](src/mp4.cpp), [frames and substreams](src/bitstream.cpp) |
| Stereo reconstruction | [ASF](src/asf.cpp), [IMDCT and QMF](src/transforms.cpp), [envelopes](src/envelopes.cpp), [high-frequency reconstruction](src/extension.cpp) |
| Binaural rendering | [IMS matrices, hybrid filtering and room response](src/renderer.cpp), [room parameters](src/room.cpp) |
| Output | [Decoder timing and delay compensation](src/decoder.cpp), [WAV and IMSF](src/pcm_output.cpp), [Command line](src/cli.cpp) |

The table headers are grouped by function into [ASF](src/asf_tables.h), [A-SPX](src/aspx_tables.h), [QMF](src/qmf_tables.h), [IMS](src/ims_tables.h) and [bitstream syntax and Huffman tables](src/bitstream). The [mathematical model](docs/ac4-ims-math.en.md) explains scaling, parameter interpolation and state across frames.

## Player integration

Add the decoder directory to the host CMake project and link the player target against the `ac4ims` static library. [`<ac4ims/decoder.h>`](include/ac4ims/decoder.h) declares the public types and functions.

```cmake
add_subdirectory(AC-4-IMS-Deko)
target_link_libraries(my_player PRIVATE ac4ims)
```

The example starts playback at the requested sample. Each call to `submit` receives two aligned signals. The host can select `block.stereo` or `block.binaural` according to the current playback mode. Each `Sample` contains two `double` values in left, right order.

```cpp
#include <ac4ims/decoder.h>

void play_from(std::uint64_t start, void (*submit)(ac4ims::PcmView)) {
    ac4ims::FileOptions options;
    options.headphones = "listener.personalized_headphone";
    ac4ims::FileDecoder player("input.m4a", options, ac4ims::Output::paired);
    player.seek(start);
    for (;;) {
        auto block = player.read();
        if (block.empty()) break;
        submit(block);
    }
}
```

- **Reading.** Each `read()` returns up to 2,048 samples per channel, or an empty view at end of file. The next read, seek or destruction invalidates the view. Copy the samples before queuing them for asynchronous playback.
- **Seeking.** Both `position()` and `sample_count()` count samples per channel after trimming. `player.seek(48000)` moves to one second, and `player.seek(player.sample_count())` moves to the end. The next `read()` restores the decoder state, so a player can coalesce requests while the user scrubs.
- **Caching.** Keep the same `FileDecoder` open for the track. The first seek into an unread region must reconstruct earlier prediction and room feedback. Later seeks can reuse states saved along the way. `FileOptions::seek_points` caps the cache at 96 states by default. Set it to 0 to disable caching.

For a single signal, use the default `Output::single`. Read `stereo` without a profile or `binaural` with one. For sequential decoding, `decode_input` returns the entire track and `decode_file` delivers blocks through a callback. Both compensate for decoder delay and trim to the container’s presentation interval. The callback’s `span` is valid only for the duration of that call.

If the host already demultiplexes the input, pass MP4 samples or complete sync frames to `Decoder::decode_view()` in order. Append the result of one `drain_view()` call at the end, drop the first `delay_samples()` samples per channel, then apply container edits. For a single pair, `decode_frame()` and `drain()` return owning buffers. After a decode error, call `reset()` or create a new instance before restarting at an independent frame.

### Verifying seeks

**Automated tests.** CTest uses synthetic bitstreams and a generated headphone profile. No music or personal profiles are bundled or downloaded. The [player tests](tests/media_tests.cpp) repeat [30 synthetic AC40 and AC41 frames](tests/fixtures.h) nine times to produce 270 frames (11.52 seconds). They also create an M4A with an edit list and a fragmented MOV to check seeks across checkpoints, trimming and alignment of the two output pairs.

**Manual checks.** [`seek_check`](tests/seek_check.cpp) reads only the files you specify. One decoder instance runs sequentially to provide a reference. A second seeks to the last sample and then to 24 other positions. At each position the tool compares up to 6,161 double-precision sample pairs byte for byte and times the interval from `seek()` through the first `read()`.

After running the Release tests above, use the generated files to check stereo and paired output. You can also substitute your own input and profile paths.

```sh
./build/seek_check build/testdata/Release/synthetic.ac4
./build/seek_check build/testdata/Release/synthetic.ac4 build/testdata/Release/synthetic.personalized_headphone --paired
```

## License and references

AC-4-IMS-Deko uses the [MIT License](LICENSE).

[ETSI TS 103 190-1](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.04.01_60/ts_10319001v010401p.pdf) describes AC-4 core decoding. [ETSI TS 103 190-2](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf) covers immersive and personalized audio.
