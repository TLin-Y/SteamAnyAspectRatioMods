import { useRef, useState } from "react";
import { getModIni, saveModIni } from "../../services/callables";
import { errorText } from "../../services/formatters";
import type { SupportedGame } from "../../services/types";
import { t } from "../../i18n";

type Options = {
  /** The game whose INI is open, and its key; re-read on every render. */
  game: SupportedGame | undefined;
  gameKey: (game: SupportedGame) => string;
  /** Shared detail-view request counter: a newer request cancels pending results. */
  requestId: { current: number };
  notifyError: (title: string, message: string) => void;
  refresh: () => Promise<string | null>;
};

/** Steam OS touchscreen input is buggy (focus issue), so this is as dialog button for editing. */
export function useIniEditor({ game, gameKey, requestId, notifyError, refresh }: Options) {
  const [openKey, setOpenKey] = useState<string | null>(null);
  const [lines, setLines] = useState<string[]>([]);
  const [exists, setExists] = useState(false);
  const [loaded, setLoaded] = useState(false);
  const [saving, setSaving] = useState(false);
  const [status, setStatus] = useState("");
  const savingRef = useRef(false);
  const latestContent = useRef("");
  const diskContent = useRef<string | null>(null);
  const pendingSave = useRef(false);
  const saveRef = useRef<() => Promise<void>>(async () => {});

  const close = () => {
    savingRef.current = false;
    pendingSave.current = false;
    setOpenKey(null);
    setSaving(false);
  };

  const open = async (target: SupportedGame, request: number): Promise<string | null> => {
    close();
    setLines([]);
    setExists(false);
    setLoaded(false);
    setStatus("");
    if (!target.ini_file || !target.game_path) return null;
    setOpenKey(gameKey(target));
    try {
      const ini = await getModIni(target.mod_id, target.game_path);
      if (request !== requestId.current) return null;
      setLines(ini.content.split(/\r\n|\n|\r/));
      latestContent.current = ini.content;
      diskContent.current = ini.exists ? ini.content : null;
      setExists(ini.exists);
      setLoaded(true);
      return null;
    } catch (error) {
      return request === requestId.current ? errorText(error) : null;
    }
  };

  const save = async () => {
    if (!game?.game_path || !game.ini_file || openKey !== gameKey(game)) return;
    if (savingRef.current) {
      pendingSave.current = true;
      return;
    }
    const content = latestContent.current;
    if (content === diskContent.current) return;
    const request = requestId.current;
    savingRef.current = true;
    setSaving(true);
    setStatus("");
    try {
      const result = await saveModIni(game.mod_id, game.game_path, content, diskContent.current);
      if (request !== requestId.current) return;
      diskContent.current = content;
      setExists(true);
      setStatus(result.permissions_preserved
        ? t("Configuration saved.")
        : t("Configuration saved, but this filesystem could not preserve the file permissions."));
    } catch (error) {
      if (request === requestId.current) notifyError(t("Could not save configuration"), errorText(error));
      return;
    } finally {
      if (request === requestId.current) {
        savingRef.current = false;
        setSaving(false);
        if (pendingSave.current) {
          pendingSave.current = false;
          window.setTimeout(() => void saveRef.current(), 0);
        }
      }
    }
    const refreshError = await refresh();
    if (refreshError && request === requestId.current) {
      notifyError(t("Configuration saved, but status refresh failed"), refreshError);
    }
  };
  saveRef.current = save;

  const commit = (index: number, value: string) => {
    if (!loaded) return;
    const updated = [...lines];
    updated[index] = value;
    setLines(updated);
    setStatus("");
    latestContent.current = updated.join("\n");
    void save();
  };

  return { state: { lines, loaded, exists, saving, status }, open, close, commit };
}
