const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const vm = require("node:vm");
const ts = require("typescript");
const i18n = require("./i18n_stub.cjs");

const src = path.join(__dirname, "..", "src");

function renderGames(report, options = {}) {
  const gameStates = options.section ? [] : [report];
  const modalStates = [];
  let states = gameStates;
  // Each component below the shown one has its own state, found by its place on the page.
  const childStates = new Map();
  const renderChild = (component, props, place) => {
    const outer = [states, hook];
    if (!childStates.has(place)) childStates.set(place, []);
    [states, hook] = [childStates.get(place), 0];
    const shown = component(props);
    [states, hook] = outer;
    return shown;
  };
  let hook = 0;
  let modal;
  const calls = [];
  const cleanups = new Map();
  let choice;
  const element = (type, props) => ({ type, props: props || {} });
  const react = {
    Fragment: "Fragment",
    useState(initial) {
      const index = hook++;
      const currentStates = states;
      if (!(index in currentStates)) currentStates[index] = typeof initial === "function" ? initial() : initial;
      return [currentStates[index], (value) => {
        currentStates[index] = typeof value === "function" ? value(currentStates[index]) : value;
      }];
    },
    useRef(initial) {
      const index = hook++;
      if (!(index in states)) states[index] = { current: initial };
      return states[index];
    },
    useSyncExternalStore: (_subscribe, getSnapshot) => getSnapshot(),
    useEffect(effect, deps) {
      const index = hook++;
      if (!options.runEffects) return;
      const previous = states[index];
      if (previous && deps && deps.every((value, i) => Object.is(value, previous[i]))) return;
      const own = states;
      own[index] = deps;
      const key = own === gameStates ? index : own;
      cleanups.get(key)?.();
      cleanups.set(key, effect());
    },
  };
  const ui = new Proxy({}, {
    get: (_, name) => name === "showModal"
      ? (node, _parent, options) => {
          modal = { node, options };
          modalStates.length = 0;
          return { Close: () => options?.fnOnClose?.() };
        }
      : name,
  });
  const api = {
    callable: (name) => async (...args) => {
      calls.push({ name, args });
      if (options.handlers?.[name]) return options.handlers[name](...args);
      if (name === "set_mod_applied") {
        const handler = args[2] ? options.apply : options.remove;
        const result = handler
          ? await handler(...args)
          : { conflicting_files: [] };
        if (args[2] === false && !result.error && result.conflicting_files.length === 0) choice = undefined;
        return result;
      }
      if (name === "select_matched_game") {
        choice = args;
        return { selected: true };
      }
      if (name === "clear_matched_game") {
        choice = undefined;
        return { cleared: true };
      }
      if (name === "get_mod_log") {
        if (options.getModLog) return options.getModLog(...args);
        return { name: args[2], content: "sample log", truncated: true };
      }
      if (name === "get_mod_readme") return { content: "Manual instructions" };
      if (name === "scan_supported_games") return {
        ...report,
        supported_games: choice ? report.supported_games.filter((game) =>
          game.ambiguity_group !== choice[0] || (game.mod_id === choice[1] && game.game_path === choice[2]),
        ).map((game) => game.ambiguity_group === choice[0] ? { ...game, match_locked: true } : game)
          : report.supported_games,
      };
      return {};
    },
    definePlugin: () => {}, openFilePicker: () => {},
  };
  const cache = new Map();
  const load = (file) => {
    if (cache.has(file)) return cache.get(file);
    const module = { exports: {} };
    cache.set(file, module.exports);
    const code = ts.transpileModule(fs.readFileSync(file, "utf8"), {
      compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020, jsx: ts.JsxEmit.ReactJSX },
    }).outputText;
    vm.runInNewContext(code, {
      module, exports: module.exports,
      window: { setTimeout, clearTimeout, setInterval, clearInterval },
      localStorage: { getItem: () => (options.manualRefresh === false ? null : "1"), setItem: () => {} },
      require(name) {
        if (name === "react") return react;
        if (name === "react/jsx-runtime") return { jsx: element, jsxs: element, Fragment: "Fragment" };
        if (name === "@decky/ui") return ui;
        if (name === "@decky/api") return api;
        if (name === "react-markdown") return { __esModule: true, default: "ReactMarkdown" };
        if (name === "./EditableValue") return { EditableValue: "EditableValue" };
        if (name.endsWith("/i18n")) return i18n;
        if (name.endsWith("/steamLaunchOptions")) return {
          prepareLaunchOptions: async () => null,
          removeLaunchOptions: options.removeLaunchOptions,
          readCurrentLaunchOptions: async () => "",
        };
        if (name.startsWith(".")) {
          const base = path.resolve(path.dirname(file), name);
          return load([".tsx", ".ts"].map((ext) => base + ext).find(fs.existsSync));
        }
        throw new Error(`Unexpected dependency: ${name}`);
      },
    });
    cache.set(file, module.exports);
    return module.exports;
  };
  const view = (name) => load(path.join(src, "components", "views", `${name}.tsx`));
  const Shown = options.section ? view(options.section.name)[options.section.name] : view("GamesTab").default;
  const render = (hiddenRevision = 0, scanRequest = 0) => {
    states = gameStates;
    hook = 0;
    return expand(Shown(options.section?.props ?? { hiddenRevision, scanRequest }), renderChild);
  };
  render.modal = () => {
    states = modalStates;
    hook = 0;
    return typeof modal.node.type === "function" ? modal.node.type(modal.node.props) : modal.node;
  };
  render.closeModal = () => modal.options?.fnOnClose?.();
  render.calls = calls;
  render.view = view;
  render.unmount = () => {
    for (const cleanup of cleanups.values()) cleanup?.();
    cleanups.clear();
  };
  // Steam unmounts the panel while a dialog is open: React state starts over, modules stay loaded.
  render.remount = () => {
    render.unmount();
    childStates.clear();
    gameStates.length = 0;
    gameStates[0] = report;
  };
  return render;
}

// Render child function components so assertions see the whole tree.
function expand(node, renderChild = (component, props) => component(props), place = "") {
  const inside = (child, step) => expand(child, renderChild, `${place}/${step}`);
  if (!node || typeof node !== "object") return node;
  if (Array.isArray(node)) return node.map(inside);
  if (node.props?.style?.visibility === "hidden") return null;
  if (typeof node.type === "function") return inside(renderChild(node.type, node.props, `${place}/${node.type.name}`), node.type.name);
  const props = { ...node.props };
  for (const name of ["children", "label", "description"]) if (props[name] !== undefined) props[name] = inside(props[name], name);
  return { ...node, props };
}

const filterText = (button) => [].concat(button.props.children).find((child) => child?.type === "span")?.props.children;

const text = (node) => (Array.isArray(node) ? node.map(text).join("") : node && typeof node === "object" ? text(node.props.children) : ["string", "number"].includes(typeof node) ? String(node) : "");
const titles = (tree) => findElements(tree, "ToggleField").map((node) => text(node.props.label));
const tags = (tree) => findElements(tree, "ToggleField").map((node) => text(node.props.description)).join();

function findElements(node, type) {
  if (!node || typeof node !== "object") return [];
  if (Array.isArray(node)) return node.flatMap((child) => findElements(child, type));
  if (typeof node.type === "function") return findElements(node.type(node.props), type);
  return [
    ...(node.type === type ? [node] : []),
    ...findElements(node.props?.label, type),
    ...findElements(node.props?.children, type),
  ];
}

