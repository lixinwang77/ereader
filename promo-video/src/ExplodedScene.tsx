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

type ExplodedSceneProps = {
  readonly heading: string;
  readonly caption: string;
  readonly style?: React.CSSProperties;
};

const ExplodedSceneInner: React.FC<ExplodedSceneProps> = ({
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
          name="Exploded"
          style={{
            position: "absolute",
            left: 40,
            top: 80,
            width: 920,
            height: 860,
            opacity: interpolate(frame, [0, 22], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
            scale: interpolate(frame, [0, 28], [0.94, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
              easing: Easing.spring({ damping: 200 }),
              output: "perceptual-scale",
            }),
          }}
        >
          <CanvasImage
            src={staticFile("device-exploded.png")}
            premountFor={fps}
            style={{
              width: 920,
              height: 860,
              objectFit: "contain",
            }}
          />
        </Interactive.Div>
        <Interactive.Div
          name="Copy"
          style={{
            position: "absolute",
            right: 100,
            top: 160,
            width: 680,
            opacity: interpolate(frame, [16, 36], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
            translate: interpolate(frame, [16, 36], ["20px 0px", "0px 0px"], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
              easing: Easing.bezier(0.16, 1, 0.3, 1),
            }),
          }}
        >
          <div
            style={{
              fontFamily: serif,
              fontSize: 60,
              fontWeight: 700,
              lineHeight: 1.28,
              color: "#1C1915",
              whiteSpace: "pre-line",
            }}
          >
            {heading}
          </div>
          <div
            style={{
              marginTop: 28,
              fontFamily: sans,
              fontSize: 30,
              lineHeight: 1.7,
              color: "#5C564C",
            }}
          >
            {caption}
          </div>
        </Interactive.Div>
        <Interactive.Div
          name="PCB"
          style={{
            position: "absolute",
            right: 100,
            bottom: 90,
            width: 520,
            height: 300,
            opacity: interpolate(frame, [34, 54], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
          }}
        >
          <CanvasImage
            src={staticFile("pcb-top.png")}
            premountFor={fps}
            style={{
              width: 520,
              height: 300,
              objectFit: "contain",
              borderRadius: 12,
            }}
          />
        </Interactive.Div>
      </Paper>
    </AbsoluteFill>
  );
};

const explodedSchema = {
  heading: {
    type: "text-content",
    default: "外壳、主板、升压\n一起开源",
    description: "Heading",
  },
  caption: {
    type: "text-content",
    default:
      "主板带 microSD、TP4056 充电和电池检测。书在卡上，没卡也能落到内部 Flash。",
    description: "Caption",
  },
} as const satisfies InteractivitySchema;

export const ExplodedScene = Interactive.withSchema({
  Component: ExplodedSceneInner,
  componentName: "<ExplodedScene>",
  schema: explodedSchema,
  wrapInSequence: true,
});
