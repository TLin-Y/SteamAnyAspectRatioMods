import {
  ButtonItem,
  DialogButton,
  PanelSection,
  PanelSectionRow,
  showModal,
} from "@decky/ui";
import { Fragment, useEffect, useRef, useState, useSyncExternalStore } from "react";
import { GameDetails, LogText } from "./GameDetails";
import { GameCard } from "./GameCard";
import { GameFilter } from "./GameFilter";
import { hideableGames, ExcludedGamesPicker } from "./ExcludedGamesPicker";
import { useManualRefresh } from "../../services/manualRefresh";
import { useIniEditor } from "./useIniEditor";
import { gameMatchesFilter } from "../../services/gameFilter";

import {
  scanSupportedGames,
  getCachedScan,
  clearMatchedGame,
  getModLog,
  getModReadme,
  selectMatchedGame,
  getDiskUsage,
  getLog,
  importAuthorDownload,
  getDownloadsFolder,
  excludeGame,
  includeGame,
  DEFAULT_PICKER_DIRECTORY,
} from "../../services/callables";
import { openFilePicker } from "@decky/api";
import type { FileSelectionType } from "@decky/api";
import {
  confirmBatchApply,
  confirmOfflineMod,
  showErrorModal,
  showLaunchOptionsInfo,
  chooseGame,
} from "../../services/modals";
import { errorText, formatBytes, formatRelativeTime, HIGHLIGHT_YELLOW } from "../../services/formatters";
import { useRemembered } from "../../services/remembered";
import { applyBlocked, gameName, type SupportedGameReport, type SupportedGame, type ModLogResult } from "../../services/types";
import { withSteamNames } from "../../services/steamNames";
import { t } from "../../i18n";
import {
  confirmModRemoval,
  type LaunchPlan,
  planLaunchOptions,
  removeModLaunchOptions,
  requiredLaunchOption,
  modFilesChanging,
  setModFiles,
  setPlannedLaunchOptions,
  showRemovalFailure,
  withRefreshError,
} from "../../services/modToggle";

const gameKey = (game: SupportedGame) => `${game.steam_app_id}-${game.game_path}-${game.mod_id}`;
let updateAllRun: Promise<void> | null = null;
type UpdateAllProgress = { done: number; total: number; game: string } | null;
let updateAllProgress: UpdateAllProgress = null;
const updateAllListeners = new Set<() => void>();
const setUpdateAllProgress = (progress: UpdateAllProgress) => {
  updateAllProgress = progress;
  updateAllListeners.forEach((listener) => listener());
};
const subscribeUpdateAll = (listener: () => void) => {
  updateAllListeners.add(listener);
  return () => {
    updateAllListeners.delete(listener);
  };
};

