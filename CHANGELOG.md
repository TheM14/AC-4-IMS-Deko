# 更新日志

[English](CHANGELOG.en.md)

## v0.1.1

**立体声和双耳输出均支持 Dolby Dialnorm。** 默认关闭。启用后，解码器根据呈现子流中的对白参考电平调整增益。

- 用 `--dialnorm` 启用，默认目标为 −31 dBFS。可用 `--ac-4-target-level` 指定 −31 至 −1 dBFS 的整数目标。单独指定目标时，程序会提示并忽略该选项。
- C++ 接口可通过 `Options::target_level` 或 `FileOptions::target_level` 设置目标电平，设为 `0` 关闭。

## v0.1.0

**AC-4-IMS-Deko 支持将 AC-4 Immersive Stereo（IMS）解码为普通立体声或双耳音频。** Windows、Linux 和 macOS 均提供命令行工具 `ac4ims` 和 C++20 静态库。

### 文件输入与双耳渲染

- 支持 AC40、AC41 裸流，以及含一条未加密 AC-4 音轨的 MP4、M4A 和 MOV 文件。读取分片 MP4 时，初始化信息和媒体分片需在同一文件中。
- 支持 48 kHz、每帧每声道 2048 个采样的单呈现 IMS 码流，涵盖 SIMPLE 和 A-SPX 两种模式。解复用和解码均无需安装 Python 或 FFmpeg。
- 默认输出普通立体声。用 `--headphones` 指定自己的 `.personalized_headphone` 文件即可渲染双耳音频。双耳渲染支持模式 0 下无附加增益、跨度为一帧或两帧的 IMS 参数更新。
- 支持带对话增强元数据的 IMS 码流。解码时保留原始对话电平。

### WAV 输出与峰值检测

- 默认写出双声道 `float32` WAV。用 `--format int24` 可写出 24 位整数 PCM。
- 导出时报告采样峰值、对应的 dBFS 电平和超出满刻度的采样时刻数。程序不自动衰减或限幅。如需降低电平，可按提示用 `--gain-db` 设置负增益后重新导出。
- 若 `int24` 输出会削波，`--clip-action ask`（默认）会在终端中询问如何处理，非交互运行时则取消输出。也可指定 `abort` 取消输出、`float32` 改用浮点格式或 `continue` 允许削波。

### 流式输出与 C++ 接口

- 用 `--stream` 通过标准输出发送 IMSF v1 音频流。指定耳机配置后加上 `--paired`，一次解码即可得到按采样对齐的立体声和双耳音频。
- `FileDecoder` 支持逐块读取和按采样定位，自动补偿解码延迟并按容器编辑列表裁切。已有解复用器的应用可将 AC-4 帧直接交给 `Decoder` 解码。
