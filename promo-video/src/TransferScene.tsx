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

type TransferSceneProps = {
  readonly heading: string;
  readonly caption: string;
  readonly style?: React.CSSProperties;
};

const TransferSceneInner: React.FC<TransferSceneProps> = ({
  heading,
  caption,
  style,
}) => {
  const frame = useCurrentFrame();
  const { fps } = useVideoConfig();

  return (
    <AbsoluteFill style={style}>
      <Paper>
        <Interactive.Div
          name="Heading"
          style={{
            position: "absolute",
            left: 120,
            top: 100,
            width: 820,
            fontFamily: serif,
            fontSize: 72,
            fontWeight: 700,
            lineHeight: 1.2,
            color: "#1C1915",
            opacity: interpolate(frame, [0, 16], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          {heading}
        </Interactive.Div>
        <Interactive.Div
          name="Caption"
          style={{
            position: "absolute",
            left: 120,
            top: 300,
            width: 700,
            fontFamily: sans,
            fontSize: 32,
            lineHeight: 1.7,
            color: "#5C564C",
            opacity: interpolate(frame, [14, 32], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          {caption}
        </Interactive.Div>
        <Interactive.Div
          name="Badges"
          style={{
            position: "absolute",
            left: 120,
            top: 560,
            display: "flex",
            gap: 16,
            opacity: interpolate(frame, [28, 46], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          {["TXT", "EPUB", "断点续传", "换锁屏"].map((label) => (
            <div
              key={label}
              style={{
                fontFamily: sans,
                fontSize: 24,
                fontWeight: 500,
                padding: "12px 22px",
                border: "1.5px solid #1C1915",
                borderRadius: 999,
                color: "#1C1915",
              }}
            >
              {label}
            </div>
          ))}
        </Interactive.Div>
        <Interactive.Div
          name="Transfer screenshot"
          style={{
            position: "absolute",
            right: 80,
            top: 120,
            width: 860,
            height: 840,
            opacity: interpolate(frame, [10, 32], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
            translate: interpolate(frame, [10, 36], ["36px 0px", "0px 0px"], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
              easing: Easing.bezier(0.16, 1, 0.3, 1),
            }),
          }}
        >
          <CanvasImage
            src={staticFile("transfer-screen.png")}
            premountFor={fps}
            style={{
              width: 860,
              height: 840,
              objectFit: "contain",
            }}
          />
        </Interactive.Div>
      </Paper>
    </AbsoluteFill>
  );
};

const transferSchema = {
  heading: {
    type: "text-content",
    default: "不用装 App，热点传书",
    description: "Heading",
  },
  caption: {
    type: "text-content",
    default:
      "连上 EReader-DBG，浏览器打开 192.168.7.1。网页里把 TXT / EPUB 转成 .ebk，再传到设备。",
    description: "Caption",
  },
} as const satisfies InteractivitySchema;

export const TransferScene = Interactive.withSchema({
  Component: TransferSceneInner,
  componentName: "<TransferScene>",
  schema: transferSchema,
  wrapInSequence: true,
});