test("Apply confirms exactly one matching game before installing it", async () => {
  const games = ["doa5lrfix", "sotdfix", "p5strikersfix"].map((id) => ({
    mod_id: id, mod_name: id, app_name: "DOA5", steam_app_id: "3000000001",
    game_path: "/games/DOA5", ambiguity_group: "shortcut", manual: false,
    source_kind: "archive", wine_dll_overrides: [], mod_files: [], file_status: "not_detected",
    files_present: [], files_missing: [], matched_by_executable: true,
  }));
  const report = {
    steam_scan: { apps_scanned: 0, libraries_scanned: 0 },
    catalogued_mods: 3, supported_games: games, warnings: [],
  };
  for (const index of [0, 1, 2]) {
    const render = renderGames(report);
    let tree = render();
    assert.equal(tags(tree), ".exe");
    assert.ok(!JSON.stringify(tree).includes("By Exe"));
    assert.ok(!JSON.stringify(tree).includes("Choose game to manage"));
    assert.ok(names(tree).includes("Custom (0/1)"));
    findElements(tree, "ToggleField")[0].props.onChange(true);
    let modal = render.modal();
    assert.equal(modal.props.bOKDisabled, true);
    assert.equal(findElements(modal, "DialogCheckbox").length, 3);
    assert.equal(render.calls.filter((call) => call.name === "set_mod_applied").length, 0);
    modal.props.onOK();
    assert.equal(render.calls.filter((call) => call.name === "set_mod_applied").length, 0);
    findElements(modal, "DialogCheckbox")[(index + 1) % 3].props.onChange(true);
    modal = render.modal();
    findElements(modal, "DialogCheckbox")[index].props.onChange(true);
    modal = render.modal();
    assert.equal(modal.props.bOKDisabled, false);
    assert.deepEqual(
      Array.from(findElements(modal, "DialogCheckbox"), (checkbox) => checkbox.props.checked),
      games.map((_, i) => i === index),
    );
    modal.props.onOK();
    await new Promise((resolve) => setImmediate(resolve));
    const apply = render.calls.find((call) => call.name === "set_mod_applied");
    assert.deepEqual(Array.from(apply.args), [games[index].mod_id, "/games/DOA5", true, null, null]);
    tree = render();
    assert.equal(tags(tree), ".exe");
    assert.deepEqual(["Edit", "Readme", "Log"].map((label) => !!heading(tree, label)), [true, true, false]);
    const status = findElements(tree, "div").find((node) =>
      typeof node.props.children === "string" && node.props.children.startsWith("Selected fix: "),
    );
    assert.equal(status.props.children, `Selected fix: ${games[index].mod_name}`);
    findElements(tree, "ToggleField")[0].props.onChange(false);
    await new Promise((resolve) => setImmediate(resolve));
    tree = render();
    assert.equal(findElements(tree, "ToggleField")[0].props.checked, false);
    assert.ok(!JSON.stringify(tree).includes("Choose game to manage"));
    assert.equal(findElements(tree, "div").some((node) =>
      Array.isArray(node.props.children) && node.props.children[0] === "Selected fix: ",
    ), false);
    findElements(tree, "ToggleField")[0].props.onChange(true);
    assert.equal(findElements(render.modal(), "DialogCheckbox").length, 3);
  }
});

test("modified INI confirmation retains selection until removal completes", async () => {
  for (const [keep, inis] of [[true, ["fix.ini"]], [false, ["Game/fix.ini", "HD/Game/fix.ini"]]]) {
    let finishRemoval;
    const game = {
      mod_id: "doa5", mod_name: "DOA5", app_name: "DOA5", steam_app_id: "1",
      game_path: "/game", ambiguity_group: "shortcut", manual: false,
      source_kind: "archive", wine_dll_overrides: [], mod_files: [], file_status: "complete",
      files_present: ["fix.asi"], files_missing: [],
    };
    const render = renderGames({
      steam_scan: { apps_scanned: 0, libraries_scanned: 0 },
      catalogued_mods: 1, supported_games: [game], warnings: [],
    }, {
      remove: async (_id, _path, _applied, _replace, preserve) =>
        preserve === null ? { conflicting_files: inis }
          : new Promise((resolve) => { finishRemoval = () => resolve({ conflicting_files: [] }); }),
    });
    findElements(render(), "ToggleField")[0].props.onChange(true);
    findElements(render.modal(), "DialogCheckbox")[0].props.onChange(true);
    render.modal().props.onOK();
    await new Promise((resolve) => setImmediate(resolve));
    findElements(render(), "ToggleField")[0].props.onChange(false);
    await new Promise((resolve) => setImmediate(resolve));
    assert.ok(JSON.stringify(render()).includes("Selected fix: "));
    const modal = render.modal();
    assert.ok(inis.every((ini) => modal.props.strDescription.includes(ini)));
    (keep ? modal.props.onOK : modal.props.onCancel)();
    await new Promise((resolve) => setImmediate(resolve));
    assert.ok(JSON.stringify(render()).includes("Selected fix: "));
    finishRemoval();
    await new Promise((resolve) => setImmediate(resolve));
    assert.ok(!JSON.stringify(render()).includes("Selected fix: "));
    assert.ok(!JSON.stringify(render()).includes("Choose game to manage"));
    const removals = render.calls.filter((call) => call.name === "set_mod_applied" && !call.args[2]);
    assert.equal(removals[1].args[4], keep);
  }
});

test("failed removal retains selection; launch-option failure does not", async () => {
  for (const failRemoval of [true, false]) {
    const game = {
      mod_id: "doa5", mod_name: "DOA5", app_name: "DOA5", steam_app_id: "1",
      game_path: "/game", ambiguity_group: "shortcut", manual: false,
      source_kind: "archive", wine_dll_overrides: ["winmm=n,b"], mod_files: [], file_status: "complete",
      files_present: ["fix.asi"], files_missing: [],
    };
    const render = renderGames({
      steam_scan: { apps_scanned: 0, libraries_scanned: 0 },
      catalogued_mods: 1, supported_games: [game], warnings: [],
    }, {
      remove: async () => failRemoval ? { error: "remove failed" } : { conflicting_files: [] },
      removeLaunchOptions: async () => { throw new Error("launch options failed"); },
    });
    findElements(render(), "ToggleField")[0].props.onChange(true);
    findElements(render.modal(), "DialogCheckbox")[0].props.onChange(true);
    render.modal().props.onOK();
    await new Promise((resolve) => setImmediate(resolve));
    findElements(render(), "ToggleField")[0].props.onChange(false);
    await new Promise((resolve) => setImmediate(resolve));
    assert.equal(JSON.stringify(render()).includes("Selected fix: "), failRemoval);
    assert.ok(!JSON.stringify(render()).includes("Choose game to manage"));
  }
});

test("Cancel or dismissing the choice never applies files", async () => {
  for (const dismiss of ["cancel", "close"]) {
    const game = {
      mod_id: "doa5", mod_name: "DOA5", app_name: "DOA5", steam_app_id: "1",
      game_path: "/game", ambiguity_group: "shortcut", manual: false,
      source_kind: "archive", wine_dll_overrides: [], mod_files: [], file_status: "not_detected",
      files_present: [], files_missing: [],
    };
    const render = renderGames({
      steam_scan: { apps_scanned: 0, libraries_scanned: 0 },
      catalogued_mods: 1, supported_games: [game], warnings: [],
    });
    findElements(render(), "ToggleField")[0].props.onChange(true);
    const modal = render.modal();
    findElements(modal, "DialogCheckbox")[0].props.onChange(true);
    if (dismiss === "cancel") render.modal().props.onCancel();
    else render.closeModal();
    await new Promise((resolve) => setImmediate(resolve));
    assert.equal(render.calls.length, 0);
    assert.equal(findElements(render(), "ToggleField")[0].props.checked, false);
  }
});

test("manual and failed choices can be cleared without removing files", async () => {
  for (const manual of [true, false]) {
    const game = {
      mod_id: "fix", mod_name: "Fix", app_name: "Game", steam_app_id: "1",
      game_path: "/game", ambiguity_group: "shortcut", manual,
      source_kind: "archive", wine_dll_overrides: [], mod_files: [], file_status: "not_detected",
      files_present: [], files_missing: [],
    };
    const render = renderGames({
      steam_scan: { apps_scanned: 0, libraries_scanned: 0 },
      catalogued_mods: 1, supported_games: [game], warnings: [],
    }, { apply: async () => ({ error: "download failed" }) });
    findElements(render(), "ToggleField")[0].props.onChange(true);
    findElements(render.modal(), "DialogCheckbox")[0].props.onChange(true);
    render.modal().props.onOK();
    await new Promise((resolve) => setImmediate(resolve));
    if (manual) {
      findElements(render(), "DialogButton").find((button) => button.props.children === "Back to games").props.onClick();
    }
    const reset = findElements(render(), "DialogButton").find((button) => button.props.children === "Clear game choice");
    assert.ok(reset);
    reset.props.onClick();
    await new Promise((resolve) => setImmediate(resolve));
    assert.equal(render.calls.filter((call) => call.name === "set_mod_applied" && !call.args[2]).length, 0);
    assert.ok(!JSON.stringify(render()).includes("Selected fix: "));
    findElements(render(), "ToggleField")[0].props.onChange(true);
    assert.equal(findElements(render.modal(), "DialogCheckbox").length, 1);
  }
});

test("one Log button shares the row of Edit and Readme and displays all logs", async () => {
  for (const logFiles of [[], ["Fix.log"], ["Fix.log", "Other.log"]]) {
    const game = {
      mod_id: "fix", mod_name: "Fix", app_name: "Game", steam_app_id: "1",
      game_path: "/game", manual: false, source_kind: "archive", wine_dll_overrides: [],
      mod_files: ["Fix.asi"], file_status: "complete", files_present: ["Fix.asi"],
      files_missing: [], log_files: logFiles,
    };
    const render = renderGames({
      steam_scan: { apps_scanned: 0, libraries_scanned: 0 },
      catalogued_mods: 1, supported_games: [game], warnings: [],
    });
    const tree = render();
    const button = findElements(tree, "DialogButton").find((item) => item.props.children === "Log");
    assert.equal(!!button, logFiles.length > 0);
    if (button) {
      assert.equal(button.props.style.minWidth, "min-content", "a word is never split, and Steam's 160px minimum is off");
      const row = findElements(tree, "Focusable").find((item) => findElements(item, "DialogButton").includes(button));
      assert.deepEqual(findElements(row, "DialogButton").map(text), ["Edit", "Readme", "Log"]);
      assert.equal(findElements(tree, "DialogButton").filter((item) => item.props.children === "Log").length, 1);
      button.props.onClick();
      await new Promise((resolve) => setImmediate(resolve));
      const logView = render();
      assert.equal(text(logView).split("sample log").length - 1, logFiles.length);
      assert.ok(JSON.stringify(logView).includes("last 256 KiB"));
      assert.deepEqual(render.calls.filter((call) => call.name === "get_mod_log").map((call) => call.args[2]), logFiles);
    }
  }
});

