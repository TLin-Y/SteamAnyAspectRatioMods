// Renders the whole panel and checks the rules Steam's gamepad navigation needs.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const ts = require("typescript");
const i18n = require("./i18n_stub.cjs");

const SRC = path.join(__dirname, "..", "src");
const CONTROLS = ["DialogButton", "ButtonItem", "ToggleField", "DropdownItem", "TextField"];

const game = (id, extra = {}) => ({
  mod_id: id, mod_name: id, app_name: id, steam_app_id: "1", game_path: `/games/${id}`, manual: false,
  source_kind: "archive", wine_dll_overrides: [], mod_files: ["Fix.asi"], file_status: "complete",
  files_present: ["Fix.asi"], files_missing: [], log_files: ["Fix.log"], ...extra,
});
const settings = {
  catalog_repository_url: "https://github.com/example/repo", catalog_ref: "main", catalog_path: "catalog.json",
  local_archive_dir: "", offline_mode: false, ini_resolution_width: 1280, ini_resolution_height: 800, force_ini_resolution: false, language: "",
};
const responses = {
  get_cached_scan: {
    scanned_at: "2026-12-22T00:00:00Z",
    report: {
      steam_scan: { apps_scanned: 2, libraries_scanned: 1 }, catalogued_mods: 2, warnings: [],
      supported_games: [game("Applied", { ini_file: "Fix.ini" }), game("Manual", { manual: true })],
    },
  },
  get_credits: {
    mod_count: 2, offline_mode: false, pack: { file_count: 0, size_bytes: 0 },
    authors: [{
      name: "Author", mod_count: 2, applied_count: 1, url: "https://github.com/author",
      mods: [
        { id: "metal-gear-solid-4", name: "METAL GEAR SOLID 4: Guns of the Patriots - Custom Aspect Ratio", version: "1.0.0", applied: true },
        { id: "sekiro", name: "Sekiro: Shadows Die Twice - GOTY Edition - SekiroFix", applied: false },
        { id: "nioh-2", name: "Nioh 2 - Nioh2Fix", applied: false },
      ],
      support: ["Mods", "Ko-fi", "Patreon", "PayPal"].map((label) => ({ label, url: `https://example.com/${label}` })),
    }, {
      name: "Idle", mod_count: 0, url: "", support: [], mods: [],
    }],
  },
  get_settings: {
    settings, defaults: settings, automatic_resolution: [1280, 800], catalog: { origin: "bundled", mod_count: 2, resolution_mod_count: 1, fetched_at: null, warning: null },
    local_archives: { count: 0, warnings: [] }, paths: { data_dir: "", log_file: "" },
  },
  get_offline_mode: false, get_language: "", get_disk_usage: 1, refresh_catalog: {}, get_log: { path: "/log", content: "one\ntwo\nthree\nfour\nfive\nsix\nseven" },
  get_mod_readme: { content: "Readme text" }, get_mod_log: { name: "Fix.log", content: "Log text", truncated: false },
  get_mod_ini: { content: "[Resolution]\r\nWidth = 1280", exists: true },
};

