import type React from "react";
import { AbsoluteFill } from "remotion";
import { sans } from "./fonts";

export const Paper: React.FC<{
  readonly children?: React.ReactNode;
  readonly backgroundColor?: string;
}> = ({ children, backgroundColor }) => {
  return (
    <AbsoluteFill
      style={{
        backgroundColor: backgroundColor ?? "#F1EDE2",
        fontFamily: sans,
        color: "#1C1915",
      }}
    >
      <AbsoluteFill
        style={{
          opacity: 0.18,
          backgroundImage:
            "radial-gradient(circle at 18% 12%, #d9d0bf 0.8px, transparent 1.2px), radial-gradient(circle at 72% 64%, #cfc6b4 0.6px, transparent 1px)",
          backgroundSize: "7px 7px, 11px 11px",
          pointerEvents: "none",
        }}
      />
      {children}
    </AbsoluteFill>
  );
};