test("partial status turns the switch off and says what is missing", async () => {
  for (const logFiles of [[], ["Fix.log"]]) {
    const game = {
      mod_id: "fix", mod_name: "Fix", app_name: "Game", steam_app_id: "1",
      game_path: "/game", manual: false, source_kind: "archive", wine_dll_overrides: [],
      mod_files: ["Fix.asi", "Fix.ini"], file_status: "complete", files_present: ["Fix.asi", "Fix.ini"],
      files_missing: [], log_files: logFiles,
    };
    const report = {
      steam_scan: { apps_scanned: 0, libraries_scanned: 0 },
      catalogued_mods: 1, supported_games: [game], warnings: [],
    };
    const render = renderGames(report);
    assert.equal(findElements(render(), "ToggleField")[0].props.checked, true);
    report.supported_games = [{ ...game, file_status: "partial", files_present: ["Fix.ini"], files_missing: ["Fix.asi"] }];
    findElements(render(), "DialogButton").find((button) => button.props.children === "Scan for supported games").props.onClick();
    await new Promise((resolve) => setImmediate(resolve));
    const tree = render();
    assert.deepEqual(titles(tree), ["Game"]);
    assert.equal(findElements(tree, "ToggleField")[0].props.checked, false);
    assert.ok(JSON.stringify(tree).includes("* Incomplete"));
    report.supported_games = [{ ...game, file_status: "not_detected", files_present: [], files_missing: game.mod_files }];
    findElements(render(), "DialogButton").find((button) => button.props.children === "Scan for supported games").props.onClick();
    await new Promise((resolve) => setImmediate(resolve));
    assert.ok(!JSON.stringify(render()).includes("* Incomplete"));
  }
});

test("a missing log does not hide other logs or its error", async () => {
  const game = {
    mod_id: "fix", mod_name: "Fix", app_name: "Game", steam_app_id: "1",
    game_path: "/game", manual: false, source_kind: "archive", wine_dll_overrides: [],
    mod_files: ["Fix.asi", "Other.asi"], file_status: "complete", files_present: [], files_missing: [],
    log_files: ["Fix.log", "Other.log"],
  };
  const render = renderGames({
    steam_scan: { apps_scanned: 0, libraries_scanned: 0 },
    catalogued_mods: 1, supported_games: [game], warnings: [],
  }, {
    getModLog: async (_id, _path, name) => {
      if (name === "Fix.log") throw new Error("file disappeared");
      return { name, content: "other log", truncated: false };
    },
  });
  findElements(render(), "DialogButton").find((button) => button.props.children === "Log").props.onClick();
  await new Promise((resolve) => setImmediate(resolve));
  const tree = render();
  assert.ok(JSON.stringify(tree).includes("file disappeared"));
  assert.ok(text(tree).includes("other log"));
});

test("manual fixes have no switch, and their log sits beside the Readme", async () => {
  const game = {
    mod_id: "fix", mod_name: "Fix", app_name: "Game", steam_app_id: "1",
    game_path: "/game", manual: true, source_kind: "archive", wine_dll_overrides: [],
    mod_files: ["Fix.asi"], file_status: "not_detected", files_present: [], files_missing: [],
    log_files: ["Fix.log"],
  };
  const render = renderGames({
    steam_scan: { apps_scanned: 0, libraries_scanned: 0 },
    catalogued_mods: 1, supported_games: [game], warnings: [],
  });
  const tree = render();
  const button = findElements(tree, "DialogButton").find((item) => item.props.children === "Log");
  assert.ok(button);
  const row = findElements(tree, "Focusable").find((item) => findElements(item, "DialogButton").includes(button));
  assert.deepEqual(findElements(row, "DialogButton").map(text), ["Readme", "Log"]);
  assert.ok(text(tree).includes("Manual install"));
  assert.equal(findElements(tree, "ToggleField").length, 0);
});

test("INI edits save each committed line and never overlap", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const game = {
    mod_id: "wo3", mod_name: "WO3 Fix", app_name: "WO3", steam_app_id: "1", game_path: "/games/WO3",
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: ["fix.ini"],
    file_status: "complete", files_present: ["fix.ini"], files_missing: [], ini_file: "fix.ini", log_files: [],
  };
  const report = { steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 1, supported_games: [game], warnings: [] };
  const saves = [];
  let finishSave;
  const render = renderGames(report, { handlers: {
    get_mod_ini: async () => ({ ini_file: "fix.ini", content: "Width=1\nHeight=2", exists: true }),
    save_mod_ini: (...args) => {
      saves.push(args[2]);
      return new Promise((resolve) => { finishSave = () => resolve({ saved: true, permissions_preserved: true }); });
    },
  } });
  const edit = findElements(render(), "DialogButton").find((button) => JSON.stringify(button.props.children).includes("Edit"));
  edit.props.onClick();
  await tick();
  const fields = () => findElements(render(), "EditableValue");
  assert.equal(fields().length, 2);

  fields()[0].props.onCommit("3");
  await tick();
  assert.deepEqual(saves, ["Width=3\nHeight=2"]);

  fields()[1].props.onCommit("4");
  await tick();
  assert.equal(saves.length, 1, "a second save waits for the first");

  finishSave();
  await new Promise((resolve) => setTimeout(resolve, 10));
  assert.deepEqual(saves, ["Width=3\nHeight=2", "Width=3\nHeight=4"]);
  finishSave();
  await new Promise((resolve) => setTimeout(resolve, 10));
  assert.ok(JSON.stringify(render()).includes("Configuration saved."));
});

test("a catalog or settings change alone neither rescans nor asks for a scan; the panel requests it", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const report = { steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 0, supported_games: [], warnings: [] };
  const render = renderGames(report, { runEffects: true });
  const scans = () => render.calls.filter((call) => call.name === "scan_supported_games").length;

  render();
  render(1);
  await tick();
  assert.equal(scans(), 0);
  assert.equal(JSON.stringify(render(1)).includes("Press Scan"), false);

  const scan = findElements(render(1), "DialogButton").find((button) => JSON.stringify(button.props.children).includes("Scan for"));
  await scan.props.onClick();
  assert.equal(scans(), 1);
  render.unmount();
});

const flush = () => new Promise((resolve) => setTimeout(resolve, 5));
const scanReport = (name = "Game") => ({
  steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 1, warnings: [],
  supported_games: [{
    mod_id: "mod", mod_name: "Mod", app_name: name, steam_app_id: "1", game_path: "/g", manual: false, source_kind: "archive",
    wine_dll_overrides: [], mod_files: [], file_status: "not_detected", files_present: [], files_missing: ["a"],
  }],
});

test("the list is never stuck: the newest scan ends the busy state, also when a request comes during a mod change", async () => {
  const scans = [];
  let endApply;
  const render = renderGames(undefined, {
    runEffects: true, manualRefresh: false,
    apply: () => new Promise((resolve) => { endApply = () => resolve({ conflicting_files: [] }); }),
    handlers: {
      get_cached_scan: async () => ({ report: scanReport("saved"), scanned_at: "2026-12-22T00:00:00Z" }),
      scan_supported_games: () => new Promise((resolve) => scans.push((name) => resolve(scanReport(name)))),
    },
  });
  const show = async (request) => {
    for (let pass = 0; pass < 3; pass++) { render(0, request); await flush(); }
    return render(0, request);
  };
  await show(0);
  findElements(await show(1), "ToggleField")[0].props.onChange(true);
  await show(2);
  assert.equal(scans.length, 1, "no scan starts while files change");
  endApply();
  await show(2);
  assert.equal(scans.length, 2);
  scans[1]("newest");
  await show(2);
  scans[0]("outdated");
  await show(2);
  const tree = render(0, 2);
  assert.ok(JSON.stringify(tree).includes("newest") && !JSON.stringify(tree).includes("outdated"));
  assert.equal(findElements(tree, "ToggleField")[0].props.disabled, false);
  assert.ok(!JSON.stringify(tree).includes("Scanning Steam libraries..."));
  render.unmount();
});

