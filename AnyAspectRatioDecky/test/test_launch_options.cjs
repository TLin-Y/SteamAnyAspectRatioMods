const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const vm = require("node:vm");
const ts = require("typescript");

const SOURCE = process.env.LAUNCH_OPTIONS_SOURCE
  || path.join(__dirname, "..", "src", "launch_options", "steamLaunchOptions.ts");

const transpile = (file) => ts.transpileModule(fs.readFileSync(file, "utf8"), {
  compilerOptions: { module: ts.ModuleKind.CommonJS, target: ts.ScriptTarget.ES2020 },
}).outputText;

const requireFrom = (dir) => (name) => {
  const file = path.resolve(dir, `${name}.ts`);
  const module = { exports: {} };
  vm.runInNewContext(transpile(file), { module, exports: module.exports, require: requireFrom(path.dirname(file)) });
  return module.exports;
};

/** Load the module against a fake Steam client whose launch options live in `options`. */
function loadLaunchOptions(options = {}) {
  const storage = new Map();
  const code = transpile(SOURCE);
  const module = { exports: {} };
  vm.runInNewContext(code, {
    module, exports: module.exports, require: requireFrom(path.dirname(SOURCE)), Error, JSON, Number, Date, Promise, Object, Array, Set, Map,
    SteamClient: {
      // Like Steam's client API, the methods need their object as `this`.
      Apps: {
        options,
        RegisterForAppDetails(appId, callback) {
          const current = this.options[appId] ?? "";
          setImmediate(() => callback({ strLaunchOptions: current }));
          return { unregister() {} };
        },
        SetAppLaunchOptions(appId, value) { this.options[appId] = value; },
      },
    },
    window: {
      setTimeout, clearTimeout,
      localStorage: {
        getItem: (key) => (storage.has(key) ? storage.get(key) : null),
        setItem: (key, value) => storage.set(key, String(value)),
      },
    },
  });
  return { api: module.exports, options, storage };
}

async function applyMod(api, appId, modId, groups) {
  const plan = await api.prepareLaunchOptions(appId, modId, groups);
  return api.applyLaunchOptions(plan, groups);
}

const scenarios = [
  ["empty options", "", ["dinput8=n,b"]],
  ["other arguments, no %command%", "-novid -fullscreen", ["dinput8=n,b"]],
  ["existing override is extended", 'WINEDLLOVERRIDES="xinput1_3=n,b" %command% -x', ["dinput8=n,b"]],
  ["rule already present", 'WINEDLLOVERRIDES="dinput8=n,b" %command%', ["dinput8=n,b"]],
  ["one of two DLLs present", 'PROTON_LOG=1 WINEDLLOVERRIDES="dxgi=n,b" %command%', ["dxgi,winmm=n,b"]],
  ["quoted argument kept", '%command% -name "My Save"', ["version=n,b"]],
];

for (const [name, initial, groups] of scenarios) {
  test(`apply then remove restores the user's options: ${name}`, async () => {
    const { api, options } = loadLaunchOptions({ 1: initial });
    const applied = await applyMod(api, 1, "mod", groups);
    assert.equal(options[1], applied.updatedOptions);
    for (const group of groups) {
      const [dlls, rule] = group.split("=");
      for (const dll of dlls.split(",")) assert.match(options[1], new RegExp(`${dll}[^;"]*=${rule}`));
    }
    assert.match(options[1], /%command%/);
    await api.removeLaunchOptions(1, "mod");
    assert.equal(options[1], initial);
  });
}

test("expected merged options", async () => {
  const expected = {
    "": 'WINEDLLOVERRIDES="dinput8=n,b" %command%',
    "-novid -fullscreen": 'WINEDLLOVERRIDES="dinput8=n,b" %command% -novid -fullscreen',
    'WINEDLLOVERRIDES="xinput1_3=n,b" %command% -x': 'WINEDLLOVERRIDES="xinput1_3=n,b;dinput8=n,b" %command% -x',
  };
  for (const [initial, merged] of Object.entries(expected)) {
    const { api, options } = loadLaunchOptions({ 1: initial });
    await applyMod(api, 1, "mod", ["dinput8=n,b"]);
    assert.equal(options[1], merged);
  }
});

test("removal keeps groups the user added after applying", async () => {
  const { api, options } = loadLaunchOptions({ 1: "" });
  await applyMod(api, 1, "mod", ["dinput8=n,b"]);
  options[1] = 'WINEDLLOVERRIDES="dinput8=n,b;d3d11=n" %command% -dx11';
  const removal = await api.removeLaunchOptions(1, "mod");
  assert.equal(removal.changed, true);
  assert.equal(options[1], 'WINEDLLOVERRIDES="d3d11=n" %command% -dx11');
});

test("a mod that added nothing has no record to remove", async () => {
  const { api, options } = loadLaunchOptions({ 1: 'WINEDLLOVERRIDES="dinput8=n,b" %command%' });
  await applyMod(api, 1, "mod", ["dinput8=n,b"]);
  const removal = await api.removeLaunchOptions(1, "mod");
  assert.equal(removal.hadRecord, false);
  assert.equal(options[1], 'WINEDLLOVERRIDES="dinput8=n,b" %command%');
});

const WRAPPER = "/run/media/deck/Steam Library/steamapps/common/Celeste/aar_run.sh";
const wrapped = (file) => `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "${file}"`;

async function applyWrapper(api, appId, modId) {
  const plan = await api.prepareLaunchOptions(appId, modId, ["winmm=n,b"], WRAPPER);
  return api.applyLaunchOptions(plan, ["winmm=n,b"], WRAPPER);
}

