import {
  ButtonItem,
  PanelSection,
  PanelSectionRow,
} from "@decky/ui";
import { Fragment, useEffect, useRef, useState, useSyncExternalStore } from "react";
import { GameDetails, LogText } from "./GameDetails";
import { GameCard } from "./GameCard";
import { GameFilter } from "./GameFilter";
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
import { gameName, isFolderGame, type SupportedGameReport, type SupportedGame, type ModLogResult } from "../../services/types";
import { withSteamNames } from "../../services/steamNames";
import { applyLaunchOptions } from "../../launch_options/steamLaunchOptions";
import { t } from "../../i18n";
import {
  planLaunchOptions,
  removeModLaunchOptions,
  requiredLaunchOption,
  setModFiles,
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

function GamesTab({ dataRevision }: { dataRevision: number }) {
  const [report, setReport] = useState<SupportedGameReport | null>(null);
  const [cachedScanTime, setCachedScanTime] = useState("");
  const [pluginUsageInfo, setPluginUsageInfo] = useState<string>("");
  const [clockTick, setClockTick] = useState(0);
  const [errorMessage, setErrorMessage] = useState("");
  const [scanning, setScanning] = useState(false);
  const [scanLog, setScanLog] = useState("");
  const [scanOutdated, setScanOutdated] = useRemembered("games.scanOutdated", false);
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
  const detailRequestId = useRef(0);
  const initialRevision = useRef(dataRevision);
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

  // Scans run only on request: a catalog or settings change just says the list may be out of date.
  useEffect(() => {
    if (dataRevision === initialRevision.current) return;
    initialRevision.current = dataRevision;
    setScanOutdated(true);
  }, [dataRevision]);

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
    showErrorModal(title, message);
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
      setScanOutdated(false);
    } catch (error) {
      notifyError(t("Steam scan failed"), t("Supported game scan failed: {error}", { error: errorText(error) }));
    } finally {
      setScanning(false);
    }
  };

  /** Rescan to refresh the game list; returns the error text instead of throwing. */
  const refresh = async (): Promise<string | null> => {
    try {
      showScan(await scanSupportedGames());
      setCachedScanTime(new Date().toISOString());
      setScanOutdated(false);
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

  /** Apply or remove a mod: files first, then the Steam launch options it needs. */
  const changeModApplied = async (game: SupportedGame, applied: boolean) => {
    if (!game.game_path) return;
    const target = { ...game, game_path: game.game_path };
    const hasOverrides = game.wine_dll_overrides.length > 0;
    const step = (text: string) => setModProgress({ key: gameKey(game), step: text });
    const refreshStatus = () => {
      step(t("Refreshing status"));
      return refresh();
    };
    const filesStep = applied ? t("Copying mod files") : t("Removing mod files");
    step(applied && hasOverrides ? t("Reading launch options") : filesStep);
    setErrorMessage("");
    try {
      if (applied && game.offline_only && !await confirmOfflineMod(gameName(game))) return;
      const launch = applied && hasOverrides ? await planLaunchOptions(game) : { plan: null, notice: "" };

      let outcome: Awaited<ReturnType<typeof setModFiles>>;
      try {
        step(filesStep);
        outcome = await setModFiles(target, applied);
      } catch (error) {
        const refreshError = await refreshStatus();
        if (!applied && hasOverrides) {
          await showRemovalFailure(game, error, refreshError);
        } else {
          notifyError(
            applied ? t("Apply failed") : t("Remove failed"),
            withRefreshError(
              applied
                ? t("Could not apply {mod}: {error}", { mod: game.mod_name, error: errorText(error) })
                : t("Could not remove {mod}: {error}", { mod: game.mod_name, error: errorText(error) }),
              refreshError,
            ),
          );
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
      if (outcome.iniWarning) setErrorMessage(outcome.iniWarning);

      if (!applied) {
        if (hasOverrides) step(t("Removing launch options"));
        const refreshError = hasOverrides ? await removeModLaunchOptions(game, refreshStatus) : await refreshStatus();
        if (refreshError && hasOverrides) setErrorMessage(t("Status refresh failed: {error}", { error: refreshError }));
        else if (refreshError) {
          notifyError(t("Status refresh failed"), t("Operation completed, but refreshing status failed: {error}", { error: refreshError }));
        }
        return;
      }
      let notice = launch.notice;
      if (launch.plan) {
        try {
          step(t("Setting launch options"));
          await applyLaunchOptions(launch.plan, game.wine_dll_overrides);
        } catch (error) {
          notice = t("Steam launch options could not be updated: {error}. Mod files were still applied.", { error: errorText(error) });
        }
      }
      const refreshError = await refreshStatus();
      if (notice) {
        const setting = requiredLaunchOption(game);
        showLaunchOptionsInfo(
          t("Launch options not updated"),
          withRefreshError(`${notice}

${t("Required setting: {setting}", { setting })}`, refreshError),
          [{ label: t("Required Steam launch option"), value: setting }],
        );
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
  for (const game of [...(report?.supported_games ?? [])].sort(
    (a, b) => Number(!!a.manual) - Number(!!b.manual),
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
  // Cards keep their position in the full list as their number, so a filtered card reads the same.
  const shownGroups = gameGroups
    .map((group, position) => ({ group, position }))
    .filter(({ group }) => group.some((game) => gameMatchesFilter(game, filter)));

  const batchGames = gameGroups
    .map(([first]) => (first.ambiguity_group && !first.match_locked ? undefined : first))
    .filter((game): game is SupportedGame & { game_path: string } =>
      !!game?.game_path && !game.manual && (!!game.update_available ||
        (game.file_status === "not_detected" && !(game.download_page && !game.download_file))));
  const newGames = batchGames.filter((game) => game.file_status === "not_detected");

  const applyMod = async (game: SupportedGame & { game_path: string }, problems: string[]) => {
    const isNew = game.file_status === "not_detected";
    const launchProblem = (notice: string) => problems.push(
      `${gameName(game)}: ${notice}\n${t("Required setting: {setting}", { setting: requiredLaunchOption(game) })}`,
    );
    if (isNew && game.offline_only && !await confirmOfflineMod(gameName(game))) {
      problems.push(t("Skipped {mod}", { mod: gameName(game) }));
      return;
    }
    setModProgress({ key: gameKey(game), step: t("Copying mod files") });
    try {
      const outcome = await setModFiles(game, true);
      if (outcome.iniWarning) problems.push(`${gameName(game)}: ${outcome.iniWarning}`);
    } catch (error) {
      problems.push(t("Could not apply {mod}: {error}", { mod: gameName(game), error: errorText(error) }));
      return;
    }
    if (game.wine_dll_overrides.length === 0) return;
    if (isFolderGame(game)) {
      if (isNew) launchProblem(t("Launch options not updated"));
      return;
    }
    setModProgress({ key: gameKey(game), step: t("Setting launch options") });
    try {
      const launch = await planLaunchOptions(game);
      if (launch.notice) launchProblem(launch.notice);
      if (launch.plan) await applyLaunchOptions(launch.plan, game.wine_dll_overrides);
    } catch (error) {
      launchProblem(t("Steam launch options could not be updated: {error}. Mod files were still applied.", { error: errorText(error) }));
    }
  };

  const applyAllMods = () => {
    if (updateAllRun) return;
    updateAllRun = (async () => {
      const problems: string[] = [];
      try {
        if (newGames.length && !await confirmBatchApply(newGames.map(gameName))) return;
        setErrorMessage("");
        for (const [done, game] of batchGames.entries()) {
          setUpdateAllProgress({ done, total: batchGames.length, game: gameName(game) });
          await applyMod(game, problems);
        }
        setUpdateAllProgress({ done: batchGames.length, total: batchGames.length, game: t("Refreshing status") });
        const refreshError = await refresh();
        if (refreshError) problems.push(t("Status refresh failed: {error}", { error: refreshError }));
      } catch (error) {
        problems.push(errorText(error));
      } finally {
        updateAllRun = null;
        setUpdateAllProgress(null);
        setToggleRevision((revision) => revision + 1);
        setModProgress(null);
      }
      if (problems.length) notifyError(t("Some mods need attention"), problems.join("\n\n"));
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
      {!selectedGame && (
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
                ? t("Found {count} supported games.", { count: gameGroups.length }) +
                  (cachedScanTime ? " " + t("Last scanned {time}.", { time: formatRelativeTime(cachedScanTime) }) : "")
                : t("Steam libraries have not been scanned."))}
          </div>
        </PanelSectionRow>
      )}
      {!selectedGame && report && scanOutdated && (
        <PanelSectionRow>
          <div role="status">{t("The catalog or settings changed. Press Scan to refresh this list.")}</div>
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
      {!selectedGame && !updateAll && batchGames.length > 0 && (
        <PanelSectionRow>
          <ButtonItem layout="below" onClick={applyAllMods} disabled={scanning || updatingMod}>
            {newGames.length === batchGames.length
              ? t("Apply all mods ({count})", { count: batchGames.length })
              : newGames.length
                ? t("Apply {apply} and update {update} mods", { apply: newGames.length, update: batchGames.length - newGames.length })
                : t("Update all mods ({count})", { count: batchGames.length })}
          </ButtonItem>
        </PanelSectionRow>
      )}
      {!selectedGame && gameGroups.length > 0 && (
        <PanelSectionRow>
          <GameFilter value={filter} onChange={setFilter} />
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
        const selectGame = async () => {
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
            await changeModApplied(chosen, true);
          } else {
            await openGameReadme(chosen);
          }
        };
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
              onSelect={() => void selectGame()}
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
