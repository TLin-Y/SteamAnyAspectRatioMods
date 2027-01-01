import { useEffect, useState } from "react";
import {
  ConfirmModal,
  DropdownItem,
  PanelSectionRow,
  ToggleField,
  showModal,
} from "@decky/ui";
import { openFilePicker } from "@decky/api";
import type { FileSelectionType } from "@decky/api";
import {
  getPluginSettings,
  setIniResolution,
  savePluginSettings,
  setOfflineMode,
  updateDependencies,
  getDiskUsage,
  getLog,
  setLanguagePreference,
} from "../../services/callables";
import { showErrorModal } from "../../services/modals";
import { errorText, formatBytes, formatCatalogUpdate } from "../../services/formatters";
import { PluginUpdateSection } from "./PluginUpdateSection";
import { Button, ButtonRow, Info, Label, Section, SmallButton, Status } from "./ui";
import { LogText } from "./LogText";
import { ScrollText } from "./ScrollText";
import { EditableValue } from "./EditableValue";
import { GuidePage } from "./GuidePage";
import { GameFoldersSection } from "./GameFoldersSection";
import { ExcludedGamesSection } from "./ExcludedGamesSection";
import { DESKTOP_ACTIONS, type ResolutionChoice } from "../../services/platform";
import { useRemembered } from "../../services/remembered";
import { setManualRefreshShown, useManualRefresh } from "../../services/manualRefresh";
import type { PluginSettingsInfo, PluginSettingsValues } from "../../services/types";
import { LANGUAGES, setLanguage, t } from "../../i18n";

const ExtraSettings = DESKTOP_ACTIONS?.SettingsSection;
const DEFAULT_RESOLUTION = ["1280", "800"];

type Resolution = { force: boolean; size: string[] };

function modCount(count: number): string {
  return count === 1 ? t("{count} mod", { count }) : t("{count} mods", { count });
}

function DiskUsage() {
  const [text, setText] = useState("");
  useEffect(() => {
    let open = true;
    getDiskUsage().then(
      (bytes) => t("Plugin disk usage: {size}", { size: formatBytes(bytes) }),
      (error) => t("Disk usage unavailable: {error}", { error: errorText(error) }),
    ).then((usage) => { if (open) setText(usage); });
    return () => {
      open = false;
    };
  }, []);
  return <Info role="status">{text}</Info>;
}

