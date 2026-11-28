import { useState } from "react";
import { ButtonItem, ConfirmModal, Navigation, PanelSection, PanelSectionRow, showModal } from "@decky/ui";
import { checkForPluginUpdate, installPluginUpdateRequest, PLUGIN_NAME, PLUGIN_VERSION } from "../../services/callables";
import { errorText } from "../../services/formatters";
import { showErrorModal } from "../../services/modals";
import { DESKTOP_ACTIONS } from "../../services/platform";
import type { PluginUpdateInfo } from "../../services/types";
import { t } from "../../i18n";

// The desktop app checks for its own release file (for this OS) and downloads it through the browser.
const DESKTOP = DESKTOP_ACTIONS !== null;

type Props = {
  busy: boolean;
  setBusy: (busy: boolean) => void;
  offline: boolean;
  /** "owner/repo" whose GitHub releases are checked. */
  repositoryLabel: string;
};

function showManualInstall(file: string, size: number, savedZip: string) {
  const sizeMb = (size / (1024 * 1024)).toFixed(2);
  showModal(
    <ConfirmModal
      bAlertDialog
      strTitle={t("Update downloaded - install it manually")}
      strDescription={
        t("File: {file}\nSize: {size} bytes ({sizeMb} MB)\nSaved to: {path}", { file, size, sizeMb, path: savedZip }) + "\n\n" +
        t("Decky plugins cannot replace themselves, so finish the update yourself:") + "\n" +
        t("1. Open Decky Settings > Developer.") + "\n" +
        t("2. Choose Install Plugin from ZIP.") + "\n" +
        t("3. Select {file} from the Downloads folder and confirm.", { file })
      }
      strOKButtonText={t("OK")}
    />,
  );
}

/** Self-update from GitHub releases. Only shown in the GitHub build; store installs update through the store. */
export function PluginUpdateSection({ busy, setBusy, offline, repositoryLabel }: Props) {
  const [update, setUpdate] = useState<PluginUpdateInfo | null>(null);
  const [status, setStatus] = useState("");

  const check = async () => {
    setBusy(true);
    setUpdate(null);
    setStatus(DESKTOP ? t("Checking for a newer app release...") : t("Checking for a newer plugin release..."));
    try {
      const result = await checkForPluginUpdate();
      setUpdate(result);
      setStatus(
        !result.update_available ? t("{name} {version} is up to date.", { name: PLUGIN_NAME, version: PLUGIN_VERSION })
          : !result.download_url
            ? DESKTOP
              ? t("Version {version} exists but has no download for this computer attached yet.", { version: result.latest_version })
              : t("Version {version} exists but has no plugin zip attached yet.", { version: result.latest_version })
          : t("Version {version} is available.", { version: result.latest_version }),
      );
    } catch (error) {
      setStatus("");
      showErrorModal(t("Plugin update check failed"), errorText(error));
    } finally {
      setBusy(false);
    }
  };

  const install = async () => {
    setBusy(true);
    setStatus(t("Downloading and installing the update..."));
    try {
      const result = await installPluginUpdateRequest();
      if (result.installed) {
        setUpdate(null);
        setStatus(result.restarted
          ? t("Updated to {version}. Decky is reloading the plugin.", { version: result.version ?? "" })
          : t("Updated to {version}. Restart Decky Loader or reboot to finish.", { version: result.version ?? "" }));
      } else {
        setStatus(t("Downloaded {file}. Install it manually (see the popup).", { file: result.file_name ?? "" }));
        showManualInstall(result.file_name ?? "", result.size_bytes ?? 0, result.saved_zip ?? "");
      }
    } catch (error) {
      setStatus("");
      showErrorModal(t("Plugin update failed"), errorText(error));
    } finally {
      setBusy(false);
    }
  };

  const confirmInstall = () => showModal(
    <ConfirmModal
      strTitle={DESKTOP
        ? t("Download {version}?", { version: update?.latest_version ?? "" })
        : t("Update to {version}?", { version: update?.latest_version ?? "" })}
      strDescription={(DESKTOP
        ? t("Opens the download of {name} {version} for this computer in your browser. Close {name}, then use the downloaded file in place of the current app.",
          { name: PLUGIN_NAME, version: update?.latest_version ?? "" })
        : t("Downloads {name} {version} from {repository} and replaces the installed plugin files.",
          { name: PLUGIN_NAME, version: update?.latest_version ?? "", repository: repositoryLabel })
      ) + " " + t("Your settings and applied mods are kept.")}
      strOKButtonText={DESKTOP ? t("Download") : t("Update")}
      onOK={DESKTOP ? () => update && Navigation.NavigateToExternalWeb(update.download_url) : install}
    />,
  );

  return (
    <PanelSection title={DESKTOP ? t("App update") : t("Plugin update")}>
      <PanelSectionRow>
        <ButtonItem
          layout="below"
          onClick={check}
          disabled={busy || offline}
          description={offline
            ? t("Unavailable in offline mode.")
            : t("Installed: {version}. Checks the releases of {repository}.", { version: PLUGIN_VERSION, repository: repositoryLabel })}
        >
          {DESKTOP ? t("Check for app update") : t("Check for plugin update")}
        </ButtonItem>
      </PanelSectionRow>
      {update?.update_available && (
        <PanelSectionRow>
          <ButtonItem layout="below" onClick={confirmInstall} disabled={busy || !update.download_url}>
            {t("Update to {version}", { version: update.latest_version })}
          </ButtonItem>
        </PanelSectionRow>
      )}
      {status && (
        <PanelSectionRow>
          <div role="status" style={{ overflowWrap: "anywhere" }}>{status}</div>
        </PanelSectionRow>
      )}
    </PanelSection>
  );
}
