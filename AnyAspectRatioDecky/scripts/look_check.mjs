// Shows made-up games of every kind on every page of the plugin on a device, in each language, and fails on what
// looks broken: text that is cut off, words split in the middle, buttons of three lines, uneven rows, overlaps.
// The games live in Steam's memory only. Nothing on the device changes: every call that would change it is refused.
//   ssh -N -L 18080:127.0.0.1:8080 deck@<address>
//   node scripts/look_check.mjs 18080 [--languages en,ru] [--scale 1.75] [--pictures <folder>]
// --scale sets Steam's interface scale for the check and puts the one before back at the end.
import { mkdirSync, readdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { parseArgs } from "node:util";
import { connect, connectSteam, literal, openPlugin, wait } from "./steam_page.mjs";

const { values: options, positionals } = parseArgs({
  allowPositionals: true,
  options: { languages: { type: "string" }, scale: { type: "string" }, pictures: { type: "string" } },
});
const port = Number(positionals[0] ?? 18080);
const LOCALES = join(import.meta.dirname, "../src/i18n/locales");
const languages = options.languages?.split(",") ?? ["en", ...readdirSync(LOCALES).map((name) => name.replace(".json", ""))];

const game = (app_name, extra = {}) => ({
  mod_id: app_name.toLowerCase().replace(/\W+/g, "-"), mod_name: `${app_name} - Fix`, app_name, steam_app_id: app_name, executable_path: "",
  executable_found: true, game_path: `/run/media/deck/games/${app_name}`, file_status: "not_detected", files_present: [], files_missing: [],
  ini_path: null, ini_file: "Fix.ini", mod_files: ["winmm.dll", "Fix.asi", "Fix.ini"], source_kind: "archive", wine_dll_overrides: [],
  log_files: ["Fix.log"], mod_version: "1.10.12", mod_authors: ["TLin-Y", "khazar321"], installed_version: "", installed_at: 1, ...extra,
});
const on = { file_status: "complete", files_present: ["Fix.asi"], installed_version: "1.10.12" };
const GAMES = [
  game("Metal Gear Solid 4: Guns of the Patriots - Master Collection Version", { ...on, installed_version: "1.9.0", update_available: true, display_tags: ["back-up-save", "launcher-1920x1080"], runtime: "Proton" }),
  game("Incomplete", { file_status: "partial", files_present: ["Fix.asi"], files_missing: ["winmm.dll", "Fix.ini"] }),
  game("Incomplete and Linux", { file_status: "partial", files_present: ["Fix.asi"], files_missing: ["winmm.dll"], native_build: "linux" }),
  game(`The Superlong${"long".repeat(12)} Adventures of a Game: The Name That Never Ends - Ultimate Definitive Edition Remastered`, on),
  game("Mod on", { ...on, display_tags: ["f9-zoom"] }), game("Offline", { offline_only: true, display_tags: ["read-readme", "proton-only"] }),
  game("Manual", { manual: true }), game("Start first", { needs_first_start: true }), game("Linux build", { native_build: "linux" }),
  game("Unsure build", { native_build: "unsure" }), game("Emulator", { ...on, resolution_mismatch: { emulator: "Eden", resolution: "1920x1080" } }),
  game("Two copies", on), game("Two copies", { ...on, mod_id: "copy", game_path: "/home/deck/.local/share/Steam/steamapps/common/Two copies" }),
  game("Not hosted", { download_page: "https://example.com" }), game("Zip found", { download_page: "https://example.com", download_file: "/home/deck/Downloads/Some-Long-Zip-Name-v1.0.zip" }),
  game("Found by exe", { ...on, matched_by_executable: true }), game("In a folder", { steam_app_id: "custom", source_kind: "local_archive" }),
];
const INI = `[AspectRatio]\n; A long explanation of what this setting does, over several lines of the panel, as many mods have it.\nEnabled = true\nAnisotropicFilteringQuality = 16\n[Paths]\ntarget_assembly = BepInEx\\core\\BepInEx.Unity.IL2CPP.dll\nName = ${"Superlong".repeat(9)}\nHotkey = Ctrl+Shift+F10 ; press it in the game`;

/** Runs in Steam's page: answers the plugin's calls for games and settings, refuses the ones that change something. */
function answerCalls({ games, ini, language }) {
  window.aarLook ??= { call: DeckyBackend.call };
  window.aarLook.language = language;
  const report = { steam_scan: { apps_scanned: 99, libraries_scanned: 2 }, catalogued_mods: 244, warnings: [], supported_games: games };
  const answers = {
    get_language: () => window.aarLook.language, refresh_catalog: () => ({}), scan_supported_games: () => report,
    get_cached_scan: () => ({ scanned_at: new Date().toISOString(), report }),
    get_mod_ini: () => ({ ini_file: "Fix.ini", content: ini, exists: true }),
    get_mod_log: () => ({ name: "Fix.log", content: "2026-12-29 16:38:48 Render size hook: true", truncated: true }),
    get_mod_readme: () => ({ content: "# Title\n\n## 1. Install\n\nExtract the files.\n\n```\nWINEDLLOVERRIDES=\"dinput8=n,b\" %command%\n```" }),
    set_mod_applied: () => ({ applied: true, conflicting_files: ["Fix.ini"], lost_settings: ["AnisotropicFilteringQuality = 16", "FOV = 1.2"] }),
  };
  DeckyBackend.call = function call(route, ...args) {
    const [plugin, method] = args;
    if (route !== "loader/call_plugin_method" || plugin !== "AnyAspectRatio") return window.aarLook.call.call(this, route, ...args);
    if (method in answers) return Promise.resolve(answers[method]());
    if (!method.startsWith("get_")) return Promise.reject(new Error(`look_check refused ${method}`));
    const real = window.aarLook.call.call(this, route, ...args);
    return method !== "get_settings" ? real : real.then((info) => ({
      ...info,
      settings: {
        ...info.settings, force_ini_resolution: true, custom_game_dirs: ["/run/media/deck/games/A long folder name/Games"],
        excluded_games: [["steam:1", "Metal Gear Solid 4: Guns of the Patriots"], ["steam:2", "Elden Ring"]],
      },
    }));
  };
}

/** Runs in the page: what looks broken below `root`. */
function findFlaws(rootOf) {
  const root = rootOf();
  const flaws = [];
  const shown = (node) => node.checkVisibility() && node.getBoundingClientRect().height > 0;
  const short = (text) => text.trim().replace(/\s+/g, " ").slice(0, 60);
  if (root.scrollWidth > root.clientWidth + 1) flaws.push(`${root.scrollWidth}px wide in ${root.clientWidth}px`);
  const edge = root.getBoundingClientRect();

  const texts = document.createTreeWalker(root, NodeFilter.SHOW_TEXT);
  for (let node = texts.nextNode(); node; node = texts.nextNode()) {
    const parent = node.parentElement;
    if (!node.data.trim() || !shown(parent) || parent.closest("svg, style, pre, code, select")) continue;
    const range = document.createRange();
    range.selectNodeContents(node);
    const box = range.getBoundingClientRect();
    if (box.right > edge.right + 1 || box.left < edge.left - 1) flaws.push(`outside the panel: ${short(node.data)}`);
    for (let holder = parent; holder !== root && holder; holder = holder.parentElement) {
      const { overflowX, overflowY, webkitLineClamp, textOverflow } = getComputedStyle(holder);
      if (webkitLineClamp !== "none" || textOverflow === "ellipsis") break; // Ends in "..." on purpose.
      const area = holder.getBoundingClientRect();
      if ((overflowX !== "visible" && (box.right > area.right + 1 || box.left < area.left - 1))
        || (overflowY === "hidden" && (box.bottom > area.bottom + 2 || box.top < area.top - 2))) { flaws.push(`cut off: ${short(node.data)}`); break; }
    }
    // Paths, links and file names may break anywhere; Chinese, Japanese and Thai have no spaces, and Korean may break
    // after any syllable.
    for (const { 0: word, index } of node.data.matchAll(/[\p{L}\p{M}\p{N}'’-]+/gu)) {
      if (/[\p{Script=Han}\p{Script=Hiragana}\p{Script=Katakana}\p{Script=Thai}\p{Script=Hangul}]/u.test(word) || /[/\\_]|\.\w{2,}/.test(node.data.slice(0, index).split(/\s/).pop() + word)) continue;
      if (/^[/\\.]/.test(node.data.slice(index + word.length))) continue;
      for (const part of word.matchAll(/[^-]+/g)) {
        if (part[0].length > 25) continue; // Longer than a line.
        range.setStart(node, index + part.index);
        range.setEnd(node, index + part.index + part[0].length);
        const tops = new Set([...range.getClientRects()].filter(({ width }) => width > 0).map(({ top }) => Math.round(top)));
        if (tops.size > 1) flaws.push(`word split: ${part[0]} (${parent.closest("button") ? "button" : "text"})`);
      }
    }
  }

  const lines = (button) => {
    const range = document.createRange();
    range.selectNodeContents(button);
    const { bottom: end } = button.getBoundingClientRect(); // Lines behind a "..." lie below it.
    const tops = [...range.getClientRects()].filter(({ width, height, bottom }) => width > 1 && height > 6 && bottom <= end + 1).map(({ top }) => top).sort((a, b) => a - b);
    return tops.filter((top, index) => !index || top - tops[index - 1] > 6).length;
  };
  const buttons = [...root.querySelectorAll("button")].filter(shown);
  for (const button of buttons) {
    const most = button.hasAttribute("aria-pressed") ? 1 : 2;
    if (lines(button) > most) flaws.push(`${lines(button)} lines: ${short(button.textContent)}`);
  }
  for (const row of new Set(buttons.map((button) => button.parentElement))) {
    const inRow = buttons.filter((button) => button.parentElement === row);
    for (const [index, button] of inRow.entries()) {
      const next = inRow[index + 1]?.getBoundingClientRect();
      const own = button.getBoundingClientRect();
      if (next && next.left >= own.right - 1 && next.top < own.bottom && Math.abs(next.height - own.height) > 2) flaws.push(`uneven buttons: ${short(row.textContent)}`);
    }
  }
  return [...new Set(flaws)];
}

const problems = new Map();
const steam = await connectSteam(port);
const show = async (language) => {
  await steam(`(${answerCalls})(${literal({ games: GAMES, ini: INI, language })})`);
  await steam("DeckyPluginLoader.deckyState.closeActivePlugin()");
  await wait(120);
  await steam("DeckyPluginLoader.deckyState.setActivePlugin('AnyAspectRatio')");
};
if (options.pictures) mkdirSync(options.pictures, { recursive: true });

const scaleNow = async () => (await connect(port, "Steam Big Picture Mode"))("devicePixelRatio");
const scaleBefore = await scaleNow();

try {
  if (options.scale) await steam(`SteamClient.Window.SetGamepadUIManualDisplayScaleFactor(${Number(options.scale)})`);
  await openPlugin(steam);
  await wait(1500);
  const panel = await connect(port, "QuickAccess");
  const dialogs = await connect(port, "Steam Big Picture Mode");
  await panel(`window.aarPanel = () => { for (let node = document.querySelector("button[aria-pressed]"); node; node = node.parentElement) if (/auto|scroll/.test(getComputedStyle(node).overflowY) && node.clientWidth > 200) return node; };
    window.aarFlaws = ${findFlaws}`);
  const [width, height, ratio] = await panel("[innerWidth, innerHeight, devicePixelRatio]");
  console.log(`scale ${ratio}: ${width}x${height}, panel ${await panel("aarPanel()?.clientWidth")}px`);

  for (const language of languages) {
    const words = language === "en" ? {} : JSON.parse(readFileSync(join(LOCALES, `${language}.json`), "utf8").replace(/^\uFEFF/, ""));
    const say = (text) => words[text] ?? text;
    const until = async (view, expression) => {
      for (let tries = 0; tries < 30; tries++) {
        if (await view(expression)) return true;
        await wait(80);
      }
      return false;
    };
    const button = (text, start) => `[...document.querySelectorAll("button")].filter((node) => node.checkVisibility()).find((node) => { const text = node.textContent.trim(); return ${start ? "text.startsWith" : "text ==="}(${literal(text)}); })`;
    const press = async (text, start = false, view = panel) => {
      if (!await until(view, `!!${button(text, start)}`)) throw new Error(`${language}: no button "${text}"`);
      await view(`${button(text, start)}.click()`);
      await wait(200);
    };
    const inspect = async (name, view = panel, root = "aarPanel") => {
      const flaws = await view(`(${findFlaws})(${root})`);
      for (const flaw of flaws) problems.set(`${name}: ${flaw}`, [...(problems.get(`${name}: ${flaw}`) ?? []), language]);
      if (!options.pictures) return;
      const long = view === panel;
      const picture = await view.send("Page.captureScreenshot", { format: "jpeg", quality: 85, ...(long && {
        captureBeyondViewport: false, clip: { x: 0, y: 0, width: 348, height, scale: 1 },
      }) });
      writeFileSync(join(options.pictures, `${language}-${name}.jpg`), Buffer.from(picture.data, "base64"));
    };
    const tab = async (index) => {
      await panel(`document.querySelectorAll("button[aria-pressed]")[${index}].click()`);
      await wait(250);
    };

    await show(language);
    if (!await until(panel, `document.querySelectorAll("button[aria-pressed]").length === 3 && document.querySelectorAll("button[aria-pressed]")[2].textContent === ${literal(say("Settings"))}`)) throw new Error(`${language}: the panel did not open`);
    await tab(0);
    await until(panel, `!!${button(say("Edit"))}`);
    // Open every group: a fold stays from the last language.
    await panel(`document.querySelectorAll("button[aria-expanded=false]").forEach((node) => node.checkVisibility() && node.click())`);
    await wait(200);
    await inspect("games");
    for (const page of ["Edit", "Log"]) {
      await press(say(page));
      await inspect(page.toLowerCase());
      await press(say("Back to games"));
    }
    await press(say("Update to {version}").replace("{version}", "v1.10.12"));
    const modal = "document.querySelector('.DialogContent, .ModalPosition, [role=dialog]')";
    if (await until(dialogs, `!!${modal}`)) {
      await wait(250);
      await inspect("update dialog", dialogs, `() => ${modal}`);
    }
    await steam("FocusNavController.DispatchVirtualButtonClick(2)");
    await until(panel, `document.querySelectorAll("button[aria-pressed]").length === 3`);
    await wait(500);
    await tab(1);
    await until(panel, `!!${button("TLin-Y", true)}`);
    await inspect("mods");
    await press("TLin-Y", true);
    await inspect("author");
    await press(say("Back"));
    await tab(2);
    if (!await panel(`!!${button(say("Hide more settings"))}`)) await press(say("More settings")); // Stays open from the last language.
    await inspect("settings");
    await press(say("How to use"));
    for (const guide of ["Steam Deck", "Manual install"]) {
      await press(say(guide));
      await inspect(`guide ${guide}`);
    }
    await press(say("Back"));
    await tab(0);
  }
} finally {
  await steam("if (window.aarLook) { DeckyBackend.call = window.aarLook.call; delete window.aarLook; }");
  if (options.scale) {
    const automatic = await steam("window.settingsStore?.m_ClientSettings?.auto_scale_factor");
    await steam(Math.abs(automatic - scaleBefore) < 0.01 ? "SteamClient.Window.SetGamepadUIAutoDisplayScale(true)"
      : `SteamClient.Window.SetGamepadUIManualDisplayScaleFactor(${scaleBefore})`);
    await wait(1500);
    if (Math.abs(await scaleNow() - scaleBefore) > 0.01) console.error(`FAIL the interface scale is not back at ${scaleBefore}: set it in Steam's Settings > Display.`);
  }
  await steam("DeckyPluginLoader.deckyState.closeActivePlugin()");
}
for (const [problem, found] of problems) console.error(`FAIL ${problem} [${found.length === languages.length ? "every language" : found.join(" ")}]`);
console.log(problems.size ? `${problems.size} problem(s)` : `${languages.length} language(s): OK`);
process.exit(problems.size ? 1 : 0);