export function SettingsTab({ onDataChanged, onHiddenChanged }: { onDataChanged: () => void; onHiddenChanged: () => void }) {
  const [info, setInfo] = useState<PluginSettingsInfo | null>(null);
  const [values, setValues] = useState<PluginSettingsValues>({
    catalog_repository_url: "",
    catalog_ref: "",
    catalog_path: "",
    local_archive_dir: "",
  });
  const [busy, setBusy] = useState(false);
  const [status, setStatus] = useState("");
  const [offlineStatus, setOfflineStatus] = useState("");
  const [resolutionStatus, setResolutionStatus] = useState("");
  const [draft, setDraft] = useState<Resolution | null>(null);
  const [showGuide, setShowGuide] = useState(false);
  const [showMore, setShowMore] = useRemembered("settings.showMore", false);
  const manualRefresh = useManualRefresh();
  const [resolutionChoices, setResolutionChoices] = useState<ResolutionChoice[]>([]);

  const repositoryLabel = (
    values.catalog_repository_url || t("the configured repository")
  ).replace("https://github.com/", "");

  const showError = (title: string, error: unknown) => {
    const message = errorText(error);
    setStatus(`${title}: ${message}`);
    showErrorModal(title, message);
  };

  const load = async () => {
    const loaded = await getPluginSettings();
    setInfo(loaded);
    const loadedValues = {
      catalog_repository_url:
        loaded.settings.catalog_repository_url || loaded.defaults.catalog_repository_url,
      catalog_ref: loaded.settings.catalog_ref || loaded.defaults.catalog_ref,
      catalog_path: loaded.settings.catalog_path || loaded.defaults.catalog_path,
      local_archive_dir: loaded.settings.local_archive_dir,
    };
    setValues(loadedValues);
  };

  useEffect(() => {
    // Inline only: a dialog remounts this tab, which would load and fail again forever.
    load().catch((error) => setStatus(`${t("Could not load settings")}: ${errorText(error)}`));
    DESKTOP_ACTIONS?.resolutionChoices().then(setResolutionChoices).catch(() => undefined);
  }, []);

  const runUpdate = async () => {
    const result = await updateDependencies();
    setStatus(formatCatalogUpdate(result));
    await load();
    onDataChanged();
  };

  const save = async (next: PluginSettingsValues) => {
    setValues(next);
    setBusy(true);
    setStatus("");
    try {
      const result = await savePluginSettings(
        next.catalog_repository_url,
        next.catalog_ref,
        next.catalog_path,
        next.local_archive_dir,
      );
      if (result.source_changed && !info?.settings.offline_mode) {
        setStatus(t("Settings saved. Fetching the catalog from the new source..."));
        await runUpdate();
      } else {
        setStatus(t("Settings saved."));
        const archiveDirChanged = next.local_archive_dir !== info?.settings.local_archive_dir;
        await load();
        if (archiveDirChanged) onDataChanged();
      }
    } catch (error) {
      await load().catch(() => undefined);
      showError(t("Could not save settings"), error);
    } finally {
      setBusy(false);
    }
  };

  const forced = info?.settings.force_ini_resolution ?? false;
  const automatic = info?.automatic_resolution.map(String) ?? ["", ""];
  const custom = info ? [String(info.settings.ini_resolution_width), String(info.settings.ini_resolution_height)] : ["", ""];
  const saved: Resolution = { force: forced, size: custom };
  const resolution = draft ?? saved;
  const [width, height] = resolution.force ? resolution.size : automatic;
  const resolutionChanged = resolution.force !== saved.force || (resolution.force && resolution.size.join() !== saved.size.join());

  const editResolution = (next: Resolution) => {
    setDraft(next);
    setResolutionStatus("");
  };

  const applyResolution = async ({ force, size }: Resolution) => {
    setBusy(true);
    setResolutionStatus(t("Scanning installed mods..."));
    try {
      const result = await setIniResolution(force, size[0], size[1]);
      setDraft(null);
      const summary = t("Updated {mods}.", { mods: modCount(result.updated.length) }) +
        (result.unchanged.length ? " " + t("{mods} already up to date.", { mods: modCount(result.unchanged.length) }) : "");
      const problems = [
        ...result.failures.map((message) => t("Failed: {message}", { message })),
        ...result.skipped.map((message) => t("Skipped: {message}", { message })),
      ];
      setResolutionStatus(problems.length
        ? `${summary} ${t("{count} need attention.", { count: problems.length })}`
        : summary);
      if (problems.length) {
        showModal(
          <ConfirmModal
            bAlertDialog
            strTitle={t("Mod resolution")}
            strDescription={[summary, ...problems].join("\n")}
            strOKButtonText={t("OK")}
          />,
        );
      }
    } catch (error) {
      setResolutionStatus(t("Could not save the resolution."));
      showError(t("Could not save the resolution."), error);
    } finally {
      await load().catch(() => undefined);
      setBusy(false);
    }
  };

  const followScreen = (follow: boolean) =>
    editResolution({ force: !follow, size: !follow && custom.join() === DEFAULT_RESOLUTION.join() ? automatic : custom });

  const chooseFolder = async () => {
    try {
      const picked = await openFilePicker(
        1 as FileSelectionType,
        values.local_archive_dir || "/home",
        false,
        true,
      );
      await save({ ...values, local_archive_dir: picked.realpath || picked.path });
    } catch {
      // Picker was dismissed.
    }
  };

  const resetToDefaults = async () => {
    if (!info) return;
    await save({ ...info.defaults, local_archive_dir: "" });
    if (forced) await applyResolution({ force: false, size: DEFAULT_RESOLUTION });
  };

  const viewLog = async () => {
    try {
      const log = await getLog(300);
      showModal(
        <ConfirmModal
          bAlertDialog
          strTitle={t("Plugin log (latest lines)")}
          strOKButtonText={t("Close")}
          strDescription={
            <div>
              <Info>
                {log.path}
              </Info>
              <ScrollText maxHeight="50vh">
                <LogText text={log.content || t("The log is empty.")} />
              </ScrollText>
            </div>
          }
        />,
      );
    } catch (error) {
      showError(t("Could not read the log"), error);
    }
  };

  const changeOfflineMode = async (enabled: boolean) => {
    setBusy(true);
    try {
      const result = await setOfflineMode(enabled);
      setOfflineStatus(
        result.warning ? `${t("Offline mode is off.")} ${result.warning}` : enabled
          ? t("Offline mode is on. The plugin makes no internet connections.")
          : t("Offline mode is off."),
      );
      onDataChanged();
      await load();
    } catch (error) {
      showError(t("Could not change offline mode"), error);
    } finally {
      setBusy(false);
    }
  };

  const changeLanguage = async (code: string) => {
    try {
      await setLanguagePreference(code);
      setInfo((current) => current && { ...current, settings: { ...current.settings, language: code } });
      setLanguage(code);
    } catch (error) {
      showError(t("Could not change the language"), error);
    }
  };
  const languageOptions = [{ code: "", name: t("Automatic (Steam language)") }, ...LANGUAGES]
    .map((entry) => ({ data: entry.code, label: entry.name }));

  const field = (label: string, key: keyof PluginSettingsValues) => (
    <PanelSectionRow>
      <EditableValue
        label={label}
        value={values[key]}
        disabled={busy || !info}
        onCommit={(value) => void save({ ...values, [key]: value })}
      />
    </PanelSectionRow>
  );

  const sizeField = (label: string, value: string, onCommit: (value: string) => void) => (
    <PanelSectionRow>
      <EditableValue label={label} value={value} numeric inline disabled={busy || !resolution.force} onCommit={onCommit} />
    </PanelSectionRow>
  );

  if (showGuide) return <GuidePage onBack={() => setShowGuide(false)} />;
  return (
    <>
      <Section>
        <PanelSectionRow><Button opens="guide" onClick={() => setShowGuide(true)}>{t("How to use")}</Button></PanelSectionRow>
      </Section>
      {!info && status && <Section><Status level="critical">{status}</Status></Section>}
      {ExtraSettings && <ExtraSettings />}
      <Section title={t("Language")}>
        <PanelSectionRow>
          <div className="aar-dropdown"><DropdownItem
            bottomSeparator="none"
            layout="below"
            rgOptions={languageOptions}
            selectedOption={info?.settings.language ?? ""}
            disabled={busy}
            onChange={(option) => void changeLanguage(String(option.data))}
          /></div>
        </PanelSectionRow>
      </Section>
      <Section title={t("Privacy")} help={t("Blocks all internet connections from this plugin. This plugin has zero tracking or upload code.")}>
        <PanelSectionRow>
          <ToggleField
            bottomSeparator="none"
            label={<Label>{t("Offline mode")}</Label>}
            checked={info?.settings.offline_mode ?? false}
            disabled={busy || !info}
            onChange={changeOfflineMode}
          />
        </PanelSectionRow>
        <Status>{offlineStatus}</Status>
      </Section>
      <ExcludedGamesSection
        saved={info?.settings.excluded_games}
        disabled={busy || !info}
        onChanged={async () => {
          await load();
          onHiddenChanged();
        }}
        onError={showError}
      />
      <Section
        title={t("Mod resolution")}
        help={info && t("{count} mods support this.", { count: info.catalog.resolution_mod_count })}
      >
        <PanelSectionRow>
          <ToggleField
            bottomSeparator="none"
            label={<Label>{t("Follow screen size")}</Label>}
            checked={!resolution.force}
            disabled={busy || !info}
            onChange={followScreen}
          />
        </PanelSectionRow>
        {sizeField(t("Width (pixels)"), width, (value) => editResolution({ force: true, size: [value, height] }))}
        {sizeField(t("Height (pixels)"), height, (value) => editResolution({ force: true, size: [width, value] }))}
        {resolution.force && resolutionChoices.length > 0 && (
          <PanelSectionRow>
            <ButtonRow wrap>
              {resolutionChoices.map((choice) => (
                <SmallButton
                  fit
                  key={`${choice.label}-${choice.width}x${choice.height}`}
                  disabled={busy}
                  onClick={() => editResolution({ force: true, size: [String(choice.width), String(choice.height)] })}
                >
                  {t("Use {label}: {width} x {height}", { label: choice.label, width: choice.width, height: choice.height })}
                </SmallButton>
              ))}
            </ButtonRow>
          </PanelSectionRow>
        )}
        <PanelSectionRow>
          <Button kind={resolutionChanged ? "main" : undefined} disabled={busy || !info} onClick={() => void applyResolution(resolution)}>
            {t("Update current")}
          </Button>
        </PanelSectionRow>
        <Status>{resolutionStatus}</Status>
      </Section>
      <GameFoldersSection
        folders={info?.settings.custom_game_dirs ?? []}
        disabled={busy || !info}
        onChanged={async () => {
          await load();
          onDataChanged();
        }}
        onError={showError}
      />
      {info?.self_update_enabled && (
        <PluginUpdateSection
          busy={busy}
          setBusy={setBusy}
          offline={info.settings.offline_mode}
          repositoryLabel={repositoryLabel}
        />
      )}
      <Section>
        <PanelSectionRow>
          <Button onClick={() => setShowMore(!showMore)}>
            {showMore ? t("Hide more settings") : t("More settings")}
          </Button>
        </PanelSectionRow>
      </Section>
      {showMore && (
        <>
          <Section>
            <PanelSectionRow>
              <ToggleField
                bottomSeparator="none"
                label={<Label>{t("Show manual scan and update buttons")}</Label>}
                checked={manualRefresh}
                onChange={setManualRefreshShown}
              />
            </PanelSectionRow>
          </Section>
          <Section title={t("Troubleshooting")}>
            <PanelSectionRow>
              <Button disabled={busy} onClick={viewLog}>
                {t("View log")}
              </Button>
            </PanelSectionRow>
          </Section>
          <Section
            title={t("Mod source (GitHub)")}
            help={info
              ? info.catalog.origin === "cache"
                ? t("Using downloaded catalog ({count} mods, fetched {time}).", {
                    count: info.catalog.mod_count,
                    time: info.catalog.fetched_at
                      ? new Date(info.catalog.fetched_at).toLocaleString()
                      : t("earlier"),
                  })
                : t("Using the catalog bundled with the plugin ({count} mods).", {
                    count: info.catalog.mod_count,
                  })
              : t("Loading settings...")}
          >
            {field(t("Repository"), "catalog_repository_url")}
            {field(t("Branch, tag, or commit"), "catalog_ref")}
            {field(t("Catalog file path"), "catalog_path")}
            <Status level="warning">{info?.catalog.warning}</Status>
          </Section>
          <Section
            title={t("Local mod archives")}
            help={t("Name each zip after its game (for example \"Game Name-v1.0.zip\") or include its Steam app ID in brackets. Contents are extracted next to the game's executable.")}
          >
            {field(t("Folder containing *.zip mods"), "local_archive_dir")}
            <PanelSectionRow>
              <Button onClick={chooseFolder} disabled={busy || !info}>
                {t("Choose folder...")}
              </Button>
            </PanelSectionRow>
            <Status>{info?.settings.local_archive_dir && t("{count} valid archive(s) found.", { count: info.local_archives.count })}</Status>
            {info?.local_archives.warnings.map((warning, index) => (
              <Status key={`${index}-${warning}`} level="warning">{warning}</Status>
            ))}
          </Section>
          <Section
            title={t("Settings")}
            help={info && (
              <>
                <DiskUsage />
                {t("Data and cache: {path}", { path: info.paths.data_dir })}
                <br />
                {t("Log file: {path}", { path: info.paths.log_file })}
              </>
            )}
          >
            <PanelSectionRow>
              <Button onClick={resetToDefaults} disabled={busy || !info}>
                {t("Reset to defaults")}
              </Button>
            </PanelSectionRow>
            <Status>{status}</Status>
          </Section>
        </>
      )}
    </>
  );
}
