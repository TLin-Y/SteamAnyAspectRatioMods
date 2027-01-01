import { setModApplied, setOfflineMode } from "./callables";
import { errorText, LaunchCancelled } from "./formatters";
import { launchWrapper } from "./launchWrapper";
import {
  confirmFileReplacement,
  confirmGoOnline,
  confirmModifiedIniRemoval,
  confirmUpdate,
  showLaunchOptionsInfo,
} from "./modals";
import { gameName, isFolderGame, type SupportedGame } from "./types";
import {
  applyLaunchOptions,
  type LaunchOptionsPlan,
  prepareLaunchOptions,
  prepareLaunchRemoval,
  readCurrentLaunchOptions,
  removeLaunchOptions,
} from "../launch_options/steamLaunchOptions";
import { t } from "../i18n";

/** The launch option a user sets by hand when the plugin cannot write it. */
export const requiredLaunchOption = (game: SupportedGame) =>
  game.launch_wrapper
    ? `${launchWrapper(game.launch_wrapper)} %command%`
    : `WINEDLLOVERRIDES="${game.wine_dll_overrides.join(";")}" %command%`;

const notInSteam = () =>
  t("This game was found in a game folder, not in Steam, so its launch options are not set automatically. Set this launch option wherever you start the game (for example, after adding it to Steam as a non-Steam game).");

export const withRefreshError = (message: string, refreshError: string | null) =>
  refreshError ? `${message} ${t("Status refresh failed: {error}", { error: refreshError })}` : message;

async function currentLaunchOptions(game: SupportedGame): Promise<{ value: string; note: string }> {
  if (isFolderGame(game)) return { value: "", note: "" };
  try {
    return { value: await readCurrentLaunchOptions(Number(game.steam_app_id), game.game_path ?? ""), note: "" };
  } catch (error) {
    return { value: "", note: `\n\n${t("Steam's current launch options could not be read: {error}", { error: errorText(error) })}` };
  }
}

export type LaunchPlan = { plan: LaunchOptionsPlan | null; notice: string; cancelled?: boolean };

/** Plan the WINEDLLOVERRIDES change before any file is touched; a notice means it must be set by hand. */
export async function planLaunchOptions(game: SupportedGame): Promise<LaunchPlan> {
  if (isFolderGame(game)) return { plan: null, notice: notInSteam() };
  try {
    const plan = await prepareLaunchOptions(
      Number(game.steam_app_id), game.mod_id, game.wine_dll_overrides, game.launch_wrapper ?? "", game.game_path ?? "",
    );
    if (plan && !plan.canWrite && plan.proposedOptions !== plan.currentOptions) {
      return { plan: null, notice: t("Steam's launch-options write API is unavailable. Mod files will still be applied.") };
    }
    return { plan, notice: "" };
  } catch (error) {
    if (error instanceof LaunchCancelled) return { plan: null, notice: "", cancelled: true };
    return { plan: null, notice: errorText(error) };
  }
}

export async function confirmModRemoval(game: SupportedGame): Promise<{ quitSteam: boolean } | null> {
  if (isFolderGame(game)) return { quitSteam: false };
  try {
    return await prepareLaunchRemoval(Number(game.steam_app_id), game.mod_id, game.game_path ?? "");
  } catch {
    return { quitSteam: false };
  }
}

/** Write the planned launch options; returns the notice to show when they must be set by hand. */
export async function setPlannedLaunchOptions(game: SupportedGame, launch: LaunchPlan): Promise<string> {
  if (!launch.plan) return launch.notice;
  try {
    await applyLaunchOptions(launch.plan, game.wine_dll_overrides, game.launch_wrapper ?? "");
    return launch.notice;
  } catch (error) {
    return t("Steam launch options could not be updated: {error}. Mod files were still applied.", { error: errorText(error) });
  }
}

export type ModFilesOutcome = { warning?: string; cancelled?: boolean; offlineMode?: "kept" | "left"; conflicts: string[]; iniWarning: string };

let modFileChanges = 0;

/** True while a mod's files are applied or removed: the automatic catalog refresh and scan wait for the next open. */
export const modFilesChanging = () => modFileChanges > 0;

/**
 * Apply or remove a mod's files. Existing files that differ are confirmed with the user and the
 * call is repeated with the answer. Throws when the backend reports an error.
 */
