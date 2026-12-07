# 嘉立创EDA 版主板原理图（脚本生成）

在嘉立创EDA(专业版) 里用 EasyEDA API Skill 的桥接（127.0.0.1:49620）画出的正式原理图，
网表与 `../gen/main.py`（KiCad v0.1）逐脚一致。导出结果：`../ereader-main-lceda.pdf` / `.png`。

| 文件 | 作用 |
| --- | --- |
| `devices.json` | 每种器件在立创系统库里的器件 UUID |
| `pins.json` | 各器件符号的引脚坐标（`node probe.mjs` 生成） |
| `planlib.py` | 版面工具：放元件、导线、电源符号、网络标签，并做连通性自检 |
| `layout.py` | A–H 各分区的版面与每个引脚应接的网络；`python3 layout.py` 自检，`--export` 生成 `plan.json` |
| `exec.mjs` | 把 `plan.json` 分批画到 EDA 当前图页 |
| `mark_nc.js` / `nc.json` | 给空脚打“非连接”标记 |
| `verify.sh` / `compare.py` | 取 EDA 网表与 layout.py 比对，并跑 ERC |
| `pdf.mjs` / `png.mjs` | 保存工程并导出 PDF / PNG |

重画步骤（EDA 已打开 ereader-main 的 P1 图页、桥接已连上）：

```
python3 layout.py --export
node run.mjs clear.js && node exec.mjs 0 6
node run.mjs mark_nc.js && ./verify.sh
node pdf.mjs ../ereader-main-lceda.pdf
```