async function openPanel() {
  const store = new Map();
  let dialog;
  const focus = { on: null };
  const body = {};
  // The parts of a DOM element the focus needs. Whatever had the focus loses it when a page replaces it.
  const domNode = (node) => ({
    ownerDocument: { body, get activeElement() { return focus.on ?? body; } },
    focus: () => { focus.on = text(node); },
    dispatchEvent: ({ type }) => { if (type === "focus") focus.steam = text(node); },
    querySelector: () => domNode(all(node, isControl)[0]),
  });
  let scope;
  let effects = [];
  let shown = new Set();
  const slot = (initial) => {
    const key = `${scope.path}#${scope.hook++}`;
    shown.add(key);
    if (!store.has(key)) store.set(key, initial());
    return key;
  };
  const react = {
    Fragment: "Fragment",
    useState(initial) {
      const key = slot(() => (typeof initial === "function" ? initial() : initial));
      return [store.get(key), (next) => store.set(key, typeof next === "function" ? next(store.get(key)) : next)];
    },
    useRef: (initial) => store.get(slot(() => ({ current: initial }))),
    useSyncExternalStore: (_subscribe, snapshot) => snapshot(),
    useEffect(effect, deps) {
      const key = slot(() => null);
      const before = store.get(key);
      if (before && deps?.every((value, index) => Object.is(value, before[index]))) return;
      store.set(key, deps ?? []);
      effects.push(effect);
    },
  };
  const element = (type, props, key) => ({ type, key, props: props || {} });
  const stubs = {
    react,
    "react/jsx-runtime": { jsx: element, jsxs: element, Fragment: "Fragment" },
    "react-markdown": { __esModule: true, default: "ReactMarkdown" },
    "@decky/ui": new Proxy({ staticClasses: {}, GamepadButton: { BUMPER_LEFT: 5, BUMPER_RIGHT: 6, TRIGGER_LEFT: 7, TRIGGER_RIGHT: 8 }, showModal: (node) => { dialog = node; } }, { get: (own, name) => own[name] ?? name }),
    "@decky/api": {
      callable: (name) => async () => {
        if (name === "scan_supported_games") return responses.get_cached_scan.report;
        assert.ok(name in responses, `no response for ${name}`);
        return responses[name];
      },
      definePlugin: (create) => create(),
    },
  };
  const modules = new Map();
  const load = (file) => {
    if (modules.has(file)) return modules.get(file).exports;
    const module = { exports: {} };
    modules.set(file, module);
    const code = ts.transpileModule(fs.readFileSync(file, "utf8"), {
      compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020, jsx: ts.JsxEmit.ReactJSX },
    }).outputText;
    const resolve = (name) => {
      if (name in stubs) return stubs[name];
      if (name.endsWith("/i18n")) return { onLanguageChange: () => () => {}, ...i18n };
      const base = path.resolve(path.dirname(file), name);
      return load([".tsx", ".ts"].map((ext) => base + ext).find(fs.existsSync));
    };
    new Function("require", "module", "exports", "window", "localStorage", code)(
      resolve, module, module.exports, { setTimeout, clearTimeout, setInterval: () => 0, clearInterval() {} },
      { getItem: () => null, setItem() {} },
    );
    return module.exports;
  };
  const expand = (node, at) => {
    if (Array.isArray(node)) return node.map((child, index) => expand(child, `${at}/${child?.key ?? index}`));
    if (!node || typeof node !== "object") return node;
    if (typeof node.type === "function") {
      scope = { path: `${at}/${node.type.name}`, hook: 0 };
      return expand(node.type(node.props), scope.path);
    }
    return { ...node, props: { ...node.props, children: expand(node.props.children, `${at}/${node.type}`) } };
  };
  const plugin = load(path.join(SRC, "index.tsx")).default;
  const render = async () => {
    let tree;
    for (let pass = 0; pass < 6; pass++) {
      shown = new Set();
      tree = expand(plugin.content, "");
      for (const key of store.keys()) if (key.includes("#") && !shown.has(key)) store.delete(key); // Unmounted.
      for (const { props } of all(tree, (node) => typeof node.props.ref === "object" && !node.props.ref.current)) props.ref.current = domNode({ type: "", props });
      for (const node of all(tree, (item) => typeof item.props.ref === "function")) node.props.ref(domNode(node));
      effects.splice(0).forEach((effect) => effect());
      await new Promise((resolve) => setImmediate(resolve));
    }
    return tree;
  };
  const press = async (label) => {
    all(await render(), (node) => isControl(node) && text(node).startsWith(label))[0].props.onClick();
    return render();
  };
  return {
    render,
    press,
    focus,
    // Steam rebuilds the panel when a dialog closes and puts the focus on the first tab.
    rebuild: () => { store.clear(); focus.on = "Games"; },
    dialog: (whole = false) => (!dialog ? null : whole ? expand(dialog, "dialog") : expand([dialog.props.strDescription, dialog.props.children], "dialog")),
    async open(tab) {
      all(await render(), (node) => "aria-pressed" in node.props).find((node) => text(node) === tab).props.onClick();
      return render();
    },
  };
}

const childrenOf = (node) => [node.props.children].flat(Infinity).filter((child) => child && typeof child === "object")
  .flatMap((child) => (child.type === "Fragment" ? childrenOf(child) : [child]));
const all = (node, match) => [node].flat(Infinity).filter((item) => item && typeof item === "object")
  .flatMap((item) => [...(match(item) ? [item] : []), ...childrenOf(item).flatMap((child) => all(child, match))]);
const text = (node) => (Array.isArray(node) ? node.map(text).join("")
  : node && typeof node === "object" ? text(node.props.children) : ["string", "number"].includes(typeof node) ? String(node) : "");
