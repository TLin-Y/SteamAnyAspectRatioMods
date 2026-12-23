const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const ts = require("typescript");
const i18n = require("./i18n_stub.cjs");

function renderSection(games, include) {
  const calls = [];
  const errors = [];
  let changed = 0;
  const element = (type, props) => ({ type, props: props || {} });
  const dependencies = {
    "../../i18n": i18n,
    "react/jsx-runtime": { jsx: element, jsxs: element, Fragment: "Fragment" },
    "@decky/ui": { DialogButton: "DialogButton", PanelSection: "PanelSection", PanelSectionRow: "PanelSectionRow" },
    "../../services/callables": {
      includeGame: async (key) => { calls.push(key); return include ? include(key) : {}; },
    },
  };
  const source = fs.readFileSync(path.join(__dirname, "../src/components/views/ExcludedGamesSection.tsx"), "utf8");
  const compiled = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.CommonJS, jsx: ts.JsxEmit.ReactJSX },
  }).outputText;
  const module = { exports: {} };
  new Function("require", "module", "exports", compiled)((name) => dependencies[name], module, module.exports);
  const tree = module.exports.ExcludedGamesSection({
    games, disabled: false,
    onChanged: async () => { changed += 1; },
    onError: (title, error) => errors.push([title, error.message]),
  });
  const find = (node, predicate) => {
    if (Array.isArray(node)) return node.flatMap((child) => find(child, predicate));
    if (!node || typeof node !== "object") return [];
    return [...(predicate(node) ? [node] : []), ...find(node.props?.children, predicate)];
  };
  return {
    tree, calls, errors,
    get changed() { return changed; },
    shows: () => find(tree, (node) => node.type === "DialogButton" && node.props.children === "Include"),
  };
}

const tick = () => new Promise((resolve) => setImmediate(resolve));

test("no excluded games, no section", () => {
  assert.equal(renderSection([]).tree, null);
});

test("each excluded game is listed by name and can be included again", async () => {
  const section = renderSection([["steam:1", "Hades"], ["folder:/games/One", "/games/One"]]);
  assert.ok(JSON.stringify(section.tree).includes("Hades"));
  assert.equal(section.shows().length, 2);
  section.shows()[1].props.onClick();
  await tick();
  assert.deepEqual(section.calls, ["folder:/games/One"]);
  assert.equal(section.changed, 1);
});

test("a failed change is reported and nothing reloads", async () => {
  const section = renderSection([["steam:1", "Hades"]], async () => { throw new Error("settings are read-only"); });
  section.shows()[0].props.onClick();
  await tick();
  assert.deepEqual(section.errors, [["Could not change the excluded games", "settings are read-only"]]);
  assert.equal(section.changed, 0);
});
