# FAKE POD NANO PRO · Zune 风格触摸播放器（ESP32-S31）

本项目是跑在 **FakePod S31 V1（ESP32-S31 + CO5300 AMOLED + CS43131）** 上的触摸播放器：
界面走 **Zune / Metro 风格**——大字号、横向分页、留白和克制的图标，强调"滑得动、跟手"；
播放页用 **RGB888 真彩色**合成封面、歌词底图与渐变，而不是 16 位色。

界面、绘制与手势由 SGL 图形库承担，固件侧实现 TF 曲库、解码、CS43131 / I²S 输出、
USB 声卡与 U 盘、经典蓝牙收发。PC（SDL2）模拟器与真机共用同一份界面代码。

---

## ⚠️ 当前状态：请先读这一段

**现在的固件音质还有比较大的问题**，其他不少方面也没有完善——播放链路、时钟、耳放档位，以及蓝牙、USB 与本地播放之间的边界，都还在打磨中。

这个仓库先把现状原样公开，方便对照、复现和讨论，而不是把它包装成完成品。

如果你在听感、测量或代码上发现问题，欢迎直接指出、批评指正：

- 提 Issue 说明现象即可，最好带上：曲目格式与采样率、输出档位、耳机型号、固件提交号；
- 有改动的想法，直接提 PR 或贴 patch 都行；
- **音质相关的问题尤其欢迎**。能帮忙定位或解决音质问题的话，不胜感激。

---

## 界面风格：Zune / Metro

- **大字号、横向分页**：标题、专辑名、曲名按层级放大，页面左右滑动切换，减少层级跳转。
- **留白与克制**：深色底、少量强调色，图标与分割线尽量轻，信息密度靠排版而不是堆控件。
- **流畅优先**：页面滑动有独立快路径，滚动按视口环缓存平移、只补新露出的一条；合成交给 PPA，触摸到画面的延迟尽量压低。
- **播放页 RGB888 真彩色**：封面解码、歌词底图和渐变遮罩按 24 位合成，避免 RGB565 的色带与抖动；面板同时支持 RGB565 / RGB888 两种输出路径。

## 项目组成

| 目录 | 内容 |
|---|---|
| `sgl-player` | 本项目主体：460×460 播放器的 PC（SDL2）版本、设计对照与真机固件 |
| `sgl-player/firmware` | 真机固件：ESP-IDF 工程，TF 曲库、解码、CS43131 / I²S 输出、USB 声卡与 U 盘、蓝牙收发 |
| `ref460` | 460×460 界面参考图与设计对照素材 |
| `design_extract` | 从设计稿提取的配色、尺寸与素材 |
| `sgl` | **上游** SGL 图形库（本项目直接引用，未改其源码） |
| `sgl-port-esp32` | SGL 在 ESP32 + CO5300 AMOLED 上的移植层 |
| `sgl-sim` | PC 模拟器 |
| `hello-sgl` | SGL 最小示例，用来验证移植环境 |
| `tools` | 构建、烧录与素材处理脚本 |

## 快速开始

PC 端界面：进入 `sgl-player` 双击 `run.bat`，或直接运行 `sgl-player\build\output\sgl_player.exe`，鼠标即手指。

真机固件：需要 ESP-IDF 6.1 与 RISC-V 工具链，构建步骤、烧录参数、USB 角色切换与音频时钟说明都在
[`sgl-player/firmware/README.md`](sgl-player/firmware/README.md) 里。

## 硬件

| 项目 | 规格 |
|---|---|
| SoC | ESP32-S31，双核 RISC-V，320 MHz |
| 屏幕 | CO5300 AMOLED 460×460，QSPI，TE 同步 |
| 触摸 | CST820 电容触摸 |
| 音频 | CS43131 DAC + 耳放，板载 24.576 MHz 晶振，I²S1 |
| 存储 | TF 卡，SDMMC 4-bit |
| 电源 | AXP2101 |

## 引用与致谢

本项目不是从零造轮子，界面之外的部分大量复用/参考了下面这些上游工程：

- **[SGL](https://github.com/sgl-org/sgl)**（MIT）：460×460 界面的绘图、控件与手势框架，本项目直接作为依赖使用。
- **[FakePod_S31](https://github.com/a505283042/FakePod_S31)**：FakePod 的 ESP32-S31 固件工程。本固件的板级初始化、AudioTask、部分解码器、AXP2101 以及 TF 曲库索引，按授权复用其 `1c21d93` 的源码；播放器界面、播放页、文件页与本工程的音频输出/蓝牙/USB 整合是本项目自己实现的。

硬件资料来自 FakePod S31 V1（原理图与引脚定义见上游仓库）。

## 反馈

音质、稳定性、界面、文档，任何一层的问题都欢迎提。当前阶段最需要的是**具体的复现条件和听感描述**，
有了这些才好判断是解码、时钟、耳放档位还是别的原因。

## 相关文档

- [`sgl-player/firmware/README.md`](sgl-player/firmware/README.md) —— 固件构建、USB、音频时钟与接线
- [`sgl-player/firmware/MEDIA-CATALOG.md`](sgl-player/firmware/MEDIA-CATALOG.md) —— 曲库索引与按需读取方案
- [`sgl-player/firmware/cmake/A2DP-FORK-PATCHES.md`](sgl-player/firmware/cmake/A2DP-FORK-PATCHES.md) —— A2DP fork 的本地补丁说明