function GamesTab({ dataRevision, hiddenRevision = 0, scanRequest = 0, offlineMode = false }: {
  dataRevision: number; hiddenRevision?: number; scanRequest?: number; offlineMode?: boolean;
}) {
  const manualRefresh = useManualRefresh();
  const [report, setReport] = useState<SupportedGameReport | null>(null);
  const [cachedScanTime, setCachedScanTime] = useState("");
  const [pluginUsageInfo, setPluginUsageInfo] = useState<string>("");
  const [clockTick, setClockTick] = useState(0);
  const [errorMessage, setErrorMessage] = useState("");
  const [scanning, setScanning] = useState(false);
  const [autoScanning, setAutoScanning] = useState(false);
  const [scanLog, setScanLog] = useState("");
  // The step a running mod change is on, shown on that game's card; null when nothing runs.
  const [modProgress, setModProgress] = useState<{ key: string; step: string } | null>(null);
  const updateAll = useSyncExternalStore(subscribeUpdateAll, () => updateAllProgress);
  const updatingMod = modProgress !== null || updateAll !== null;
  const [toggleRevision, setToggleRevision] = useState(0);
  const [selectedGameKey, setSelectedGameKey] = useRemembered<string | null>("games.selected", null);
  const [ambiguitySelections, setAmbiguitySelections] = useState<Record<string, string>>({});
  const [detailView, setDetailView] = useRemembered<"manage" | "readme" | "log">("games.detailView", "manage");
  const [readmeTitle, setReadmeTitle] = useState("");
  const [readmeContent, setReadmeContent] = useState("");
  const [readmeLoading, setReadmeLoading] = useState(false);
  const [modLogs, setModLogs] = useState<ModLogResult[] | null>(null);
  const [filter, setFilter] = useRemembered("games.filter", "");
  const [sortBy, setSortBy] = useRemembered<"installed" | "name">("games.sort", "installed");
  const detailRequestId = useRef(0);
  const shownHiddenRevision = useRef(hiddenRevision);
  const scanStarted = useRef(false);
  // After a remount the remembered game's details (INI, ReadMe or log) are loaded again.
  const restoringDetails = useRef(selectedGameKey !== null);

  useEffect(() => {
    let cancelled = false;
    const showCachedScan = (replace: boolean) => getCachedScan()
      .then((cached) => {
        if (cancelled || !cached || scanStarted.current) return;
        setReport((current) => (replace ? null : current) ?? withSteamNames(cached.report));
        setCachedScanTime(cached.scanned_at);
      })
      .catch(() => {});
    void showCachedScan(false);
    void updateAllRun?.then(() => showCachedScan(true));
    return () => {
      cancelled = true;
    };
  }, []);

  useEffect(() => {
    if (hiddenRevision === shownHiddenRevision.current) return;
    shownHiddenRevision.current = hiddenRevision;
    getCachedScan()
      .then((cached) => {
        if (cached) setReport(withSteamNames(cached.report));
      })
      .catch(() => {});
  }, [hiddenRevision]);

  useEffect(() => {
    let cancelled = false;
    getDiskUsage()
      .then((bytes) => {
        if (cancelled) return;
        setPluginUsageInfo(t("Plugin disk usage: {size}", { size: formatBytes(bytes) }));
      })
      .catch((error) => {
        if (!cancelled) setPluginUsageInfo(t("Disk usage unavailable: {error}", { error: errorText(error) }));
      });
    return () => {
      cancelled = true;
    };
  }, [dataRevision, cachedScanTime, clockTick]);

  useEffect(() => {
    const timer = window.setInterval(() => setClockTick((tick) => tick + 1), 60_000);
    return () => window.clearInterval(timer);
  }, []);


  // While scanning, show the plugin log lines written since "Scan started" (slow SD cards and USB drives).
  useEffect(() => {
    if (!scanning) {
      setScanLog("");
      return;
    }
    const timer = window.setInterval(() => {
      getLog(200).then(({ content }) => {
        const lines = content.split("\n");
        const start = lines.map((line) => line.endsWith(" Scan started")).lastIndexOf(true);
        const recent = start < 0 ? [] : lines.slice(start + 1).slice(-8);
        setScanLog(recent.map((line) => line.replace(/^\S+ \S+ \w+ /, "")).join("\n")); // Drop date, time, level.
      }, () => undefined);
    }, 1000);
    return () => window.clearInterval(timer);
  }, [scanning]);

  const showScan = (scan: SupportedGameReport) => setReport(withSteamNames(scan));

  const notifyError = (title: string, message: string) => {
    setErrorMessage(message);
    return showErrorModal(title, message);
  };

  const scanForSupportedGames = async () => {
    scanStarted.current = true;
    setScanning(true);
    setReport(null);
    setCachedScanTime("");
    setErrorMessage("");
    try {
      showScan(await scanSupportedGames());
      setCachedScanTime(new Date().toISOString());
    } catch (error) {
      notifyError(t("Steam scan failed"), t("Supported game scan failed: {error}", { error: errorText(error) }));
    } finally {
      setScanning(false);
    }
  };

  useEffect(() => {
    if (!scanRequest || updateAllRun || modFilesChanging()) return;
    let open = true;
    void (async () => {
      try {
        setAutoScanning(true);
        setScanning(true);
        scanStarted.current = true;
        const scan = await scanSupportedGames();
        if (!open) return;
        showScan(scan);
        setCachedScanTime(new Date().toISOString());
      } catch (error) {
        console.error("Automatic scan failed:", error);
      } finally {
        if (open) {
          setScanning(false);
          setAutoScanning(false);
        }
      }
    })();
    return () => {
      open = false;
    };
  }, [scanRequest]);

  /** Rescan to refresh the game list; returns the error text instead of throwing. */
  const refresh = async (): Promise<string | null> => {
    try {
      showScan(await scanSupportedGames());
      setCachedScanTime(new Date().toISOString());
      return null;
    } catch (error) {
      return errorText(error);
    }
  };

  const markUpToDate = (game: SupportedGame) =>
    setReport((current) => current && {
      ...current,
      supported_games: current.supported_games.map((candidate) =>
        candidate.mod_id === game.mod_id && candidate.game_path === game.game_path
          ? { ...candidate, update_available: false }
          : candidate,
      ),
    });

  /** Forget the user's pick in every ambiguity group that pointed at this game. */
  const forgetChoice = (game: SupportedGame) =>
    setAmbiguitySelections((current) => {
      const updated = { ...current };
      if (game.ambiguity_group) delete updated[game.ambiguity_group];
      for (const candidate of report?.supported_games ?? []) {
        const group = candidate.ambiguity_group;
        if (
          group && candidate.mod_id === game.mod_id &&
          candidate.game_path === game.game_path &&
          current[group] === gameKey(candidate)
        ) delete updated[group];
      }
      return updated;
    });

 const changeModApplied = async (game: SupportedGame, applied: boolean, batch = false) => {
    if (!game.game_path) return;
    const target = { ...game, game_path: game.game_path };
    const hasOverrides = game.wine_dll_overrides.length > 0 || !!game.launch_wrapper;
    const step = (text: string) => setModProgress({ key: gameKey(game), step: text });
    const refreshStatus = async () => {
      if (batch) return null;
      step(t("Refreshing status"));
      return refresh();
    };
    const filesStep = applied ? t("Copying mod files") : t("Removing mod files");
    step(hasOverrides ? t("Reading launch options") : filesStep);
    setErrorMessage("");
    try {
      if (applied && game.offline_only && !await confirmOfflineMod(gameName(game))) return;
      const launch: LaunchPlan = applied && hasOverrides ? await planLaunchOptions(game) : { plan: null, notice: "" };
      if (launch.cancelled) return;
      const removal = !applied && hasOverrides ? await confirmModRemoval(game) : { quitSteam: false };
      if (!removal) return;

      let outcome: Awaited<ReturnType<typeof setModFiles>>;
      try {
        step(filesStep);
        outcome = await setModFiles(target, applied);
      } catch (error) {
        const refreshError = await refreshStatus();
        if (!applied && hasOverrides) {
          await showRemovalFailure(game, error, refreshError);
        } else {
          const closed = notifyError(
            applied ? t("Apply failed") : t("Remove failed"),
            withRefreshError(
              applied
                ? t("Could not apply {mod}: {error}", { mod: game.mod_name, error: errorText(error) })
                : t("Could not remove {mod}: {error}", { mod: game.mod_name, error: errorText(error) }),
              refreshError,
            ),
          );
          if (batch) await closed;
        }
        return;
      }
      if (outcome.warning) {
        showErrorModal(t("Mod removal needs attention"), outcome.warning);
        await refreshStatus();
        return;
      }
      if (outcome.conflicts.length === 0) {
        if (applied) markUpToDate(game);
        else forgetChoice(game);
      }
      if (outcome.iniWarning && batch) await showErrorModal(gameName(game), outcome.iniWarning);
      else if (outcome.iniWarning) setErrorMessage(outcome.iniWarning);

      if (!applied) {
        if (hasOverrides) step(t("Removing launch options"));
        const refreshError = hasOverrides ? await removeModLaunchOptions(game, refreshStatus, removal.quitSteam) : await refreshStatus();
        if (refreshError && hasOverrides) setErrorMessage(t("Status refresh failed: {error}", { error: refreshError }));
        else if (refreshError) {
          notifyError(t("Status refresh failed"), t("Operation completed, but refreshing status failed: {error}", { error: refreshError }));
        }
        return;
      }
      if (launch.plan) step(t("Setting launch options"));
      const notice = await setPlannedLaunchOptions(game, launch);
      const refreshError = await refreshStatus();
      if (notice) {
        const setting = requiredLaunchOption(game);
        const closed = showLaunchOptionsInfo(
          t("Set this launch option"),
          withRefreshError(notice, refreshError),
          [{ label: t("Required Steam launch option"), value: setting }],
        );
        if (batch) await closed;
      } else if (refreshError) {
        notifyError(t("Status refresh failed"), t("Operation completed, but refreshing status failed: {error}", { error: refreshError }));
      }
    } finally {
      setToggleRevision((revision) => revision + 1);
      setModProgress(null);
    }
  };

  const selectedGame = report?.supported_games.find(
    (game) => gameKey(game) === selectedGameKey,
  );
  const ini = useIniEditor({
    game: selectedGame, gameKey, requestId: detailRequestId, refresh,
    notifyError: (title, message) => failDetails(title, message),
  });
  const gameGroups: SupportedGameReport["supported_games"][] = [];
  const ambiguityGroups = new Map<string, SupportedGameReport["supported_games"]>();
  const byName = (a: SupportedGame, b: SupportedGame) => gameName(a).localeCompare(gameName(b));
  for (const game of (report?.supported_games ?? []).filter((game) => !game.excluded).sort(
    (a, b) => Number(!!a.manual) - Number(!!b.manual)
      || (sortBy === "installed" ? (b.installed_at ?? 0) - (a.installed_at ?? 0) : 0)
      || byName(a, b),
  )) {
    if (!game.ambiguity_group) {
      gameGroups.push([game]);
      continue;
    }
    let group = ambiguityGroups.get(game.ambiguity_group);
    if (!group) {
      group = [];
      ambiguityGroups.set(game.ambiguity_group, group);
      gameGroups.push(group);
    }
    group.push(game);
  }
  const copyKey = (game: SupportedGame) => `${game.steam_app_id}:${game.mod_id}`;
  const copies = new Map<string, number>();
  for (const [first] of gameGroups) copies.set(copyKey(first), (copies.get(copyKey(first)) ?? 0) + 1);
  // Cards keep their position in the full list as their number, so a filtered card reads the same.
  const shownGroups = gameGroups
    .map((group, position) => ({ group, position }))
    .filter(({ group }) => group.some((game) => gameMatchesFilter(game, filter)));

  const selectGame = async (group: SupportedGame[], batch = false) => {
    const groupId = group[0].ambiguity_group;
    if (!groupId) return;
    const chosen = await chooseGame(group);
    if (!chosen) {
      setToggleRevision((revision) => revision + 1);
      return;
    }
    if (!chosen.game_path) {
      notifyError(t("Game selection failed"), t("The selected game folder is unavailable. Scan again and retry."));
      return;
    }
    try {
      await selectMatchedGame(groupId, chosen.mod_id, chosen.game_path);
    } catch (error) {
      notifyError(t("Game selection failed"), errorText(error));
      setToggleRevision((revision) => revision + 1);
      return;
    }
    setAmbiguitySelections((current) => ({ ...current, [groupId]: gameKey(chosen) }));
    if (!chosen.manual) {
      await changeModApplied(chosen, true, batch);
    } else if (!batch) {
      // In a batch the next game would follow while the ReadMe is open; its card keeps the ReadMe button.
      await openGameReadme(chosen);
    }
  };

  const allGames = report?.supported_games ?? [];
  const hiddenCount = hideableGames(allGames).filter(([, game]) => game.excluded).length;

  const changeExcluded = async (key: string, game: SupportedGame, excluded: boolean) => {
    try {
      if (excluded) await excludeGame(game.steam_app_id, game.game_path ?? "", gameName(game));
      else await includeGame(key);
    } catch (error) {
      notifyError(t("Could not change the excluded games"), errorText(error));
      return false;
    }
    const cached = await getCachedScan().catch(() => null);
    if (cached) setReport(withSteamNames(cached.report));
    return true;
  };

  const editHidden = () => {
    const modal = showModal(
      <ExcludedGamesPicker games={allGames} onChange={changeExcluded} closeModal={() => modal.Close()} />,
    );
  };

  const unresolved = ([first]: SupportedGame[]) => !!first.ambiguity_group && !first.match_locked;
  const needsApply = (game: SupportedGame) => game.file_status !== "complete" && !(game.download_page && !game.download_file);
  // A choice still to make is offered as one item: any of its games may need the mod, and choosing is never an update.
  const batchGroups = gameGroups.filter((group) => !!group[0].game_path && !group[0].manual && !applyBlocked(group[0]) &&
    (unresolved(group) ? group.some((game) => needsApply(game) || !!game.update_available) : !!group[0].update_available || group.every(needsApply)));
  const newGroups = batchGroups.filter((group) => unresolved(group) || group[0].file_status !== "complete");

  const applyAllMods = () => {
    if (updateAllRun) return;
    updateAllRun = (async () => {
      try {
        const listed = batchGroups.map((group) =>
          newGroups.includes(group) ? gameName(group[0]) : `${gameName(group[0])} (${t("Update")})`);
        if (newGroups.length && !await confirmBatchApply(listed)) return;
        for (const [done, group] of batchGroups.entries()) {
          setUpdateAllProgress({ done, total: batchGroups.length, game: gameName(group[0]) });
          await (unresolved(group) ? selectGame(group, true) : changeModApplied(group[0], true, true));
        }
        setUpdateAllProgress({ done: batchGroups.length, total: batchGroups.length, game: t("Refreshing status") });
        const refreshError = await refresh();
        if (refreshError) showErrorModal(t("Status refresh failed"), refreshError);
      } catch (error) {
        showErrorModal(t("Apply failed"), errorText(error));
      } finally {
        updateAllRun = null;
        setUpdateAllProgress(null);
      }
    })();
    return updateAllRun;
  };

  const leaveDetails = () => {
    detailRequestId.current += 1;
    ini.close();
    setSelectedGameKey(null);
    setDetailView("manage");
    setReadmeLoading(false);
  };

  // Steam remounts the panel when the error dialog closes, and a remount reopens the remembered
  // game; staying on a page that failed to load would show the same error again forever.
  const failDetails = (title: string, message: string) => {
    leaveDetails();
    notifyError(title, message);
  };

  const openGameDetails = async (game: SupportedGame) => {
    const requestId = ++detailRequestId.current;
    setSelectedGameKey(gameKey(game));
    setDetailView("manage");
    const error = await ini.open(game, requestId);
    if (error) failDetails(t("Could not load configuration"), error);
  };

  const openGameReadme = async (
    game: SupportedGame,
  ) => {
    const requestId = ++detailRequestId.current;
    setSelectedGameKey(gameKey(game));
    setDetailView("readme");
    setReadmeTitle("");
    setReadmeContent("");
    setReadmeLoading(true);
    try {
      const readme = await getModReadme(game.mod_id);
      if (requestId !== detailRequestId.current) return;
      setReadmeTitle(readme.title);
      setReadmeContent(readme.content);
    } catch (error) {
      if (requestId === detailRequestId.current) {
        failDetails(t("Could not load ReadMe"), errorText(error));
      }
    } finally {
      if (requestId === detailRequestId.current) {
        setReadmeLoading(false);
      }
    }
  };

  const openGameLog = async (game: SupportedGame) => {
    if (!game.game_path) return;
    const requestId = ++detailRequestId.current;
    setSelectedGameKey(gameKey(game));
    setDetailView("log");
    setModLogs(null);
    const gamePath = game.game_path;
    const results = await Promise.all((game.log_files ?? []).map(async (name): Promise<ModLogResult> => {
      try {
        return await getModLog(game.mod_id, gamePath, name);
      } catch (error) {
        return { name, error: errorText(error) };
      }
    }));
    if (requestId === detailRequestId.current) setModLogs(results);
  };

  useEffect(() => {
    if (!restoringDetails.current || !selectedGame) return;
    restoringDetails.current = false;
    if (detailView === "readme") void openGameReadme(selectedGame);
    else if (detailView === "log") void openGameLog(selectedGame);
    else void openGameDetails(selectedGame);
  }, [selectedGame]);

  const chooseDownload = async (game: SupportedGame) => {
    let picked;
    try {
      const start = await getDownloadsFolder().catch(() => DEFAULT_PICKER_DIRECTORY);
      picked = await openFilePicker(0 as FileSelectionType, start, true, false, undefined, ["zip"]);
    } catch {
      return;
    }
    setModProgress({ key: gameKey(game), step: t("Checking the zip") });
    try {
      await importAuthorDownload(game.mod_id, picked.realpath || picked.path);
      const refreshError = await refresh();
      if (refreshError) notifyError(t("Status refresh failed"), refreshError);
    } catch (error) {
      notifyError(t("Could not use this zip"), errorText(error));
    } finally {
      setModProgress(null);
    }
  };

  const resetGameChoice = async (game: SupportedGame) => {
    const group = game.ambiguity_group;
    if (!group || !game.game_path) return;
    setModProgress({ key: gameKey(game), step: t("Clearing game choice") });
    try {
      await clearMatchedGame(group, game.mod_id, game.game_path);
      setAmbiguitySelections((current) => {
        const updated = { ...current };
        delete updated[group];
        return updated;
      });
      const refreshError = await refresh();
      if (refreshError) {
        setReport(null);
        notifyError(t("Status refresh failed"), t("Choice cleared; scan again: {error}", { error: refreshError }));
      }
    } catch (error) {
      notifyError(t("Could not clear game choice"), errorText(error));
    } finally {
      setModProgress(null);
    }
  };



  return (
    <PanelSection>
      {!selectedGame && autoScanning && (
        <PanelSectionRow>
          <div role="status" style={{ width: "100%" }}>
            <div style={{ color: HIGHLIGHT_YELLOW, fontSize: "0.85em" }}>{t("Scanning Steam libraries...")}</div>
            <div style={{ height: "6px", marginTop: "4px", borderRadius: "3px", background: "rgba(255,255,255,0.2)", overflow: "hidden" }}>
              <div style={{
                height: "100%", width: "30%", borderRadius: "3px", background: HIGHLIGHT_YELLOW,
                animation: "aar-auto-check 1.2s ease-in-out infinite",
              }} />
            </div>
            <style>{"@keyframes aar-auto-check { from { transform: translateX(-100%); } to { transform: translateX(340%); } }"}</style>
          </div>
        </PanelSectionRow>
      )}
      {!selectedGame && manualRefresh && (
        <PanelSectionRow>
          <ButtonItem
            layout="below"
            onClick={scanForSupportedGames}
            disabled={scanning || updatingMod}
          >
            {scanning ? t("Scanning Steam libraries...") : t("Scan for supported games")}
          </ButtonItem>
        </PanelSectionRow>
      )}
      {!selectedGame && scanLog && (
        <PanelSectionRow>
          <div style={{ fontSize: "12px", opacity: 0.8, width: "100%" }}><LogText text={scanLog} /></div>
        </PanelSectionRow>
      )}
      {!selectedGame && (
        <PanelSectionRow>
          <div role="status">
            {errorMessage ||
              (report
                ? (cachedScanTime
                  ? (offlineMode
                    ? t("Found {count} supported games. Scanned {time}; the mod list does not update in offline mode.", { count: gameGroups.length, time: "\u0000" })
                    : t("Found {count} supported games. Mod list updated {time}.", { count: gameGroups.length, time: "\u0000" }))
                    .split("\u0000")
                    .flatMap((part, index) => index === 0 ? [part] : [
                      <span key="time" style={{ color: HIGHLIGHT_YELLOW }}>{formatRelativeTime(cachedScanTime)}</span>, part,
                    ])
                  : t("Found {count} supported games.", { count: gameGroups.length }))
                : t("Steam libraries have not been scanned."))}
          </div>
        </PanelSectionRow>
      )}
      {!selectedGame && allGames.length > 0 && (
        <PanelSectionRow>
          <DialogButton
            style={{ width: "auto", minWidth: 0, padding: "4px 10px", fontSize: "0.85em", color: "#8b929a" }}
            onClick={editHidden}
            disabled={scanning || updatingMod}
          >
            {t("Excluded games: {count}", { count: hiddenCount })}
          </DialogButton>
        </PanelSectionRow>
      )}
      {!selectedGame && allGames.some((game) => game.offline_only) && (
        <PanelSectionRow>
          <div style={{ fontSize: "0.8em", opacity: 0.8 }}>{t("Offline-only mods are excluded by default.")}</div>
        </PanelSectionRow>
      )}
      {!selectedGame && pluginUsageInfo && (
        <PanelSectionRow>
          <div role="status">{pluginUsageInfo}</div>
        </PanelSectionRow>
      )}
      {!selectedGame && updateAll && (
        <PanelSectionRow>
          <div role="status" style={{ width: "100%" }}>
            <div style={{ color: HIGHLIGHT_YELLOW, overflowWrap: "anywhere" }}>
              {`${Math.min(updateAll.done + 1, updateAll.total)}/${updateAll.total}: ${updateAll.game}`}
            </div>
            <div style={{ height: "6px", marginTop: "4px", borderRadius: "3px", background: "rgba(255,255,255,0.2)" }}>
              <div style={{
                height: "100%", borderRadius: "3px", background: HIGHLIGHT_YELLOW,
                width: `${(100 * updateAll.done) / updateAll.total}%`,
              }} />
            </div>
          </div>
        </PanelSectionRow>
      )}
      {!selectedGame && !updateAll && batchGroups.length > 0 && (
        <PanelSectionRow>
          <ButtonItem layout="below" onClick={applyAllMods} disabled={scanning || updatingMod}>
            {newGroups.length === batchGroups.length
              ? t("Apply all mods ({count})", { count: batchGroups.length })
              : newGroups.length
                ? t("Apply {apply} and update {update} mods", { apply: newGroups.length, update: batchGroups.length - newGroups.length })
                : t("Update all mods ({count})", { count: batchGroups.length })}
          </ButtonItem>
        </PanelSectionRow>
      )}
      {!selectedGame && gameGroups.length > 0 && (
        <PanelSectionRow>
          <div style={{ display: "flex", alignItems: "center", gap: "6px", width: "100%" }}>
            <div style={{ flex: 1, minWidth: 0 }}><GameFilter value={filter} onChange={setFilter} /></div>
            <DialogButton
              aria-label={sortBy === "installed" ? t("Newest first") : t("By name")}
              style={{ width: "auto", minWidth: 0, flex: "0 0 auto", padding: "4px 8px", fontSize: "0.85em" }}
              onClick={() => setSortBy(sortBy === "installed" ? "name" : "installed")}
            >
              {sortBy === "installed" ? "🕒" : "A-Z"}
            </DialogButton>
          </div>
        </PanelSectionRow>
      )}
      {!selectedGame && filter.trim() && (
        <PanelSectionRow>
          <div role="status">
            {shownGroups.length
              ? t("Showing {shown} of {total} games.", { shown: shownGroups.length, total: gameGroups.length })
              : t("No games match \"{filter}\".", { filter: filter.trim() })}
          </div>
        </PanelSectionRow>
      )}
      {report?.supported_games.length === 0 && (
        <PanelSectionRow>
          <div role="status">{t("No catalogued games were found in the scanned Steam libraries.")}</div>
        </PanelSectionRow>
      )}
      {selectedGame ? (
        <GameDetails
          game={selectedGame}
          view={detailView}
          readme={{ title: readmeTitle, content: readmeContent, loading: readmeLoading }}
          logs={modLogs}
          ini={ini.state}
          onBack={leaveDetails}
          onIniCommit={ini.commit}
        />
      ) : shownGroups.map(({ group, position: index }, shownIndex, ordered) => {

        const first = group[0];
        const groupId = first.ambiguity_group;
        const game = first.match_locked ? first : groupId
          ? group.find((candidate) => gameKey(candidate) === ambiguitySelections[groupId])
          : first;
        return (
          <Fragment key={groupId ?? gameKey(first)}>
            {first.manual && !ordered[shownIndex - 1]?.group[0].manual && (
              <PanelSection title={t("Manual fixes")}>
                <PanelSectionRow>
                  <div>{t("These fixes cannot be installed automatically. Open the ReadMe for the steps.")}</div>
                </PanelSectionRow>
              </PanelSection>
            )}
            <GameCard
              first={first}
              game={game}
              index={index}
              groupId={groupId}
              toggleRevision={toggleRevision}
              updating={updatingMod}
              progress={game && modProgress?.key === gameKey(game) ? modProgress.step : null}
              readmeLoading={readmeLoading}
              showFolder={(copies.get(copyKey(first)) ?? 0) > 1}
              onSelect={() => void selectGame(group)}
              onApply={(selected, applied) => void changeModApplied(selected, applied)}
              onClear={(selected) => void resetGameChoice(selected)}
              onEdit={(selected) => void openGameDetails(selected)}
              onReadme={(selected) => void openGameReadme(selected)}
              onLog={(selected) => void openGameLog(selected)}
              onChooseDownload={(selected) => void chooseDownload(selected)}
            />
          </Fragment>
        );
      })}

      {!selectedGame && report?.warnings
        .filter((warning) => !warning.startsWith("Steam library is unavailable:"))
        .map((warning, index) => (
          <PanelSectionRow key={`${index}-${warning}`}>
            <div role="status">{warning}</div>
          </PanelSectionRow>
        ))}
    </PanelSection>
  );
}

export default GamesTab;
