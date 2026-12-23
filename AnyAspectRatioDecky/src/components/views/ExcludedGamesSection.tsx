import { DialogButton, PanelSection, PanelSectionRow } from "@decky/ui";
import { includeGame } from "../../services/callables";
import { t } from "../../i18n";

export function ExcludedGamesSection({
  games,
  disabled,
  onChanged,
  onError,
}: {
  games: [string, string][];
  disabled: boolean;
  onChanged: () => Promise<void>;
  onError: (title: string, error: unknown) => void;
}) {
  if (games.length === 0) return null;

  const show = async (key: string) => {
    try {
      await includeGame(key);
      await onChanged();
    } catch (error) {
      onError(t("Could not change the excluded games"), error);
    }
  };

  return (
    <PanelSection title={t("Excluded games")}>
      <PanelSectionRow>
        <div style={{ fontSize: "0.8em", opacity: 0.8 }}>
          {t("This plugin won't touch or apply mods for excluded games.")}
        </div>
      </PanelSectionRow>
      {games.map(([key, name]) => (
        <PanelSectionRow key={key}>
          <div style={{ display: "flex", alignItems: "center", gap: "8px", width: "100%" }}>
            <div style={{ flex: 1, minWidth: 0, overflowWrap: "anywhere" }}>{name}</div>
            <DialogButton
              style={{ flex: "0 0 auto", width: "auto", minWidth: "80px", padding: "6px 12px" }}
              disabled={disabled}
              onClick={() => void show(key)}
            >
              {t("Include")}
            </DialogButton>
          </div>
        </PanelSectionRow>
      ))}
    </PanelSection>
  );
}
