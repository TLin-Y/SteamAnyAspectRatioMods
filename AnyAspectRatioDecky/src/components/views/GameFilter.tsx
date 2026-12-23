import { DialogButton, TextField } from "@decky/ui";
import { INLINE_TEXT_INPUT } from "../../services/platform";
import { editInDialog } from "../modals/TextInputModal";
import { t } from "../../i18n";

const CLEAR_BUTTON_STYLE = { flex: "0 0 auto", minWidth: "64px", width: "auto", padding: "6px 12px" };
const FIELD_STYLE = {
  flex: 1, minWidth: 0, display: "flex", alignItems: "center", gap: "8px", padding: "6px 12px", textAlign: "left" as const,
  background: "rgba(0, 0, 0, 0.35)", border: "1px solid rgba(255, 255, 255, 0.2)", borderRadius: "4px",
};

function SearchIcon() {
  return (
    <svg width="16" height="16" viewBox="0 0 16 16" aria-hidden="true" style={{ flex: "0 0 auto" }}>
      <circle cx="6.5" cy="6.5" r="5" fill="none" stroke="currentColor" strokeWidth="2" />
      <line x1="10.5" y1="10.5" x2="15" y2="15" stroke="currentColor" strokeWidth="2" strokeLinecap="round" />
    </svg>
  );
}

export function GameFilter({ value, onChange }: { value: string; onChange: (value: string) => void }) {
  const clear = value ? (
    <DialogButton style={CLEAR_BUTTON_STYLE} onClick={() => onChange("")}>
      {t("Clear")}
    </DialogButton>
  ) : null;

  if (INLINE_TEXT_INPUT) {
    return (
      <div className="aar-filter" style={{ display: "flex", alignItems: "center", gap: "8px", width: "100%" }}>
        <div style={{ flex: 1, minWidth: 0 }}>
          <TextField
            value={value}
            aria-label={t("Filter games by name")}
            onChange={(event) => onChange(event.currentTarget.value)}
          />
        </div>
        {clear}
      </div>
    );
  }

  const edit = async () => {
    const next = await editInDialog(t("Filter games by name"), value);
    if (next !== null) onChange(next.trim());
  };
  return (
    <div style={{ display: "flex", alignItems: "center", gap: "8px", width: "100%" }}>
      <DialogButton style={FIELD_STYLE} onClick={edit}>
        <SearchIcon />
        <span style={{ flex: 1, minWidth: 0, overflowWrap: "anywhere" }}>
          {value || t("Filter games by name")}
        </span>
      </DialogButton>
      {clear}
    </div>
  );
}