const isControl = (node) => CONTROLS.includes(node.type);

for (const tab of ["Games", "Mods", "Settings"]) {
  test(`${tab}: the D-pad reaches every control, and only the visible ones`, async () => {
    const tree = await (await openPanel()).open(tab);
    assert.equal(all(tree, (node) => node.props["aria-pressed"] === true).map(text).join(), tab);
    assert.ok(all(tree, isControl).length > 6, "the tab has loaded");

    assert.deepEqual(all(tree, (node) => ["button", "input", "select", "a"].includes(node.type)).map(text), [],
      "Steam's navigation skips plain HTML controls");

    const hidden = all(tree, (node) => node.props.style?.display === "none" && all(node, isControl).length > 0);
    assert.equal(hidden.length, tab === "Games" ? 0 : 1);
    assert.ok(hidden.every((node) => node.type === "Focusable" && node.props.childFocusDisabled === true),
      "Steam's navigation enters hidden controls unless childFocusDisabled is set");
    assert.equal(all(tree, (node) => node.props.childFocusDisabled === true).length, hidden.length);

    const rows = all(tree, (node) => node.props.style?.display === "flex"
      && childrenOf(node).filter((child) => all(child, isControl).length > 0).length > 1);
    assert.ok(rows.length > 0);
    for (const row of rows) {
      const label = all(row, isControl).map((node) => text(node) || node.type).join(" | ");
      assert.equal(row.type, "Focusable", `left/right leaves the row: ${label}`);
      assert.equal(row.props["flow-children"], row.props.style.flexWrap === "wrap" ? "grid" : "row", label);
      for (const button of all(row, (node) => node.type === "DialogButton")) {
        assert.notEqual(button.props.style?.minWidth, undefined, `Steam's 160px minimum overflows the row: ${label}`);
      }
    }
    for (const button of all(tree, (node) => node.type === "DialogButton")) {
      assert.ok(!Object.keys(button.props.style ?? {}).some((key) => key.startsWith("background")),
        `a background hides Steam's focus highlight: ${text(button)}`);
    }
  });
}

const LONG_TEXTS = [
  ["Readme", "Games", "Readme text"], ["Log", "Games", "Log text"], ["How to use", "Settings", "Turn on a mod"],
  ["Author", "Mods", "Nioh 2"], ["All supported games", "Mods", "Nioh 2"], ["View log", "Settings", "seven"],
];
for (const [label, tab, content] of LONG_TEXTS) {
  test(`${label}: the D-pad scrolls the text step by step`, async () => {
    const panel = await openPanel();
    await panel.open(tab);
    if (label === "View log") await panel.press("More settings");
    const page = [await panel.press(label), panel.dialog()];
    const [scroller, ...others] = all(page, (node) => node.props.focusable === true);
    assert.equal(others.length, 0);
    assert.ok(text(scroller).includes(content), "the text itself takes the focus");

    const moves = [];
    const place = (top, height) => ({ getBoundingClientRect: () => ({ top, bottom: top + height }) });
    const box = { ...place(0, 400), scrollHeight: 1000, clientHeight: 400, scrollBy: ({ top }) => moves.push(top) };
    globalThis.getComputedStyle = () => ({ overflowY: "auto" });
    const show = (top) => { scroller.props.ref.current = { ...place(top, 1000), parentElement: box, offsetHeight: 1000 }; };
    show(0);
    assert.deepEqual([scroller.props.onMoveUp(), scroller.props.onMoveDown()], [false, true]);
    show(-500);
    assert.deepEqual([scroller.props.onMoveUp(), scroller.props.onMoveDown()], [true, true]);
    show(-600);
    assert.equal(scroller.props.onMoveDown(), false, "at the end the focus may move on");
    assert.deepEqual(moves, [200, -200, 100]);

    scroller.props.ref.current = { ...place(-500, 0), parentElement: box, offsetHeight: 0 };
    assert.deepEqual([scroller.props.onMoveUp(), scroller.props.onMoveDown()], [false, false], "a hidden text keeps the focus");
  });
}

