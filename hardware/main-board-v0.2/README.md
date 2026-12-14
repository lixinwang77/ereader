# 主板 v0.2

第一版（`../main-board/`）已经在生产，这一版是在它的基础上改的，第一版的文件和 Gerber 没有动。

嘉立创EDA 工程里对应 `Board_v0.2`（原理图 `Schematic_v0.2`，PCB `PCB_v0.2`），原理图连接和第一版一样（只删了 SW14–16，补了 EN / BOOT 焊盘的符号），主要改的是 PCB。原理图 PDF：`ereader-main-v0.2-sch.pdf`。

## 和第一版的区别

- 板子从 39.5mm 加长到 **47.5mm**（67 × 47.5mm），往上长了 8mm。四个角：下面两个 R4.5，上面两个 R1。
- 屏幕往下挪 8mm，盖住板子上半部分；屏幕下沿在板子 y = 11.0mm（坐标原点是正面看左下角，板子下沿离机壳底 1.5mm，下巴 12.5mm）。
- 下巴里只剩三个前面板按键 SW11 / SW12 / SW13，位置和第一版一样（y = 4.5mm，x = 12.25 / 33.5 / 54.75mm）。原来在下巴里的阻容都挪到了背面。
- 屏幕排线触点在“显示面的反面”，不能像草图那样 180° 折到板子正面，所以：
  - 板上开了一个 **22 × 1.2mm 的槽**，(22.4, 9.1) 到 (44.4, 10.3)，两端圆头，就在屏幕下沿下面（排线 24 脚 0.8mm 间距，宽约 19.5mm，两边各留约 1.2mm；和屏幕托板 STEP 里 22mm 的排线槽一致）；
  - 排线在屏幕下沿往后折 90°，穿过槽，再贴着板子背面往上；
  - 排线座 **P1 改到背面**，中心 (33.5, 17.9)，正面看 1 脚在左边（x = 24.3mm）。方向示意见 `p1-pin1-orientation.png`，打板前请拿屏幕实物核对一次。
- 屏幕的 9 个滤波电容（C2–C9、C13）放在背面 P1 上方一排（中心 y = 22.9mm）；Q10 / C22 在 P1 右边。
- 2026-12-14：**P1 和这排电容整体上移了 3mm**（P1 中心 y 14.9 → 17.9，电容 y 19.9 → 22.9，x 不变）。槽、屏幕下沿、Q10 / C22 / C38 和其他元件都没动。挪完后删掉冲突的走线，重新布通，DRC 0 错误。改前改后见 `images/p1-area-before-3mm.png` / `images/p1-area-after-3mm.png`（嘉立创EDA 底层视图）。改之前的工程备份：`lceda/backup/ereader-main-before-p1-up-3mm-20261214.epro`。
- 屏幕背后（正面 y > 11）的正面元件都在原位往上平移了 8mm，高度和第一版一样。
- USB-C、TF 卡、天线、电池座、侧面电源键（TS-1187A，接 J13）位置和第一版一样，只随上半部分整体上移 8mm 的那部分跟着移。天线净空区不变（x ≥ 60，y ≥ 25.5）。
- 去掉了三个按键：
  - **SW14（电源键）** 删了。电源键用线直接接到 J13 第 4 脚（KEY_POWER_RAW，正面丝印 PWR）和第 5 脚（GND）。
  - **SW15（EN / 复位）和 SW16（IO0 / 下载）** 删了，原位置各留两个背面焊盘（信号 + GND，中心距 2.15mm），背面丝印 EN、BOOT。用镊子短接一下就等于按一下按键：短接 BOOT 再上电或复位进下载模式，短接 EN 复位。
  - BOM 和坐标文件里已经没有这三个按键了。
  - 原理图里这两对焊盘画成 **JP1（EN–GND）** 和 **JP2（IO0–GND）**（系统库 Jumper2 符号，不进 BOM、不进 PCB 同步，PCB 上仍是那四个独立焊盘），旁边有文字说明；KEY_POWER_RAW 旁边注明“电源键经 J13.4/5 外接”。删 SW14 留下的线头和地符号已清掉。改前改后对比：`images/sch-stubs-before-*.png` / `images/sch-stubs-after-*.png`。
- 安装孔 MH1 (2.4, 9.2)、MH2 (64.8, 9.0)、MH3 (23.6, 2.4) 不变。
- 元件间距：背面阻容先用 `relax.py` 拉开到 ≥ 0.8mm，之后又在 EDA 里手工调了一轮（USB-C J10 往板外挪了 0.66mm，中心 (33.5, 4.4)；电源、充电、Type-C 周围一圈阻容重新排过）。手工调完后用 `step4_fix.py` 删掉和新位置冲突的线和过孔，再用 `router.py` 补齐。