test("the panel shows its controls before the saved list arrives, and a finished scan beats a late saved list", async () => {
  for (const savedFirst of [true, false]) {
    let load, finish;
    const render = renderGames(undefined, {
      runEffects: true, manualRefresh: false,
      handlers: {
        get_cached_scan: () => new Promise((resolve) => { load = () => resolve({ report: scanReport("saved"), scanned_at: "2026-12-22T00:00:00Z" }); }),
        scan_supported_games: () => new Promise((resolve) => { finish = () => resolve(scanReport("new")); }),
      },
    });
    const show = async () => { render(0, 1); await flush(); return JSON.stringify(render(0, 1)); };
    const waiting = await show();
    assert.ok(waiting.includes("Scanning Steam libraries...") && !waiting.includes("have not been scanned"));
    (savedFirst ? load : finish)();
    assert.ok((await show()).includes(savedFirst ? "saved" : "new"));
    (savedFirst ? finish : load)();
    assert.ok((await show()).includes('"new"'));
    render.unmount();
  }
  const empty = renderGames(undefined, { runEffects: true, handlers: { get_cached_scan: async () => null } });
  empty();
  await flush();
  assert.ok(JSON.stringify(empty()).includes("Steam libraries have not been scanned."));
  empty.unmount();
});

test("the status line keeps the room of its longest text, so the list does not move when a check starts", () => {
  const { Steady } = renderGames(scanned([])).view("ui");
  for (const shown of [0, 1]) {
    const layers = Steady({ shown, children: ["42 games", "Checking..."] }).props.children;
    assert.deepEqual(layers.map((layer) => [layer.props.style.gridArea, layer.props.style.visibility]),
      [0, 1].map((index) => ["1 / 1", index === shown ? "visible" : "hidden"]));
  }
});

test("a requested scan keeps the list on screen and shows its progress", async () => {
  const tick = () => new Promise((resolve) => setTimeout(resolve, 10));
  const game = {
    mod_id: "mod0", mod_name: "Dead Cells Fix", app_name: "Dead Cells", steam_app_id: "100", game_path: "/games/0",
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: [], file_status: "not_detected",
    files_present: [], files_missing: [],
  };
  let finish;
  const report = { steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 1, supported_games: [game], warnings: [] };
  const render = renderGames(report, {
    runEffects: true,
    handlers: { scan_supported_games: () => new Promise((resolve) => { finish = () => resolve(report); }) },
  });
  render(0, 0);
  await tick();
  assert.equal(render.calls.filter((call) => call.name === "scan_supported_games").length, 0);
  const rows = findElements(render(0, 1), "PanelSectionRow").length;
  await tick();
  let tree = render(0, 1);
  assert.ok(JSON.stringify(tree).includes("Dead Cells"));
  assert.equal(findElements(tree, "PanelSectionRow").length, rows, "nothing below moves");
  assert.equal(findElements(tree, "div").filter((node) => node.props.role === "status"
    && JSON.stringify(node.props.children).includes("Scanning Steam libraries...")).length, 1);
  finish();
  await tick();
  tree = render(0, 1);
  assert.equal(JSON.stringify(tree).includes("Scanning Steam libraries..."), false);
  render.unmount();
});

test("an automatic scan waits while a mod is being applied", async () => {
  const tick = () => new Promise((resolve) => setTimeout(resolve, 10));
  const game = {
    mod_id: "mod0", mod_name: "Dead Cells Fix", app_name: "Dead Cells", steam_app_id: "100", game_path: "/games/0",
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: [], file_status: "not_detected",
    files_present: [], files_missing: [],
  };
  let finish;
  const report = { steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 1, supported_games: [game], warnings: [] };
  const render = renderGames(report, {
    runEffects: true,
    apply: () => new Promise((resolve) => { finish = () => resolve({ conflicting_files: [] }); }),
  });
  const scans = () => render.calls.filter((call) => call.name === "scan_supported_games").length;
  findElements(render(), "ToggleField")[0].props.onChange(true);
  await tick();
  assert.ok(finish);
  render(0, 1);
  await tick();
  assert.equal(scans(), 0);
  finish();
  await tick();
  const afterApply = scans();
  render(0, 2);
  await tick();
  assert.equal(scans(), afterApply + 1);
  render.unmount();
});

test("removing a mod names the INI settings the user changed", async () => {
  const game = {
    mod_id: "fix", mod_name: "Fix", app_name: "Fix Game", steam_app_id: "1", game_path: "/games/Fix",
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: ["fix.ini"],
    file_status: "complete", files_present: ["fix.ini"], files_missing: [], ini_file: "fix.ini",
  };
  const render = renderGames({
    steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 1, supported_games: [game], warnings: [],
  }, { remove: async (...args) => args[4] === null
    ? { conflicting_files: ["fix.ini"], ini_changes: ["Width = 1920"] }
    : { conflicting_files: [] } });
  findElements(render(), "ToggleField")[0].props.onChange(false);
  await new Promise((resolve) => setTimeout(resolve, 10));
  const modal = render.modal();
  assert.equal(modal.props.strTitle, "Keep modified configuration?");
  assert.ok(JSON.stringify(modal).includes("Width = 1920"));
});

test("the Edit view keeps the mod files behind a button and sets comments apart from settings", async () => {
  const game = {
    mod_id: "wo3", mod_name: "WO3 Fix", app_name: "WO3", steam_app_id: "1", game_path: "/games/WO3",
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: ["dinput8.dll", "fix.ini"],
    file_status: "complete", files_present: ["dinput8.dll", "fix.ini"], files_missing: [], ini_file: "fix.ini", log_files: [],
  };
  const render = renderGames({
    steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 1, supported_games: [game], warnings: [],
  }, { handlers: { get_mod_ini: async () => ({ ini_file: "fix.ini", content: "[Fix]\n; Guide text\nWidth = 1280", exists: true }) } });
  findElements(render(), "DialogButton").find((button) => button.props.children === "Edit").props.onClick();
  await new Promise((resolve) => setTimeout(resolve, 10));
  let tree = render();
  assert.equal(JSON.stringify(tree).includes("dinput8.dll"), false);
  assert.ok(JSON.stringify(tree).includes("Guide text"));
  assert.equal(JSON.stringify(tree).includes("; Guide text"), false);
  findElements(tree, "DialogButton").find((button) => button.props.children === "Mod files (2)").props.onClick();
  tree = render();
  assert.ok(JSON.stringify(tree).includes("dinput8.dll"));
});

test("an INI line splits into its name, value and comment, and an edit keeps the rest", () => {
  const module = { exports: {} };
  const source = fs.readFileSync(path.join(src, "services", "iniLine.ts"), "utf8");
  vm.runInNewContext(ts.transpileModule(source, { compilerOptions: { module: ts.ModuleKind.CommonJS } }).outputText, module);
  for (const [line, name, value, comment, edited] of [
    ["Width = 1280", "Width", "1280", "", "Width = NEW"],
    ["Width=1280  ", "Width", "1280", "", "Width=NEW  "],
    ["  Key = a b ; pixels", "Key", "a b", "pixels", "  Key = NEW ; pixels"],
    ["Color = #FFF", "Color", "#FFF", "", "Color = NEW"],
    ["Args = a=b", "Args", "a=b", "", "Args = NEW"],
    ["Key =", "Key", "", "", "Key =NEW"],
    ["just text", "", "just text", "", "NEW"],
  ]) {
    const part = module.exports.splitIniLine(line);
    assert.deepEqual([part.name, part.value, part.comment, `${part.before}NEW${part.after}`], [name, value, comment, edited], line);
    assert.equal(part.before + part.value + part.after, line);
  }
});

test("games are listed newest installed first, or by name", () => {
  const games = [["Hades", 1], ["Celeste", 3], ["Alice", 2]].map(([name, found]) => ({
    mod_id: name, mod_name: `${name} Fix`, app_name: name, steam_app_id: name, game_path: `/games/${name}`,
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: [], file_status: "not_detected",
    files_present: [], files_missing: [], installed_at: found,
  }));
  const render = renderGames({ steam_scan: { apps_scanned: 3, libraries_scanned: 1 }, catalogued_mods: 3, supported_games: games, warnings: [] });
  let tree = render();
  assert.deepEqual(titles(tree), ["Celeste", "Alice", "Hades"]);
  const sort = () => findElements(render(), "DialogButton").find((button) => ["Newest first", "By name"].includes(button.props["aria-label"]));
  assert.equal(sort().props.children, "🕒");
  sort().props.onClick();
  assert.equal(sort().props.children, "A-Z");
  tree = render();
  assert.deepEqual(titles(tree), ["Alice", "Celeste", "Hades"]);
});

const listed = (name, extra) => ({
  mod_id: name, mod_name: name, app_name: name, steam_app_id: name, game_path: `/games/${name}`, manual: false, source_kind: "archive",
  wine_dll_overrides: [], mod_files: [], file_status: "not_detected", files_present: [], files_missing: [], installed_at: 1, ...extra,
});
const scanned = (games) => ({
  steam_scan: { apps_scanned: games.length, libraries_scanned: 1 }, catalogued_mods: games.length, warnings: [], supported_games: games,
});
// The headings with their count, "Steam (1/2)", and the names on the cards, from top to bottom.
const names = (node) => (Array.isArray(node) ? node.flatMap(names)
  : !node || typeof node !== "object" ? []
    : node.type === "strong" ? [text(node)]
      : "aria-expanded" in node.props
        ? [`${text(node.props.children[1])} (${text(node.props.children[2])})`]
        : [node.props.label, node.props.children].flatMap(names));