test("B on a page goes back to its tab instead of closing the plugin", async () => {
  for (const [label, tab] of [["Edit", "Games"], ["Readme", "Games"], ["Log", "Games"], ["How to use", "Settings"], ["Author", "Mods"]]) {
    const panel = await openPanel();
    const goesBack = (tree) => all(tree, (node) => node.props.onCancelButton);
    const before = await panel.open(tab);
    assert.deepEqual(goesBack(before), [], `${tab}: B on a tab is Steam's`);
    panel.focus.on = null;
    const [page, ...others] = goesBack(await panel.press(label));
    assert.equal(others.length, 0);
    assert.ok(all(page, isControl).some((node) => text(node).startsWith("Back")), `${label}: B works on the whole page`);
    assert.match(panel.focus.on, /^Back/, `${label}: without a focus on the page, B goes to Steam`);
    panel.focus.on = null;
    page.props.onCancelButton();
    assert.equal(text(await panel.render()), text(before), label);
    assert.ok(panel.focus.on?.startsWith(label), `${label}: back on the button that opened the page`);
  }
});

test("closing an INI value's dialog leaves the focus on that value, and B still goes back to Edit", async () => {
  const panel = await openPanel();
  await panel.open("Games");
  await panel.press("Edit");
  await panel.press("1280");
  panel.rebuild();
  const tree = await panel.render();
  assert.equal(panel.focus.on, "1280");
  panel.focus.on = null;
  all(tree, (node) => node.props.onCancelButton)[0].props.onCancelButton();
  await panel.render();
  assert.equal(panel.focus.on, "Edit");
});

test("a page left through the tabs does not pull the focus back later", async () => {
  const panel = await openPanel();
  await panel.open("Mods");
  await panel.press("Author");
  await panel.open("Settings");
  panel.focus.on = "Mods";
  await panel.open("Mods");
  assert.equal(panel.focus.on, "Mods");
});

// Each line of a mod list: the name, what is said about it, and the name's colour.
const modRows = (tree) => all(tree, (node) => node.type === "div" && node.props.children?.[0]?.type === "span" && node.props.style?.alignItems === "baseline")
  .map(({ props: { children: [name, details] } }) => [text(name), text(details), name.props.style.color]);
const [ON, OFF] = ["#dcdedf", "#8b929a"];

test("all mods, a search and an author's page are the same list: one line each, applied first, then by name", async () => {
  const list = (author) => [
    ["Metal Gear Solid 4: Guns of the Patriots", author ? `${author} · v1.0.0` : "v1.0.0", ON],
    ["Nioh 2", author, OFF], ["Sekiro: Shadows Die Twice - GOTY Edition", author, OFF],
  ];
  for (const [button, author] of [["All supported games", "Author"], ["Author", ""]]) {
    const panel = await openPanel();
    await panel.open("Mods");
    const tree = await panel.press(button);
    assert.deepEqual(modRows(tree), list(author), button);
    assert.ok(text(tree).includes("1/3"), button);
  }
});

test("How to use is the first thing in Settings: a button for each guide with the open one marked, and Back", async () => {
  const panel = await openPanel();
  const buttons = (tree) => all(tree, (node) => node.type === "DialogButton").map(text);
  const page = await panel.open("Settings");
  const settings = buttons(page);
  assert.ok(text(page).includes("How to useLanguage"), "right above the first setting");
  assert.ok(text(await panel.press("How to use")).includes("Turn on a mod"));
  const guides = (tree) => all(tree, (node) => node.type === "DialogButton" && ["Steam Deck", "Manual install", "Android"].includes(text(node)))
    .map((node) => [text(node), node.props["aria-current"], node.props.style.fontWeight]);
  const marked = (open) => ["Steam Deck", "Manual install", "Android"].map((title) => [title, ...(title === open ? ["page", "bold"] : [undefined, undefined])]);
  assert.deepEqual(guides(await panel.render()), marked("Steam Deck"));
  assert.deepEqual(guides(await panel.press("Manual install")), marked("Manual install"));
  const back = await panel.press("Back");
  assert.deepEqual(buttons(back), settings);
});

test("an author without an applied mod is dimmed", async () => {
  const tree = await (await openPanel()).open("Mods");
  const colour = (name) => all(tree, (node) => node.type === "DialogButton" && text(node).startsWith(name))[0].props.style["--aar-text"];
  assert.deepEqual([colour("Author"), colour("Idle")], [ON, OFF]);
});

