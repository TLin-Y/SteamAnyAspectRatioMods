import { useEffect, useState } from "react";
import {
  ButtonItem,
  ConfirmModal,
  DialogButton,
  DropdownItem,
  PanelSection,
  PanelSectionRow,
  ToggleField,
  showModal,
} from "@decky/ui";
import { openFilePicker } from "@decky/api";
import type { FileSelectionType } from "@decky/api";
import {
  getPluginSettings,
  updateCurrentResolution,
  savePluginSettings,
  setOfflineMode,
  updateDependencies,
  getLog,
  setLanguagePreference,
} from "../../services/callables";
import { showErrorModal } from "../../services/modals";
import { errorText, formatCatalogUpdate } from "../../services/formatters";
import { PluginUpdateSection } from "./PluginUpdateSection";
import { EditableValue } from "./EditableValue";
import { GameFoldersSection } from "./GameFoldersSection";
import { ExcludedGamesSection } from "./ExcludedGamesSection";
import { DESKTOP_ACTIONS, type ResolutionChoice } from "../../services/platform";
import { useRemembered } from "../../services/remembered";
import { setManualRefreshShown, useManualRefresh } from "../../services/manualRefresh";
import type { PluginSettingsInfo, PluginSettingsValues } from "../../services/types";
import { LANGUAGES, setLanguage, t } from "../../i18n";

type SettingsFormValues = PluginSettingsValues & {
  ini_resolution_width: string;
  ini_resolution_height: string;
};

const ExtraSettings = DESKTOP_ACTIONS?.SettingsSection;
const PENDING_STYLE = { color: "#ff9830", fontWeight: "bold" } as const;

function modCount(count: number): string {
  return count === 1 ? t("{count} mod", { count }) : t("{count} mods", { count });
}

