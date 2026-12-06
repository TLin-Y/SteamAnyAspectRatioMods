const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const vm = require("node:vm");
const ts = require("typescript");
const i18n = require("./i18n_stub.cjs");

const src = path.join(__dirname, "..", "src");

function renderGames(report, options = {}) {
  const gameStates = [report];
  const modalStates = [];
  let states = gameStates;
  let hook = 0;
  let modal;
  const calls = [];
  const cleanups = [];
  let choice;
  const element = (type, props) => ({ type, props: props || {} });
  const react = {
    Fragment: "Fragment",
    useState(initial) {
      const index = hook++;
      const currentStates = states;
      if (!(index in currentStates)) currentStates[index] = initial;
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
      states[index] = deps;
      const cleanup = effect();
      if (typeof cleanup === "function") cleanups.push(cleanup);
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
      if (name === "get_mod_readme") return { title: "ReadMe", content: "Manual instructions" };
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
  const GamesTab = load(path.join(src, "components", "views", "GamesTab.tsx")).default;
  const render = (dataRevision = 0) => {
    states = gameStates;
    hook = 0;
    return expand(GamesTab({ dataRevision }));
  };
  render.modal = () => {
    states = modalStates;
    hook = 0;
    return typeof modal.node.type === "function" ? modal.node.type(modal.node.props) : modal.node;
  };
  render.closeModal = () => modal.options?.fnOnClose?.();
  render.calls = calls;
  render.unmount = () => cleanups.splice(0).forEach((cleanup) => cleanup());
  // Steam unmounts the panel while a dialog is open: React state starts over, modules stay loaded.
  render.remount = () => {
    render.unmount();
    gameStates.length = 0;
    gameStates[0] = report;
  };
  return render;
}

// Render child function components so assertions see the whole tree.
function expand(node) {
  if (!node || typeof node !== "object") return node;
  if (Array.isArray(node)) return node.map(expand);
  if (typeof node.type === "function") return expand(node.type(node.props));
  const children = node.props?.children;
  return children === undefined ? node : { ...node, props: { ...node.props, children: expand(children) } };
}

function findElements(node, type) {
  if (!node || typeof node !== "object") return [];
  if (Array.isArray(node)) return node.flatMap((child) => findElements(child, type));
  if (typeof node.type === "function") return findElements(node.type(node.props), type);
  return [
    ...(node.type === type ? [node] : []),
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
    assert.ok(JSON.stringify(findElements(tree, "strong")).includes("(.exe)"));
    assert.ok(!JSON.stringify(tree).includes("By Exe"));
    assert.ok(!JSON.stringify(tree).includes("Choose game to manage"));
    assert.ok(findElements(tree, "div").some((node) =>
      typeof node.props.children === "string" && node.props.children.includes("Found 1 supported games."),
    ));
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
    assert.ok(JSON.stringify(findElements(tree, "strong")).includes("(.exe)"));
    assert.equal(findElements(tree, "DialogButton").filter((button) => button.props.children !== "Filter games by name").length, 2);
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
  for (const keep of [true, false]) {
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
        preserve === null ? { conflicting_files: ["fix.ini"] }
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
      findElements(render(), "ButtonItem").find((button) => button.props.children === "Back to games").props.onClick();
    }
    const reset = findElements(render(), "ButtonItem").find((button) => button.props.children === "Clear game choice");
    assert.ok(reset);
    reset.props.onClick();
    await new Promise((resolve) => setImmediate(resolve));
    assert.equal(render.calls.filter((call) => call.name === "set_mod_applied" && !call.args[2]).length, 0);
    assert.ok(!JSON.stringify(render()).includes("Selected fix: "));
    findElements(render(), "ToggleField")[0].props.onChange(true);
    assert.equal(findElements(render.modal(), "DialogCheckbox").length, 1);
  }
});

test("one Log button shares the Apply row and displays all logs", async () => {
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
      assert.equal(button.props.style.flex, "0 0 22%");
      assert.equal(button.props.style.maxWidth, "25%");
      assert.equal(button.props.style.minWidth, 0);
      const row = findElements(tree, "PanelSectionRow").find((item) =>
        findElements(item, "DialogButton").includes(button),
      );
      assert.equal(findElements(row, "ToggleField").length, 1);
      assert.equal(findElements(tree, "DialogButton").filter((item) => item.props.children === "Log").length, 1);
      button.props.onClick();
      await new Promise((resolve) => setImmediate(resolve));
      const logView = render();
      assert.equal(findElements(logView, "pre").length, logFiles.length);
      assert.ok(findElements(logView, "pre").every((node) => node.props.children === "sample log"));
      assert.ok(JSON.stringify(logView).includes("last 256 KiB"));
      assert.deepEqual(render.calls.filter((call) => call.name === "get_mod_log").map((call) => call.args[2]), logFiles);
    }
  }
});

