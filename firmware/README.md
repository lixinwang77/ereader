# firmware

在 **Ubuntu + ESP-IDF** 下开发。

建议：

1. 安装 ESP-IDF（与板子匹配的稳定版即可）
2. 在本目录创建工程，或把现有 IDF 工程放到这里
3. 目标板：合宙 ESP32-S3 N16R8V（OPI PSRAM；勿用 GPIO35/36/37）
4. 屏幕：`SE0398NZ07-FNG-A1`，默认 A1 驱动；接线见仓库 `docs/项目文档.md` 第 3.2 节

M1 目标：SPI 点亮 + 四色色块 + 串口打印全刷耗时（ms）。