test("a native Linux build gets the launch script in front of the command, and removal restores the options", async () => {
  const expected = {
    "": `${wrapped(WRAPPER)} %command%`,
    "-novid": `${wrapped(WRAPPER)} %command% -novid`,
    "/usr/libexec/armada/armada-game-launch %command%": `${wrapped(WRAPPER)} /usr/libexec/armada/armada-game-launch %command%`,
    "PROTON_LOG=1 gamemoderun %command% -x": `PROTON_LOG=1 ${wrapped(WRAPPER)} gamemoderun %command% -x`,
  };
  for (const [initial, merged] of Object.entries(expected)) {
    const { api, options } = loadLaunchOptions({ 1: initial });
    await applyWrapper(api, 1, "celeste");
    assert.equal(options[1], merged);
    assert.doesNotMatch(options[1], /WINEDLLOVERRIDES/);
    await api.removeLaunchOptions(1, "celeste");
    assert.equal(options[1], initial);
  }
});

test("the launch script is added once and removal keeps what the user added", async () => {
  const { api, options } = loadLaunchOptions({ 1: "" });
  await applyWrapper(api, 1, "celeste");
  await applyWrapper(api, 1, "celeste");
  assert.equal(options[1], `${wrapped(WRAPPER)} %command%`);
  options[1] = `${wrapped(WRAPPER)} %command% -windowed`;
  await api.removeLaunchOptions(1, "celeste");
  assert.equal(options[1], "%command% -windowed");
});

test("a launch script the user typed is recognised and left in place", async () => {
  const typed = `${wrapped(WRAPPER)} %command%`;
  const { api, options } = loadLaunchOptions({ 1: typed });
  await applyWrapper(api, 1, "celeste");
  assert.equal(options[1], typed);
  await api.removeLaunchOptions(1, "celeste");
  assert.equal(options[1], typed);
});

async function applyWith(api, wrapper) {
  const plan = await api.prepareLaunchOptions(1, "celeste", ["winmm=n,b"], wrapper);
  return api.applyLaunchOptions(plan, ["winmm=n,b"], wrapper);
}

test("a moved game folder replaces the old launch script instead of stacking it", async () => {
  const { api, options } = loadLaunchOptions({ 1: "-novid" });
  await applyWith(api, "/a/Celeste/aar_run.sh");
  const plan = await api.prepareLaunchOptions(1, "celeste", ["winmm=n,b"], "/b/Celeste/aar_run.sh");
  assert.equal(plan.proposedOptions, `${wrapped("/b/Celeste/aar_run.sh")} %command% -novid`);
  await applyWith(api, "/b/Celeste/aar_run.sh");
  assert.equal(options[1], `${wrapped("/b/Celeste/aar_run.sh")} %command% -novid`);
  await api.removeLaunchOptions(1, "celeste");
  assert.equal(options[1], "-novid");
});

test("switching between the Windows and the native build keeps one owned setting and Remove clears it", async () => {
  const { api, options } = loadLaunchOptions({ 1: "%command% -x" });
  await applyWith(api, "");
  await applyWith(api, WRAPPER);
  assert.equal(options[1], `WINEDLLOVERRIDES="winmm=n,b" ${wrapped(WRAPPER)} %command% -x`);
  await applyWith(api, "");
  assert.equal(options[1], 'WINEDLLOVERRIDES="winmm=n,b" %command% -x');
  await applyWith(api, WRAPPER);
  await api.removeLaunchOptions(1, "celeste");
  assert.equal(options[1], "%command% -x");
});

test("launch script paths with shell characters round-trip", async () => {
  const odd = `/run/media/deck/Lib "x" $HOME \`y\` back\\slash ü/Celeste/aar_run.sh`;
  const { api, options } = loadLaunchOptions({ 1: "" });
  await applyWith(api, odd);
  await applyWith(api, odd);
  assert.equal((options[1].match(/aar_run\.sh/g) ?? []).length, 1);
  await api.removeLaunchOptions(1, "celeste");
  assert.equal(options[1], "");
});

test("the launch script path as a plain game argument does not count as the wrapper", async () => {
  const { api, options } = loadLaunchOptions({ 1: `%command% ${WRAPPER.replace(/ /g, "_")}` });
  const plain = WRAPPER.replace(/ /g, "_");
  await applyWith(api, plain);
  assert.equal(options[1], `${wrapped(plain)} %command% ${plain}`);
  await api.removeLaunchOptions(1, "celeste");
  assert.equal(options[1], `%command% ${plain}`);
});

test("ownership records from before the launch script still load; a malformed one is refused", async () => {
  const key = "anyaspectratio.launch-options.v1";
  const old = { originalOptions: "", addedGroups: ["winmm=n,b"], createdAssignment: true, commandTokenAdded: true };
  const { api, options, storage } = loadLaunchOptions({ 1: 'WINEDLLOVERRIDES="winmm=n,b" %command%' });
  storage.set(key, JSON.stringify({ version: 1, records: { "1:celeste": old } }));
  await applyWith(api, WRAPPER);
  await api.removeLaunchOptions(1, "celeste");
  assert.equal(options[1], "");
  storage.set(key, JSON.stringify({ version: 1, records: { "1:celeste": { ...old, addedWrapper: 5 } } }));
  await assert.rejects(api.prepareLaunchOptions(1, "celeste", ["winmm=n,b"], WRAPPER), /ownership data is invalid/);
});

test("incomplete quoting is refused", async () => {
  const { api } = loadLaunchOptions({ 1: '%command% -name "unterminated' });
  await assert.rejects(api.prepareLaunchOptions(1, "mod", ["dinput8=n,b"]), /incomplete quoting/);
});
