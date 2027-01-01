const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const ts = require("typescript");
const i18n = require("./i18n_stub.cjs");

function createSettingsHarness(updateResult = { updated: ["Game"], unchanged: [], skipped: [], failures: [] }, sourceChanged = false, api_changes = {}) {
  const states = [];
  let stateIndex = 0;
  let initialEffect;
  let effectsRegistered = false;
  const calls = [];
  const errors = [];
  const modals = [];
  const sizes = [];
  let catalogUpdateCalls = 0;
  const settings = {
    catalog_repository_url: "https://github.com/example/repo",
    catalog_ref: "main",
    catalog_path: "catalog.json",
    local_archive_dir: "",
    offline_mode: false,
    ini_resolution_width: 1280,
    ini_resolution_height: 800,
    force_ini_resolution: false,
  };
  const defaults = { ...settings };
  const getSettings = async () => ({
    settings: { ...settings },
    defaults,
    automatic_resolution: [1920, 1200],
    catalog: { origin: "bundled", mod_count: 1, resolution_mod_count: 153, fetched_at: null, warning: null },
    local_archives: { count: 0, warnings: [] },
    paths: { data_dir: "", log_file: "" },
  });
  const api = {
    getPluginSettings: getSettings,
    setLanguagePreference: async (code) => code,
    savePluginSettings: async (...args) => {
      calls.push(args);
      Object.assign(settings, {
        catalog_repository_url: args[0],
        catalog_ref: args[1],
        catalog_path: args[2],
        local_archive_dir: args[3],
      });
      return { source_changed: sourceChanged };
    },
    updateDependencies: async () => {
      catalogUpdateCalls += 1;
      return { catalog_changed: true, mod_count: 1, local_archive_count: 0, warnings: [] };
    },
    PLUGIN_VERSION: "test",
    setIniResolution: async (force, width, height) => {
      sizes.push([force, width, height]);
      if (!/^[0-9]+$/.test(width) || !/^[0-9]+$/.test(height)) throw new Error("INI resolution dimensions must be whole numbers");
      Object.assign(settings, { force_ini_resolution: force, ini_resolution_width: Number(width), ini_resolution_height: Number(height) });
      return updateResult;
    },
    ...api_changes,
  };
  const hooks = {
    useState(initial) {
      const index = stateIndex++;
      if (!(index in states)) states[index] = initial;
      return [states[index], (next) => {
        states[index] = typeof next === "function" ? next(states[index]) : next;
      }];
    },
    useRef(initial) {
      const index = stateIndex++;
      if (!(index in states)) states[index] = { current: initial };
      return states[index];
    },
    useEffect(effect) {
      if (!effectsRegistered) initialEffect = effect;
    },
  };
  const element = (type, props) => ({ type, props: props || {} });
  const dependencies = {
    react: hooks,
    "react/jsx-runtime": { jsx: element, jsxs: element, Fragment: "Fragment" },
    "@decky/ui": {
      ...Object.fromEntries(
        ["ConfirmModal", "DropdownItem", "PanelSection", "PanelSectionRow", "ToggleField"]
          .map((name) => [name, name]),
      ),
      showModal: (modal) => modals.push(modal),
    },
    "@decky/api": {},
    "../../services/callables": api,
    "../../services/modals": { showErrorModal: (...args) => errors.push(args) },
    "../../services/formatters": {
      formatCatalogUpdate: () => "Catalog updated.",
      errorText: (error) => (error instanceof Error ? error.message : String(error)),
    },
    "./PluginUpdateSection": { PluginUpdateSection: "PluginUpdateSection" },
    "./GuidePage": { GuidePage: "GuidePage" },
    "./EditableValue": { EditableValue: "EditableValue" },
    "./ScrollText": { ScrollText: "ScrollText" },
    "./LogText": { LogText: "LogText" },
    "./ui": new Proxy({}, { get: (_, name) => name }),
    "./GameFoldersSection": { GameFoldersSection: "GameFoldersSection" },
    "./ExcludedGamesSection": { ExcludedGamesSection: "ExcludedGamesSection" },
    "../../services/platform": { DESKTOP_ACTIONS: null },
    "../../services/remembered": { useRemembered: (_key, initial) => hooks.useState(initial) },
    "../../services/manualRefresh": { useManualRefresh: () => true, setManualRefreshShown: () => {} },
    "../../i18n": i18n,
  };
  const source = fs.readFileSync(path.join(__dirname, "../src/components/views/SettingsTab.tsx"), "utf8");
  const compiled = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.CommonJS, jsx: ts.JsxEmit.ReactJSX },
  }).outputText;
  const module = { exports: {} };
  new Function("require", "module", "exports", compiled)(
    (name) => {
      if (!(name in dependencies)) throw new Error(`Unexpected dependency: ${name}`);
      return dependencies[name];
    },
    module,
    module.exports,
  );
  const render = () => {
    stateIndex = 0;
    return module.exports.SettingsTab({ onDataChanged() {} });
  };
  const find = (root, predicate) => {
    if (Array.isArray(root)) {
      for (const child of root) {
        const found = find(child, predicate);
        if (found) return found;
      }
      return undefined;
    }
    if (!root || typeof root !== "object") return undefined;
    if (predicate(root)) return root;
    return find(root.props?.children, predicate);
  };
  const section = (tree, title) => find(tree, (item) => item.type === "Section" && item.props.title === title);
  const field = (tree, title, label) => find(section(tree, title), (item) =>
    item.type === "EditableValue" && item.props.label === label,
  );
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  // Commits a value the way the edit dialog's OK does, then waits for the save.
  const commit = async (title, label, value) => {
    field(render(), title, label).props.onCommit(value);
    await tick();
  };
  const text = (node) => {
    if (typeof node === "string") return node;
    if (Array.isArray(node)) return node.map(text).join("");
    return node && typeof node === "object" ? text(node.props?.children) : "";
  };
  const button = (tree, title, label) => find(section(tree, title), (item) =>
    item.type === "Button" && text(item.props.children).replace(/ \*$/, "") === label,
  );
  const moreToggle = () => find(render(), (item) =>
    item.type === "Button" && /more settings/i.test(text(item.props.children)),
  );
  return {
    calls, sizes, errors, settings, render, field, commit, button, modals, find, text, moreToggle,
    showMore() {
      moreToggle().props.onClick();
    },
    get catalogUpdateCalls() { return catalogUpdateCalls; },
    async initialize() {
      render();
      effectsRegistered = true;
      initialEffect();
      await new Promise((resolve) => setImmediate(resolve));
    },
  };
}

