# ereader · 墨水屏小说阅读器

ESP32-S3 + 华为拆机四色墨水屏（`SE0398NZ07-FNG-A1`）小说阅读器。只读小说，4 个实体按键（左 / Home / 右 + 电源键）。传书走设备自己开的 Wi-Fi 热点和固件里自带的网页，不用装手机 App（没有 Flutter / 原生 App）。

## 功能

- **阅读**：书是 `.ebk` 格式，由传书网页在浏览器里从 TXT / EPUB 转好再传。中文按字断行，英文按单词断行；开引号、开括号不留在行尾，句号、闭引号等不落到行首，`——`、`……` 不拆开；扩展区汉字和 emoji 正常解码（字库里没有的字显示为空心方框）。每 30 来字硬换行的 TXT 会自动拼回段落，一段一行的书不拼；段落都没有缩进的书（如 EPUB 导入的），每段开头空两个全角字。进度按字节偏移保存，改字号行距后仍停在原处。
- **书架**：第一项是「传书」，其余按最近阅读排序，显示阅读进度；书名太长时在整字处截断。
- **阅读菜单**：目录（打开时定位到正在读的章节）、书签（每本最多 16 个）、跳转进度，以及字号（32 / 36 / 40 px）、行距、定期清屏（默认每 30 页一次黑白清屏，去掉翻页留下的灰色字格）。
- **传书网页**：书架选「传书」，手机或电脑连热点 `EReader-DBG`（密码 `33355555`），浏览器打开 `http://192.168.7.1/`。连上热点后手机一般会自动弹出一个小窗口（强制门户），按里面的提示到浏览器里打开传书页；电脑（Windows）会直接在浏览器里打开传书页。
  - 导入 TXT（自动识别 UTF-8 / UTF-16 / GBK、清理多余空行、识别章节）和 EPUB，一次可选多本；分块上传带 CRC，断了能续传；
  - 单本书最多 16 MB，空书不上传，都在网页上直接说明；
  - 每本书用随机编号存放，阅读器从不覆盖已有的书；
  - 还能查看和删除书、换锁屏图片（浏览器里转成四色）、安装字库（不用 esptool）。
- **息屏和睡眠**：任何界面按电源键，或 1 分钟没有操作，都会显示锁屏图并进入深度睡眠，只有电源键能唤醒，醒来回到原来的界面和页。调试时可以在 `menuconfig → eReader power` 打开 `Debug: never deep sleep`，保留 USB 串口。
- **电池**（主板 v0.2）：书架和阅读页显示电量和充电状态；电量低时保存进度、显示「电量低」并睡眠。
- **存储**：书、进度、书签优先放 microSD 卡，没卡时放内部 Flash（`storage` 分区）；卡可以热插拔。字库和阅读设置总在内部存储，拔卡不影响。

## 硬件

| 部件 | 型号 |
| --- | --- |
| 主控 | ESP32-S3，16 MB Flash + 8 MB PSRAM（验证用合宙 ESP32-S3 N16R8V 开发板；自制主板用 ESP32-S3-WROOM-1-N16R8） |
| 屏幕 | `SE0398NZ07-FNG-A1`（JD79665AA，768×552，BWRY 四色），竖屏使用（552×768） |
| 屏驱动 | 自制 flamj0 风格四色升压电路：验证阶段是单独的 2 层 FR4 升压板飞线到开发板（不用原厂 `JY_DC24` 小板）；主板上已集成 |
| 主板 | [`hardware/main-board-v0.2/`](hardware/main-board-v0.2/README.md)：升压驱动、microSD（4-bit，带卡检测）、TP4056 充电、电池电压检测、USB-C（S3 自带 USB，没有 USB 转串口芯片） |
| 外壳 | [`hardware/enclosure/`](hardware/enclosure/README.md) |

详细规格、接线与里程碑见 [`docs/项目文档.md`](docs/项目文档.md)，引脚默认值见 [`firmware/README.md`](firmware/README.md)。

## 目录

