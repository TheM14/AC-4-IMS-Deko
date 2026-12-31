# AC-4-IMS-Deko

[English](README.en.md) · [解码与双耳渲染的数学模型](docs/ac4-ims-math.md) · [播放器接入](#播放器接入) · [发布版本](https://github.com/TheM14/AC-4-IMS-Deko/releases) · [C++ 接口](include/ac4ims/decoder.h)

AC-4-IMS-Deko 是一个 C++20 音频解码器。它可以从 **AC-4 Immersive Stereo（IMS）** 码流还原立体声，也可以根据码流中的空间参数和听者的房间模型，渲染为**双耳耳机音频**。两种输出均为 48 kHz 双声道 PCM。

命令行工具可写入 WAV 或向标准输出发送音频。播放器可直接链接静态库，通过 [`FileDecoder`](include/ac4ims/decoder.h) 按采样定位，一次解码即可取得时间对齐的立体声和双耳音频，播放时可随时切换。

## 构建与运行

版本发布后，可从 GitHub Releases 下载 `ac4ims_v<版本号>_<平台>.zip`，平台名为 `windows`、`linux` 或 `macos`。解压后可直接运行根目录的 `ac4ims`（Windows 为 `ac4ims.exe`）。Windows 发布版使用静态运行库（`/MT`）。要链接 `lib/` 下的静态库，请从同一版本的源码中取得 [`include/ac4ims/`](include/ac4ims) 下的公共头文件。

[持续集成](.github/workflows/ci.yml)在三个平台上构建并测试解码器、命令行工具和静态库。只有推送与 [`version.h`](include/ac4ims/version.h) 一致的 `v<版本号>` 标签并通过全部测试，才会发布三个 ZIP、`SHA256SUMS` 和版本说明。

### 从源码构建

需要 CMake 3.20 或更高版本和 C++20 编译器。以下命令在仓库根目录执行。Ninja 和 Visual Studio 两种构建方式任选其一，已有构建目录请沿用原生成器。Windows 可在 Visual Studio 2022 的 x64 开发者 PowerShell 中运行。

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/ac4ims --help
./build/ac4ims --version
```

使用 Ninja 构建后，Windows 下可直接运行 `.\build\ac4ims.exe`。若使用下面的 Visual Studio 生成器，`ac4ims.exe` 和 `seek_check.exe` 均在 `build\Release` 目录下。

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

CMake 和命令行的 `--version` 共用 [`<ac4ims/version.h>`](include/ac4ims/version.h) 中的 `ac4ims::version`。

- **输入**　支持裸 AC40、AC41 同步流，以及含一条未加密 AC-4 音轨的 MP4、M4A、MOV。分片文件需在同一文件中包含初始化信息。要求音轨时间连续，编辑列表至多包含一个正常速率的区间。
- **解码范围**　48 kHz、每帧 2048 个采样的单呈现 IMS，支持 SIMPLE 和 A-SPX。双耳渲染支持模式 0、无附加增益的一帧或两帧参数更新。解复用和解码无需 Python、FFmpeg 或外部表文件。
- **双耳渲染**　需要自备 `.personalized_headphone` 文件。可用 [SoundID Tools 的 Dolby Headphone Personalization](https://support.sonarworks.com/hc/en-us/articles/32518763134354-Dolby-Headphone-Personalization-with-SoundID-Tools) 扫描并导出。普通立体声无需此文件。
- **测试**　使用[合成码流和模拟耳机配置](#验证定位结果)。配置时传 `-DBUILD_TESTING=OFF` 可跳过测试目标。可选的 zlib 仅用于读取压缩的 `.npz` 测试模型，预编译版未启用此选项。

## 命令行用法

以下命令依次演示立体声解码、双耳渲染和截取裸流开头的 75 帧（3.2 秒）。每条命令可独立运行。

```sh
./build/ac4ims input.m4a stereo.wav
./build/ac4ims input.m4a headphones.wav --headphones "listener.personalized_headphone"
./build/ac4ims input.ac4 preview.wav --limit 75
```

**WAV 默认为 48 kHz 双声道 IEEE float32。** 用 `--format int24` 可写出 24 位整数 PCM。请指定尚不存在的 `.wav` 文件。单个 WAV 受 RIFF 的 4 GiB 大小限制。下表中的 `N` 均为正整数。

| 选项 | 用途 |
|---|---|
| `--headphones PATH` | 载入听者配置，按 IMS 参数渲染双耳音频 |
| `--format F` | WAV 格式为 `float32` 或 `int24`。也可按输出模式使用 `--speaker-format F` 或 `--binaural-format F`，三者选一 |
| `--dialnorm` | 启用 Dialnorm（默认关闭），目标电平默认为 −31 dBFS |
| `--ac-4-target-level X` | 设置 −31 至 −1 dBFS 的整数目标。未启用 `--dialnorm` 时提示并忽略此选项 |
| `--gain-db X` | 输出增益，范围 −200 至 +200 dB，默认 0 dB。负值表示衰减 |
| `--clip-action A` | Int24 超满刻度时的处理方式，可选 `ask`（默认）、`abort`、`float32` 或 `continue` |
| `--bands N` | 仅保留最低的 N 个 QMF 子带，范围 1 至 64，默认 64。采样率不变 |
| `--limit N` | 只解码前 N 个编码帧，计入编辑列表隐藏的预卷，再按呈现区间裁切 |
| `--max-frames N` | 建立索引时检查整个输入，超过 N 帧即报错，即使同时指定了 `--limit` |
| `--stream` | 通过标准输出发送 IMSF 音频流，省略 WAV 路径 |
| `--paired` | 同时输出立体声和双耳音频，需同时指定 `--stream` 和 `--headphones` |

### 采样峰值与 Int24 输出

解码器不自动衰减、归一化或限幅。`peak` 显示应用增益后、整数转换前的最大采样绝对值，`peak level` 以 dBFS 表示同一峰值。任一声道的绝对值超过 1 时，超满刻度计数加一。左右声道同时超出也只计一次。

Int24 可能削波时，`ask` 在终端中询问是否改写为 Float32（回车）、截断到满刻度（`i`）或取消（`a`）。非交互运行时，`ask` 和 `abort` 均报告峰值并删除未完成的文件。`float32` 仅在超满刻度时切换格式，`continue` 明确允许削波。

第一条命令在发生削波时取消导出。若需重试，可按提示设置 `--gain-db`，为峰值留出约 0.1 dB 余量。建议值是下次运行的总增益。第二条命令以手动衰减 3 dB 为例。

```sh
./build/ac4ims input.m4a stereo24.wav --format int24 --clip-action abort
./build/ac4ims input.m4a stereo24.wav --format int24 --gain-db -3
```

### 从标准输出读取音频

用 `--stream` 可将音频通过管道传给其他程序，也可重定向到文件。下例将两路音频保存在一个文件中。Windows 下可在 `cmd.exe` 中重定向，避免将二进制数据当作文本处理。

```sh
./build/ac4ims input.m4a --stream --headphones "listener.personalized_headphone" --paired > output.imsf
```

IMSF v1 的流头固定为 24 字节。整数和后续交错的 `float32` PCM 均使用小端字节序。`--gain-db` 同时作用于两路。峰值报告写入标准错误流，双路模式分别报告立体声和双耳峰值。

| 字节偏移 | 类型 | 内容 |
|---:|---|---|
| 0 | ASCII | `IMSF` |
| 4 | `uint32` | 版本号 1 |
| 8 | `uint32` | 采样率 48000 |
| 12 | `uint32` | 声道数 C，取 2 或 4 |
| 16 | `uint64` | 每声道采样数 N |

单路按左、右排列。双路依次为**立体声左、立体声右、双耳左、双耳右**。完整流长为 `24 + 4 × C × N` 字节。诊断信息写入标准错误流，接收端应同时检查字节数和退出码。

## 模块与数据流

两路输出共用频谱解码、QMF 分析和高频重建。IMS 码流给出左右耳直达声的混合系数和房间声的发送量。渲染器从 pHRTF 的 Table A 读取 48 kHz 房间模型，直达声的计算不使用 Table B 中按方向存储的个人响应。

```mermaid
flowchart TB
    A["AC-4 / MP4 / M4A / MOV"] --> B["同步帧与子流解析"]
    B --> C["ASF 频谱解码与 IMDCT"]
    C --> D["QMF 分析、压扩与 A-SPX"]
    D --> S["QMF 合成与立体声输出"]
    B --> E["EMDF 中的 IMS 参数"]
    E --> F["两入三出混合与低频细分"]
    D --> F
    F -->|左右耳直达声| H["双耳回混与子带合并"]
    F -->|房间激励| R["全通滤波与反馈延迟网络"]
    P["pHRTF Table A"] --> R
    R -->|左右耳房间声| H
    H --> T["QMF 合成与双耳输出"]
```

| 处理阶段 | 实现 |
|---|---|
| 输入与时间轴 | [文件索引与定位](src/media.cpp)、[MP4 解复用](src/mp4.cpp)、[帧与子流](src/bitstream.cpp) |
| 立体声重建 | [ASF](src/asf.cpp)、[IMDCT 与 QMF](src/transforms.cpp)、[包络](src/envelopes.cpp)、[高频重建](src/extension.cpp) |
| 双耳渲染 | [IMS 矩阵、混合滤波与房间声](src/renderer.cpp)、[房间参数](src/room.cpp) |
| 输出 | [解码时序与延迟补偿](src/decoder.cpp)、[WAV 与 IMSF](src/pcm_output.cpp)、[命令行](src/cli.cpp) |

固定表按用途分为 [ASF](src/asf_tables.h)、[A-SPX](src/aspx_tables.h)、[QMF](src/qmf_tables.h)、[IMS](src/ims_tables.h) 和[码流语法与 Huffman 表](src/bitstream)。[数学模型](docs/ac4-ims-math.md)说明各阶段的尺度、参数插值和跨帧状态。

## 播放器接入

在宿主的 CMake 项目中引入本目录，将播放器目标链接到 `ac4ims` 静态库。公开类型和函数均在 [`<ac4ims/decoder.h>`](include/ac4ims/decoder.h) 中。

```cmake
add_subdirectory(AC-4-IMS-Deko)
target_link_libraries(my_player PRIVATE ac4ims)
```

下例从指定采样开始播放。`submit` 在每次调用中收到两路对齐的音频，可按当前播放模式读取 `block.stereo` 或 `block.binaural`。每个 `Sample` 按左、右顺序包含两个 `double`。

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

- **读取**　`read()` 每次返回每声道至多 2048 个采样，文件结束时返回空视图。下一次读取、定位或销毁实例会使视图失效。异步播放队列需先复制音频。
- **定位**　`position()` 和 `sample_count()` 均按裁切后每声道的采样数计。`player.seek(48000)` 定位到第 1 秒，`player.seek(player.sample_count())` 定位到末尾。解码状态在下次 `read()` 时恢复，拖动进度条时可合并多次定位。
- **缓存**　同一文件保持一个 `FileDecoder` 实例。首次跳到未读区域时需重建此前的预测与房间反馈。之后可复用沿途保存的状态。`FileOptions::seek_points` 默认上限为 96，设为 0 可关闭缓存。

只需一路时使用默认的 `Output::single`。未配置耳机模型时读取 `stereo`，配置后读取 `binaural`。顺序处理文件可用 `decode_input` 取得整段音频，或用 `decode_file` 逐块回调。两者均已补偿延迟并按容器的呈现区间裁切。回调收到的 `span` 只在本次调用内有效。

已有解复用器时，可按顺序将 MP4 样本或完整同步帧传入 `Decoder::decode_view()`。结束时调用一次 `drain_view()`，拼接后从开头去掉 `delay_samples()` 个采样，再处理容器裁切。单路也可用返回自有缓冲区的 `decode_frame()` 和 `drain()`。解码出错后应先调用 `reset()` 或重建实例，再从独立起点开始。

### 验证定位结果

**自动测试**　CTest 使用合成码流和模拟耳机配置，无需下载音频。项目不附带歌曲或个人配置。[播放器测试](tests/media_tests.cpp)将 [30 帧合成的 AC40、AC41 数据](tests/fixtures.h)重复 9 次，得到 270 帧（11.52 秒），再生成带编辑列表的 M4A 和分片 MOV，验证跨检查点定位、首尾裁切和双路对齐。

**手动验证**　[`seek_check`](tests/seek_check.cpp) 只读取命令行指定的文件。它用一个解码实例从头连续解码作为基准，另一个实例先定位到最后一个采样，再跳转到 24 个位置。每处逐字节比对最多 6161 对双精度采样，并报告从 `seek()` 到第一次 `read()` 返回的耗时。

按上文运行 Release 测试后，可直接用生成的文件验证立体声和双路输出。也可以把路径换成自己的输入文件和耳机配置。

```sh
./build/seek_check build/testdata/Release/synthetic.ac4
./build/seek_check build/testdata/Release/synthetic.ac4 build/testdata/Release/synthetic.personalized_headphone --paired
```

## 许可与参考资料

项目采用 [MIT 许可](LICENSE)。

AC-4 核心解码与沉浸式音频语法分别见 [ETSI TS 103 190-1](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.04.01_60/ts_10319001v010401p.pdf) 和 [ETSI TS 103 190-2](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf)。
