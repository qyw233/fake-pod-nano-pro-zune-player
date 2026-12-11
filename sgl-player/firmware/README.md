# SGL Player · ESP32-S31 本地播放器

固件与 PC 模拟器共用 SGL 的绘制和手势代码。真机使用这里的本地播放后端，从 TF 卡的 `/MUSIC` 读取 MP3、FLAC、WAV 和 Opus。首页提供播放页、歌曲／专辑／歌手、文件浏览和设置。播放页支持 JPEG 封面与 UTF-8 同步 LRC。文件页浏览 TF 卡并播放已索引的音频。

设置中可以调整亮度、主题、随机、睡眠定时和侧键模式。电源键和 K1 短按可以设成音量加减或上一曲／下一曲。K1 长按熄屏或唤醒，播放继续。电源键长按会停止音频并保存设置，由 AXP2101 执行关机。音量、亮度、主题、随机模式和侧键模式保存在本地 NVS。

AudioTask、部分解码器、AXP2101 以及 TF 曲库索引复用授权的 FakePod_S31 `1c21d93a4e621e7b4740b5999873e1d3948b585e` 源码。仓库内的 `main/audio_output/` 实现 CS43131 控制和 I²S PCM 输出。参考检出目录的 `src/audio/decoders/wav_decoder.*` 带有本工程的 WAV 高清 PCM 补丁（16/24/32bit、44.1/48/88.2/96kHz、WAVE_FORMAT_EXTENSIBLE），同一补丁也提交在 FakePod_SGL 仓库，两处需保持一致。启动、播放控制、实体按键和界面是本工程自己的实现。显示和触摸直连 SGL。参考工程的应用和 LVGL 组件不进入本固件。上游音频模块内部仍带其它音源的兼容代码，固件仅提供本地播放入口。

TF 卡有线播放默认开放 192 kHz，支持 16/24/32-bit FLAC（单声道或双声道）和双声道整型 PCM WAV。192 kHz 使用 ESP32-S31 APLL、12.288 MHz BCLK 和 CS43131 的 24.576 MHz 晶振直连。旧版因屏幕刷新并发时的实时余量关闭了这档，可用 `-DPLAYER_PCM_192KHZ=OFF` 恢复旧版的采样率限制。

## USB 声卡与 U 盘

从播放器主菜单进入 `usb`，选择 `sound card` 或 `storage`，长按 `hold to switch`。播放器重启并打开相应的 USB 状态页。使用支持数据的 Type‑C 线。电脑只识别到串口时，把播放器端的插头翻面再插。