```
firmware/            ESP-IDF 固件（在 Ubuntu 上开发）
firmware-selftest/   主板 v0.2 不接屏时的上电自检固件
web/                 传书网页（单个 index.html，构建时 gzip 嵌进固件）
tools/               字库生成、.ebk 打包、锁屏图四色转换、网页测试等脚本
docs/                项目文档、字体、刷新波形实测
hardware/            主板原理图 / PCB、外壳
app/                 空目录（不做手机 App）
```

## 上手

1. **编译刷机**（Ubuntu + ESP-IDF v6.1，详见 [`firmware/README.md`](firmware/README.md)）：

   ```bash
   source ~/esp/esp-idf/export.sh
   cd firmware
   idf.py set-target esp32s3
   idf.py build
   idf.py -p /dev/ttyACM0 flash monitor
   ```

2. **装字库**（推荐；不装也能用，界面和正文会退回固件内置的 16 px 字体放大）：用 `tools/gen_font_bin.py` 从思源黑体生成 `f24.bin`、`f32.bin`、`f36.bin`、`f40.bin`，进「传书」后在网页「字库」卡片里一次选中四个文件上传。见 [`docs/字体.md`](docs/字体.md) §5。
3. **传书**：书架选「传书」按 Home，屏幕上会显示热点名称、密码和网址（带网址二维码）；连上热点、打开网页，选 TXT / EPUB 上传。连上热点后弹出的小窗口里选不了文件（安卓确定不行，iPhone 不保证），点里面的「好，去浏览器传书」，再到浏览器输入网址。传书期间保持连着这个热点（它不能上网，手机可能会自动切回移动数据）。任意键退出，5 分钟没有操作会自动关闭。

## 按键速查

| 界面 | 左 | Home | 右 |
| --- | --- | --- | --- |
| 书架 | 上移；长按上一屏 | 打开书 / 进入传书 | 下移；长按下一屏 |
| 阅读 | 上一页；长按回书架 | 阅读菜单；长按回书架 | 下一页；按住连续翻页 |
| 阅读菜单 | 上移；长按回到阅读 | 确认；在字号 / 行距 / 清屏上切换数值；长按回书架 | 下移 |

电源键：任何界面按一下息屏并深度睡眠，再按一下回到原来的页。目录、书签、跳转进度等其余按键见 [`firmware/README.md`](firmware/README.md) 的按键表。

## 文档

- [`docs/项目文档.md`](docs/项目文档.md)：需求、硬件方案、交互、固件架构、传书 API、`.ebk` 格式、里程碑
- [`firmware/README.md`](firmware/README.md)：编译刷机、存储分布、API 表、刷新策略、按键、电源
- [`web/README.md`](web/README.md)：传书网页
- [`docs/字体.md`](docs/字体.md)：字库生成、安装和排版规则
- [`docs/刷新波形.md`](docs/刷新波形.md)：刷新方式、快刷波形实测、串口调试台
- [`firmware-selftest/README.md`](firmware-selftest/README.md)：主板上电测试

## 许可

本仓库自己的代码、文档和硬件设计以 MIT 许可发布，见根目录 [`LICENSE`](LICENSE)（Copyright 2026–2027 lixinwang77）。

第三方材料仍用各自原来的许可，本仓库不重新授权：

- **字体**：思源黑体 / Noto Sans CJK，SIL Open Font License 1.1。仓库不放 TTF/OTF；内置 16 px 点阵（`firmware/components/font/font_data.c`）和用 `tools/gen_font_bin.py` 生成的 `f*.bin` 由该字体转成，仍属 OFL。见 [`docs/字体.md`](docs/字体.md)。
- **样例书**：`tools/sample_books/` 正文来自 Project Gutenberg 公版书（已去掉 PG 页眉页脚）。
- **硬件参考**：四色升压拓扑参考 [flamj0 开源 FPC 板](https://oshwhub.com/flamj0/mo-shui-ping-fpc-zhuan-jie-ban)（立创开源，GPL 3.0）；本仓库主板是自绘原理图/PCB，未收录对方工程文件。
- **屏驱动**：`epd_driver` 为自写 ESP-IDF 组件。协议/初始化思路参考社区实现（MoInk、InkSight、Natsuki jd79665aa-driver 等），未整份拷贝其源码。快刷 LUT 为本项目实测；原厂 OTP 波形在屏内，仓库不含厂商波形文件。
