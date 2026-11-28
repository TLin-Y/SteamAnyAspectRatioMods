// Stand-in for src/i18n in the UI harnesses: English text with {placeholders} filled in.
module.exports = {
  t: (text, values) => (values ? text.replace(/\{(\w+)\}/g, (match, key) => (key in values ? String(values[key]) : match)) : text),
  LANGUAGES: [{ code: "en", name: "English" }],
  setLanguage() {},
};
