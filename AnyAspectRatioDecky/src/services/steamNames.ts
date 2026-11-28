import { isFolderGame, type SupportedGameReport } from "./types";

type AppStore = { GetAppOverviewByAppID?: (appId: number) => { display_name?: unknown } | null | undefined };

/**
 * Adds the name Steam's library shows for each game, in the Steam client's language.
 * Only Decky has a Steam client to ask; elsewhere, and for games found in folders, the catalog name stays.
 */
export function withSteamNames(report: SupportedGameReport): SupportedGameReport {
  const store = (globalThis as { appStore?: AppStore }).appStore;
  if (!store?.GetAppOverviewByAppID) return report;
  return {
    ...report,
    supported_games: report.supported_games.map((game) => {
      if (isFolderGame(game)) return game;
      let name: unknown;
      try {
        name = store.GetAppOverviewByAppID?.(Number(game.steam_app_id))?.display_name;
      } catch {
        name = undefined;
      }
      return typeof name === "string" && name.trim() && name !== game.app_name ? { ...game, steam_name: name } : game;
    }),
  };
}
