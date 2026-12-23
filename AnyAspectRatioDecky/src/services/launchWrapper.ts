import { doubleQuoted } from "./doubleQuoted";

export const WRAPPER_FALLBACK = `[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"`;

export const launchWrapperTokens = (path: string) => [
  { raw: "/bin/bash", value: "/bin/bash" },
  { raw: "-c", value: "-c" },
  { raw: `'${WRAPPER_FALLBACK}'`, value: WRAPPER_FALLBACK },
  { raw: doubleQuoted(path), value: path },
];

export const launchWrapper = (path: string) => launchWrapperTokens(path).map(({ raw }) => raw).join(" ");
