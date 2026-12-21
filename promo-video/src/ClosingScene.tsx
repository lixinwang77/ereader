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

type ClosingSceneProps = {
  readonly title: string;
  readonly url: string;
  readonly style?: React.CSSProperties;
};

const ClosingSceneInner: React.FC<ClosingSceneProps> = ({
  title,
  url,
  style,
}) => {
  const frame = useCurrentFrame();
  const { fps } = useVideoConfig();

  return (
    <AbsoluteFill style={style}>
      <Paper>
        <Interactive.Div
          name="Device"
          style={{
            position: "absolute",
            left: 140,
            top: 80,
            width: 520,
            height: 780,
            opacity: interpolate(frame, [0, 22], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
            scale: interpolate(frame, [0, 30], [0.92, 1], {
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
              width: 520,
              height: 780,
              objectFit: "contain",
            }}
          />
        </Interactive.Div>
        <Interactive.Div
          name="Title"
          style={{
            position: "absolute",
            left: 780,
            top: 280,
            width: 980,
            fontFamily: serif,
            fontSize: 80,
            fontWeight: 700,
            lineHeight: 1.2,
            color: "#1C1915",
            opacity: interpolate(frame, [12, 32], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          {title}
        </Interactive.Div>
        <Interactive.Div
          name="URL"
          style={{
            position: "absolute",
            left: 780,
            top: 520,
            fontFamily: sans,
            fontSize: 36,
            color: "#5C564C",
            opacity: interpolate(frame, [24, 44], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          {url}
        </Interactive.Div>
        <Interactive.Div
          name="Gold rule"
          style={{
            position: "absolute",
            left: 780,
            top: 610,
            height: 4,
            backgroundColor: "#C9A227",
            width: interpolate(frame, [32, 48], [0, 220], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
              easing: Easing.bezier(0.16, 1, 0.3, 1),
            }),
          }}
        />
        <Interactive.Div
          name="Tagline"
          style={{
            position: "absolute",
            left: 780,
            top: 640,
            fontFamily: sans,
            fontSize: 28,
            color: "#8A8172",
            opacity: interpolate(frame, [36, 56], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          只读小说。开源。
        </Interactive.Div>
      </Paper>
    </AbsoluteFill>
  );
};

const closingSchema = {
  title: {
    type: "text-content",
    default: "去读一本闲书。",
    description: "Title",
  },
  url: {
    type: "text-content",
    default: "github.com/lixinwang77/ereader",
    description: "URL",
  },
} as const satisfies InteractivitySchema;

export const ClosingScene = Interactive.withSchema({
  Component: ClosingSceneInner,
  componentName: "<ClosingScene>",
  schema: closingSchema,
  wrapInSequence: true,
});
