import { ConfirmModal, Navigation, showModal } from "@decky/ui";
import type { ReactElement } from "react";
import { HIGHLIGHT_YELLOW } from "./formatters";
import { DESKTOP_ACTIONS } from "./platform";
import type { LaunchOptionsDisplay, SupportedGame } from "./types";
import { LaunchOptionsInfoModal } from "../components/modals/LaunchOptionsInfoModal";
import { GameChoiceModal } from "../components/modals/GameChoiceModal";
import { t } from "../i18n";

function ask<Answer>(dismissed: Answer, render: (answer: (value: Answer) => void) => ReactElement): Promise<Answer> {
  return new Promise((resolve) => {
    let settled = false;
    let closeModal: (() => void) | undefined;
    const answer = (value: Answer) => {
      if (settled) return;
      settled = true;
      resolve(value);
      closeModal?.();
    };
    closeModal = showModal(render(answer), undefined, { fnOnClose: () => answer(dismissed) }).Close;
  });
}

export function confirmFileReplacement(
  gameName: string,
  conflictingFiles: string[],
  backupFiles: string[] = [],
): Promise<boolean> {
  const backupConflicts = conflictingFiles.filter((file) => backupFiles.includes(file));
  const otherConflicts = conflictingFiles.filter((file) => !backupFiles.includes(file));
  const description = backupConflicts.length > 0
    ? t("This mod requires replacing the original {files}. The original file will be backed up so it can be restored when you unapply the mod.", { files: backupConflicts.join(", ") }) +
      (otherConflicts.length ? `\n\n${t("Other conflicting files:")}\n${otherConflicts.join("\n")}` : "") +
      `\n\n${t("Go ahead?")}`
    : `${t("{game} has files that differ from this mod's source:", { game: gameName })}\n${conflictingFiles.join("\n")}\n\n` +
      t("Replace these files? Choosing \"Keep existing files\" preserves them and still applies the other mod files.");
  return ask(false, (answer) => (
    <ConfirmModal
      strTitle={<>
        <span style={{ display: "block", color: HIGHLIGHT_YELLOW }}>{gameName}</span>
        {backupConflicts.length > 0 ? t("Replace original game file?") : t("Existing mod files differ")}
      </>}
      strDescription={description}
      strOKButtonText={backupConflicts.length > 0 ? t("Replace original file") : t("Replace files")}
      strCancelButtonText={t("Keep existing files")}
      onOK={() => answer(true)}
      onCancel={() => answer(false)}
      onEscKeypress={() => answer(false)}
    />
  ));
}

export const confirmAction = (title: string, description: string, okText: string) => ask(false, (answer) => (
  <ConfirmModal
    strTitle={title}
    strDescription={description}
    strOKButtonText={okText}
    strCancelButtonText={t("Cancel")}
    onOK={() => answer(true)}
    onCancel={() => answer(false)}
    onEscKeypress={() => answer(false)}
  />
));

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

export const confirmModifiedIniRemoval = (gameName: string, iniFiles: string[], changes: string[] = []) => ask(true, (answer) => (
  <ConfirmModal
    strTitle={t("Keep modified configuration?")}
    strDescription={iniFiles.length > 1
      ? t("{game}'s {files} differ from the mod's original configuration. Keep them when removing the mod files?", { game: gameName, files: iniFiles.join(", ") })
      : t("{game}'s {file} differs from the mod's original configuration. Keep it when removing the mod files?", { game: gameName, file: iniFiles[0] })}
    strOKButtonText={t("Keep configuration")}
    strCancelButtonText={t("Delete configuration")}
    onOK={() => answer(true)}
    onCancel={() => answer(false)}
    onEscKeypress={() => answer(true)}
  >
    {changes.length > 0 && (
      <div style={{ fontSize: "0.85em" }}>
        <div>{t("Changed settings:")}</div>
        {changes.map((line) => (
          <div key={line} style={{ fontFamily: "monospace", overflowWrap: "anywhere" }}>{line}</div>
        ))}
      </div>
    )}
  </ConfirmModal>
));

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
        t("When it is done, open the Games tab again. If the zip is somewhere else, use Choose zip.")}
      strOKButtonText={t("Open page")}
      onOK={() => Navigation.NavigateToExternalWeb(url)}
    />,
  );
}

/** Resolves when the dialog is closed, so Apply all can show one game's dialog at a time. */
export function showErrorModal(title: string, message: string): Promise<void> {
  return new Promise((resolve) => {
    showModal(
      <ConfirmModal
        bAlertDialog
        strTitle={title}
        strDescription={message}
        strOKButtonText={t("OK")}
      />,
      undefined,
      { fnOnClose: () => resolve() },
    );
  });
}

export function showLaunchOptionsInfo(
  title: string,
  message: string,
  values: LaunchOptionsDisplay[],
): Promise<void> {
  return new Promise((resolve) => {
    let closeModal = () => {};
    const modal = showModal(
      <LaunchOptionsInfoModal
        title={title}
        message={message}
        values={values}
        closeModal={() => closeModal()}
      />,
      undefined,
      { fnOnClose: () => resolve() },
    );
    closeModal = modal.Close;
  });
}

export function isEditableIniLine(line: string): boolean {
  const trimmed = line.trim();
  return (
    trimmed.length > 0 &&
    !/^\[[^\]]*\]\s*(?:[;#].*)?$/.test(trimmed) &&
    !/^[;#]/.test(trimmed)
  );
}

export const chooseGame = (games: SupportedGame[]) => ask<SupportedGame | null>(null, (answer) => (
  <GameChoiceModal games={games} onChoose={answer} onCancel={() => answer(null)} />
));