export function SettingsTab({ onDataChanged, onHiddenChanged }: { onDataChanged: () => void; onHiddenChanged: () => void }) {
  const [info, setInfo] = useState<PluginSettingsInfo | null>(null);
  const [values, setValues] = useState<SettingsFormValues>({
    catalog_repository_url: "",
    catalog_ref: "",
    catalog_path: "",
    local_archive_dir: "",
    ini_resolution_width: "",
    ini_resolution_height: "",
  });
  const [busy, setBusy] = useState(false);
  const [status, setStatus] = useState("");
  const [resolutionStatus, setResolutionStatus] = useState("");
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
      ini_resolution_width: String(loaded.settings.ini_resolution_width),
      ini_resolution_height: String(loaded.settings.ini_resolution_height),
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

  const save = async (next: SettingsFormValues) => {
    const resolutionChanged = next.ini_resolution_width !== values.ini_resolution_width ||
      next.ini_resolution_height !== values.ini_resolution_height;
    setValues(next);
    setBusy(true);
    setStatus("");
    if (resolutionChanged) setResolutionStatus("");
    try {
      const result = await savePluginSettings(
        next.catalog_repository_url,
        next.catalog_ref,
        next.catalog_path,
        next.local_archive_dir,
        next.ini_resolution_width,
        next.ini_resolution_height,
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
      if (resolutionChanged) setResolutionStatus(t("Resolution saved."));
    } catch (error) {
      await load().catch(() => undefined);
      if (resolutionChanged) setResolutionStatus(t("Could not save the resolution."));
      showError(t("Could not save settings"), error);
    } finally {
      setBusy(false);
    }
  };

  const updateCurrent = async () => {
    setBusy(true);
    setResolutionStatus(t("Scanning installed mods..."));
    try {
      const result = await updateCurrentResolution();
      setInfo((current) => current && {
        ...current,
        settings: {
          ...current.settings,
          ini_resolution_update_pending: result.resolution_update_pending,
        },
      });
      const summary = t("Updated {mods}.", { mods: modCount(result.updated.length) }) +
        (result.unchanged.length ? " " + t("{mods} already up to date.", { mods: modCount(result.unchanged.length) }) : "");
      const problems = [
        ...result.failures.map((message) => t("Failed: {message}", { message })),
        ...result.skipped.map((message) => t("Skipped: {message}", { message })),
      ];
      setResolutionStatus(problems.length
        ? `${summary} ${t("{count} need attention.", { count: problems.length })}`
        : summary);
      showModal(
        <ConfirmModal
          bAlertDialog
          strTitle={t("Update current mods")}
          strDescription={[summary, ...problems].join("\n")}
          strOKButtonText={t("OK")}
        />,
      );
    } catch (error) {
      setResolutionStatus(t("Could not update current mods."));
      showError(t("Could not update current mods"), error);
    } finally {
      setBusy(false);
    }
  };

  const confirmUpdateCurrent = () => showModal(
    <ConfirmModal
      strTitle={t("Update current mods?")}
      strDescription={t(
        "Scan installed mods and update catalogued INI resolution values to {width} x {height}. Other settings and zero values are kept. This overwrites any existing resolution values in those fields.",
        { width: info?.settings.ini_resolution_width ?? "", height: info?.settings.ini_resolution_height ?? "" },
      )}
      strOKButtonText={t("Update current")}
      onOK={updateCurrent}
    />,
  );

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
    const next: SettingsFormValues = {
      ...info.defaults,
      local_archive_dir: "",
      ini_resolution_width: String(info.defaults.ini_resolution_width),
      ini_resolution_height: String(info.defaults.ini_resolution_height),
    };
    await save(next);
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
              <div style={{ fontSize: "0.8em", opacity: 0.7, overflowWrap: "anywhere" }}>
                {log.path}
              </div>
              <pre
                style={{
                  maxHeight: "50vh",
                  overflow: "auto",
                  fontSize: "0.7em",
                  whiteSpace: "pre-wrap",
                  overflowWrap: "anywhere",
                }}
              >
                {log.content || t("The log is empty.")}
              </pre>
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
      setStatus(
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

  const field = (label: string, key: keyof SettingsFormValues, numeric = false) => (
    <PanelSectionRow>
      <EditableValue
        label={label}
        value={values[key]}
        numeric={numeric}
        disabled={busy || !info}
        onCommit={(value) => void save({ ...values, [key]: value })}
      />
    </PanelSectionRow>
  );

  return (
    <>
      {ExtraSettings && <ExtraSettings />}
      <PanelSection title={t("Language")}>
        <PanelSectionRow>
          <DropdownItem
            layout="below"
            rgOptions={languageOptions}
            selectedOption={info?.settings.language ?? ""}
            disabled={busy}
            onChange={(option) => void changeLanguage(String(option.data))}
          />
        </PanelSectionRow>
      </PanelSection>
      <PanelSection title={t("Privacy")}>
        <PanelSectionRow>
          <ToggleField
            label={t("Offline mode")}
            description={t("Blocks all internet connections from this plugin. This plugin has zero tracking or upload code.")}
            checked={info?.settings.offline_mode ?? false}
            disabled={busy || !info}
            onChange={changeOfflineMode}
          />
        </PanelSectionRow>
      </PanelSection>
      <PanelSection title={t("Default mod INI resolution")}>
        {field(t("Width (pixels)"), "ini_resolution_width", true)}
        {field(t("Height (pixels)"), "ini_resolution_height", true)}
        {resolutionChoices.length > 0 && (
          <PanelSectionRow>
            <div style={{ display: "flex", flexWrap: "wrap", gap: "8px", width: "100%" }}>
              {resolutionChoices.map((choice) => (
                <DialogButton
                  key={`${choice.label}-${choice.width}x${choice.height}`}
                  style={{ flex: "1 1 auto", width: "auto", minWidth: 0, padding: "6px 12px" }}
                  disabled={busy || !info}
                  onClick={() => void save({
                    ...values,
                    ini_resolution_width: String(choice.width),
                    ini_resolution_height: String(choice.height),
                  })}
                >
                  {t("Use {label}: {width} x {height}", { label: choice.label, width: choice.width, height: choice.height })}
                </DialogButton>
              ))}
            </div>
          </PanelSectionRow>
        )}
        <PanelSectionRow>
          <ButtonItem layout="below" disabled={busy || !info} onClick={confirmUpdateCurrent}>
            <span style={info?.settings.ini_resolution_update_pending ? PENDING_STYLE : undefined}>
              {t("Update current")}{info?.settings.ini_resolution_update_pending ? " *" : ""}
            </span>
          </ButtonItem>
        </PanelSectionRow>
        {info?.settings.ini_resolution_update_pending && (
          <PanelSectionRow>
            <div role="status" style={PENDING_STYLE}>
              {t("Saved resolution has not been used to update current mods. Select Update current to apply it.")}
            </div>
          </PanelSectionRow>
        )}
        {resolutionStatus && (
          <PanelSectionRow>
            <div role="status">{resolutionStatus}</div>
          </PanelSectionRow>
        )}
        <PanelSectionRow>
          <div style={{ fontSize: "0.8em", opacity: 0.8 }}>
            {t("Only some mods support this.")}
          </div>
        </PanelSectionRow>
      </PanelSection>
      <GameFoldersSection
        folders={info?.settings.custom_game_dirs ?? []}
        disabled={busy || !info}
        onChanged={async () => {
          await load();
          onDataChanged();
        }}
        onError={showError}
      />
      <ExcludedGamesSection
        games={info?.settings.excluded_games ?? []}
        disabled={busy || !info}
        onChanged={async () => {
          await load();
          onHiddenChanged();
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
      <PanelSection title={t("Troubleshooting")}>
        <PanelSectionRow>
          <ButtonItem layout="below" disabled={busy} onClick={viewLog}>
            {t("View log")}
          </ButtonItem>
        </PanelSectionRow>
      </PanelSection>
      <PanelSection>
        <PanelSectionRow>
          <ButtonItem layout="below" onClick={() => setShowMore(!showMore)}>
            {showMore ? t("Hide more settings") : t("More settings")}
          </ButtonItem>
        </PanelSectionRow>
      </PanelSection>
      {showMore && (
        <>
          <PanelSection>
            <PanelSectionRow>
              <ToggleField
                label={t("Show manual scan and update buttons")}
                checked={manualRefresh}
                onChange={setManualRefreshShown}
              />
            </PanelSectionRow>
          </PanelSection>
          <PanelSection title={t("Mod source (GitHub)")}>
            {field(t("Repository"), "catalog_repository_url")}
            {field(t("Branch, tag, or commit"), "catalog_ref")}
            {field(t("Catalog file path"), "catalog_path")}
            <PanelSectionRow>
              <div role="status" style={{ overflowWrap: "anywhere" }}>
                {info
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
              </div>
            </PanelSectionRow>
            {info?.catalog.warning && (
              <PanelSectionRow>
                <div role="status">{info.catalog.warning}</div>
              </PanelSectionRow>
            )}
          </PanelSection>
          <PanelSection title={t("Local mod archives")}>
            {field(t("Folder containing *.zip mods"), "local_archive_dir")}
            <PanelSectionRow>
              <ButtonItem layout="below" onClick={chooseFolder} disabled={busy || !info}>
                {t("Choose folder...")}
              </ButtonItem>
            </PanelSectionRow>
            <PanelSectionRow>
              <div role="status" style={{ overflowWrap: "anywhere" }}>
                {t("Name each zip after its game (for example \"Game Name-v1.0.zip\") or include its Steam app ID in brackets. Contents are extracted next to the game's executable.")}
                {info && info.settings.local_archive_dir
                  ? " " + t("{count} valid archive(s) found.", { count: info.local_archives.count })
                  : ""}
              </div>
            </PanelSectionRow>
            {info?.local_archives.warnings.map((warning, index) => (
              <PanelSectionRow key={`${index}-${warning}`}>
                <div role="status" style={{ overflowWrap: "anywhere" }}>{warning}</div>
              </PanelSectionRow>
            ))}
          </PanelSection>
          <PanelSection title={t("Settings")}>
            <PanelSectionRow>
              <ButtonItem layout="below" onClick={resetToDefaults} disabled={busy || !info}>
                {t("Reset to defaults")}
              </ButtonItem>
            </PanelSectionRow>
            {status && (
              <PanelSectionRow>
                <div role="status" style={{ overflowWrap: "anywhere" }}>{status}</div>
              </PanelSectionRow>
            )}
            {info && (
              <PanelSectionRow>
                <div style={{ overflowWrap: "anywhere", fontSize: "0.8em", opacity: 0.7 }}>
                  {t("Data and cache: {path}", { path: info.paths.data_dir })}
                  <br />
                  {t("Log file: {path}", { path: info.paths.log_file })}
                </div>
              </PanelSectionRow>
            )}
          </PanelSection>
        </>
      )}
    </>
  );
}
