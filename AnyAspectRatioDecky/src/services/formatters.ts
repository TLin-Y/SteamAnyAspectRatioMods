import type { updateDependencies } from "./callables";
import { t } from "../i18n";

/** Game titles on the Games tab and applied mods/authors on the Mods tab. */
export const APPLIED_BLUE = "#64b5f6";
/** A running mod change, and the game a dialog asks about. */
export const HIGHLIGHT_YELLOW = "#ffd84d";

export function formatCatalogUpdate(result: Awaited<ReturnType<typeof updateDependencies>>): string {
  const summary = `${result.catalog_changed ? t("Catalog updated") : t("Catalog already up to date")}: ` +
    t("{mods} mod(s), {archives} local archive(s).", { mods: result.mod_count, archives: result.local_archive_count }) + " " +
    t("Cached mod downloads were refreshed.");
  return [summary, ...result.warnings].join("\n");
}

export function errorText(error: unknown): string {
  const text = (error instanceof Error ? error.message : String(error ?? "")).trim();
  return text || t("Unexpected error. Details are in Settings > View log.");
}

export class LaunchCancelled extends Error {}

export function formatBytes(bytes: number): string {
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 ** 2) return `${(bytes / 1024).toFixed(1)} KB`;
  if (bytes >= 1024 ** 3) return `${(bytes / 1024 ** 3).toFixed(2)} GB`;
  return `${(bytes / 1024 ** 2).toFixed(1)} MB`;
}

export function formatRelativeTime(dateString: string): string {
  const date = new Date(dateString);
  const now = new Date();
  const diffMs = now.getTime() - date.getTime();
  const diffSecs = Math.floor(diffMs / 1000);

  if (diffSecs < 60) return t("just now");
  const diffMins = Math.floor(diffSecs / 60);
  if (diffMins < 60) return t("{minutes}m ago", { minutes: diffMins });
  const diffHours = Math.floor(diffMins / 60);
  if (diffHours < 24) return t("{hours}h ago", { hours: diffHours });
  const diffDays = Math.floor(diffHours / 24);
  const remainingHours = diffHours % 24;
  if (remainingHours > 0) return t("{days}d{hours}h ago", { days: diffDays, hours: remainingHours });
  return t("{days}d ago", { days: diffDays });
}

export const MOD_LOG_BUTTON_STYLE = {
  flex: "0 0 22%",
  width: "22%",
  minWidth: 0,
  maxWidth: "25%",
  padding: "0 4px",
  height: "36px",
};
