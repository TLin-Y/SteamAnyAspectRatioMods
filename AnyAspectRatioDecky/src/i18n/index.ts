import de from "./locales/de.json";
import es from "./locales/es.json";
import fr from "./locales/fr.json";
import it from "./locales/it.json";
import ja from "./locales/ja.json";
import ko from "./locales/ko.json";
import ptBR from "./locales/pt-BR.json";
import ru from "./locales/ru.json";
import zhCN from "./locales/zh-CN.json";
import zhTW from "./locales/zh-TW.json";

// Each locale file maps the English text, as written in the code, to its translation.
// A missing entry shows the English text, so a new string never breaks a language.
const TRANSLATIONS: Record<string, Record<string, string>> = {
  de, es, fr, it, ja, ko, "pt-BR": ptBR, ru, "zh-CN": zhCN, "zh-TW": zhTW,
};

export const LANGUAGES: Array<{ code: string; name: string }> = [
  { code: "en", name: "English" },
  { code: "zh-CN", name: "简体中文" },
  { code: "zh-TW", name: "繁體中文" },
  { code: "ja", name: "日本語" },
  { code: "ko", name: "한국어" },
  { code: "fr", name: "Français" },
  { code: "de", name: "Deutsch" },
  { code: "es", name: "Español" },
  { code: "it", name: "Italiano" },
  { code: "pt-BR", name: "Português (Brasil)" },
  { code: "ru", name: "Русский" },
];

// Steam's own language names, as reported by the Steam client.
const STEAM_LANGUAGES: Record<string, string> = {
  english: "en", schinese: "zh-CN", tchinese: "zh-TW", japanese: "ja", koreana: "ko",
  french: "fr", german: "de", spanish: "es", latam: "es", italian: "it",
  brazilian: "pt-BR", portuguese: "pt-BR", russian: "ru",
};

/** Map a Steam language name or a browser locale ("zh-Hant-HK", "pt_PT") to a supported code. */
function supportedLanguage(name: string | undefined | null): string | null {
  if (!name) return null;
  const lowered = name.toLowerCase().replace(/_/g, "-");
  if (STEAM_LANGUAGES[lowered]) return STEAM_LANGUAGES[lowered];
  if (lowered.startsWith("zh")) return /-(tw|hk|mo|hant)\b/.test(lowered) ? "zh-TW" : "zh-CN";
  if (lowered.startsWith("pt")) return "pt-BR";
  const base = lowered.split("-")[0];
  return LANGUAGES.some((language) => language.code === base) ? base : null;
}

function steamLanguage(): string | null {
  const manager = (globalThis as { LocalizationManager?: { m_rgLocalesToUse?: string[] } }).LocalizationManager;
  return supportedLanguage(manager?.m_rgLocalesToUse?.[0]);
}

function systemLanguage(): string | null {
  const navigatorLike = (globalThis as { navigator?: { languages?: readonly string[]; language?: string } }).navigator;
  for (const locale of [...(navigatorLike?.languages ?? []), navigatorLike?.language]) {
    const code = supportedLanguage(locale);
    if (code) return code;
  }
  return null;
}

/** The language the plugin uses when the user has not chosen one: Steam's, then the system's, then English. */
function detectLanguage(): string {
  return steamLanguage() ?? systemLanguage() ?? "en";
}

let active = detectLanguage();
const listeners = new Set<() => void>();

/** Lets a view redraw when the language changes; returns the unsubscribe function. */
export function onLanguageChange(listener: () => void): () => void {
  listeners.add(listener);
  return () => {
    listeners.delete(listener);
  };
}

/** "" follows Steam / the system; otherwise one of LANGUAGES. */
export function setLanguage(preference: string): void {
  active = supportedLanguage(preference) ?? detectLanguage();
  listeners.forEach((listener) => listener());
}

export function t(text: string, values?: Record<string, string | number>): string {
  const template = TRANSLATIONS[active]?.[text] ?? text;
  if (!values) return template;
  return template.replace(/\{(\w+)\}/g, (match, key: string) => (key in values ? String(values[key]) : match));
}
