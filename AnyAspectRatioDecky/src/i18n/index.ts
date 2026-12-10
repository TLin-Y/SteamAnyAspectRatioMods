import ar from "./locales/ar.json";
import bg from "./locales/bg.json";
import cs from "./locales/cs.json";
import da from "./locales/da.json";
import de from "./locales/de.json";
import el from "./locales/el.json";
import es from "./locales/es.json";
import es419 from "./locales/es-419.json";
import fi from "./locales/fi.json";
import fr from "./locales/fr.json";
import hu from "./locales/hu.json";
import id from "./locales/id.json";
import it from "./locales/it.json";
import ja from "./locales/ja.json";
import ko from "./locales/ko.json";
import ms from "./locales/ms.json";
import nb from "./locales/nb.json";
import nl from "./locales/nl.json";
import pl from "./locales/pl.json";
import pt from "./locales/pt.json";
import ptBR from "./locales/pt-BR.json";
import ro from "./locales/ro.json";
import ru from "./locales/ru.json";
import sv from "./locales/sv.json";
import th from "./locales/th.json";
import tr from "./locales/tr.json";
import uk from "./locales/uk.json";
import vi from "./locales/vi.json";
import zhCN from "./locales/zh-CN.json";
import zhTW from "./locales/zh-TW.json";

// Each locale file maps the English text, as written in the code, to its translation.
// A missing entry shows the English text, so a new string never breaks a language.
const TRANSLATIONS: Record<string, Record<string, string>> = {
  ar, bg, cs, da, de, el, es, "es-419": es419, fi, fr, hu, id, it, ja, ko, ms, nb, nl, pl, pt, "pt-BR": ptBR,
  ro, ru, sv, th, tr, uk, vi, "zh-CN": zhCN, "zh-TW": zhTW,
};

// English first, then the order of Steam's own language list.
export const LANGUAGES: Array<{ code: string; name: string }> = [
  { code: "en", name: "English" },
  { code: "zh-CN", name: "简体中文" },
  { code: "zh-TW", name: "繁體中文" },
  { code: "ja", name: "日本語" },
  { code: "ko", name: "한국어" },
  { code: "th", name: "ไทย" },
  { code: "ar", name: "العربية" },
  { code: "id", name: "Bahasa Indonesia" },
  { code: "ms", name: "Bahasa Melayu" },
  { code: "bg", name: "Български" },
  { code: "cs", name: "Čeština" },
  { code: "da", name: "Dansk" },
  { code: "de", name: "Deutsch" },
  { code: "es", name: "Español - España" },
  { code: "es-419", name: "Español - Latinoamérica" },
  { code: "el", name: "Ελληνικά" },
  { code: "fr", name: "Français" },
  { code: "it", name: "Italiano" },
  { code: "hu", name: "Magyar" },
  { code: "nl", name: "Nederlands" },
  { code: "nb", name: "Norsk" },
  { code: "pl", name: "Polski" },
  { code: "pt", name: "Português" },
  { code: "pt-BR", name: "Português - Brasil" },
  { code: "ro", name: "Română" },
  { code: "ru", name: "Русский" },
  { code: "fi", name: "Suomi" },
  { code: "sv", name: "Svenska" },
  { code: "tr", name: "Türkçe" },
  { code: "vi", name: "Tiếng Việt" },
  { code: "uk", name: "Українська" },
];

// Steam's own language names, as reported by the Steam client.
const STEAM_LANGUAGES: Record<string, string> = {
  english: "en", schinese: "zh-CN", sc_schinese: "zh-CN", tchinese: "zh-TW", japanese: "ja", koreana: "ko",
  korean: "ko", thai: "th", arabic: "ar", indonesian: "id", malay: "ms", bulgarian: "bg", czech: "cs",
  danish: "da", german: "de", spanish: "es", latam: "es-419", greek: "el", french: "fr", italian: "it",
  hungarian: "hu", dutch: "nl", norwegian: "nb", polish: "pl", portuguese: "pt", brazilian: "pt-BR",
  romanian: "ro", russian: "ru", finnish: "fi", swedish: "sv", turkish: "tr", vietnamese: "vi", ukrainian: "uk",
};

/** Map a Steam language name or a browser locale ("zh-Hant-HK", "pt_PT", "es-MX") to a supported code. */
function supportedLanguage(name: string | undefined | null): string | null {
  if (!name) return null;
  const steam = STEAM_LANGUAGES[name.toLowerCase()];
  if (steam) return steam;
  const lowered = name.toLowerCase().replace(/_/g, "-");
  const exact = LANGUAGES.find((language) => language.code.toLowerCase() === lowered);
  if (exact) return exact.code;
  const [base, region] = lowered.split("-");
  if (base === "zh") return /-(tw|hk|mo|hant)\b/.test(lowered) ? "zh-TW" : "zh-CN";
  if (base === "pt") return region === "br" ? "pt-BR" : "pt";
  if (base === "es") return !region || region === "es" ? "es" : "es-419";
  if (base === "no" || base === "nn") return "nb";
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
