import { linearTiming, TransitionSeries } from "@remotion/transitions";
import { fade } from "@remotion/transitions/fade";
import { useVideoConfig } from "remotion";
import { ClosingScene } from "./ClosingScene";
import { ExplodedScene } from "./ExplodedScene";
import { HardwareScene } from "./HardwareScene";
import { MenuScene } from "./MenuScene";
import { OpeningScene } from "./OpeningScene";
import { ReadingScene } from "./ReadingScene";
import { TransferScene } from "./TransferScene";

export const IntroVideo = () => {
  const { fps } = useVideoConfig();

  return (
    <TransitionSeries>
      <TransitionSeries.Sequence
        name="Opening"
        durationInFrames={150}
        premountFor={fps}
      >
        <OpeningScene
          title={"墨水屏\n小说阅读器"}
          subtitle="只读小说。四个实体按键。传书走设备自己的热点和网页。"
          kicker="EREADER"
        />
      </TransitionSeries.Sequence>
      <TransitionSeries.Transition
        presentation={fade()}
        timing={linearTiming({ durationInFrames: 15 })}
      />
      <TransitionSeries.Sequence
        name="Hardware"
        durationInFrames={180}
        premountFor={fps}
      >
        <HardwareScene heading="一块只用来读书的机器" />
      </TransitionSeries.Sequence>
      <TransitionSeries.Transition
        presentation={fade()}
        timing={linearTiming({ durationInFrames: 15 })}
      />
      <TransitionSeries.Sequence
        name="Reading"
        durationInFrames={210}
        premountFor={fps}
      >
        <ReadingScene
          heading="翻页像纸，排版像书"
          caption="中文按字断行，英文按词。开引号不留行尾，句号不落到行首。改字号之后，进度仍停在原处。"
        />
      </TransitionSeries.Sequence>
      <TransitionSeries.Transition
        presentation={fade()}
        timing={linearTiming({ durationInFrames: 15 })}
      />
      <TransitionSeries.Sequence
        name="Menu"
        durationInFrames={180}
        premountFor={fps}
      >
        <MenuScene heading="阅读菜单，三个按键就够" />
      </TransitionSeries.Sequence>
      <TransitionSeries.Transition
        presentation={fade()}
        timing={linearTiming({ durationInFrames: 15 })}
      />
      <TransitionSeries.Sequence
        name="Transfer"
        durationInFrames={210}
        premountFor={fps}
      >
        <TransferScene
          heading="不用装 App，热点传书"
          caption="连上 EReader-DBG，浏览器打开 192.168.7.1。网页里把 TXT / EPUB 转成 .ebk，再传到设备。"
        />
      </TransitionSeries.Sequence>
      <TransitionSeries.Transition
        presentation={fade()}
        timing={linearTiming({ durationInFrames: 15 })}
      />
      <TransitionSeries.Sequence
        name="Exploded"
        durationInFrames={180}
        premountFor={fps}
      >
        <ExplodedScene
          heading={"外壳、主板、升压\n一起开源"}
          caption="主板带 microSD、TP4056 充电和电池检测。书在卡上，没卡也能落到内部 Flash。"
        />
      </TransitionSeries.Sequence>
      <TransitionSeries.Transition
        presentation={fade()}
        timing={linearTiming({ durationInFrames: 15 })}
      />
      <TransitionSeries.Sequence
        name="Closing"
        durationInFrames={150}
        premountFor={fps}
      >
        <ClosingScene
          title="去读一本闲书。"
          url="github.com/lixinwang77/ereader"
        />
      </TransitionSeries.Sequence>
    </TransitionSeries>
  );
};