const lines = (tree) => names(tree);
const heading = (tree, title) => findElements(tree, "DialogButton").find((button) => text(button).startsWith(title));
const find = async (render, query) => {
  findElements(render(), "DialogButton").find((button) => filterText(button) !== undefined).props.onClick();
  findElements(render.modal(), "TextField")[0].props.onChange({ currentTarget: { value: query } });
  render.modal().props.onOK();
  await new Promise((resolve) => setImmediate(resolve));
};

test("games are grouped: new version, Steam, custom; each group is sorted and counts what is shown", async () => {
  const render = renderGames(scanned([
    listed("Manual A", { manual: true, installed_at: 9 }), listed("Exe B", { matched_by_executable: true, installed_at: 8 }),
    listed("Steam C"), listed("Folder D", { steam_app_id: "custom", installed_at: 7 }), listed("Steam E", { installed_at: 2 }),
    listed("Update F", { file_status: "complete", update_available: true }), listed("Half G", { file_status: "partial", matched_by_executable: true }),
    listed("Start H", { needs_first_start: true }), listed("Shape I", { file_status: "complete", resolution_mismatch: { emulator: "Eden" } }),
  ]));
  assert.deepEqual(lines(render()), [
    "New version (2)", "Half G", "Update F", "Steam (1/5)", "Manual A", "Steam E", "Shape I", "Start H", "Steam C",
    "Custom (0/2)", "Exe B", "Folder D",
  ]);
  await find(render, "folder");
  assert.deepEqual(lines(render()), ["Custom (0/1)", "Folder D"]);
});

test("Steam and custom cards look alike: the background's strength and the name tell whether the mod is on", () => {
  const on = { file_status: "complete" };
  const render = renderGames(scanned([
    listed("Steam on", on), listed("Steam off"), listed("Exe on", { matched_by_executable: true, ...on }), listed("Exe off", { matched_by_executable: true }),
    listed("Exe update", { matched_by_executable: true, update_available: true, ...on }),
  ]));
  assert.deepEqual(lines(render()).filter((line) => line.endsWith(")")), ["New version (1)", "Steam (1/2)", "Custom (1/2)"]);
  const cards = findElements(render(), "div").filter((node) => node.props.className === "aar-section")
    .map((card) => [card.props.style.background, ...findElements(card, "strong").map((name) => [text(name), name.props.style.color])]);
  const [WHITE, GREY] = ["#dcdedf", "#8b929a"];
  assert.deepEqual(cards, [
    ["rgba(255, 255, 255, 0.055)", ["Exe update", WHITE]],
    ["rgba(255, 255, 255, 0.015)", ["Steam off", GREY]], ["rgba(255, 255, 255, 0.055)", ["Steam on", WHITE]],
    ["rgba(255, 255, 255, 0.015)", ["Exe off", GREY]], ["rgba(255, 255, 255, 0.055)", ["Exe on", WHITE]],
  ]);
});

test("the groups look alike, only the title of New version is yellow", () => {
  const render = renderGames(scanned([
    listed("Steam A"), listed("Exe B", { matched_by_executable: true }), listed("Manual C", { manual: true }), listed("New D", { update_available: true }),
  ]));
  const bars = findElements(render(), "DialogButton").filter((node) => "aria-expanded" in node.props);
  assert.deepEqual(bars.map((bar) => bar.props.style["--aar-text"]), ["#ffd84d", ...Array(2).fill("#dcdedf")]);
  const fills = bars.map((bar) => bar.props.style["--aar-fill"]);
  assert.deepEqual([fills[0], fills[0]], [fills[1], fills[2]]);
});

test("two presses before the list is drawn again both count", () => {
  const render = renderGames(scanned([listed("Steam A"), listed("Exe B", { matched_by_executable: true })]));
  const drawn = render();
  heading(drawn, "Steam").props.onClick();
  heading(drawn, "Custom").props.onClick();
  assert.deepEqual(lines(render()), ["Steam (0/1)", "Custom (0/1)"]);
  const folded = render();
  heading(folded, "Steam").props.onClick();
  heading(folded, "Steam").props.onClick();
  assert.deepEqual(lines(render()), ["Steam (0/1)", "Custom (0/1)"]);
});

test("a group folds at its heading, stays folded after a remount, and a search looks into it", async () => {
  const render = renderGames(scanned([listed("Steam A"), listed("Exe B", { matched_by_executable: true })]));
  assert.equal(heading(render(), "Steam").props["aria-expanded"], true);
  heading(render(), "Steam").props.onClick();
  assert.deepEqual(lines(render()), ["Steam (0/1)", "Custom (0/1)", "Exe B"]);
  assert.equal(heading(render(), "Steam").props["aria-expanded"], false);
  render.remount();
  assert.deepEqual(lines(render()), ["Steam (0/1)", "Custom (0/1)", "Exe B"]);
  await find(render, "steam");
  assert.deepEqual(lines(render()), ["Steam (0/1)", "Steam A"]);
  heading(render(), "Steam").props.onClick();
  assert.deepEqual(lines(render()), ["Steam (0/1)"], "what a search found folds too");
  await find(render, "steam a");
  assert.deepEqual(lines(render()), ["Steam (0/1)", "Steam A"], "a new search starts open");
  findElements(render(), "DialogButton").find((button) => text(button) === "Clear").props.onClick();
  assert.deepEqual(lines(render()), ["Steam (0/1)", "Custom (0/1)", "Exe B"], "the list is folded as before the search");
  heading(render(), "Steam").props.onClick();
  assert.deepEqual(lines(render()), ["Steam (0/1)", "Steam A", "Custom (0/1)", "Exe B"]);
});

test("the Scan button waits for the manual buttons switch; the status is one short line", async () => {
  const report = { steam_scan: { apps_scanned: 0, libraries_scanned: 1 }, catalogued_mods: 0, supported_games: [], warnings: [] };
  assert.ok(JSON.stringify(renderGames(report)()).includes("Scan for supported games"));
  const render = renderGames(report, { manualRefresh: false, runEffects: true });
  assert.equal(JSON.stringify(render(0, 0)).includes("Scan for supported games"), false);
  render(0, 1);
  await new Promise((resolve) => setTimeout(resolve, 10));
  const status = JSON.stringify(render(0, 1));
  assert.ok(status.includes("0 games · updated just now"), status);
  render.unmount();
});

test("the open game and its INI come back after the panel is remounted", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const game = {
    mod_id: "wo3", mod_name: "WO3 Fix", app_name: "WO3", steam_app_id: "1", game_path: "/games/WO3",
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: ["fix.ini"],
    file_status: "complete", files_present: ["fix.ini"], files_missing: [], ini_file: "fix.ini", log_files: [],
  };
  const report = { steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 1, supported_games: [game], warnings: [] };
  const render = renderGames(report, { runEffects: true, handlers: {
    get_mod_ini: async () => ({ ini_file: "fix.ini", content: "Width=1", exists: true }),
  } });
  const iniLoads = () => render.calls.filter((call) => call.name === "get_mod_ini").length;
  const edit = findElements(render(), "DialogButton").find((button) => JSON.stringify(button.props.children).includes("Edit"));
  edit.props.onClick();
  await tick();
  assert.equal(iniLoads(), 1);

  render.remount();
  render();
  await tick();
  assert.equal(iniLoads(), 2);
  assert.equal(findElements(render(), "EditableValue")[0].props.value, "1");
  render.unmount();
});

test("an INI that fails to load returns to the list, so a remount does not retry it forever", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const game = {
    mod_id: "wo3", mod_name: "WO3 Fix", app_name: "WO3", steam_app_id: "1", game_path: "/games/WO3",
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: ["fix.ini"],
    file_status: "complete", files_present: ["fix.ini"], files_missing: [], ini_file: "fix.ini", log_files: [],
  };
  const report = { steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 1, supported_games: [game], warnings: [] };
  const render = renderGames(report, { runEffects: true, handlers: {
    get_mod_ini: async () => { throw new Error("Game installation is no longer available"); },
  } });
  const iniLoads = () => render.calls.filter((call) => call.name === "get_mod_ini").length;
  const onList = () => JSON.stringify(render()).includes("Scan for supported games");
  const edit = findElements(render(), "DialogButton").find((button) => JSON.stringify(button.props.children).includes("Edit"));
  edit.props.onClick();
  await tick();
  assert.equal(iniLoads(), 1);
  assert.ok(onList());

  render.remount();
  render();
  await tick();
  assert.equal(iniLoads(), 1);
  assert.ok(onList());
  render.unmount();
});

