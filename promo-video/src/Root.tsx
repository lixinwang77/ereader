import { Composition, Folder } from "remotion";
import { ClosingScene } from "./ClosingScene";
import { ExplodedScene } from "./ExplodedScene";
import { HardwareScene } from "./HardwareScene";
import { IntroVideo } from "./IntroVideo";
import { MenuScene } from "./MenuScene";
import { OpeningScene } from "./OpeningScene";
import { ReadingScene } from "./ReadingScene";
import { TransferScene } from "./TransferScene";

export const RemotionRoot = () => {
  return (
    <>
      <Folder name="Scenes">
        <Composition
          id="Opening"
          component={OpeningScene}
          width={1920}
          height={1080}
          fps={30}
          durationInFrames={150}
          defaultProps={{
            title: "墨水屏\n小说阅读器",
            subtitle: "只读小说。四个实体按键。传书走设备自己的热点和网页。",
            kicker: "EREADER",
          }}
        />
        <Composition
          id="Hardware"
          component={HardwareScene}
          width={1920}
          height={1080}
          fps={30}
          durationInFrames={180}
          defaultProps={{
            heading: "一块只用来读书的机器",
          }}
        />
        <Composition
          id="Reading"
          component={ReadingScene}
          width={1920}
          height={1080}
          fps={30}
          durationInFrames={210}
          defaultProps={{
            heading: "翻页像纸，排版像书",
            caption:
              "中文按字断行，英文按词。开引号不留行尾，句号不落到行首。改字号之后，进度仍停在原处。",
          }}
        />
        <Composition
          id="Menu"
          component={MenuScene}
          width={1920}
          height={1080}
          fps={30}
          durationInFrames={180}
          defaultProps={{
            heading: "阅读菜单，三个按键就够",
          }}
        />
        <Composition
          id="Transfer"
          component={TransferScene}
          width={1920}
          height={1080}
          fps={30}
          durationInFrames={210}
          defaultProps={{
            heading: "不用装 App，热点传书",
            caption:
              "连上 EReader-DBG，浏览器打开 192.168.7.1。网页里把 TXT / EPUB 转成 .ebk，再传到设备。",
          }}
        />
        <Composition
          id="Exploded"
          component={ExplodedScene}
          width={1920}
          height={1080}
          fps={30}
          durationInFrames={180}
          defaultProps={{
            heading: "外壳、主板、升压\n一起开源",
            caption:
              "主板带 microSD、TP4056 充电和电池检测。书在卡上，没卡也能落到内部 Flash。",
          }}
        />
        <Composition
          id="Closing"
          component={ClosingScene}
          width={1920}
          height={1080}
          fps={30}
          durationInFrames={150}
          defaultProps={{
            title: "去读一本闲书。",
            url: "github.com/lixinwang77/ereader",
          }}
        />
      </Folder>
      <Composition
        id="EreaderIntro"
        component={IntroVideo}
        width={1920}
        height={1080}
        fps={30}
        durationInFrames={1170}
      />
    </>
  );
};
