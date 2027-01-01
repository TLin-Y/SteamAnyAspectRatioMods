import {
  PanelSection,
  PanelSectionRow,
} from "@decky/ui";
import { useEffect, useRef, useState } from "react";
import { GameDetails } from "./GameDetails";
import { LogText } from "./LogText";
import { GameCard } from "./GameCard";
import { GameFilter } from "./GameFilter";
import { AppliedCount, Button, ButtonRow, Divider, Group, Info, SmallButton, Steady, Wide, type GroupBarProps } from "./ui";
import { ProgressBar } from "./ProgressBar";
import { useGameList } from "./useGameList";
import { hideableGames } from "./ExcludedGamesPicker";
import { useManualRefresh } from "../../services/manualRefresh";
import { useIniEditor } from "./useIniEditor";
import { gameMatchesFilter } from "../../services/gameFilter";

import {
  clearMatchedGame,
  getModLog,
  getModReadme,
  selectMatchedGame,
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
import { errorText, formatRelativeTime } from "../../services/formatters";
import { useRemembered } from "../../services/remembered";
import { applyBlocked, GAME_GROUPS, gameGroup, gameKey, gameName, modApplied, type GameGroup, type SupportedGame, type ModLogResult } from "../../services/types";
import { createStore } from "../../services/store";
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

let updateAllRun: Promise<void> | null = null;
const updateAllProgress = createStore<{ done: number; total: number; game: string } | null>(null);

function GamesTab({ hiddenRevision = 0, scanRequest = 0, checkingCatalog = false, onOnline }: {
  hiddenRevision?: number; scanRequest?: number; checkingCatalog?: boolean; onOnline?: () => void;
}) {
  const manualRefresh = useManualRefresh();
  const { report, setReport, scannedAt, scanning, scanLog, scan, showSavedScan } = useGameList();
  const [, setClockTick] = useState(0);
  const [errorMessage, setErrorMessage] = useState("");
  // The step a running mod change is on, shown on that game's card; null when nothing runs.
  const [modProgress, setModProgress] = useState<{ key: string; step: string } | null>(null);
  const updateAll = updateAllProgress.use();
  const updatingMod = modProgress !== null || updateAll !== null;
  const [toggleRevision, setToggleRevision] = useState(0);
  const [selectedGameKey, setSelectedGameKey] = useRemembered<string | null>("games.selected", null);
  const [ambiguitySelections, setAmbiguitySelections] = useState<Record<string, string>>({});
  const [detailView, setDetailView] = useRemembered<"manage" | "readme" | "log">("games.detailView", "manage");
  const [readmeContent, setReadmeContent] = useState("");
  const [readmeLoading, setReadmeLoading] = useState(false);
  const [modLogs, setModLogs] = useState<ModLogResult[] | null>(null);
  const [filter, setFilter] = useRemembered("games.filter", "");
  const [folded, setFolded] = useRemembered<GameGroup[]>("games.folded", []);
  // A search has its own folding: it starts with everything it found open, and leaves the list's folding alone.
  const [foldedInSearch, setFoldedInSearch] = useRemembered<GameGroup[]>("games.foldedInSearch", []);
  const search = (text: string) => {
    setFilter(text);
    setFoldedInSearch([]);
  };
  const [sortBy, setSortBy] = useRemembered<"installed" | "name">("games.sort", "installed");
  const detailRequestId = useRef(0);
  const stopBatch = useRef(false);
  const shownHiddenRevision = useRef(hiddenRevision);
  // After a remount the remembered game's details (INI, Readme or log) are loaded again.
  const restoringDetails = useRef(selectedGameKey !== null);

  useEffect(() => {
    void showSavedScan();
    void updateAllRun?.then(showSavedScan);
  }, []);

  useEffect(() => {
    if (hiddenRevision === shownHiddenRevision.current) return;
    shownHiddenRevision.current = hiddenRevision;
    void showSavedScan();
  }, [hiddenRevision]);

  useEffect(() => {
    const timer = window.setInterval(() => setClockTick((tick) => tick + 1), 60_000);
    return () => window.clearInterval(timer);
  }, []);

  const notifyError = (title: string, message: string) => {
    setErrorMessage(message);
    return showErrorModal(title, message);
  };

  const scanForSupportedGames = async () => {
    setErrorMessage("");
    const error = await scan("manual");
    if (error) notifyError(t("Steam scan failed"), t("Supported game scan failed: {error}", { error }));
  };

  useEffect(() => {
    if (!scanRequest || updateAllRun || modFilesChanging()) return;
    void scan("auto").then((error) => { if (error) console.error("Automatic scan failed:", error); });
  }, [scanRequest]);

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
      return scan();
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
      if (outcome.offlineMode === "left") onOnline?.();
      stopBatch.current = outcome.offlineMode === "kept";
      if (outcome.cancelled) return;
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
    game: selectedGame, requestId: detailRequestId, refresh: scan,
    notifyError: (title, message) => failDetails(title, message),
  });
  const gameGroups: SupportedGame[][] = [];
  const ambiguityGroups = new Map<string, SupportedGame[]>();
  const byName = (a: SupportedGame, b: SupportedGame) => gameName(a).localeCompare(gameName(b));
  for (const game of (report?.supported_games ?? []).filter((game) => !game.excluded).sort(
    (a, b) => GAME_GROUPS.indexOf(gameGroup(a)) - GAME_GROUPS.indexOf(gameGroup(b))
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
  const shownGroups = gameGroups.filter((group) => group.some((game) => gameMatchesFilter(game, filter)));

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
      // In a batch the next game would follow while the Readme is open; its card keeps the Readme button.
      await openGameReadme(chosen);
    }
  };

  const allGames = report?.supported_games ?? [];
  const excludedCount = hideableGames(allGames).filter(([, game]) => game.excluded).length;

  const unresolved = ([first]: SupportedGame[]) => !!first.ambiguity_group && !first.match_locked;
  const needsApply = (game: SupportedGame) => game.file_status !== "complete" && !(game.download_page && !game.download_file);
  // A choice still to make is offered as one item: any of its games may need the mod, and choosing is never an update.
  const batchGroups = gameGroups.filter((group) => !!group[0].game_path && !group[0].manual && !applyBlocked(group[0]) &&
    (unresolved(group) ? group.some((game) => needsApply(game) || !!game.update_available) : !!group[0].update_available || group.every(needsApply)));
  const newGroups = batchGroups.filter((group) => unresolved(group) || group[0].file_status !== "complete");

  const applyAllMods = () => {
    if (updateAllRun) return;
    stopBatch.current = false;
    updateAllRun = (async () => {
      try {
        const listed = batchGroups.map((group) =>
          newGroups.includes(group) ? gameName(group[0]) : `${gameName(group[0])} (${t("Update")})`);
        if (newGroups.length && !await confirmBatchApply(listed)) return;
        for (const [done, group] of batchGroups.entries()) {
          updateAllProgress.set({ done, total: batchGroups.length, game: gameName(group[0]) });
          await (unresolved(group) ? selectGame(group, true) : changeModApplied(group[0], true, true));
          if (stopBatch.current) break;
        }
        updateAllProgress.set({ done: batchGroups.length, total: batchGroups.length, game: t("Refreshing status") });
        const refreshError = await scan();
        if (refreshError) showErrorModal(t("Status refresh failed"), refreshError);
      } catch (error) {
        showErrorModal(t("Apply failed"), errorText(error));
      } finally {
        updateAllRun = null;
        updateAllProgress.set(null);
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

  const openGameReadme = async (game: SupportedGame) => {
    const requestId = ++detailRequestId.current;
    setSelectedGameKey(gameKey(game));
    setDetailView("readme");
    setReadmeContent("");
    setReadmeLoading(true);
    try {
      const readme = await getModReadme(game.mod_id);
      if (requestId !== detailRequestId.current) return;
      setReadmeContent(readme.content);
    } catch (error) {
      if (requestId === detailRequestId.current) {
        failDetails(t("Could not load Readme"), errorText(error));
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
      const refreshError = await scan();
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
      const refreshError = await scan();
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

  const facts = { count: gameGroups.length, excluded: excludedCount, time: formatRelativeTime(scannedAt) };
  const summary = report === null ? t("Steam libraries have not been scanned.")
    : !report || !scannedAt ? ""
      : excludedCount ? t("{count} games · {excluded} excluded · updated {time}", facts)
        : t("{count} games · updated {time}", facts);

  if (selectedGame) {
    return (
      <PanelSection>
        <GameDetails
          game={selectedGame}
          view={detailView}
          readme={{ content: readmeContent, loading: readmeLoading }}
          logs={modLogs}
          ini={ini.state}
          onBack={leaveDetails}
          onIniCommit={ini.commit}
        />
      </PanelSection>
    );
  }

  const headings: Record<GameGroup, Pick<GroupBarProps, "name" | "highlight">> = {
    update: { name: t("New version"), highlight: true },
    steam: { name: "Steam" },
    custom: { name: t("Custom") },
  };
  const [foldedNow, setFoldedNow] = filter.trim() ? [foldedInSearch, setFoldedInSearch] : [folded, setFolded];
  const isOpen = (name: GameGroup) => !foldedNow.includes(name);
  const toggleGroup = (name: GameGroup) => setFoldedNow((latest) =>
    latest.includes(name) ? latest.filter((other) => other !== name) : [...latest, name]);
  const fold = (name: GameGroup) => ({ ...headings[name], open: isOpen(name), onToggle: () => toggleGroup(name) });
  const busy = scanning !== null || updatingMod;
  const shownNote = errorMessage ? 0 : checkingCatalog ? 1 : scanning === "auto" ? 2 : 0;
  return (
    <PanelSection>
      {manualRefresh && (
        <Wide>
          <Button onClick={scanForSupportedGames} disabled={busy}>
            {scanning === "manual" ? t("Scanning Steam libraries...") : t("Scan for supported games")}
          </Button>
        </Wide>
      )}
      {scanLog && (
        <PanelSectionRow>
          <LogText text={scanLog} />
        </PanelSectionRow>
      )}
      <PanelSectionRow>
        <Steady shown={shownNote}>
          <Info role="status" level={errorMessage ? "warning" : "info"}>{errorMessage || summary}</Info>
          <ProgressBar label={t("Checking for mod updates...")} done={shownNote === 1 ? undefined : 0} />
          <ProgressBar label={t("Scanning Steam libraries...")} done={shownNote === 2 ? undefined : 0} />
        </Steady>
      </PanelSectionRow>
      {updateAll && (
        <PanelSectionRow>
          <ProgressBar
            label={`${Math.min(updateAll.done + 1, updateAll.total)}/${updateAll.total}: ${updateAll.game}`}
            done={updateAll.done / updateAll.total}
          />
        </PanelSectionRow>
      )}
      {!updateAll && batchGroups.length > 0 && (
        <Wide>
          <Button kind="main" onClick={applyAllMods} disabled={busy}>
            {newGroups.length === batchGroups.length
              ? t("Apply all mods ({count})", { count: batchGroups.length })
              : newGroups.length
                ? t("Apply {apply} and update {update} mods", { apply: newGroups.length, update: batchGroups.length - newGroups.length })
                : t("Update all mods ({count})", { count: batchGroups.length })}
          </Button>
        </Wide>
      )}
      {gameGroups.length > 0 && (
        <Wide>
          <ButtonRow>
            <div style={{ flex: 1, minWidth: 0 }}><GameFilter name="games filter" value={filter} onChange={search} /></div>
            <SmallButton
              fit large
              label={sortBy === "installed" ? t("Newest first") : t("By name")}
              onClick={() => setSortBy(sortBy === "installed" ? "name" : "installed")}
            >
              {sortBy === "installed" ? "🕒" : "A-Z"}
            </SmallButton>
          </ButtonRow>
        </Wide>
      )}
      {filter.trim() && (
        <PanelSectionRow>
          <Info role="status">
            {shownGroups.length
              ? t("Showing {shown} of {total} games.", { shown: shownGroups.length, total: gameGroups.length })
              : t("No games match \"{filter}\".", { filter: filter.trim() })}
          </Info>
        </PanelSectionRow>
      )}
      {report?.supported_games.length === 0 && (
        <PanelSectionRow>
          <Info role="status">{t("No catalogued games were found in the scanned Steam libraries.")}</Info>
        </PanelSectionRow>
      )}
      {allGames.length > 0 && <Divider />}
      {GAME_GROUPS.map((name) => {
        const games = shownGroups.filter(([first]) => gameGroup(first) === name);
        const applied = games.filter((group) => group.some(modApplied)).length;
        return games.length > 0 && (
          <Group
            key={name} {...fold(name)}
            count={name === "update" ? games.length : <AppliedCount applied={applied} total={games.length} />}
          >
            {games.map((group) => {
              const first = group[0];
              const groupId = first.ambiguity_group;
              const game = first.match_locked ? first : groupId
                ? group.find((candidate) => gameKey(candidate) === ambiguitySelections[groupId])
                : first;
              return (
                <GameCard
                  key={groupId ?? gameKey(first)}
                  first={first}
                  game={game}
                  groupId={groupId}
                  toggleRevision={toggleRevision}
                  updating={updatingMod || scanning === "manual"}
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
              );
            })}
          </Group>
        );
      })}
    </PanelSection>
  );
}

export default GamesTab;
