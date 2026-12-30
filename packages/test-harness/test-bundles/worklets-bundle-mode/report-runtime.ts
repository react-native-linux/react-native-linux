import { getRuntimeKind } from "react-native-worklets";

let calls = 0;

export const reportRuntime = (): string => {
  calls += 1;
  return `${String(getRuntimeKind())} call ${String(calls)}`;
};
