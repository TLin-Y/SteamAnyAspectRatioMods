import { ConfirmModal, Navigation, showModal } from "@decky/ui";
import { HIGHLIGHT_YELLOW } from "./formatters";
import { DESKTOP_ACTIONS } from "./platform";
import type { LaunchOptionsDisplay, SupportedGame } from "./types";
import { LaunchOptionsInfoModal } from "../components/modals/LaunchOptionsInfoModal";
import { GameChoiceModal } from "../components/modals/GameChoiceModal";
import { t } from "../i18n";

export function confirmFileReplacement(
  gameName: string,
  conflictingFiles: string[],
  backupFiles: string[] = [],
): Promise<boolean> {
  return new Promise((resolve) => {
    let settled = false;
    let closeModal: (() => void) | undefined;
    const finish = (replaceIni: boolean) => {
      if (settled) return;
      settled = true;
      resolve(replaceIni);
      closeModal?.();
    };

    const backupConflicts = conflictingFiles.filter((file) => backupFiles.includes(file));
    const otherConflicts = conflictingFiles.filter((file) => !backupFiles.includes(file));
    const description = backupConflicts.length > 0
      ? t("This mod requires replacing the original {files}. The original file will be backed up so it can be restored when you unapply the mod.", { files: backupConflicts.join(", ") }) +
        (otherConflicts.length ? `\n\n${t("Other conflicting files:")}\n${otherConflicts.join("\n")}` : "") +
        `\n\n${t("Go ahead?")}`
      : `${t("{game} has files that differ from this mod's source:", { game: gameName })}\n${conflictingFiles.join("\n")}\n\n` +
        t("Replace these files? Choosing \"Keep existing files\" preserves them and still applies the other mod files.");
    const modal = showModal(
      <ConfirmModal
        strTitle={<>
          <span style={{ display: "block", color: HIGHLIGHT_YELLOW }}>{gameName}</span>
          {backupConflicts.length > 0 ? t("Replace original game file?") : t("Existing mod files differ")}
        </>}
        strDescription={description}
        strOKButtonText={backupConflicts.length > 0 ? t("Replace original file") : t("Replace files")}
        strCancelButtonText={t("Keep existing files")}
        onOK={() => finish(true)}
        onCancel={() => finish(false)}
        onEscKeypress={() => finish(false)}
      />,
      undefined,
      { fnOnClose: () => finish(false) },
    );
    closeModal = modal.Close;
  });
}

function confirmAction(title: string, description: string, okText: string): Promise<boolean> {
  return new Promise((resolve) => {
    let settled = false;
    let closeModal: (() => void) | undefined;
    const finish = (confirmed: boolean) => {
      if (settled) return;
      settled = true;
      resolve(confirmed);
      closeModal?.();
    };
    const modal = showModal(
      <ConfirmModal
        strTitle={title}
        strDescription={description}
        strOKButtonText={okText}
        strCancelButtonText={t("Cancel")}
        onOK={() => finish(true)}
        onCancel={() => finish(false)}
        onEscKeypress={() => finish(false)}
      />,
      undefined,
      { fnOnClose: () => finish(false) },
    );
    closeModal = modal.Close;
  });
}

export const confirmOfflineMod = (gameName: string) => confirmAction(
  t("Offline play only"),
  t("{game}'s mod must only be used offline. Do not play online with mods active; this can result in a ban. Close the game before applying or removing the mod. Continue?", { game: gameName }),
  t("Apply offline mod"),
);

export const confirmBatchApply = (gameNames: string[]) => confirmAction(
  t("Apply mods to these games ({count})?", { count: gameNames.length }),
  gameNames.join("\n"),
  t("Apply"),
);

export function confirmModifiedIniRemoval(
  gameName: string,
  iniFile: string,
): Promise<boolean> {
  return new Promise((resolve) => {
    let settled = false;
    let closeModal: (() => void) | undefined;
    const finish = (keepIni: boolean) => {
      if (settled) return;
      settled = true;
      resolve(keepIni);
      closeModal?.();
    };

    const modal = showModal(
      <ConfirmModal
        strTitle={t("Keep modified configuration?")}
        strDescription={t("{game}'s {file} differs from the mod's original configuration. Keep it when removing the mod files?", { game: gameName, file: iniFile })}
        strOKButtonText={t("Keep configuration")}
        strCancelButtonText={t("Delete configuration")}
        onOK={() => finish(true)}
        onCancel={() => finish(false)}
        onEscKeypress={() => finish(true)}
      />,
      undefined,
      { fnOnClose: () => finish(true) },
    );
    closeModal = modal.Close;
  });
}

/** SteamOS's browser saves downloads silently, so say where the zip goes before opening the page. */
export function openAuthorPage(url: string) {
  if (DESKTOP_ACTIONS) {
    Navigation.NavigateToExternalWeb(url);
    return;
  }
  showModal(
    <ConfirmModal
      strTitle={t("Download from the author's page")}
      strDescription={t("The browser shows no message when the download finishes. The zip is saved to your Downloads folder.") + "\n\n" +
        t("When it is done, come back here and press Scan. If the zip is somewhere else, use Choose zip.")}
      strOKButtonText={t("Open page")}
      onOK={() => Navigation.NavigateToExternalWeb(url)}
    />,
  );
}

export function showErrorModal(title: string, message: string) {
  showModal(
    <ConfirmModal
      bAlertDialog
      strTitle={title}
      strDescription={message}
      strOKButtonText={t("OK")}
    />,
  );
}

export function showLaunchOptionsInfo(
  title: string,
  message: string,
  values: LaunchOptionsDisplay[],
): void {
  let closeModal = () => {};
  const modal = showModal(
    <LaunchOptionsInfoModal
      title={title}
      message={message}
      values={values}
      closeModal={() => closeModal()}
    />,
  );
  closeModal = modal.Close;
}

export function isEditableIniLine(line: string): boolean {
  const trimmed = line.trim();
  return (
    trimmed.length > 0 &&
    !/^\[[^\]]*\]\s*(?:[;#].*)?$/.test(trimmed) &&
    !/^[;#]/.test(trimmed)
  );
}

export function chooseGame(games: SupportedGame[]): Promise<SupportedGame | null> {
  return new Promise((resolve) => {
    let settled = false;
    let closeModal: (() => void) | undefined;
    const finish = (game: SupportedGame | null) => {
      if (settled) return;
      settled = true;
      resolve(game);
      closeModal?.();
    };
    const modal = showModal(
      <GameChoiceModal games={games} onChoose={finish} onCancel={() => finish(null)} />,
      undefined,
      { fnOnClose: () => finish(null) },
    );
    closeModal = modal.Close;
  });
}
