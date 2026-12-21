import type React from "react";
import {
  AbsoluteFill,
  CanvasImage,
  Easing,
  Interactive,
  interpolate,
  staticFile,
  useCurrentFrame,
  useVideoConfig,
  type InteractivitySchema,
} from "remotion";
import { sans, serif } from "./fonts";
import { Paper } from "./Paper";

const Callout: React.FC<{
  readonly name: string;
  readonly title: string;
  readonly body: string;
  readonly delay: number;
}> = ({ name, title, body, delay }) => {
  const frame = useCurrentFrame();

  return (
    <Interactive.Div
      name={name}
      style={{
        marginBottom: 36,
        opacity: interpolate(frame, [delay, delay + 16], [0, 1], {
          extrapolateLeft: "clamp",
          extrapolateRight: "clamp",
        }),
        translate: interpolate(
          frame,
          [delay, delay + 18],
          ["24px 0px", "0px 0px"],
          {
            extrapolateLeft: "clamp",
            extrapolateRight: "clamp",
            easing: Easing.bezier(0.16, 1, 0.3, 1),
          },
        ),
      }}
    >
      <div
        style={{
          fontFamily: serif,
          fontSize: 40,
          fontWeight: 600,
          color: "#1C1915",
        }}
      >
        {title}
      </div>
      <div
        style={{
          marginTop: 8,
          fontFamily: sans,
          fontSize: 26,
          color: "#6A6358",
          lineHeight: 1.5,
        }}
      >
        {body}
      </div>
    </Interactive.Div>
  );
};

type MenuSceneProps = {
  readonly heading: string;
  readonly style?: React.CSSProperties;
};

const MenuSceneInner: React.FC<MenuSceneProps> = ({ heading, style }) => {
  const frame = useCurrentFrame();
  const { fps } = useVideoConfig();

  return (
    <AbsoluteFill style={style}>
      <Paper>
        <Interactive.Div
          name="Screenshot"
          style={{
            position: "absolute",
            left: 140,
            top: 90,
            width: 552,
            height: 768,
            opacity: interpolate(frame, [0, 18], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
            scale: interpolate(frame, [0, 24], [0.96, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
              easing: Easing.spring({ damping: 200 }),
              output: "perceptual-scale",
            }),
          }}
        >
          <CanvasImage
            src={staticFile("read-menu.png")}
            premountFor={fps}
            style={{
              width: 552,
              height: 768,
              objectFit: "contain",
              border: "10px solid #2C2C29",
              borderRadius: 36,
            }}
          />
        </Interactive.Div>
        <Interactive.Div
          name="Heading"
          style={{
            position: "absolute",
            left: 820,
            top: 140,
            width: 920,
            fontFamily: serif,
            fontSize: 64,
            fontWeight: 700,
            lineHeight: 1.25,
            color: "#1C1915",
            opacity: interpolate(frame, [8, 24], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          {heading}
        </Interactive.Div>
        <Interactive.Div
          name="Callouts"
          style={{
            position: "absolute",
            left: 820,
            top: 360,
            width: 880,
          }}
        >
          <Callout
            name="TOC"
            title="目录 · 书签"
            body="打开目录就停在正在读的章。每本最多 16 个书签。"
            delay={18}
          />
          <Callout
            name="Type"
            title="字号 · 行距 · 清屏"
            body="32 / 36 / 40 px。定期黑白清屏，去掉翻页留下的灰影。"
            delay={32}
          />
          <Callout
            name="Sleep"
            title="电源键睡眠"
            body="一分钟无操作息屏深睡，醒来还在原来那一页。"
            delay={46}
          />
        </Interactive.Div>
      </Paper>
    </AbsoluteFill>
  );
};

const menuSchema = {
  heading: {
    type: "text-content",
    default: "阅读菜单，三个按键就够",
    description: "Heading",
  },
} as const satisfies InteractivitySchema;

export const MenuScene = Interactive.withSchema({
  Component: MenuSceneInner,
  componentName: "<MenuScene>",
  schema: menuSchema,
  wrapInSequence: true,
});