test("the Mods tab thanks the authors below their names, then the supporters and the contributors in a group of their own", async () => {
  const shown = text(await (await openPanel()).open("Mods"));
  const places = ["Authors", "Thank you to every author.", "Special thanks", "Supporters", "Adrenadylan", "Contributors", "Khazar321"].map((words) => shown.indexOf(words));
  assert.ok(places[0] > 0);
  assert.deepEqual(places, [...places].sort((a, b) => a - b));
});

test("All supported games opens its list in place and folds it again; it stays where it is", async () => {
  const panel = await openPanel();
  await panel.open("Mods");
  const controls = (tree) => all(tree, (node) => node.type === "DialogButton").map((node) => [text(node), node.props["aria-expanded"]]);
  const folded = controls(await panel.render());
  const open = await panel.press("All supported games");
  const bar = folded.findIndex(([label]) => label.startsWith("All supported games"));
  assert.deepEqual(controls(open), [...folded.slice(0, bar), [folded[bar][0], true], ["Filter games by name", undefined], ...folded.slice(bar + 1)],
    "the filter is in the list it searches");
  assert.equal(modRows(open).length, 3);
  const again = await panel.press("All supported games");
  assert.deepEqual([controls(again), modRows(again).length], [folded, 0]);
});

test("the Mods tab tells which games are supported and which have their mod applied", async () => {
  const panel = await openPanel();
  await panel.open("Mods");
  await panel.press("All supported games");
  const search = async (query) => {
    // The first filter belongs to the hidden Games tab.
    all(await panel.render(), (node) => node.type === "DialogButton" && !("aria-expanded" in node.props) && text(node) && all(node, (child) => child.type === "svg").length > 0)[1].props.onClick();
    const [field] = all(panel.dialog(true), (node) => node.type === "TextField");
    field.props.onChange({ currentTarget: { value: query } });
    all(panel.dialog(true), (node) => node.type === "ConfirmModal")[0].props.onOK();
    // The Games tab stays mounted behind the Mods tab.
    const tree = all(await panel.render(), (node) => node.props.focusable === true);
    return modRows(tree);
  };
  assert.deepEqual(await search("mgs4"), [["Metal Gear Solid 4: Guns of the Patriots", "Author · v1.0.0", ON]]);
  assert.deepEqual(await search("sekiro"), [["Sekiro: Shadows Die Twice - GOTY Edition", "Author", OFF]]);
  assert.deepEqual(await search("NIOH"), [["Nioh 2", "Author", OFF]]);
  const shown = text(await panel.render());
  assert.ok(shown.includes("1/3") && shown.includes("Supporters"), "a search changes only the list");
  assert.equal(modRows(await panel.press("All supported games")).length, 0);
  assert.equal(modRows(await panel.press("All supported games")).length, 1, "the search is kept while folded");
  assert.deepEqual(await search("halo"), []);
  assert.ok(text(await panel.render()).includes('No games match "halo".'));
});

test("the search box shows a grey hint until something is typed", async () => {
  const panel = await openPanel();
  const box = async () => all(await panel.render(), (node) => node.type === "DialogButton" && !("aria-expanded" in node.props)
    && all(node, (child) => child.type === "svg").length > 0)[0];
  assert.deepEqual([text(await box()), (await box()).props.style.color], ["Filter games by name", OFF]);
  (await box()).props.onClick();
  all(panel.dialog(true), (node) => node.type === "TextField")[0].props.onChange({ currentTarget: { value: "mgs" } });
  all(panel.dialog(true), (node) => node.type === "ConfirmModal")[0].props.onOK();
  await panel.render();
  assert.deepEqual([text(await box()), (await box()).props.style.color], ["mgs", undefined]);
});

test("only ui.tsx sets how buttons and texts look, so the tabs stay alike", () => {
  const views = path.join(SRC, "components", "views");
  for (const name of fs.readdirSync(views).filter((file) => file.endsWith(".tsx") && file !== "ui.tsx")) {
    // The badges of a Readme copy the look of their website.
    const source = fs.readFileSync(path.join(views, name), "utf8").replace(/function ReadmeImage[\s\S]*?\n}/, "");
    for (const own of ["fontSize", "fontWeight", "<DialogButton", "<ButtonItem", "<PanelSection title"]) {
      assert.ok(!source.includes(own), `${name}: ${own} belongs in ui.tsx`);
    }
  }
});