const RES = "Mod resolution";
const WIDTH = "Width (pixels)";
const HEIGHT = "Height (pixels)";
const shown = (h) => [WIDTH, HEIGHT].map((label) => h.field(h.render(), RES, label).props.value);
const APPLY = "Update current";
const apply = async (h) => {
  h.button(h.render(), RES, APPLY).props.onClick();
  await new Promise((resolve) => setImmediate(resolve));
};
const force = async (h, on) => {
  h.find(h.render(), (item) => item.type === "ToggleField" && h.text(item.props.label) === "Follow screen size").props.onChange(!on);
  await new Promise((resolve) => setImmediate(resolve));
};

test("without a forced size the boxes show this screen and cannot be edited", async () => {
  const h = createSettingsHarness();
  assert.deepEqual(shown(h), ["", ""]);
  await h.initialize();
  assert.deepEqual(shown(h), ["1920", "1200"]);
  assert.equal(h.find(h.render(), (item) => item.type === "ToggleField" && h.text(item.props.label) === "Follow screen size").props.checked, true);
  assert.equal(h.find(h.render(), (item) => item.props?.title === RES).props.help, "153 mods support this.");
  for (const label of [WIDTH, HEIGHT]) assert.equal(h.field(h.render(), RES, label).props.disabled, true);
});

test("the switch and the boxes change no mod until Apply", async () => {
  const h = createSettingsHarness();
  await h.initialize();
  assert.equal(h.button(h.render(), RES, APPLY).props.kind, undefined);
  await force(h, true);
  assert.deepEqual(shown(h), ["1920", "1200"], "starts from this screen's size");
  await h.commit(RES, WIDTH, "1156");
  await h.commit(RES, HEIGHT, "720");
  assert.deepEqual(h.sizes, []);
  assert.equal(h.button(h.render(), RES, APPLY).props.kind, "main");
  await apply(h);
  assert.deepEqual(h.sizes, [[true, "1156", "720"]]);
  assert.equal(h.button(h.render(), RES, APPLY).props.kind, undefined);
  await force(h, false);
  assert.deepEqual(shown(h), ["1920", "1200"]);
  await force(h, true);
  assert.deepEqual(shown(h), ["1156", "720"], "the user's own size comes back");
  assert.equal(h.button(h.render(), RES, APPLY).props.kind, undefined, "back to what the mods have");
  await force(h, false);
  await apply(h);
  assert.deepEqual(h.sizes.slice(1), [[false, "1156", "720"]]);
  assert.deepEqual([h.errors, h.modals], [[], []], "nothing to say when every mod was updated");
});

