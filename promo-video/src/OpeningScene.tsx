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

type OpeningSceneProps = {
  readonly title: string;
  readonly subtitle: string;
  readonly kicker: string;
  readonly style?: React.CSSProperties;
};

const OpeningSceneInner: React.FC<OpeningSceneProps> = ({
  title,
  subtitle,
  kicker,
  style,
}) => {
  const frame = useCurrentFrame();
  const { fps } = useVideoConfig();

  return (
    <AbsoluteFill style={style}>
      <Paper>
        <Interactive.Div
          name="Gold rule"
          style={{
            position: "absolute",
            left: 120,
            top: 118,
            width: interpolate(frame, [8, 1 * fps], [0, 88], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
              easing: Easing.bezier(0.16, 1, 0.3, 1),
            }),
            height: 4,
            backgroundColor: "#C9A227",
          }}
        />
        <Interactive.Div
          name="Kicker"
          style={{
            position: "absolute",
            left: 120,
            top: 148,
            fontFamily: sans,
            fontSize: 28,
            letterSpacing: 10,
            fontWeight: 500,
            color: "#8A8172",
            opacity: interpolate(frame, [6, 22], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          {kicker}
        </Interactive.Div>
        <Interactive.Div
          name="Title"
          style={{
            position: "absolute",
            left: 120,
            top: 220,
            width: 900,
            fontFamily: serif,
            fontSize: 92,
            fontWeight: 700,
            lineHeight: 1.18,
            letterSpacing: 2,
            whiteSpace: "pre-line",
            color: "#1C1915",
            opacity: interpolate(frame, [12, 36], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
            translate: interpolate(frame, [12, 36], ["0px 18px", "0px 0px"], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
              easing: Easing.bezier(0.16, 1, 0.3, 1),
            }),
          }}
        >
          {title}
        </Interactive.Div>
        <Interactive.Div
          name="Subtitle"
          style={{
            position: "absolute",
            left: 120,
            top: 490,
            width: 760,
            fontFamily: sans,
            fontSize: 36,
            fontWeight: 400,
            lineHeight: 1.55,
            color: "#5C564C",
            opacity: interpolate(frame, [28, 52], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          {subtitle}
        </Interactive.Div>
        <Interactive.Div
          name="Specs row"
          style={{
            position: "absolute",
            left: 120,
            bottom: 120,
            display: "flex",
            gap: 28,
            fontFamily: sans,
            fontSize: 26,
            color: "#5C564C",
            opacity: interpolate(frame, [44, 68], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          <span>ESP32-S3</span>
          <span style={{ color: "#C9A227" }}>·</span>
          <span>四色墨水屏</span>
          <span style={{ color: "#C9A227" }}>·</span>
          <span>开源硬件</span>
        </Interactive.Div>
        <Interactive.Div
          name="Device"
          style={{
            position: "absolute",
            right: 90,
            top: 70,
            width: 560,
            height: 840,
            opacity: interpolate(frame, [10, 40], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
            scale: interpolate(frame, [10, 50], [0.88, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
              easing: Easing.spring({ damping: 200 }),
              output: "perceptual-scale",
            }),
          }}
        >
          <CanvasImage
            src={staticFile("device-front.png")}
            premountFor={fps}
            style={{
              width: 560,
              height: 840,
              objectFit: "contain",
            }}
          />
        </Interactive.Div>
      </Paper>
    </AbsoluteFill>
  );
};

const openingSchema = {
  title: { type: "text-content", default: "墨水屏\n小说阅读器", description: "Title" },
  subtitle: {
    type: "text-content",
    default: "只读小说。四个实体按键。传书走设备自己的热点和网页。",
    description: "Subtitle",
  },
  kicker: { type: "text-content", default: "EREADER", description: "Kicker" },
} as const satisfies InteractivitySchema;

export const OpeningScene = Interactive.withSchema({
  Component: OpeningSceneInner,
  componentName: "<OpeningScene>",
  schema: openingSchema,
  wrapInSequence: true,
});