test("partial status updates the Apply label after scanning", async () => {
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
    assert.equal(findElements(render(), "ToggleField")[0].props.label, "Apply");
    report.supported_games = [{ ...game, file_status: "partial", files_present: ["Fix.ini"], files_missing: ["Fix.asi"] }];
    findElements(render(), "ButtonItem").find((button) => button.props.children === "Scan for supported games").props.onClick();
    await new Promise((resolve) => setImmediate(resolve));
    const tree = render();
    assert.equal(findElements(tree, "ToggleField")[0].props.label, "Apply *");
    assert.equal(findElements(tree, "ToggleField")[0].props.checked, false);
    assert.ok(JSON.stringify(tree).includes("* Incomplete"));
    report.supported_games = [{ ...game, file_status: "not_detected", files_present: [], files_missing: game.mod_files }];
    findElements(render(), "ButtonItem").find((button) => button.props.children === "Scan for supported games").props.onClick();
    await new Promise((resolve) => setImmediate(resolve));
    assert.equal(findElements(render(), "ToggleField")[0].props.label, "Apply");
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
  assert.equal(findElements(tree, "pre")[0].props.children, "other log");
});

test("manual fix logs share the manual install row", async () => {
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
  assert.equal(button.props.style.maxWidth, "25%");
  const row = findElements(tree, "PanelSectionRow").find((item) => findElements(item, "DialogButton").includes(button));
  assert.ok(JSON.stringify(row).includes("Manual install"));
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

  fields()[0].props.onCommit("Width=3");
  await tick();
  assert.deepEqual(saves, ["Width=3\nHeight=2"]);

  fields()[1].props.onCommit("Height=4");
  await tick();
  assert.equal(saves.length, 1, "a second save waits for the first");

  finishSave();
  await new Promise((resolve) => setTimeout(resolve, 10));
  assert.deepEqual(saves, ["Width=3\nHeight=2", "Width=3\nHeight=4"]);
  finishSave();
  await new Promise((resolve) => setTimeout(resolve, 10));
  assert.ok(JSON.stringify(render()).includes("Configuration saved."));
});

