# ereader 介绍片

给 [ereader](https://github.com/lixinwang77/ereader) 做的 1920×1080 产品介绍片（约 39 秒）。画面用仓库里的外壳渲染、传书截图和阅读菜单截图，风格贴近四色墨水屏。

主合成：`EreaderIntro`

## 预览

```bash
cd promo-video
npm i
npm run dev
```

浏览器打开 Remotion Studio，选 `EreaderIntro`。

## 导出

```bash
npx remotion render EreaderIntro out/ereader-intro.mp4
```

成片默认写到 `promo-video/out/`（已 gitignore）。