const statuses = (h) => {
  const found = [];
  h.find(h.render(), (item) => { if (item.type === "Status") found.push(h.text(item)); });
  return found.filter(Boolean);
};

test("settings that cannot be read say so without opening More settings", async () => {
  const h = createSettingsHarness(undefined, false, { getPluginSettings: async () => { throw new Error("disk full"); } });
  await h.initialize();
  assert.deepEqual(statuses(h), ["Could not load settings: disk full"]);
});

test("what offline mode did stands below its switch", async () => {
  const h = createSettingsHarness(undefined, false, { setOfflineMode: async () => ({ offline_mode: false, warning: "Could not refresh the online catalog" }) });
  await h.initialize();
  await h.find(h.render(), (item) => item.type === "ToggleField").props.onChange(false);
  assert.deepEqual(statuses(h), ["Offline mode is off. Could not refresh the online catalog"]);
});

test("a rejected size shows the error and stays in the box to correct", async () => {
  const h = createSettingsHarness();
  await h.initialize();
  await force(h, true);
  await h.commit(RES, WIDTH, "");
  await apply(h);
  assert.equal(h.errors.length, 1);
  assert.equal(h.settings.ini_resolution_width, 1280);
  const tree = h.render();
  assert.equal(h.field(tree, RES, WIDTH).props.value, "");
  assert.ok(h.find(tree, (item) => item.type === "Status" && h.text(item) === "Could not save the resolution."));
});

test("other settings leave the resolution alone", async () => {
  const h = createSettingsHarness();
  await h.initialize();
  h.showMore();
  await h.commit("Local mod archives", "Folder containing *.zip mods", "/mods");
  assert.deepEqual(h.calls[0].slice(3), ["/mods"]);
  assert.deepEqual(h.sizes, []);
});

test("changing the catalog source still refreshes it automatically", async () => {
  const h = createSettingsHarness(undefined, true);
  await h.initialize();
  h.showMore();
  await h.commit("Mod source (GitHub)", "Branch, tag, or commit", "new-branch");
  assert.equal(h.calls[0][1], "new-branch");
  assert.equal(h.catalogUpdateCalls, 1);
  assert.deepEqual(h.errors, []);
});

test("resetting defaults stops forcing a resolution", async () => {
  const h = createSettingsHarness();
  await h.initialize();
  await force(h, true);
  await apply(h);
  h.showMore();
  await h.button(h.render(), "Settings", "Reset to defaults").props.onClick();
  assert.deepEqual(h.sizes[1], [false, "1280", "800"]);
  assert.equal(h.field(h.render(), RES, WIDTH).props.disabled, true);
});

test("update results show counts and only the mods that need attention", async () => {
  const h = createSettingsHarness({
    updated: ["Game A", "Game B", "Game C"],
    unchanged: ["Game D"],
    skipped: ["Game E: select the correct mod first."],
    failures: ["Game F: permission denied"],
  });
  await h.initialize();
  await force(h, true);
  await apply(h);
  assert.equal(
    h.modals[0].props.strDescription,
    "Updated 3 mods. 1 mod already up to date.\nFailed: Game F: permission denied\nSkipped: Game E: select the correct mod first.",
  );
  assert.ok(h.find(h.render(), (item) => h.text(item) === "Updated 3 mods. 1 mod already up to date. 2 need attention."));
});

test("source, archive folder and reset stay hidden until More settings is opened", async () => {
  const h = createSettingsHarness();
  await h.initialize();
  const sections = (tree) => ["Mod source (GitHub)", "Local mod archives", "Settings"]
    .map((title) => !!h.find(tree, (item) => item.type === "Section" && item.props.title === title));
  assert.deepEqual(sections(h.render()), [false, false, false]);
  assert.equal(h.text(h.moreToggle().props.children), "More settings");
  h.showMore();
  assert.deepEqual(sections(h.render()), [true, true, true]);
  assert.equal(h.text(h.moreToggle().props.children), "Hide more settings");
  assert.ok(h.find(h.render(), (item) => item.type === "Section" && item.props.title === "Troubleshooting"), "the log is for advanced users");
  assert.ok(h.find(h.render(), (item) => item.type === "ToggleField" && h.text(item.props.label) === "Show manual scan and update buttons"));
});
