# esp32clock

[English](README.md) | 简体中文

适用于 **乐鑫 ESP32-P4-Function-EV-Board**(配 7 英寸 1024×600 HMI 子板)的时钟。

- 左右滑动可在 Flip、Digital、Classic、Diver 和[水族箱](AQUARIUM.md)之间切换，系统会记住上次使用的表盘。长按进入设置；在水族箱内任意方向拖动可调整视角，在设置中可选择时钟或水族箱应用。
- 通过板载 ESP32-C6(ESP-Hosted)使用 Wi-Fi 6,SNTP 校时。
- 长按时钟或水族箱进入设置，可打开 Aquarium、Clock、Wi-Fi、Time zone 和 Brightness。水族箱支持按名称或学名搜索鱼种、预览并为鱼命名，确认后保存 1–12 条鱼（默认 4 条）。

实现与模块说明见 [ARCHITECTURE.md](ARCHITECTURE.md),水族箱与配置说明见 [AQUARIUM.md](AQUARIUM.md)。


## 1. 硬件

| 项目 | 说明 |
| --- | --- |
| 主板 | ESP32-P4-Function-EV-Board V1.6(芯片版本 v3.1) |
| 屏幕 | ESP32-P4-HMI-SubBoard V1.2,7 寸 1024×600,EK79007 + GT911 触摸 |
| 接线 | FPC 排线 **加两根杜邦线**:子板 `RST_LCD` → J1 `GPIO27`,`PWM` → J1 `GPIO26`。不接则黑屏。 |
| 供电 | 单根 USB-C 线,见 [1.1](#11-单线供电) |
| Wi-Fi | 板载 ESP32-C6,经 ESP-Hosted(SDIO) |
| 固件架构 | 普通单应用,`idf.py` 构建烧录 |
| UI 框架 | LVGL 9 |
| ESP-IDF | v6.1.1 |

### 1.1 单线供电

默认主板和屏幕各用一根 USB 线。
[官方用户指南](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32p4/esp32-p4-function-ev-board/user_guide.html#hardware-setup)
推荐给子板单独接线,但也允许改由主板的 5V 脚给子板供电。本项目已在 V1.6 主板 + V1.2 子板上验证可用。

从子板 **J6** 排针到主板 **J1** 排针,共 4 根杜邦线:

| 子板 J6 | 主板 J1 | 作用 |
| --- | --- | --- |
| `5V` | `5V`(第 2 或 4 脚,最下面两行) | 供电 |
| `GND` | 任意 `GND`(如第 6 脚,从下数第 3 行) | 地 |
| `RST_LCD` | `GPIO27` | 面板复位 |
| `PWM` | `GPIO26` | 背光 PWM |

J6 其余脚(`UP/DN`、`SHLR`、`INT_TP`、`RST_TP`)不接。FPC 排线只传数据,不供电。

步骤:断电,拔掉子板上的 USB 线,按上表接线,确认 5V/GND 没接反也没接到 3V3,
再只给主板接一根 USB-C 线。

注意:
- 使用带数据线的优质线缆。建议在主板任一 USB-C 口接 5V/2A 以上的充电器;
  电脑 USB 口可能带不动背光。
- 背光闪烁、板子重启或触摸异常,说明供电不足:换更强的充电器,或改回两根线。
- 官方文档没有给出屏幕电流,也没说明 J1 的 5V 脚是输入还是输出,有疑问请查
  [子板原理图](https://dl.espressif.com/dl/schematics/esp32-p4-function-ev-board-lcd-subboard-schematics.pdf)。


## 2. 开发流程

### 2.1 选 BSP

用 ESP Component Registry 查到官方 BSP:`espressif/esp32_p4_function_ev_board`(v5.2.3,
要求 ESP-IDF ≥ 5.4)。它集成了:

- 显示:`ek79007`(1024×600)、`ili9881c`(800×1280)、`lt8912b`(HDMI)
- 触摸:GT911
- 音频、SD 卡、USB、摄像头

BSP 不含 Wi-Fi:P4 没有片上无线,Wi-Fi 6 来自外挂 ESP32-C6,需另外接入 `esp_hosted`。

### 2.2 验证硬件:先跑 BSP 官方示例

```sh
idf.py create-project-from-example "espressif/esp32_p4_function_ev_board:display"
idf.py set-target esp32p4
idf.py build flash monitor
```

这一步先确认工具链、BSP 与板子本身没问题,再动应用代码。

### 2.3 屏幕连接

ESP32-P4-HMI-SubBoard(LCD 转接板)上的 `RST_LCD` 和 `PWM` 信号引到排针,**必须用杜邦线接到主板**:

- `RST_LCD` → 主板 J1 的 `GPIO27`(面板复位)
- `PWM` → 主板 J1 的 `GPIO26`(背光 PWM)

不接线时面板得不到复位,背光 PWM 悬空,所以"初始化全部成功却不显示"。接线后红绿蓝白正常轮换。

### 2.4 Wi-Fi 与 SNTP

`net/wifi_service.c` 基于标准 `esp_wifi` / `esp_netif` API
(扫描、连接、保存最多 16 个网络到 NVS、断线重连、SNTP):

- 加入依赖 `espressif/esp_wifi_remote`,它会拉取 `esp_hosted`;
  默认 SDIO 引脚与 Function EV Board 一致(CLK18 CMD19 D0–D3 14–17,复位 GPIO54)。
- 校时前,时钟页底部显示状态:Connecting / Synchronizing / 引导长按进入设置。

### 2.5 设置界面

用 LVGL 实现(`settings/settings_ui.c`):

- **长按**时钟或水族箱进入设置。Clock 页可选择四种表盘，Clock 和 Aquarium 页右下角各有打开应用的按钮。
- **鱼种目录（Fish catalog）**：左侧搜索并选择鱼种，右侧查看预览、输入名字并添加。点 **Next** 查看或移除已选鱼，点 **Confirm** 保存名单。保留的鱼继续使用原有生长和喂食记录。
- **鱼缸配置（Tank profiles）**：预览所选配置的水草、岩石、珊瑚和底砂，以及玻璃边框、水面和光线。选择后立即应用并保存。
- **Make fish hungry** 清零当天的喂食计数，鱼的体型保持原样。巡游鱼可在侧壁转弯，也可游出画面后从另一侧沿原方向进入。
- **Wi-Fi 页:** 扫描列表(信号强度、Saved / Connected / Open / Password required)、
  Refresh、点击网络连接。
- **密码页:** 密码模式输入框 + 屏幕键盘,8–63 位或 64 位十六进制,离开页面即清空。
- **亮度页:** 5%–100% 滑块,松手或点 Back 时写入 NVS,重启后保持。

### 2.6 其他调整

- 固件使用 16 MB 闪存与 [partitions.csv](partitions.csv) 中的 2 MiB factory 应用分区。NVS、PHY 和 factory 应用的偏移保持不变。
- 启用 LVGL 字体 Montserrat 20/24/28/32,默认 14 号字在 1024×600 上太小。


## 3. 构建与烧录

需要 ESP-IDF v6.1.1(v5.4+ 应可用)。

```sh
source ~/.espressif/tools/activate_idf_v6.1.1.sh   # 按你的安装路径
idf.py set-target esp32p4
idf.py menuconfig          # 可选: esp32 clock -> initial Wi-Fi SSID/password
idf.py -p <PORT> flash monitor
```

Wi-Fi 也可以在设备上选择(长按 → Wi-Fi)。

- 使用板子标 **UART** 的 USB-C 口。macOS 上串口形如 `/dev/cu.usbmodemXXXX`。
- 连不上时:按住 BOOT 再按 RESET,然后松开 BOOT。
- `monitor` 占用串口时无法烧录,先按 `Ctrl+]` 退出。
- 板子 ≤ V1.4(芯片版本 < v3.0)需在 `sdkconfig.defaults` 加
  `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y`。
- 本移植在 V1.6 板子上验证。


## 4. 已知限制与后续

- 时区只支持固定偏移(12 个时区,无夏令时)。
- 编译有 LVGL 弃用警告(`lv_list`、`lv_obj_add_flag` 等),不影响功能。
- `sdkconfig` 可能包含 menuconfig 设置的 Wi-Fi 密码,已加入 `.gitignore`,不要提交。
- 适用于 Function EV Board V1.2/1.3 的 HMI 子板,在 V1.6 主板上实测可用。
