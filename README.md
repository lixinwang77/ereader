# ereader · 墨水屏小说阅读器

ESP32-S3 + 华为拆机四色墨水屏（`SE0398NZ07-FNG-A1`）小说阅读器。传书走设备 SoftAP 自带网页（非 Flutter App）。

## 硬件（已确认）

| 部件 | 型号 |
| --- | --- |
| 主控 | 合宙 ESP32-S3 N16R8V |
| 屏幕 | `SE0398NZ07-FNG-A1`（JD79665AA，768×552，BWRY） |
| 驱动硬件 | 自制 flamj0 风格 2 层 FR4 四色升压板，飞线到合宙 S3（非 JY_DC24 默认） |

详细规格、接线与里程碑见 [`docs/项目文档.md`](docs/项目文档.md)。

## 目录

```
firmware/   ESP-IDF 固件（建议在 Ubuntu 上开发）
web/        传书网页（HTML/CSS/JS，构建时嵌进固件；无 Flutter）
tools/      字库 / .ebk 等脚本
docs/       项目文档与实测记录
```

## 开发说明

固件目标环境为 **Ubuntu + ESP-IDF**。详见 [`firmware/README.md`](firmware/README.md)。

当前软件主线：**SoftAP 传书**（`EReader-DBG` → `http://192.168.7.1/`，固件内嵌的传书页 + `/api/*`，导入 TXT / EPUB）；传书页还能装**字库**（上传 `tools/gen_font_bin.py` 生成的 `f24.bin`…`f40.bin`，不用 esptool，见 [`docs/字体.md`](docs/字体.md) §5）；传书页还能换**锁屏图片**（手机选图 → 浏览器裁成 552×768 并转四色（先把颜色映射到四色墨水混得出的范围，再优先用亮度相近的墨水混色后抖动，颗粒少、灰白处不出红黄杂点；屏上没有绿和蓝，绿显示为暗黄、蓝显示为深色）→ 存到 `/storage/lockscreen.bin`，「恢复默认海报」删掉它）；面板驱动（CS-per-byte init）已在 `main`。
