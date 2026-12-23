import { useEffect, useState } from "react";
import { copyToClipboard } from "../../../AnyAspectRatioDecky/src/services/clipboard";
import { errorText } from "../../../AnyAspectRatioDecky/src/services/formatters";
import { showErrorModal } from "../../../AnyAspectRatioDecky/src/services/modals";
import { requiredLaunchOption } from "../../../AnyAspectRatioDecky/src/services/modToggle";
import { isFolderGame, type SupportedGame } from "../../../AnyAspectRatioDecky/src/services/types";
import { launchAction } from "./decky-api";
import { ConfirmModal, DialogButton, TextField } from "./decky-ui";
import { readCurrentLaunchOptions } from "./launchOptions";
import { t } from "../../../AnyAspectRatioDecky/src/i18n";

type WineInfo = {
  bottle: { name: string; tool: string } | null;
  message?: string;
  current?: string;
  required: string;
};

type ModalProps = { game: SupportedGame; closeModal?: () => void };

export function ArgsModal({ game, closeModal }: ModalProps) {
  return game.launch_wrapper
    ? <SteamLaunchOption game={game} closeModal={closeModal} />
    : <WineOverrides game={game} closeModal={closeModal} />;
}

function CopyLine({ line, status, setStatus }: { line: string; status: string; setStatus: (status: string) => void }) {
  return (
    <>
      <div className="aar-info-status">{line}</div>
      <div className="aar-button-row">
        <DialogButton onClick={() => void copyToClipboard(line).then(() => setStatus(t("Copied.")))}>{t("Copy")}</DialogButton>
      </div>
      {status && <div role="status" className="aar-info-status">{status}</div>}
    </>
  );
}

function SteamLaunchOption({ game, closeModal }: ModalProps) {
  const [current, setCurrent] = useState<string | null>(null);
  const [status, setStatus] = useState("");

  useEffect(() => {
    if (isFolderGame(game)) return;
    readCurrentLaunchOptions(Number(game.steam_app_id), game.game_path ?? "")
      .then(setCurrent)
      .catch((error) => setStatus(errorText(error)));
  }, []);

  return (
    <ConfirmModal bAlertDialog strTitle={t("Required Steam launch option")} strOKButtonText={t("Close")} closeModal={closeModal}
      strDescription={t("Applying the mod sets this Steam launch option. If the mod does not load, check it in the game's Steam Properties > General > Launch Options.")}>
      <CopyLine line={requiredLaunchOption(game)} status={status} setStatus={setStatus} />
      {current !== null && (
        <>
          <div>{t("Current Steam launch options")}</div>
          <div className="aar-info-status">{current}</div>
        </>
      )}
    </ConfirmModal>
  );
}

function WineOverrides({ game, closeModal }: ModalProps) {
  const [info, setInfo] = useState<WineInfo | null>(null);
  const [value, setValue] = useState("");
  const [status, setStatus] = useState(() => t("Reading the Wine settings..."));
  const title = t("Wine DLL overrides: {game}", { game: game.app_name });

  useEffect(() => {
    launchAction<WineInfo>("info", [game.steam_app_id, game.mod_id, null, game.game_path])
      .then((loaded) => {
        setInfo(loaded);
        setValue(loaded.current ?? "");
        setStatus("");
      })
      .catch((error) => setStatus(t("Could not read the Wine settings: {error}", { error: errorText(error) })));
  }, []);

  const save = () => {
    launchAction("set", [game.steam_app_id, game.mod_id, value, game.game_path])
      .catch((error) => showErrorModal(t("Could not save the Wine overrides"), errorText(error)));
  };

  if (info && !info.bottle) {
    return (
      <ConfirmModal bAlertDialog strTitle={title} strOKButtonText={t("Close")} strDescription={info.message} closeModal={closeModal}>
        <CopyLine line={requiredLaunchOption(game)} status={status} setStatus={setStatus} />
      </ConfirmModal>
    );
  }

  return (
    <ConfirmModal
      strTitle={title}
      strDescription={info?.bottle?.tool === "Proton"
        ? t("Set in this game's Proton prefix. The mod needs {required}.", { required: info.required })
        : info?.bottle
          ? t("Set in the {tool} bottle \"{bottle}\" for this game only. The mod needs {required}.", {
            tool: info.bottle.tool, bottle: info.bottle.name, required: info.required,
          })
          : undefined}
      strOKButtonText={t("Save")}
      strCancelButtonText={t("Cancel")}
      bOKDisabled={!info}
      onOK={save}
      closeModal={closeModal}
    >
      {info && (
        <TextField
          aria-label={info.required}
          value={value}
          onChange={(event) => setValue(event.currentTarget.value)}
        />
      )}
      {status && <div role="status" className="aar-info-status">{status}</div>}
    </ConfirmModal>
  );
}