export async function setModFiles(
  game: SupportedGame & { game_path: string },
  applied: boolean,
): Promise<ModFilesOutcome> {
  modFileChanges += 1;
  try {
    return await changeModFiles(game, applied);
  } finally {
    modFileChanges -= 1;
  }
}

async function changeModFiles(
  game: SupportedGame & { game_path: string },
  applied: boolean,
): Promise<ModFilesOutcome> {
  const result = await setModApplied(game.mod_id, game.game_path, applied, null, null);
  if (result.offline) {
    if (!await confirmGoOnline()) return { cancelled: true, offlineMode: "kept", conflicts: [], iniWarning: "" };
    await setOfflineMode(false);
    return { ...await changeModFiles(game, applied), offlineMode: "left" };
  }
  if (result.warning) return { warning: result.warning, conflicts: [], iniWarning: "" };
  const iniWarning = result.ini_adjustment_warning ?? "";
  if (result.conflicting_files.length === 0) return { conflicts: [], iniWarning };
  if (result.lost_settings && !await confirmUpdate(gameName(game), game.mod_version ?? "", result.lost_settings)) {
    return { cancelled: true, conflicts: [], iniWarning };
  }
  const retry = applied
    ? await setModApplied(
        game.mod_id, game.game_path, true,
        !!result.lost_settings || await confirmFileReplacement(gameName(game), result.conflicting_files, game.backup_files ?? []),
        null,
      )
    : await setModApplied(
        game.mod_id, game.game_path, false, null,
        await confirmModifiedIniRemoval(gameName(game), result.conflicting_files, result.ini_changes ?? []),
      );
  return {
    conflicts: retry.conflicting_files,
    iniWarning: (applied ? retry.ini_adjustment_warning : undefined) ?? iniWarning,
  };
}

/** Removing the files failed: show the error together with Steam's current launch options. */
export async function showRemovalFailure(game: SupportedGame, error: unknown, refreshError: string | null) {
  const current = await currentLaunchOptions(game);
  showLaunchOptionsInfo(
    t("Mod removal failed"),
    withRefreshError(t("Could not remove {mod}: {error}", { mod: game.mod_name, error: errorText(error) }) + current.note, refreshError),
    [{ label: t("Current Steam launch options"), value: current.value }],
  );
}

/**
 * After the files are removed, drop the override groups this plugin added and show what Steam has now.
 * Returns the status-refresh error, if any.
 */
export async function removeModLaunchOptions(
  game: SupportedGame,
  refresh: () => Promise<string | null>,
  quitSteam = false,
): Promise<string | null> {
  if (isFolderGame(game)) {
    const refreshError = await refresh();
    showLaunchOptionsInfo(
      t("Mod files removed"),
      t("If you set {option} where you start {game}, you can remove it now.", { option: requiredLaunchOption(game), game: gameName(game) }),
      [],
    );
    return refreshError;
  }
  try {
    const removal = await removeLaunchOptions(Number(game.steam_app_id), game.mod_id, game.game_path ?? "", quitSteam);
    const refreshError = await refresh();
    if (!removal.hadRecord) {
      showLaunchOptionsInfo(t("Mod files deleted successfully"), "", [
        { label: t("Current Steam options"), value: removal.currentOptions },
      ]);
    } else {
      showLaunchOptionsInfo(
        t("Mod files removed"),
        removal.changed
          ? t("Removed {mod} files and the launch-option settings the plugin added. Other launch-option arguments were kept.", { mod: game.mod_name })
          : t("Removed {mod} files. The launch-option settings the plugin added were no longer there, so Steam launch options were left unchanged.", { mod: game.mod_name }),
        [
          { label: t("Launch options before removing"), value: removal.currentOptions },
          { label: t("Launch options after removing"), value: removal.updatedOptions },
        ],
      );
    }
    return refreshError;
  } catch (error) {
    const refreshError = await refresh();
    const current = await currentLaunchOptions(game);
    showLaunchOptionsInfo(
      t("Launch options removal failed"),
      withRefreshError(
        t("{mod} files were removed, but Steam's launch options could not be updated: {error}", { mod: game.mod_name, error: errorText(error) }) + current.note
          + (game.launch_wrapper ? `\n\n${t("If you set {option} where you start {game}, you can remove it now.", { option: requiredLaunchOption(game), game: gameName(game) })}` : ""),
        refreshError,
      ),
      [{ label: t("Current Steam launch options"), value: current.value }],
    );
    return null;
  }
}