test("an INI save refused by the backend returns to the list", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const game = {
    mod_id: "wo3", mod_name: "WO3 Fix", app_name: "WO3", steam_app_id: "1", game_path: "/games/WO3",
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: ["fix.ini"],
    file_status: "complete", files_present: ["fix.ini"], files_missing: [], ini_file: "fix.ini", log_files: [],
  };
  const report = { steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 1, supported_games: [game], warnings: [] };
  const saves = [];
  const render = renderGames(report, { handlers: {
    get_mod_ini: async () => ({ ini_file: "fix.ini", content: "Width=1", exists: true }),
    save_mod_ini: async (...args) => { saves.push(args); throw new Error("Mod INI no longer exists"); },
  } });
  const edit = findElements(render(), "DialogButton").find((button) => JSON.stringify(button.props.children).includes("Edit"));
  edit.props.onClick();
  await tick();
  findElements(render(), "EditableValue")[0].props.onCommit("2");
  await tick();
  assert.deepEqual(saves.map((args) => args.slice(2)), [["Width=2", "Width=1"]]);
  assert.ok(JSON.stringify(render()).includes("Scan for supported games"));
});

test("Update all applies every outdated mod and confirms each conflict by game", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const games = ["P5R", "WO3", "DMC5"].map((name, index) => ({
    mod_id: name.toLowerCase(), mod_name: `${name} Fix`, app_name: name, steam_app_id: String(index + 1),
    game_path: `/games/${name}`, manual: false, source_kind: "archive", wine_dll_overrides: ["dinput8=n,b"],
    mod_files: ["fix.asi"], file_status: "complete", files_present: ["fix.asi"], files_missing: [],
    update_available: index < 2,
  }));
  const report = { steam_scan: { apps_scanned: 3, libraries_scanned: 1 }, catalogued_mods: 3, supported_games: games, warnings: [] };
  const updateButton = (tree) => findElements(tree, "DialogButton").find((button) =>
    JSON.stringify(button.props.children).includes("Update all mods"));
  assert.equal(updateButton(renderGames({ ...report, supported_games: [games[2]] })()), undefined);

  const render = renderGames(report, {
    apply: async (id, _path, _applied, replace) =>
      id === "p5r" && replace === null ? { conflicting_files: ["fix.ini"] }
        : { conflicting_files: [], ini_adjustment_warning: id === "wo3" ? "Could not adjust fix.ini" : undefined },
  });
  const button = updateButton(render());
  assert.ok(JSON.stringify(button.props.children).includes("(2)"));
  const running = button.props.onClick();
  await tick();
  assert.ok(JSON.stringify(render.modal().props.strTitle).includes("P5R"));
  render.remount();
  assert.equal(updateButton(render()), undefined);
  assert.ok(JSON.stringify(render()).includes("1/2: P5R"));
  const scan = findElements(render(), "DialogButton").find((item) => JSON.stringify(item.props.children).includes("Scan for"));
  assert.equal(scan.props.disabled, true);
  assert.ok(findElements(render(), "ToggleField").every((toggle) => toggle.props.disabled));
  render.modal().props.onOK();
  // The panel reloaded while P5R's dialog was open, so WO3's INI note comes as a dialog, and Update all waits for it.
  for (let i = 0; i < 50 && render.modal().props.strTitle !== "WO3"; i++) await tick();
  assert.deepEqual([render.modal().props.strTitle, render.modal().props.strDescription], ["WO3", "Could not adjust fix.ini"]);
  let finished = false;
  running.then(() => { finished = true; });
  await tick();
  assert.equal(finished, false);
  render.closeModal();
  await running;

  const applies = render.calls.filter((call) => call.name === "set_mod_applied").map((call) => Array.from(call.args));
  assert.deepEqual(applies, [
    ["p5r", "/games/P5R", true, null, null],
    ["p5r", "/games/P5R", true, true, null],
    ["wo3", "/games/WO3", true, null, null],
  ]);
  assert.equal(render.calls.filter((call) => call.name === "scan_supported_games").length, 1);
});

test("offline mode is asked about once: leaving it goes on, keeping it ends Update all", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const games = ["One", "Two"].map((name) => listed(name, { file_status: "complete", update_available: true }));
  for (const [answer, applies, finished] of [["onOK", 3, 2], ["onCancel", 1, 0]]) {
    let offline = true;
    let applied = 0;
    const render = renderGames(scanned(games), {
      apply: async () => {
        if (!offline) applied += 1;
        return offline ? { applied: false, conflicting_files: [], offline: true } : { conflicting_files: [] };
      },
      handlers: { set_offline_mode: async (on) => { offline = on; return { offline_mode: on }; } },
    });
    const running = findElements(render(), "DialogButton").find((button) => JSON.stringify(button.props.children).includes("Update all mods")).props.onClick();
    for (let i = 0; i < 20; i++) await tick();
    assert.equal(render.modal().props.strTitle, "Offline mode");
    render.modal().props[answer]();
    await running;
    assert.deepEqual([render.calls.filter((call) => call.name === "set_mod_applied").length, applied], [applies, finished]);
    assert.equal(offline, answer === "onCancel");
  }
});

test("a card with a new version has an Update button, which asks before settings are reset", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const game = listed("Fix", { file_status: "complete", update_available: true, mod_version: "1.1.0" });
  const update = (render) => findElements(render(), "DialogButton").find((button) => button.props.children === "Update to v1.1.0");
  assert.equal(update(renderGames(scanned([{ ...game, update_available: false }]))), undefined);
  for (const answer of ["onCancel", "onOK"]) {
    const render = renderGames(scanned([game]), {
      apply: async (_id, _path, _applied, replace) => (replace === null ? { conflicting_files: ["fix.ini"], lost_settings: ["FOV = 1.2"] } : { conflicting_files: [] }),
    });
    update(render).props.onClick();
    for (let i = 0; i < 20; i++) await tick();
    const modal = render.modal();
    assert.ok(text(modal.props.strTitle).includes("Update to v1.1.0?"));
    assert.ok(text(expand(modal)).includes("FOV = 1.2"));
    modal.props[answer]();
    for (let i = 0; i < 20; i++) await tick();
    const applies = render.calls.filter((call) => call.name === "set_mod_applied").map((call) => call.args[3]);
    assert.deepEqual(applies, answer === "onOK" ? [null, true] : [null], "Cancel leaves everything as it is");
  }
});

test("a long path keeps its start and its end, which tell two installs apart", () => {
  const render = renderGames(scanned([
    listed("Same", { steam_app_id: "1", game_path: "/home/deck/.local/share/Steam/steamapps/common/Same" }),
    listed("Same", { steam_app_id: "1", game_path: "/run/media/deck/card/steamapps/common/Same" }),
    listed("Same", { steam_app_id: "1", game_path: "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Same Game: Remastered" }),
  ]));
  const shown = text(render());
  for (const path of ["/home/deck/\u2026/common/Same", "/run/media/deck/card/steamapps/common/Same", "C:\\Program Files (x86)\\\u2026\\Same Game: Remastered"]) assert.ok(shown.includes(path), path);
});

test("Apply all switches each card on in turn, with every dialog its card would show", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const base = {
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: ["fix.asi"],
    file_status: "not_detected", files_present: [], files_missing: ["fix.asi"],
  };
  const game = (name, extra = {}) => ({
    ...base, mod_id: name.toLowerCase(), mod_name: `${name} Fix`, app_name: name,
    steam_app_id: name, game_path: `/games/${name}`, ...extra,
  });
  const games = [
    game("Fresh"),
    game("Outdated", { file_status: "complete", files_present: ["fix.asi"], files_missing: [], update_available: true }),
    game("Manual", { manual: true }),
    game("Unchosen", { ambiguity_group: "pick", game_path: "/games/Shared" }),
    game("Unchosen2", { ambiguity_group: "pick", game_path: "/games/Shared" }),
    game("NoZip", { download_page: "https://example.com" }),
    game("FoundByExe", { matched_by_executable: true }),
    game("Offline", { offline_only: true }),
    game("Partial", { file_status: "partial", files_present: ["fix.asi"], files_missing: ["fix.ini"] }),
  ];
  games.forEach((entry, index) => { entry.installed_at = 1000 - index; });
  const render = renderGames({ steam_scan: { apps_scanned: 9, libraries_scanned: 1 }, catalogued_mods: 9, supported_games: games, warnings: [] });
  const applies = () => render.calls.filter((call) => call.name === "set_mod_applied").map((call) => call.args[0]);
  const button = () => findElements(render(), "DialogButton").find((item) => JSON.stringify(item.props.children).includes(" mods"));
  const modalTitled = async (title) => {
    for (let i = 0; i < 50 && !JSON.stringify(render.modal().props.strTitle).includes(title); i++) await tick();
    return render.modal();
  };
  assert.ok(JSON.stringify(button().props.children).includes("Apply 5 and update 1 mods"));

  let running = button().props.onClick();
  const list = await modalTitled("Apply mods to these games (6)?");
  assert.equal(list.props.strDescription, "Outdated (Update)\nPartial\nFresh\nUnchosen\nOffline\nFoundByExe");
  list.props.onCancel();
  await running;
  assert.deepEqual(applies(), []);

  running = button().props.onClick();
  (await modalTitled("Apply mods to these games")).props.onOK();
  const chooser = await modalTitled("Select the game for");
  findElements(chooser, "DialogCheckbox")[0].props.onChange(true);
  render.modal().props.onOK();
  (await modalTitled("Offline play only")).props.onCancel();
  await running;
  assert.deepEqual(applies(), ["outdated", "partial", "fresh", "unchosen", "foundbyexe"]);
});