- **USB DAC**。在电脑上选 `SGL Player USB DAC` 作为输出，耳机插到播放器的 3.5 mm 插孔。USB Audio Class 2 提供双声道 24-bit PCM，主机可选 48 或 96 kHz。`options` 里的 `computer controls volume` 可切换电脑和播放器音量控制。选择播放器控制时，用侧键或屏幕音量控件调节。
- **U 盘**。电脑识别 `SGL Player Storage`，可访问播放器的 TF 卡。进入 `storage` 前，在 USB 的 `options` 中可打开 `write protect`。传输结束后，先在电脑上安全弹出，再到播放器选择 `options → eject safely` 并长按确认。若电脑已弹出而播放器仍在等待，拔掉 USB 线后再确认。`update library after eject` 默认开启。关闭后优先加载已保存的曲库，首次建库或缓存失效时仍会扫描。
- **板载接线**。CS43131 在 I²S1，BCLK/WS/SDIN 对应 GPIO52/51/50，RESET 对应 GPIO53，I²C1 SDA/SCL 对应 GPIO55/54，地址 `0x30`。DAC 数字侧为 1.8 V，板上已做电平转换，使用板载 24.576 MHz 晶振。TF 卡的 SDMMC CLK/CMD 对应 GPIO24/25，D0–D3 对应 GPIO20–23。USB 使用板载 Type‑C 和专用 PHY，量产板无需另接线。[原理图](https://github.com/osptek/devkit-fake_pod_nano_pro/blob/main/hardware/FakePod_S31_Schematic_V1.0.pdf) · [硬件说明](https://github.com/osptek/devkit-fake_pod_nano_pro/blob/main/docs/hardware_v1.md)

USB 角色通过重启切换，U 盘模式独占 SDMMC。`default mode on plug-in` 默认是 `manual`，也可设为 `storage`、`sound card` 或 `last used`，在播放器运行时检测到新的插线动作后切换。参考界面中的 USB 麦克风和 UAC1 在本固件的设置页中显示为不可用。首次从旧构建目录升级时，如果保存的配置关闭了 TinyUSB MSC 或 MSC Async I/O，请启用这两项，或按下面的构建命令使用一个新构建目录。

所有耳放档共用同一套 DAC 时钟。44.1、88.2、176.4 kHz 使用 CS43131 的 22.5792 MHz PLL。32、48、96、192 kHz 使用 CS43131 的 24.576 MHz 晶振直连。ESP32-S31 I²S 使用 APLL。起播日志记录 DAC 时钟源、I²S 有效位宽和槽宽、内部 MCLK、BCLK 目标频率及 SDK 返回的 APLL 频率。

`PLAYER_LITE_PCM_ALIGNMENT` 默认开启，只应用于 TF 本地 PCM 耳机输出。晶振偏置设为 12.5 µA。48 kHz 的内部 MCLK 为 512 倍采样率，其余采样率为 256 倍。16-bit PCM 使用 16-bit 槽，24-bit 和 32-bit PCM 使用 32-bit 槽。Playback 耳放、滤波和音量设置继续生效。设为 `OFF` 可恢复 32-bit 固定槽和原移植版时钟。

`-DPLAYER_CS43131_LITE_PROFILE=ON` 启用 Lite 播放配置，包含高压耳放档和随曲目设置 DAC 接收位深。

在 Lite 配置上加 `-DPLAYER_CS43131_LITE_LOW_VOLTAGE=ON`，普通耳机档使用标称 0.5 Vrms，CS43131 寄存器为 `0x0B0000=0x1C` 和 `0x080000=0x00`。该选项默认关闭，Lite 时钟和音量曲线可继续用于低压档。

## 显示与内存

- FakePod S31 V1 使用 460×460 CO5300 QSPI AMOLED，显存列偏移 10。默认 QSPI 时钟为 80 MHz，RGB565 高字节先发，使用 TE 上升沿同步。
- CST820 使用 I2C 地址 `0x15`，触摸可配置交换 X/Y 和镜像。I2C 需要板级上拉。
- 每条扫描带最多 16 行。双 DMA 缓冲合计 29,440 字节（28.75 KiB），绘制下一条扫描带时可发送上一条。SGL 对象内存池为 4 KiB。解码工作区、曲库和动态封面放入 PSRAM。
- 默认从 Flash 直接读取字体和首页背景。启用 `-DPLAYER_TF_FONTS=ON` 可从 TF 卡按需加载字形。TF 扫描、文件页读取和封面／歌词加载在后台任务执行。播放进度局部刷新。滑动进度条时先预览，松手后提交一次实际定位。
- 应用分区为 6 MiB，构建使用该板的 16 MB Flash，DIO / 80 MHz。

## 接线配置

默认板级配置对应 FakePod S31 V1。触摸和 AXP2101 共用 I²C0。CS43131 使用参考工程的 I²C1 与 I²S1。

| 信号 | FakePod S31 V1 GPIO |
| --- | --- |
| AMOLED VCI_EN | 44 |
| CO5300 CS / CLK | 37 / 38 |
| CO5300 D0–D3 | 39 / 40 / 42 / 43 |
| CO5300 RST / TE | 36 / 35 |
| CST820 SDA / SCL | 48 / 47 |
| CST820 RST / INT | 46 / 45，当前固件轮询触点 |

[FakePod S31 V1 硬件引脚](https://github.com/a505283042/FakePod_S31/blob/1c21d93a4e621e7b4740b5999873e1d3948b585e/src/board/board_pins.h) · [屏幕供电与初始化顺序](https://github.com/a505283042/FakePod_S31/blob/1c21d93a4e621e7b4740b5999873e1d3948b585e/src/drivers/display/display.cpp)

## 构建

使用 ESP-IDF 6.1.1 与 `esp32s31` 目标。本机可在 PowerShell 中从 G 盘激活工具链。
Windows 交叉编译器通过 `workspace` 目录联接访问源码。`SGL_FAKEPOD_DIR` 指向本地的参考源码检出目录。新固件使用独立的构建目录和配置文件。

```powershell
$espRoot = 'G:\esp32-s31'
$env:IDF_TOOLS_PATH = "$espRoot\tools"
$env:Path = "$espRoot\python\cpython-3.12-windows-x86_64-none;$env:Path"
& "$espRoot\sdk\esp-idf-v6.1.1\export.ps1"
$src = "$espRoot\workspace\sgl-player\firmware"
$out = "$espRoot\local-player-build"
$tfFonts = 'OFF'  # OFF = 完整字库在 Flash，ON = 字形按需从 TF 卡读取

cmake -G Ninja -S $src -B $out -DESP_PLATFORM=1 -DPYTHON_DEPS_CHECKED=1 -DCCACHE_ENABLE=1 `
  "-DSDKCONFIG=$out/sdkconfig.local" "-DSGL_FAKEPOD_DIR=$espRoot/reference/FakePod_S31" "-DPLAYER_TF_FONTS=$tfFonts"
cmake --build $out --parallel 8
```

产物为 `sgl_local_s31.bin`。烧录参数记录在构建目录的 `flash_args`。烧录时将 `COMx` 替换为板卡的串口。

有线耳放可通过 `-DPLAYER_CS43131_HIGH_VOLTAGE=ON` 选择 Fake Pod Nano v1.2.0 Lite 的标称 1.732 Vrms 档，写入 `0x0B0000=0x1E` 和 `0x080000=0x30`。将开关设为 `OFF`（默认）并重新编译可回退到 0.5 Vrms 普通耳机档。两档共用 SGL 音量曲线。CS43131 手册规定高压模式适用于 600 Ω 及以上负载，并要求 VP 至少为 3.3 V。

在同一构建目录修改 `$tfFonts` 后，重新配置并增量编译即可切换。两版共用内置的英文字母、数字等基础点阵字体。Flash 版内嵌完整字库。TF 版内嵌字形索引和基础界面字形，需要把同一源码版本的 [unicode_outlines.bin](../demo/assets/unicode_outlines.bin) 放在 TF 卡根目录。曲名和歌词按需读取字形轮廓页，每次最多读取 4 KiB。卡上字体缺失或版本不匹配时，基础界面可用，其余字形用方框显示。

封面缩放的编译选项为 `-DPLAYER_DEFAULT_PPA_COVER_SCALE=ON` 或 `OFF`。开启时，RGB565 和 RGB888 的 JPEG 封面优先走 PPA 缩放。PPA 的比例按 1/16 取值。缩小时可用一次变换或两次缩小，最终裁剪每个轴最多丢掉原正方形边长的 5%。放大时超过同一裁剪阈值会用 CPU 输出精确尺寸。PPA 分配或提交失败时也走 CPU，关闭编译选项时全部用 CPU 缩放。大 PNG 按行解码和缩小，以限制解码内存。

专辑双列显示 176×176。滑动预览由 128×128 缓存图生成，也可用同专辑已有的 64×64 暂时显示。横向切页的完整快照可以直接用 PPA 放大预览。页面停稳后，后台逐张读取可见专辑的原图，生成 176×176 局部补画，提交后释放这份图。专辑详情和艺人横栏共用 128×128 的专辑缩略图缓存。

```powershell
$env:ESPPORT = 'COMx'
cmake --build $out --target flash
```

首帧日志包含内部空闲堆和最大连续块。后续日志记录 AudioTask 和 TF 曲库状态。真机验收覆盖四种格式、触摸滑动、双侧键、睡眠唤醒和设置持久化。
