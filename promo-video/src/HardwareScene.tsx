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

type Spec = {
  readonly index: string;
  readonly label: string;
  readonly detail: string;
};

const SpecRow: React.FC<{
  readonly spec: Spec;
  readonly delay: number;
}> = ({ spec, delay }) => {
  const frame = useCurrentFrame();

  return (
    <Interactive.Div
      name={spec.label}
      style={{
        display: "flex",
        alignItems: "baseline",
        gap: 28,
        paddingTop: 28,
        paddingBottom: 28,
        borderBottom: "1px solid #D6CFC0",
        opacity: interpolate(frame, [delay, delay + 16], [0, 1], {
          extrapolateLeft: "clamp",
          extrapolateRight: "clamp",
        }),
        translate: interpolate(
          frame,
          [delay, delay + 18],
          ["0px 16px", "0px 0px"],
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
          width: 52,
          fontFamily: sans,
          fontSize: 22,
          letterSpacing: 2,
          color: "#C9A227",
          fontWeight: 500,
        }}
      >
        {spec.index}
      </div>
      <div>
        <div
          style={{
            fontFamily: serif,
            fontSize: 44,
            fontWeight: 600,
            color: "#1C1915",
            lineHeight: 1.2,
          }}
        >
          {spec.label}
        </div>
        <div
          style={{
            marginTop: 8,
            fontFamily: sans,
            fontSize: 26,
            color: "#6A6358",
          }}
        >
          {spec.detail}
        </div>
      </div>
    </Interactive.Div>
  );
};

type HardwareSceneProps = {
  readonly heading: string;
  readonly style?: React.CSSProperties;
};

const HardwareSceneInner: React.FC<HardwareSceneProps> = ({
  heading,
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
            top: 96,
            width: 900,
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
          name="Specs"
          style={{
            position: "absolute",
            left: 120,
            top: 250,
            width: 780,
          }}
        >
          <SpecRow
            spec={{
              index: "01",
              label: "ESP32-S3",
              detail: "16 MB Flash · 8 MB PSRAM · 自制主板 v0.2",
            }}
            delay={10}
          />
          <SpecRow
            spec={{
              index: "02",
              label: "四色墨水屏",
              detail: "SE0398NZ07 · 768×552 BWRY · 竖屏 552×768",
            }}
            delay={22}
          />
          <SpecRow
            spec={{
              index: "03",
              label: "四个实体按键",
              detail: "左 / Home / 右 · 侧边电源键深度睡眠",
            }}
            delay={34}
          />
        </Interactive.Div>
        <Interactive.Div
          name="Keys"
          style={{
            position: "absolute",
            right: 70,
            top: 430,
            width: 800,
            height: 300,
            opacity: interpolate(frame, [18, 42], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
            scale: interpolate(frame, [18, 50], [0.92, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
              easing: Easing.spring({ damping: 200 }),
              output: "perceptual-scale",
            }),
          }}
        >
          <CanvasImage
            src={staticFile("keys.png")}
            premountFor={fps}
            style={{
              width: 800,
              height: 300,
              objectFit: "contain",
            }}
          />
        </Interactive.Div>
      </Paper>
    </AbsoluteFill>
  );
};

const hardwareSchema = {
  heading: {
    type: "text-content",
    default: "一块只用来读书的机器",
    description: "Heading",
  },
} as const satisfies InteractivitySchema;

export const HardwareScene = Interactive.withSchema({
  Component: HardwareSceneInner,
  componentName: "<HardwareScene>",
  schema: hardwareSchema,
  wrapInSequence: true,
});