test("the name filter keeps matching games and can be cleared", async () => {
  const games = ["Dead Cells", "Persona 4 Golden", "Persona 5 Royal"].map((name, index) => ({
    mod_id: `mod${index}`, mod_name: `${name} Fix`, app_name: name, steam_app_id: String(100 + index),
    game_path: `/games/${index}`, manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: [],
    file_status: "not_detected", files_present: [], files_missing: [],
  }));
  const render = renderGames({
    steam_scan: { apps_scanned: 3, libraries_scanned: 1 }, catalogued_mods: 3, supported_games: games, warnings: [],
  });
  const filterButton = (tree) => findElements(tree, "DialogButton").find((button) => filterText(button) !== undefined);
  let tree = render();
  assert.deepEqual(titles(tree), ["Dead Cells", "Persona 4 Golden", "Persona 5 Royal"]);

  filterButton(tree).props.onClick();
  findElements(render.modal(), "TextField")[0].props.onChange({ currentTarget: { value: "  PERSONA 5 " } });
  render.modal().props.onOK();
  await new Promise((resolve) => setImmediate(resolve));
  tree = render();
  assert.deepEqual(titles(tree), ["Persona 5 Royal"]);
  assert.equal(filterText(filterButton(tree)), "PERSONA 5");
  assert.ok(JSON.stringify(tree).includes("Showing 1 of 3 games."));

  findElements(tree, "DialogButton").find((button) => button.props.children === "Clear").props.onClick();
  tree = render();
  assert.equal(titles(tree).length, 3);
  assert.equal(filterText(filterButton(tree)), "Filter games by name");
});

test("excluded games stay out of the list and of Apply all", async () => {
  const games = ["Dead Cells", "Hades", "Sanabi"].map((name, index) => ({
    mod_id: `mod${index}`, mod_name: `${name} Fix`, app_name: name, steam_app_id: String(100 + index),
    game_path: `/games/${index}`, manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: [],
    file_status: "not_detected", files_present: [], files_missing: [], excluded: index === 1,
  }));
  const render = renderGames({
    steam_scan: { apps_scanned: 3, libraries_scanned: 1 }, catalogued_mods: 3, supported_games: games, warnings: [],
  });
  const tree = render();
  assert.deepEqual(titles(tree), ["Dead Cells", "Sanabi"]);
  assert.ok(JSON.stringify(tree).includes("Apply all mods (2)"));
});

test("the line above the list tells how many games are excluded, and says nothing when there are none", async () => {
  const line = async (games) => {
    const render = renderGames(undefined, {
      runEffects: true, manualRefresh: false, handlers: { get_cached_scan: async () => ({ report: scanned(games), scanned_at: new Date().toISOString() }) },
    });
    render();
    await flush();
    const shown = text(render());
    render.unmount();
    return shown;
  };
  assert.ok((await line([listed("Dead Cells"), listed("Hades", { excluded: true })])).startsWith("1 games · 1 excluded · updated just now"));
  assert.ok((await line([listed("Dead Cells")])).startsWith("1 games · updated just now"));
});

const press = (render, label) => findElements(render(), "DialogButton").find((button) => text(button).startsWith(label)).props.onClick();
/** The Excluded games box in Settings; `null` for saved is what it gets while the settings load. The saved list and what the last scan found reach it separately. */
const openExcluded = async (report, handlers = {}, saved = []) => {
  const done = { changed: 0, errors: [] };
  const props = {
    saved: saved ?? undefined, disabled: false, onError: (title, error) => done.errors.push([title, error.message]),
    onChanged: async () => { done.changed += 1; props.saved = [...props.saved]; },
  };
  const render = renderGames(report, {
    runEffects: true, section: { name: "ExcludedGamesSection", props },
    handlers: { get_cached_scan: async () => ({ report, scanned_at: "2026-12-22T00:00:00Z" }), exclude_game: async () => ({}), include_game: async () => ({}), ...handlers },
  });
  render();
  await flush();
  return Object.assign(render, { done, called: (name) => render.calls.filter((call) => call.name === name).map((call) => [...call.args]) });
};

test("Settings lists every excluded game: by the user, by default, and those not on this device now; each can be included", async () => {
  const games = [listed("Dead Cells"), listed("HADES", { excluded: true }), listed("Offline", { excluded: true, offline_only: true })];
  const render = await openExcluded(scanned(games), {}, [["steam:HADES", "HADES"], ["steam:9", "On the SD card"]]);
  assert.ok(text(render()).startsWith("Excluded games3"));
  const rows = () => findElements(render(), "DialogButton").filter((button) => text(button) === "Include");
  assert.deepEqual(["Hades", "Offline", "On the SD card"].map((name) => text(render()).includes(name)), [true, true, true]);
  assert.ok(!text(render()).includes("Dead Cells"));
  assert.equal(rows().length, 3);
  for (const row of rows()) await row.props.onClick();
  await flush();
  assert.deepEqual(render.called("include_game"), [["steam:HADES"], ["steam:Offline"], ["steam:9"]]);
  assert.equal(render.done.changed, 3);
  render.unmount();
});

test("the last scan is read once while the settings are still loading", async () => {
  const render = await openExcluded(scanned([listed("Dead Cells")]), {}, null);
  for (let redraw = 0; redraw < 3; redraw++) {
    render();
    await flush();
  }
  assert.equal(render.called("get_cached_scan").length, 1);
  render.unmount();
});

test("the Excluded games box is there with nothing excluded, and a failed change is reported", async () => {
  const render = await openExcluded(scanned([listed("Dead Cells")]), { exclude_game: async () => { throw new Error("settings are read-only"); } });
  assert.ok(text(render()).startsWith("Excluded gamesChoose gamesThis plugin"));
  press(render, "Choose games");
  const toggle = () => findElements(render.modal(), "ToggleField")[0].props;
  toggle().onChange(true);
  assert.equal(toggle().checked, true);
  await flush();
  assert.equal(toggle().checked, false, "the switch goes back");
  assert.deepEqual([render.done.errors, render.done.changed], [[["Could not change the excluded games", "settings are read-only"]], 0]);
  render.unmount();
});

test("scan warnings stay off the Games tab: they are in the log", () => {
  const render = renderGames({ ...scanned([listed("Hades")]), warnings: ["No Brotato.exe"] });
  assert.ok(!text(render()).includes("Brotato"));
});

test("the excluded games list saves each switch at once and lists excluded games first", async () => {
  const render = await openExcluded(scanned([listed("Dead Cells"), listed("Hades", { excluded: true }), listed("Sanabi")]));
  press(render, "Choose games");
  const toggles = () => findElements(render.modal(), "ToggleField");
  const shown = () => toggles().map((toggle) => [toggle.props.label, toggle.props.checked]);
  assert.equal(render.modal().props.strOKButtonText, "Close");
  assert.deepEqual(shown(), [["Hades", true], ["Dead Cells", false], ["Sanabi", false]]);
  toggles()[1].props.onChange(true);
  toggles()[0].props.onChange(false);
  await flush();
  assert.deepEqual([render.called("exclude_game"), render.called("include_game")], [[["Dead Cells", "/games/Dead Cells", "Dead Cells"]], [["steam:Hades"]]]);
  assert.deepEqual(shown(), [["Hades", false], ["Dead Cells", true], ["Sanabi", false]]);
  render.unmount();
});

test("the excluded games list can be searched, and a switch still belongs to its game", async () => {
  const render = await openExcluded(scanned([listed("Dead Cells"), listed("Hades"), listed("Sanabi")]));
  press(render, "Choose games");
  const type = (value) => findElements(render.modal(), "TextField")[0].props.onChange({ currentTarget: { value } });
  const shown = () => findElements(render.modal(), "ToggleField").map((toggle) => [toggle.props.label, toggle.props.checked]);
  type("had");
  assert.deepEqual(shown(), [["Hades", false]]);
  findElements(render.modal(), "ToggleField")[0].props.onChange(true);
  await new Promise((resolve) => setTimeout(resolve, 10));
  assert.equal(render.calls.find((call) => call.name === "exclude_game").args[2], "Hades");
  type("halo");
  assert.deepEqual(shown(), []);
  assert.ok(text(expand(render.modal())).includes('No games match "halo".'));
  type("");
  assert.deepEqual(shown(), [["Dead Cells", false], ["Hades", true], ["Sanabi", false]]);
});

