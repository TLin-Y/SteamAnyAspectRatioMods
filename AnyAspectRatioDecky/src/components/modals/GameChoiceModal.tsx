import { ConfirmModal, DialogCheckbox } from "@decky/ui";
import { useState } from "react";
import { gameName, type SupportedGame } from "../../services/types";
import { t } from "../../i18n";

export function GameChoiceModal({
  games,
  onChoose,
  onCancel,
}: {
  games: SupportedGame[];
  onChoose: (game: SupportedGame) => void;
  onCancel: () => void;
}) {
  const [selectedIndex, setSelectedIndex] = useState<number | null>(null);

  return (
    <ConfirmModal
      strTitle={t("Select the game for {game}", { game: gameName(games[0]) })}
      strDescription={t("Several fixes match this executable. Select exactly one game.")}
      strOKButtonText={t("Confirm")}
      strCancelButtonText={t("Cancel")}
      bOKDisabled={selectedIndex === null}
      onOK={() => {
        if (selectedIndex !== null) onChoose(games[selectedIndex]);
      }}
      onCancel={onCancel}
      onEscKeypress={onCancel}
    >
      {games.map((game, index) => (
        <DialogCheckbox
          key={`${game.mod_id}-${game.game_path}`}
          label={game.mod_name}
          description={game.game_path ?? t("Unknown game folder")}
          checked={selectedIndex === index}
          controlled
          onChange={(checked) => setSelectedIndex(checked ? index : null)}
        />
      ))}
    </ConfirmModal>
  );
}
