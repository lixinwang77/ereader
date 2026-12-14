# 主板 v0.2 上电测试（墨水屏还没接）

按顺序做，前一步没过就先别往下走。全程**先不要接电池、不要接屏**，第 6 步才接电池。

需要：万用表、USB-A 转 C 的线（最好中间串一个 USB 电流表）、一张 FAT32 的 TF 卡、镊子。
元件位置看 `hardware/main-board/solder-guide.html` 或 `hardware/main-board-v0.2/images/`。

## 1. 目检

- ESP32 模组两侧和底下的 GND 焊盘、TP4056（U11）、RT9080（U12）、USBLC6（U13）、USB-C（J10）的脚有没有连锡。
- 有极性的件方向：D10（SS14）、D11/D12（LED）、D13、D1–D3、Q1、Q10–Q12、U11–U13 的 1 脚。
- **R39 不要焊**（DNP，它会把屏电源开关 Q12 短路掉）。

## 2. 不通电量电阻（防短路）

万用表打到电阻档，黑笔接 GND（TP13）：

| 红笔 | 正常 | 不正常 |
| --- | --- | --- |
| VBUS（C20 非地端 / F10 靠里一端） | 约 4.6 kΩ（R16 4.7k 并 R19+R20） | 接近 0 |
| VSYS（C22 非地端） | 几 kΩ 以上，读数可能慢慢上升（电容在充） | 接近 0 |
| +3V3（TP12） | 几百 Ω 以上，慢慢上升 | 接近 0 |
| 电池 J11 正（BAT+） | 约 2 MΩ 量级 | 接近 0 |

任何一项接近 0 Ω 就别通电，先找连锡。

## 3. 第一次插 USB（不接电池）

用 USB-A 转 C 的线插电脑或 5V 充电头。

- 电流：几十 mA 正常（空片或自检固件 40–100 mA）。超过 200 mA 或者有件发烫，马上拔掉。
- 用手背碰一下 U12、D10、U11、ESP32 模组，都不应该烫。
- 万用表量（黑笔接 TP13）：

| 测点 | 应该是 |
| --- | --- |
| VBUS（C20） | 约 5.0 V |
| VSYS（C22） | 约 4.6–4.8 V（5V 减 SS14 压降） |
| +3V3（TP12） | 3.25–3.35 V |
| VBUS_DET（R20 非地端） | 约 3.0 V |
| EN（C28 非地端） | 约 3.3 V |
| EPD_3V3（C1 非地端） | 约 0 V（Q12 默认关） |
| SD_3V3（C33 非地端） | 约 0 V（Q11 默认关） |

- 没接电池时 TP4056 的红 / 绿灯可能闪或者常亮，这是正常的（它在对着空的电池脚充电）。

## 4. 电脑能不能认到板子

板上没有 USB 转串口芯片，用的是 ESP32-S3 自带的 USB。插上后：

- Mac：`ls /dev/cu.usbmodem*`，应出现一个 `/dev/cu.usbmodemXXXX`（系统信息里叫 USB JTAG/serial debug unit）。
- 认不到：
  1. 换一根确定能传数据的线，先用 A 转 C 的线（C 转 C 要靠 R10/R11 两个 5.1k）。
  2. 镊子短接背面 **BOOT** 两个焊盘不松开，再短接一下 **EN**（或者拔插 USB），然后松开 BOOT，进下载模式再看。
  3. 还不行就查 J10 的 D+/D−（A6/B6、A7/B7）、U13、模组 13/14 脚（GPIO19/20）的焊接。

## 5. 烧自检固件

自检固件不需要屏幕，日志直接从 USB 口出来。

**方法 A：浏览器（不用装任何东西）**
用 Chrome 打开 https://espressif.github.io/esptool-js/ ，Connect 选 usbmodem 那个口，
Flash Address 填 `0x0`，文件选 `ereader-selftest-v0.2.bin`，Program。烧完点 Disconnect，
再在同一页面的 Console 里 Connect，短接一下 EN 复位（或者拔插 USB），就能看到日志。

**方法 B：命令行**

```bash
pip install esptool
python -m esptool --chip esp32s3 -p /dev/cu.usbmodemXXXX write_flash 0x0 ereader-selftest-v0.2.bin
# 看日志（任选一个）
python -m serial.tools.miniterm /dev/cu.usbmodemXXXX 115200
screen /dev/cu.usbmodemXXXX 115200      # 退出：Ctrl-A 然后 K
```

**方法 C：自己编译**

```bash
cd firmware-selftest
idf.py set-target esp32s3
idf.py -p /dev/cu.usbmodemXXXX flash monitor
```

开机先倒数 5 秒（等电脑打开串口），然后依次跑：

| 项目 | 通过的样子 | 没过先查 |
| --- | --- | --- |
| 芯片 / Flash / PSRAM | Flash 16 MB、PSRAM 8 MB | 模组型号；PSRAM 是 0 说明不是 N16R8 |
| USB 检测 | `VBUS_DET = 1` | R19 / R20，GPIO38 |
| 充电状态 / 电池 | 没接电池时电压乱跳或接近 4.2V，正常 | 第 6 步接上电池再看 |
| microSD | 插卡时“挂载成功（4-bit）”和“写入 / 读回一致” | 量 C33 是否 3.3V（测试时会打开）；Q11、R41；卡座焊脚；只有 1-bit 能挂说明 D1/D2/D3 有问题 |
| 屏电源 Q12 | 前 3 秒 C1 约 0V，接下来 10 秒约 3.3V，之后回 0V | Q12、R38、GPIO40 |
| Wi-Fi | 能扫到周围的网络，最强的大于 −75 dBm | 天线区有没有被焊锡、手指挡住 |

跑完进入监视模式：

- 逐个按左、OK、右三个键，以及接在 J13 第 4/5 脚的电源键，每个键都应打印“按下 / 松开”，四个都按过会提示“按键 通过”。哪个没反应查那一路的 100k 上拉、100nF、1k 串联电阻。
- 插拔 TF 卡时 “TF 检测脚” 数字应该变。
- 长按 OK 2 秒重新跑一遍全部自检。

## 6. 接电池

拔掉 USB。确认电池线红色接 J11 的 **BAT+**（接反会直接烧 TP4056 和 RT9080），再焊上 / 插上电池。

- 注意：板上没有电源开关，RT9080 的 EN 直接接 VIN，**接上电池板子就一直通电**。
- 只接电池：+3V3 仍是 3.3V；日志里 USB 显示“无”，电池电压和万用表在 J11 量到的差不多（误差 0.1V 以内）。
  （只接电池时看不到 USB 日志，可以先插 USB 再拔，看拔掉前后的状态打印；或者用万用表量 TP12。）
- 再插 USB：红灯亮，日志显示“充电中”；充满后变绿灯、显示“未充电”。
- 充电电流约 400 mA（R12 3k），TP4056 会温热，不应烫手。

## 7. 接屏前最后检查

- 第 5 步里 Q12 开关正常（EPD_3V3 能在 0 / 3.3V 之间切换）。
- 升压部分 D1、D2、D3 方向，Q1、L1、R1、R2 焊好；C10–C12 是 50V 的。
- P1 排线座的 1 脚方向对照 `hardware/main-board-v0.2/p1-pin1-orientation.png`。
- 没接屏时升压电路不工作（Q1 的栅极由屏幕自己的驱动芯片控制），所以升压只能接屏后验证。