test("the excluded games list shows the folder of games that share a name", async () => {
  const games = [["Hades", "100", "/steam/Hades"], ["Hades", "custom", "/games/Hades"], ["Sanabi", "102", "/steam/Sanabi"]]
    .map(([name, app, path], index) => ({
      mod_id: `mod${index}`, mod_name: `${name} Fix`, app_name: name, steam_app_id: app, game_path: path, manual: false,
      source_kind: "archive", wine_dll_overrides: [], mod_files: [], file_status: "not_detected",
      files_present: [], files_missing: [], excluded: index === 2,
    }));
  const report = { steam_scan: { apps_scanned: 3, libraries_scanned: 1 }, catalogued_mods: 3, supported_games: games, warnings: [] };
  const render = await openExcluded(report);
  press(render, "Choose games");
  assert.deepEqual(findElements(render.modal(), "ToggleField").map((toggle) => [toggle.props.label, toggle.props.description]),
    [["Sanabi", undefined], ["Hades", "/steam/Hades"], ["Hades", "/games/Hades"]]);
});

test("showing a hidden game again reloads the list without asking for a scan", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const game = {
    mod_id: "mod0", mod_name: "Dead Cells Fix", app_name: "Dead Cells", steam_app_id: "100", game_path: "/games/0",
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: [], file_status: "not_detected",
    files_present: [], files_missing: [], excluded: true,
  };
  const report = { steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 1, supported_games: [game], warnings: [] };
  const shown = { ...report, supported_games: [{ ...game, excluded: false }] };
  let saved = report;
  const render = renderGames(report, {
    runEffects: true,
    handlers: { get_cached_scan: async () => ({ report: saved, scanned_at: "2026-12-22T00:00:00Z" }) },
  });
  assert.deepEqual(titles(render()), []);
  await tick();
  assert.deepEqual(titles(render()), []);
  saved = shown;
  render(1);
  await tick();
  const tree = render(1);
  assert.deepEqual(titles(tree), ["Dead Cells"]);
  assert.equal(JSON.stringify(tree).includes("Press Scan to refresh"), false);
  assert.equal(render.calls.filter((call) => call.name === "scan_supported_games").length, 0);
  render.unmount();
});

test("two installs of one game are two cards, each showing its folder", () => {
  const copy = (path) => ({
    mod_id: "mhr", mod_name: "MH Rise Fix", app_name: "MONSTER HUNTER RISE", steam_app_id: "1446780", game_path: path,
    manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: [], file_status: "not_detected",
    files_present: [], files_missing: [],
  });
  const single = { ...copy("/games/Hades"), mod_id: "hades", app_name: "Hades", steam_app_id: "1145360" };
  const render = renderGames({
    steam_scan: { apps_scanned: 3, libraries_scanned: 2 }, catalogued_mods: 2, warnings: [],
    supported_games: [copy("/Bottles/Steam/MonsterHunterRise"), copy("/Bottles/Preview/MonsterHunterRise"), single],
  });
  const text = JSON.stringify(render());
  assert.ok(text.includes("/Bottles/Steam/MonsterHunterRise") && text.includes("/Bottles/Preview/MonsterHunterRise"));
  assert.equal(text.includes("/games/Hades"), false);
  assert.ok(text.includes("Apply all mods (3)"));
});

test("Apply all offers an open choice as one plain item and stays on the list after a manual pick", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const base = {
    source_kind: "archive", wine_dll_overrides: [], mod_files: ["fix.asi"], manual: false,
    file_status: "not_detected", files_present: [], files_missing: ["fix.asi"],
  };
  const candidate = (name, group, extra = {}) => ({
    ...base, mod_id: name.toLowerCase(), mod_name: `${name} Fix`, app_name: group, steam_app_id: group,
    game_path: `/games/${group}`, ambiguity_group: group, ...extra,
  });
  const games = [
    candidate("Updated", "First", { file_status: "complete", files_present: ["fix.asi"], files_missing: [], update_available: true }),
    candidate("NoZip", "First", { download_page: "https://example.com" }),
    candidate("NoZip2", "Second", { download_page: "https://example.com" }),
    candidate("Manual", "Second", { manual: true }),
  ];
  const render = renderGames({ steam_scan: { apps_scanned: 2, libraries_scanned: 1 }, catalogued_mods: 4, supported_games: games, warnings: [] });
  const modalTitled = async (title) => {
    for (let i = 0; i < 50 && !JSON.stringify(render.modal().props.strTitle).includes(title); i++) await tick();
    return render.modal();
  };
  const button = findElements(render(), "DialogButton").find((item) => JSON.stringify(item.props.children).includes(" mods"));
  assert.ok(JSON.stringify(button.props.children).includes("Apply all mods (2)"));
  const running = button.props.onClick();
  const list = await modalTitled("Apply mods to these games (2)?");
  assert.equal(list.props.strDescription, "First\nSecond");
  list.props.onCancel();
  await running;

  const second = renderGames({ steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 2, supported_games: games.slice(2), warnings: [] });
  const secondButton = findElements(second(), "DialogButton").find((item) => JSON.stringify(item.props.children).includes(" mods"));
  const secondRun = secondButton.props.onClick();
  for (let i = 0; i < 50 && !JSON.stringify(second.modal().props.strTitle).includes("Apply mods"); i++) await tick();
  second.modal().props.onOK();
  for (let i = 0; i < 50 && !JSON.stringify(second.modal().props.strTitle).includes("Select the game for"); i++) await tick();
  findElements(second.modal(), "DialogCheckbox")[1].props.onChange(true);
  second.modal().props.onOK();
  await secondRun;
  assert.equal(second.calls.some((call) => call.name === "get_mod_readme"), false);
  assert.equal(second.calls.some((call) => call.name === "set_mod_applied"), false);
});

test("Apply all shows each folder game's launch-option note one at a time", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const games = ["One", "Two"].map((name) => ({
    mod_id: name.toLowerCase(), mod_name: `${name} Fix`, app_name: name, steam_app_id: "custom", game_path: `/games/${name}`,
    manual: false, source_kind: "archive", wine_dll_overrides: ["dinput8=n,b"], mod_files: ["fix.asi"],
    file_status: "not_detected", files_present: [], files_missing: ["fix.asi"],
  }));
  const render = renderGames({ steam_scan: { apps_scanned: 0, libraries_scanned: 0 }, catalogued_mods: 2, supported_games: games, warnings: [] });
  const applies = () => render.calls.filter((call) => call.name === "set_mod_applied").map((call) => call.args[0]);
  const button = findElements(render(), "DialogButton").find((item) => JSON.stringify(item.props.children).includes(" mods"));
  const running = button.props.onClick();
  for (let i = 0; i < 50 && !JSON.stringify(render.modal().props.strTitle).includes("Apply mods"); i++) await tick();
  render.modal().props.onOK();
  for (let i = 0; i < 50 && applies().length < 1; i++) await tick();
  for (let i = 0; i < 20; i++) await tick();
  assert.deepEqual(applies(), ["one"]);
  render.closeModal();
  for (let i = 0; i < 50 && applies().length < 2; i++) await tick();
  assert.deepEqual(applies(), ["one", "two"]);
  for (let i = 0; i < 20; i++) await tick();
  render.closeModal();
  await running;
});

test("games from a game folder never touch Steam launch options", async () => {
  const game = {
    mod_id: "folder-mod", mod_name: "Folder mod", app_name: "Folder Game", steam_app_id: "custom",
    game_path: "/games/Folder Game", manual: false, source_kind: "archive", wine_dll_overrides: ["dinput8=n,b"],
    mod_files: ["fix.asi"], file_status: "not_detected", files_present: [], files_missing: ["fix.asi"],
    matched_by_executable: true,
  };
  const render = renderGames({
    steam_scan: { apps_scanned: 0, libraries_scanned: 0 }, catalogued_mods: 1, supported_games: [game], warnings: [],
  });
  const tree = render();
  assert.equal(tags(tree), "Folder");
  findElements(tree, "ToggleField")[0].props.onChange(true);
  await new Promise((resolve) => setTimeout(resolve, 10));
  let modal = render.modal();
  assert.equal(modal.props.strTitle, "Set this launch option");
  assert.match(modal.props.strDescription, /not in Steam/);
  assert.doesNotMatch(modal.props.strDescription, /WINEDLLOVERRIDES/);
  assert.ok(JSON.stringify(modal).includes('WINEDLLOVERRIDES=\\"dinput8=n,b\\" %command%'));
  assert.deepEqual(render.calls.find((call) => call.name === "set_mod_applied").args.slice(0, 3),
    ["folder-mod", "/games/Folder Game", true]);

  findElements(render(), "ToggleField")[0].props.onChange(false);
  await new Promise((resolve) => setTimeout(resolve, 10));
  modal = render.modal();
  assert.equal(modal.props.strTitle, "Mod files removed");
  assert.match(modal.props.strDescription, /you can remove it now/);
});
