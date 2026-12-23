export const doubleQuoted = (value: string) => `"${value.replace(/(["\\$`])/g, "\\$1")}"`;
