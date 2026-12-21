import type React from "react";
import {
  AbsoluteFill,
  Easing,
  Interactive,
  interpolate,
  useCurrentFrame,
  type InteractivitySchema,
} from "remotion";
import { sans, serif } from "./fonts";
import { Paper } from "./Paper";

const pageOne = [
  "第一回　甄士隐梦幻识通灵",
  "此开卷第一回也。作者自云：因曾历过一番梦幻之后，故将真事隐去，而借“通灵”之说，撰此《石头记》一书也。",
  "列位看官：你道此书从何而来？原来女娲氏炼石补天之时，于大荒山无稽崖炼成顽石三万六千五百零一块。娲皇氏只用了三万六千五百块，单单剩了一块未用，便弃在青埂峰下。",
];

const pageTwo = [
  "第一回　甄士隐梦幻识通灵",
  "谁知此石自经锻炼之后，灵性已通，因见众石俱得补天，独自己无材不堪入选，遂自怨自叹，日夜悲号惭愧。",
  "一日正当嗟悼之际，俄见一僧一道远远而来。先是说些云山雾海神仙玄幻之事，后便说到红尘中荣华富贵。此石听了，不觉打动凡心。",
];

const Page: React.FC<{
  readonly lines: string[];
  readonly page: string;
}> = ({ lines, page }) => {
  return (
    <div
      style={{
        width: 552,
        height: 768,
        backgroundColor: "#F6F1E4",
        border: "10px solid #2C2C29",
        borderRadius: 36,
        padding: "48px 42px 36px",
        boxSizing: "border-box",
        display: "flex",
        flexDirection: "column",
      }}
    >
      <div
        style={{
          fontFamily: serif,
          fontSize: 36,
          fontWeight: 600,
          lineHeight: 1.7,
          color: "#1C1915",
          flex: 1,
        }}
      >
        {lines.map((line) => (
          <p
            key={line.slice(0, 12)}
            style={{
              margin: "0 0 22px",
              textIndent: line.startsWith("第") ? 0 : 72,
            }}
          >
            {line}
          </p>
        ))}
      </div>
      <div
        style={{
          display: "flex",
          justifyContent: "space-between",
          fontFamily: sans,
          fontSize: 20,
          color: "#8A8172",
        }}
      >
        <span>红楼梦</span>
        <span>{page}</span>
      </div>
    </div>
  );
};

type ReadingSceneProps = {
  readonly heading: string;
  readonly caption: string;
  readonly style?: React.CSSProperties;
};

const ReadingSceneInner: React.FC<ReadingSceneProps> = ({
  heading,
  caption,
  style,
}) => {
  const frame = useCurrentFrame();

  return (
    <AbsoluteFill style={style}>
      <Paper>
        <Interactive.Div
          name="Heading"
          style={{
            position: "absolute",
            left: 120,
            top: 110,
            width: 720,
            fontFamily: serif,
            fontSize: 64,
            fontWeight: 700,
            lineHeight: 1.25,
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
            width: 680,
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
          name="Page stack"
          style={{
            position: "absolute",
            right: 160,
            top: 96,
            opacity: interpolate(frame, [8, 28], [0, 1], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
            }),
            translate: interpolate(frame, [8, 32], ["40px 0px", "0px 0px"], {
              extrapolateLeft: "clamp",
              extrapolateRight: "clamp",
              easing: Easing.bezier(0.16, 1, 0.3, 1),
            }),
          }}
        >
          <div style={{ position: "relative", width: 552, height: 768 }}>
            <div
              style={{
                position: "absolute",
                inset: 0,
                opacity: interpolate(frame, [84, 92, 104], [1, 0, 0], {
                  extrapolateLeft: "clamp",
                  extrapolateRight: "clamp",
                }),
              }}
            >
              <Page lines={pageOne} page="3 / 428" />
            </div>
            <div
              style={{
                position: "absolute",
                inset: 0,
                opacity: interpolate(frame, [84, 92, 104], [0, 0, 1], {
                  extrapolateLeft: "clamp",
                  extrapolateRight: "clamp",
                }),
              }}
            >
              <Page lines={pageTwo} page="4 / 428" />
            </div>
            <div
              style={{
                position: "absolute",
                inset: 0,
                backgroundColor: "#1C1915",
                borderRadius: 36,
                opacity: interpolate(frame, [84, 90, 98], [0, 0.55, 0], {
                  extrapolateLeft: "clamp",
                  extrapolateRight: "clamp",
                }),
              }}
            />
          </div>
        </Interactive.Div>
      </Paper>
    </AbsoluteFill>
  );
};

const readingSchema = {
  heading: {
    type: "text-content",
    default: "翻页像纸，排版像书",
    description: "Heading",
  },
  caption: {
    type: "text-content",
    default:
      "中文按字断行，英文按词。开引号不留行尾，句号不落到行首。改字号之后，进度仍停在原处。",
    description: "Caption",
  },
} as const satisfies InteractivitySchema;

export const ReadingScene = Interactive.withSchema({
  Component: ReadingSceneInner,
  componentName: "<ReadingScene>",
  schema: readingSchema,
  wrapInSequence: true,
});