test("catalog or settings changes never rescan; they ask for a manual scan", async () => {
  const tick = () => new Promise((resolve) => setImmediate(resolve));
  const report = { steam_scan: { apps_scanned: 1, libraries_scanned: 1 }, catalogued_mods: 0, supported_games: [], warnings: [] };
  const render = renderGames(report, { runEffects: true });
  const hint = (tree) => JSON.stringify(tree).includes("Press Scan to refresh");
  const scans = () => render.calls.filter((call) => call.name === "scan_supported_games").length;

  assert.equal(hint(render(0)), false);
  render(1);
  await tick();
  assert.equal(scans(), 0);
  assert.equal(hint(render(1)), true);

  const scan = findElements(render(1), "ButtonItem").find((button) => JSON.stringify(button.props.children).includes("Scan for"));
  await scan.props.onClick();
  assert.equal(scans(), 1);
  assert.equal(hint(render(1)), false);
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
  assert.equal(findElements(render(), "EditableValue")[0].props.value, "Width=1");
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
  findElements(render(), "EditableValue")[0].props.onCommit("Width=2");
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
  const updateButton = (tree) => findElements(tree, "ButtonItem").find((button) =>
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
  const scan = findElements(render(), "ButtonItem").find((item) => JSON.stringify(item.props.children).includes("Scan for"));
  assert.equal(scan.props.disabled, true);
  assert.ok(findElements(render(), "ToggleField").every((toggle) => toggle.props.disabled));
  render.modal().props.onOK();
  await running;

  const applies = render.calls.filter((call) => call.name === "set_mod_applied").map((call) => Array.from(call.args));
  assert.deepEqual(applies, [
    ["p5r", "/games/P5R", true, null, null],
    ["p5r", "/games/P5R", true, true, null],
    ["wo3", "/games/WO3", true, null, null],
  ]);
  assert.equal(render.calls.filter((call) => call.name === "scan_supported_games").length, 1);
  // The panel reloaded while P5R's dialog was open, so WO3's INI note comes as a dialog.
  assert.deepEqual([render.modal().props.strTitle, render.modal().props.strDescription], ["WO3", "Could not adjust fix.ini"]);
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
  const render = renderGames({ steam_scan: { apps_scanned: 9, libraries_scanned: 1 }, catalogued_mods: 9, supported_games: games, warnings: [] });
  const applies = () => render.calls.filter((call) => call.name === "set_mod_applied").map((call) => call.args[0]);
  const button = () => findElements(render(), "ButtonItem").find((item) => JSON.stringify(item.props.children).includes(" mods"));
  const modalTitled = async (title) => {
    for (let i = 0; i < 50 && !JSON.stringify(render.modal().props.strTitle).includes(title); i++) await tick();
    return render.modal();
  };
  assert.ok(JSON.stringify(button().props.children).includes("Apply 5 and update 1 mods"));

  let running = button().props.onClick();
  const list = await modalTitled("Apply mods to these games (6)?");
  assert.equal(list.props.strDescription, "Fresh\nOutdated (Update)\nUnchosen\nFoundByExe\nOffline\nPartial");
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
  assert.deepEqual(applies(), ["fresh", "outdated", "unchosen", "foundbyexe", "partial"]);
});

test("the name filter keeps matching games with their list numbers and can be cleared", async () => {
  const games = ["Dead Cells", "Persona 4 Golden", "Persona 5 Royal"].map((name, index) => ({
    mod_id: `mod${index}`, mod_name: `${name} Fix`, app_name: name, steam_app_id: String(100 + index),
    game_path: `/games/${index}`, manual: false, source_kind: "archive", wine_dll_overrides: [], mod_files: [],
    file_status: "not_detected", files_present: [], files_missing: [],
  }));
  const render = renderGames({
    steam_scan: { apps_scanned: 3, libraries_scanned: 1 }, catalogued_mods: 3, supported_games: games, warnings: [],
  });
  const titles = (tree) => findElements(tree, "strong").map((node) => node.props.children.slice(0, 2).join(""));
  const filterButton = (tree) => findElements(tree, "DialogButton")
    .find((button) => String(button.props.children).startsWith("Filter"));
  let tree = render();
  assert.deepEqual(titles(tree), ["1. Dead Cells", "2. Persona 4 Golden", "3. Persona 5 Royal"]);

  filterButton(tree).props.onClick();
  findElements(render.modal(), "TextField")[0].props.onChange({ currentTarget: { value: "  PERSONA 5 " } });
  render.modal().props.onOK();
  await new Promise((resolve) => setImmediate(resolve));
  tree = render();
  assert.deepEqual(titles(tree), ["3. Persona 5 Royal"]);
  assert.equal(filterButton(tree).props.children, "Filter: PERSONA 5");
  assert.ok(JSON.stringify(tree).includes("Showing 1 of 3 games."));

  findElements(tree, "DialogButton").find((button) => button.props.children === "Clear").props.onClick();
  tree = render();
  assert.equal(titles(tree).length, 3);
  assert.equal(filterButton(tree).props.children, "Filter games by name");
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
  assert.ok(JSON.stringify(findElements(tree, "strong")).includes("(Folder)"));
  findElements(tree, "ToggleField")[0].props.onChange(true);
  await new Promise((resolve) => setTimeout(resolve, 10));
  let modal = render.modal();
  assert.equal(modal.props.strTitle, "Launch options not updated");
  assert.match(modal.props.strDescription, /not in Steam/);
  assert.match(modal.props.strDescription, /WINEDLLOVERRIDES="dinput8=n,b" %command%/);
  assert.deepEqual(render.calls.find((call) => call.name === "set_mod_applied").args.slice(0, 3),
    ["folder-mod", "/games/Folder Game", true]);

  findElements(render(), "ToggleField")[0].props.onChange(false);
  await new Promise((resolve) => setTimeout(resolve, 10));
  modal = render.modal();
  assert.equal(modal.props.strTitle, "Mod files removed");
  assert.match(modal.props.strDescription, /you can remove it now/);
});
