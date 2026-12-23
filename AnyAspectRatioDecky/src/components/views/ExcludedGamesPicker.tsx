import { ConfirmModal, ToggleField } from "@decky/ui";
import { useState } from "react";
import { t } from "../../i18n";
import { gameName, type SupportedGame } from "../../services/types";

export const exclusionKey = (game: SupportedGame) =>
  game.steam_app_id === "custom" ? `folder:${game.game_path ?? ""}` : `steam:${game.steam_app_id}`;

/** One row per game a hide covers: every copy of a Steam app, or one folder game. */
export function hideableGames(games: SupportedGame[]): [string, SupportedGame][] {
  const byKey = new Map<string, SupportedGame>();
  for (const game of games) {
    if (!byKey.has(exclusionKey(game))) byKey.set(exclusionKey(game), game);
  }
  return [...byKey].sort(([, a], [, b]) => gameName(a).localeCompare(gameName(b)));
}

export function ExcludedGamesPicker({
  games,
  onChange,
  closeModal,
}: {
  games: SupportedGame[];
  onChange: (key: string, game: SupportedGame, excluded: boolean) => Promise<boolean>;
  closeModal?: () => void;
}) {
  const [rows] = useState(() => hideableGames(games).sort(([, a], [, b]) => Number(!!b.excluded) - Number(!!a.excluded)));
  const [excluded, setExcluded] = useState(() => new Set(rows.filter(([, game]) => game.excluded).map(([key]) => key)));
  const [sharedNames] = useState(() => {
    const names = rows.map(([, game]) => gameName(game));
    return new Set(names.filter((name, index) => names.indexOf(name) !== index));
  });
  const mark = (key: string, on: boolean) => setExcluded((current) => {
    const next = new Set(current);
    if (on) next.add(key);
    else next.delete(key);
    return next;
  });
  const toggle = async (key: string, game: SupportedGame, on: boolean) => {
    mark(key, on);
    if (!await onChange(key, game, on)) mark(key, !on);
  };

  return (
    <ConfirmModal
      bAlertDialog
      strTitle={t("Excluded games")}
      strDescription={t("This plugin won't touch or apply mods for excluded games.")}
      strOKButtonText={t("Close")}
      closeModal={closeModal}
    >
      {rows.map(([key, game]) => (
        <ToggleField
          key={key}
          label={gameName(game)}
          description={sharedNames.has(gameName(game)) ? game.game_path : undefined}
          checked={excluded.has(key)}
          onChange={(on) => void toggle(key, game, on)}
        />
      ))}
    </ConfirmModal>
  );
}
