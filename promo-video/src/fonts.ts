import { loadFont as loadSerif } from "@remotion/google-fonts/NotoSerifSC";
import { loadFont as loadSans } from "@remotion/google-fonts/NotoSansSC";

export const { fontFamily: serif } = loadSerif("normal", {
  weights: ["400", "600", "700"],
  subsets: ["latin", "chinese-simplified"],
  ignoreTooManyRequestsWarning: true,
});

export const { fontFamily: sans } = loadSans("normal", {
  weights: ["400", "500", "700"],
  subsets: ["latin", "chinese-simplified"],
  ignoreTooManyRequestsWarning: true,
});