test("what a control did and what it is for stand below it, by the same two helpers everywhere", async () => {
  const views = path.join(SRC, "components", "views");
  for (const name of ["SettingsTab", "ModsTab", "PluginUpdateSection", "GameFoldersSection", "ExcludedGamesSection"]) {
    const source = fs.readFileSync(path.join(views, `${name}.tsx`), "utf8");
    assert.ok(!/<\/Button>\s*(<\/PanelSectionRow>\s*<PanelSectionRow>\s*)?<Info/.test(source), `${name}: use help of the Section, or Status`);
    assert.ok(!/description=\{<Info/.test(source), `${name}: a switch is explained by help of its Section`);
  }
  const settings = text(await (await openPanel()).open("Settings"));
  for (const [control, help] of [["Choose games", "This plugin won't touch"], ["Update current", "mods support this."], ["Add game folder", "For games outside Steam"]]) {
    assert.ok(settings.indexOf(control) >= 0 && settings.indexOf(control) < settings.indexOf(help), help);
  }
});

test("L2 and R2 scroll almost a screen and take the focus along, unless it is still in view", () => {
  const module = { exports: {} };
  const code = ts.transpileModule(fs.readFileSync(path.join(SRC, "services", "focus.ts"), "utf8"), { compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020 } }).outputText;
  new Function("module", "exports", "getComputedStyle", code)(module, module.exports, () => ({ overflowY: "auto" }));
  const document = { activeElement: null };
  const box = {
    clientHeight: 400, scrollHeight: 2000, scrollTop: 0,
    scrollBy({ top }) { this.scrollTop = Math.max(0, Math.min(1600, this.scrollTop + top)); },
    getBoundingClientRect: () => ({ top: 0, bottom: 400, height: 400 }),
  };
  const page = { parentElement: box, ownerDocument: document, contains: (node) => controls.includes(node), querySelectorAll: () => controls };
  const controls = [0, 150, 300, 450, 600, 900].map((place) => ({
    place, checkVisibility: () => true, focus() { document.activeElement = this; }, dispatchEvent() { document.steam = this; box.scrollTop -= 90; },
    getBoundingClientRect: () => ({ top: place - box.scrollTop, bottom: place - box.scrollTop + 40, height: 40 }),
  }));
  const scroll = (direction) => {
    module.exports.scrollPage(page, direction);
    return [box.scrollTop, document.activeElement.place];
  };
  document.activeElement = controls[1];
  assert.deepEqual(scroll(1), [340, 450]);
  document.activeElement = controls[4];
  assert.deepEqual(scroll(-1), [0, 0]);
  document.activeElement = controls[2];
  assert.deepEqual(scroll(-1), [0, 300], "already at the top: the focus stays");
  document.activeElement = { getBoundingClientRect: () => ({ top: 10, bottom: 40, height: 30 }), place: "Decky's Back button" };
  assert.deepEqual(scroll(1), [340, 450]);
});

test("L1 and R1 switch the tabs, round in a circle, and the focus goes to the open tab", async () => {
  const panel = await openPanel();
  const press = async (button) => {
    (await panel.render()).props.onButtonDown({ detail: { button } });
    return all(await panel.render(), (node) => node.props["aria-pressed"]).map(text).join();
  };
  const [L1, R1, A] = [5, 6, 1];
  assert.equal(await press(A), "Games");
  for (const expected of ["Mods", "Settings", "Games"]) {
    assert.equal(await press(R1), expected);
    assert.deepEqual([panel.focus.on, panel.focus.steam], [expected, expected], "Steam only follows the event");
  }
  assert.equal(await press(L1), "Settings");
});

test("the tab bar is the first thing on the page, where the desktop app's stylesheet looks for it", async () => {
  const [first] = (await (await openPanel()).render()).props.children;
  assert.deepEqual(all(first, (node) => node.type === "DialogButton").map(text), ["Games", "Mods", "Settings"]);
});

test("no view uses a plain button or a layout Steam does not have", () => {
  for (const name of fs.readdirSync(SRC, { recursive: true }).filter((file) => file.endsWith(".tsx"))) {
    const source = fs.readFileSync(path.join(SRC, name), "utf8");
    assert.ok(!/<button\b/.test(source), `${name}: plain <button>`);
    for (const [, layout] of source.matchAll(/flow-children="([^"]*)"/g)) {
      assert.ok(["row", "column", "grid"].includes(layout), `${name}: Steam has no "${layout}" layout`);
    }
  }
});
