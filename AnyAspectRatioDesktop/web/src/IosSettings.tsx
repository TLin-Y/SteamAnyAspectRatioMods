import { useEffect, useState } from "react";
import { PanelSection, PanelSectionRow, ToggleField } from "./decky-ui";
import { bcdControllerFix, type ControllerFix } from "./decky-api";
import { showErrorModal } from "../../../AnyAspectRatioDecky/src/services/modals";
import { errorText } from "../../../AnyAspectRatioDecky/src/services/formatters";
import { t } from "../../../AnyAspectRatioDecky/src/i18n";

export function IosSettings() {
  const ios = window.pywebview?.platform === "ios";
  const [state, setState] = useState<ControllerFix | null>(null);
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    if (ios) bcdControllerFix().then(setState).catch(() => setState(null));
  }, [ios]);

  if (!ios || !state?.available) return null;
  const change = (enabled: boolean) => {
    setBusy(true);
    bcdControllerFix(enabled)
      .then(setState)
      .catch((error) => showErrorModal(t("Fix controllers in SDL games"), errorText(error)))
      .finally(() => setBusy(false));
  };
  return (
    <PanelSection title={state.apps?.join(" / ") || "Madeira"}>
      <PanelSectionRow>
        <ToggleField
          label={t("Fix controllers in SDL games")}
          description={t("For games such as Hades that see no controller in {app}. Adds one line to {app}'s settings for all games; turn it off to remove it.", { app: state.apps?.[0] ?? "Madeira" })}
          checked={state.enabled}
          disabled={busy}
          onChange={change}
        />
      </PanelSectionRow>
    </PanelSection>
  );
}
