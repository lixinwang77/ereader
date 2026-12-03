# sample_books — 公版中文样例书

Bring-up / SoftAP 传书用 UTF-8 文本与最小 `EBK1` 包。正文来自 **Project Gutenberg**（Waterloo 镜像），已去掉 PG 页眉页脚。

| 文件 | 书名 | 说明 |
| --- | --- | --- |
| `xiyouji.{txt,ebk}` | 西游记 | 长篇；大文件压力测试 |
| `hongloumeng.{txt,ebk}` | 红楼梦 | 长篇 |
| `doupengxianhua.{txt,ebk}` | 豆棚闲话 | 中篇 |
| `yulouchun.{txt,ebk}` | 玉楼春 | 中篇 |
| `kuangrenriji.{txt,ebk}` | 狂人日记 | 短篇；快速 SoftAP 冒烟 |

## 手机 SoftAP 上传（推荐）

**不要**用 ubuntu-for-ai 主机 Wi-Fi 连接设备 SoftAP。

1. 手机连 `EReader-DBG` / `33355555`，打开 `http://192.168.7.1/`
2. 选 `.txt` → **「TXT 临时打成最小 .ebk」** → 上传  
   或直接选已打好的 `.ebk` 上传
3. 大文件（西游记 / 红楼梦）优先有 SD；无卡时走 LittleFS `storage`（约 12.9 MB，两本长篇可挤下但会占满）

## 本机重新打包

```bash
python3 tools/pack_minimal_ebk.py --title '狂人日记' --author '鲁迅' \
  tools/sample_books/kuangrenriji.txt -o tools/sample_books/kuangrenriji.ebk
```

布局与 `web/index.html` 的 `packMinimalEbk` 一致（单章 TOC，M7 完整章节表另做）。

从 Gutenberg raw 再洗一遍：

```bash
python3 tools/sample_books/prepare_from_gutenberg.py raw/xxx.txt cleaned.txt
```