## PCB

- 四层，板厚 1.0mm（下单时选四层、1.0mm）。层：顶层 / 内层 1（整层 GND）/ 内层 2 / 底层，四层都有 GND 铺铜。
- 走线规则沿用第一版：VBUS / VBUS_IN / VSYS / VBAT ≥ 0.4mm，+3V3 ≥ 0.3mm，EPD_3V3 / SD_3V3 / GND ≥ 0.25mm，USB 0.3mm，信号 0.2mm；过孔 0.6 / 0.3mm。线-线 0.102mm，其他 0.152mm，孔/槽 0.3mm。
- 嘉立创EDA DRC：间距、线宽、过孔、未连接网络都是 0。只有一条“PCB 和原理图网表不一致”的提示，第一版 PCB 现在跑 DRC 也有同样这一条；逐脚核对过，v0.2 PCB 每个焊盘的网络和原理图完全相同。
- USB-C 两个定位孔现在在 (30.61, 5.64)、(36.39, 5.64)（`common.py` 的 `PEGS`），走线离孔 ≥ 0.3mm。

## 文件

- `fab/ereader-main-v0.2-gerber.zip`、`fab/ereader-main-v0.2-BOM.csv`、`fab/ereader-main-v0.2-CPL.csv`：嘉立创EDA 导出的生产文件。
- `images/pcb-top.png`、`images/pcb-bottom.png`：两面的渲染图（背面图是从背面看的镜像）。
- `p1-pin1-orientation.png`：P1 排线 1 脚方向。
- `ereader-main-v0.2-sch.pdf`：原理图（嘉立创EDA 导出）。
- `lceda/backup/ereader-main-before-sch-tidy-20261214.epro`：整理原理图前的整个工程备份，需要回退时在嘉立创EDA 里导入。
- `lceda/`：改板用的脚本。脚本要用 shapely / numpy / pillow（`pip install shapely numpy pillow`）（通过 easyeda 桥接在打开的 PCB_v0.2 里执行）。
  - `step1_move.py`：删旧铺铜/板框，挪元件（上半部分 +8mm，下巴阻容挪到背面，P1 翻到背面）。
  - `step2_tracks.py`：把第一版的走线按同样的拉伸映射搬过来，删掉和新位置冲突的线，加 USB-C 那块的手工走线。输入是第一版 PCB 的导出（`dump.js` 在 PCB1 上跑一次）。
  - `router.py`：网格布线器，补齐剩下没连上的网络。`status.py` 查未连接，`check.py` 查间距。
  - `finalize.py`：线头补到焊盘中心，过孔不小于 0.5mm。
  - `apply.py`：把 `final.json` 写进 EDA（板框、槽〔多层填充＝挖槽区域〕、天线禁布区、走线、过孔、四层 GND 铺铜）。写完会调用 `touch_vias.js`：用 API 新建的过孔要“动一下”嘉立创EDA 才会把它算进连通，否则 DRC 会报所有带过孔的网络未连接。
  - `relax.py`：把背面阻容按包络互相推开到指定间距（只挪两三脚的小元件）。`step3_rework.py`：挪完后删掉碰到旧焊盘的线。
  - `step4_fix.py`：读 EDA 里现在的铜（手工改过的），删掉所有违反间距的线和过孔，剪掉悬空线头，交给 `router.py` 补。
  - `sw_to_pads.js`：在 `apply.py` 之后跑，删 SW14 / SW15 / SW16，换成焊盘和丝印。
  - `final.json`：最近一次写进 EDA 的走线和过孔快照。
  - 只改局部时（比如 2026-12-14 挪 P1）用增量流程，不动板框和铺铜：`dump.js` 导出 → `step4_fix.py` → `router.py` → `finalize_new.py`（只给新走线补焊盘中心短线）→ `diffapply.py dump.json final.json --go`（只删多余的、只加新的）→ `touch_vias.js` → `drc.js`。`totracks.py` 把 dump 转成 tracks 格式，给 `status.py` / `check.py` 用。`router.py` 里 USB-C 定位孔的禁布半径从 0.55 改成 0.67mm，之前新布的线离孔只有 0.27mm，DRC 报错。

## 还没做

- 丝印只是跟着元件走了，背面几处电容位号挤在一起（C2/C13/C5…、C29/R24/R30 一带），不影响生产，后面可以再整理。
- 外壳要按新板框、槽的位置和屏幕下沿重新出一版。按键帽不要超过 y ≈ 8.6mm，给排线折弯和槽留位置。
