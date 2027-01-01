(function () {
    "use strict";

    const fs = require("fs");
    const path = require("path");

    const MOD_NAME = "AlabasterDawn_ARFix";
    const BUNDLE_SCRIPT = /(^|\/)dist\/bundle\.js$/;
    const SCREEN_SIZE_STATEMENT = /(([\w$]+(?:\s*\/\*[^*]*\*\/\s*)?\.[\w$]+)\.SCREEN_HEIGHT\s*=\s*\d+\s*;)/g;

    const gameDir = [nw.__dirname, path.dirname(process.execPath), process.cwd()]
        .find((dir) => dir && fs.existsSync(path.join(dir, "package.json"))) || process.cwd();
    const iniPath = path.join(gameDir, MOD_NAME + ".ini");

    function readIni() {
        const values = {};
        let section = "";
        let text = "";
        try {
            text = fs.readFileSync(iniPath, "utf8");
        } catch (e) {
            return values;
        }
        for (const raw of text.split(/\r?\n/)) {
            const line = raw.replace(/[;#].*$/, "").trim();
            const header = line.match(/^\[(.+)\]$/);
            const pair = line.match(/^([^=]+)=(.*)$/);
            if (header) section = header[1].trim().toLowerCase();
            else if (pair) values[section + "." + pair[1].trim().toLowerCase()] = pair[2].trim();
        }
        return values;
    }

    function number(values, key, fallback, min, max) {
        const v = parseFloat(values[key]);
        return Number.isFinite(v) ? Math.min(max, Math.max(min, v)) : fallback;
    }

    function flag(values, key, fallback) {
        const v = (values[key] || "").toLowerCase();
        if (["1", "true", "yes", "on"].includes(v)) return true;
        if (["0", "false", "no", "off"].includes(v)) return false;
        return fallback;
    }

    function loadSettings() {
        const ini = readIni();
        return {
            enabled: flag(ini, "aspectratio.enabled", true),
            width: Math.round(number(ini, "resolution.width", 0, 0, 16384)),
            height: Math.round(number(ini, "resolution.height", 0, 0, 16384)),
            fov: number(ini, "view.fov", 1, 0.5, 2),
        };
    }

    const settings = loadSettings();
    const USE_GAME_SIZE = 1;
    const fillsScreen = settings.width === 0 || settings.height === 0;
    const hasWindowSize = !fillsScreen && settings.width !== USE_GAME_SIZE;

    function screenRatio() {
        return hasWindowSize ? settings.width / settings.height : screen.width / screen.height;
    }

    function even(v) {
        return Math.max(2, Math.round(v / 2) * 2);
    }

    function configureScreen(conf) {
        const baseW = conf.SCREEN_WIDTH;
        const baseH = conf.SCREEN_HEIGHT;
        const ratio = screenRatio();
        const w = ratio >= baseW / baseH ? baseH * ratio : baseW;
        const h = ratio >= baseW / baseH ? baseH : baseW / ratio;
        conf.SCREEN_WIDTH = even(w * settings.fov);
        conf.SCREEN_HEIGHT = even(h * settings.fov);
    }

    function patchBundle(source) {
        const count = (source.match(SCREEN_SIZE_STATEMENT) || []).length;
        if (count !== 1) throw new Error(`screen size: found ${count} matches, expected 1`);
        return source.replace(SCREEN_SIZE_STATEMENT, (m, statement, conf) => `${statement} window.__ARFix.configureScreen(${conf});`);
    }

    function runPatched(scriptElement) {
        const src = scriptElement.getAttribute("src");
        const pageDir = path.dirname(decodeURIComponent(new URL(document.URL).pathname));
        const bundlePath = path.join(gameDir, pageDir, src);
        let code;
        try {
            code = patchBundle(fs.readFileSync(bundlePath, "utf8"));
        } catch (e) {
            alert(`${MOD_NAME}: this game version is not supported, the game runs unmodified.\n\n${e.message}`);
            return;
        }
        scriptElement.type = "text/x-arfix-replaced";
        const patched = document.createElement("script");
        patched.textContent = code + `\n//# sourceURL=${src}`;
        scriptElement.after(patched);
    }

    function startFullScreen() {
        window.addEventListener("load", () => setTimeout(() => nw.Window.get().enterFullscreen(), 500));
    }

    function keepWindowSize() {
        const win = nw.Window.get();
        const request = { w: 0, h: 0 };
        const apply = (attempt) => {
            if (win.isFullscreen || attempt > 3) return;
            const frameW = Math.max(0, window.outerWidth - window.innerWidth);
            const frameH = Math.max(0, window.outerHeight - window.innerHeight);
            const fit = Math.min(1, (screen.availWidth - frameW) / settings.width, (screen.availHeight - frameH) / settings.height);
            const w = Math.round(settings.width * fit);
            const h = Math.round(settings.height * fit);
            if (window.innerWidth === w && window.innerHeight === h) return;
            request.w = attempt === 0 ? w : request.w + w - window.innerWidth;
            request.h = attempt === 0 ? h : request.h + h - window.innerHeight;
            win.resizeTo(request.w, request.h);
            win.moveTo(Math.round(screen.availLeft + (screen.availWidth - w - frameW) / 2), Math.round(screen.availTop + (screen.availHeight - h - frameH) / 2));
            setTimeout(() => apply(attempt + 1), 200);
        };
        const applySoon = () => setTimeout(() => apply(0), 100);
        win.on("restore", applySoon);
        win.on("leave-fullscreen", applySoon);
        window.addEventListener("load", applySoon);
    }

    if (!settings.enabled) return;

    window.__ARFix = { configureScreen };
    const observer = new MutationObserver((records) => {
        for (const record of records) {
            for (const node of record.addedNodes) {
                if (node.tagName === "SCRIPT" && BUNDLE_SCRIPT.test(node.getAttribute("src") || "")) {
                    observer.disconnect();
                    runPatched(node);
                    return;
                }
            }
        }
    });
    observer.observe(document, { childList: true, subtree: true });
    if (fillsScreen) startFullScreen();
    else if (hasWindowSize) keepWindowSize();
})();
