# ereader · 墨水屏小说阅读器

ESP32-S3 + 华为拆机四色墨水屏（`SE0398NZ07-FNG-A1`）小说阅读器。传书走设备 SoftAP 自带网页（非 Flutter App）。

## 硬件（已确认）

| 部件 | 型号 |
| --- | --- |
| 主控 | 合宙 ESP32-S3 N16R8V |
| 屏幕 | `SE0398NZ07-FNG-A1`（JD79665AA，768×552，BWRY） |
| 驱动硬件 | 原厂升压小板保留，SPI 飞线 |

详细规格、接线与里程碑见 [`docs/项目文档.md`](docs/项目文档.md)。

## 目录

```
firmware/   ESP-IDF 固件（建议在 Ubuntu 上开发）
web/        传书网页（HTML/CSS/JS → LittleFS）
tools/      字库 / .ebk 等脚本
docs/       项目文档与实测记录
```

## 开发说明

固件目标环境为 **Ubuntu + ESP-IDF**。本机仓库先放文档与目录骨架；`firmware/` 在 Ubuntu 侧用 `idf.py create-project` 或按文档第 5 节建组件。

当前优先：**M1 点亮屏幕**，实测全刷耗时，结果写回 `docs/`。
