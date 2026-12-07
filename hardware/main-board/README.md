# 阅读器主板原理图 v0.1

单块主板：ESP32-S3-WROOM-1-N16R8 + 墨水屏升压驱动 + TP4056 充电 + RT9080 3.3V + microSD + 4 键 + USB-C。
设计说明见 Claude Docs「阅读器正式版原理图设计 v0.1」。

| 文件 | 内容 |
| --- | --- |
| `ereader-main.kicad_sch` / `.kicad_pro` | KiCad 7 原理图工程，可在嘉立创 EDA 专业版「导入 → KiCad」打开 |
| `ereader-main.pdf` | 原理图 PDF（A1） |
| `BOM.csv` | 物料清单（位号、数量、值、封装、LCSC 编号） |
| `ereader.kicad_sym` | 自建符号：TP4056、RT9080-33GJ5 |
| `ereader.pretty/` | 24P 0.8mm 金手指封装（占位，建议换成验证板的 `24P_golden_finger`） |
| `gen/` | 生成脚本：`python3 main.py` 重建原理图，`check.py` 检查关键网络并重出 BOM |

## 约定

- 连线方式：各引脚用同名网络标签相连（没有画导线），网络与导线等效。
- 屏幕升压部分（C1–C13、L1、Q1、R1、R2、D1–D3、P1）位号、元件值、LCSC 编号照抄「华为墨水屏驱动板 V1.0」；主板其余元件位号从 10 开始。
- 封装手焊优先：阻容 0805（大电容 1206，带 HandSolder 焊盘），MOS SOT-23，二极管 SOD-123/SMA。
- GPIO 与固件 Kconfig 默认值一致：EPD 8–13、按键 4–7、SD 14/15/16（+17/18/21 为 4-bit）。新增：GPIO1 电池电压、GPIO2 充电状态、GPIO38 USB 检测、GPIO39 SD 电源、GPIO40 屏电源。

## 待确认

- 24P 金手指封装：请用验证板的同名封装替换占位封装。
- 无 LCSC 编号的器件在嘉立创 EDA 里按值和封装选料。
