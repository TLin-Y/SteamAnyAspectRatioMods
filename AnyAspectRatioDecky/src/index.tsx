import {
  staticClasses,
  DialogButton,
  Focusable,
  GamepadButton,
  PanelSection,
  PanelSectionRow,
} from "@decky/ui";
import type { GamepadEvent } from "@decky/ui";
import { definePlugin } from "@decky/api";
import { useState, useEffect, useRef } from "react";

import { PLUGIN_NAME, PLUGIN_VERSION, getLanguagePreference, getOfflineMode, refreshCatalog } from "./services/callables";
import { onLanguageChange, setLanguage, t } from "./i18n";
import { useRemembered } from "./services/remembered";
import { manualRefreshShown } from "./services/manualRefresh";
import { modFilesChanging } from "./services/modToggle";
import { scrollPage, takeFocus } from "./services/focus";
import { ButtonRow, forgetOpened, Info, UiStyle } from "./components/views/ui";
import GamesTab from "./components/views/GamesTab";
import { SettingsTab } from "./components/views/SettingsTab";
import { ModsTab } from "./components/views/ModsTab";

type TabId = "games" | "mods" | "settings";

// Opening the panel or the Games tab fetches the newest catalog and rescans, at most this often.
const AUTO_CHECK_INTERVAL_MS = 10_000;
const FIRST_SCROLL_PAUSE_MS = 450;
const NEXT_SCROLL_PAUSE_MS = 250;
let lastAutoCheck = -AUTO_CHECK_INTERVAL_MS;

function Content() {
  const [tab, setTab] = useRemembered<TabId>("tab", "games");
  const [dataRevision, setDataRevision] = useState(0);
  const [hiddenRevision, setHiddenRevision] = useState(0);
  const [scanRequest, setScanRequest] = useState(0);
  // A catalog or settings change refreshes the game list the same way opening the panel does.
  const onDataChanged = () => {
    setDataRevision((revision) => revision + 1);
    if (!manualRefreshShown()) setScanRequest((request) => request + 1);
  };
  const [offlineMode, setOfflineMode] = useState(false);
  const [checkingCatalog, setCheckingCatalog] = useState(false);
  const [checkRequest, setCheckRequest] = useState(0);
  const open = useRef(true);
  useEffect(() => () => {
    open.current = false;
  }, []);
  const [, setLanguageRevision] = useState(0);

  useEffect(() => {
    const unsubscribe = onLanguageChange(() => setLanguageRevision((revision) => revision + 1));
    getLanguagePreference()
      .then(setLanguage)
      .catch((error) => console.error("Could not read the language setting:", error));
    return unsubscribe;
  }, []);

  useEffect(() => {
    // With the manual buttons shown, the user decides when to fetch and scan.
    if (manualRefreshShown() || modFilesChanging() || Date.now() - lastAutoCheck < AUTO_CHECK_INTERVAL_MS) return;
    lastAutoCheck = Date.now();
    void (async () => {
      try {
        if (!await getOfflineMode()) {
          setCheckingCatalog(true);
          await refreshCatalog();
        }
      } catch (error) {
        console.error("Could not check for mod updates:", error);
      }
      if (!open.current) return;
      setCheckingCatalog(false);
      setScanRequest((request) => request + 1);
    })();
  }, [checkRequest]);

  useEffect(() => {
    getOfflineMode()
      .then(setOfflineMode)
      .catch((error) => console.error("Could not read offline mode:", error));
  }, [dataRevision]);

  const tabs: Array<{ id: TabId; label: string }> = [
    { id: "games", label: t("Games") },
    { id: "mods", label: t("Mods") },
    { id: "settings", label: t("Settings") },
  ];
  const tabButtons = useRef<(HTMLElement | null)[]>([]);
  const openTab = (id: TabId) => {
    setTab(id);
    forgetOpened();
    if (id === "games") setCheckRequest((request) => request + 1);
  };
  const switchTab = (step: 1 | -1) => {
    const next = (tabs.findIndex(({ id }) => id === tab) + step + tabs.length) % tabs.length;
    openTab(tabs[next].id);
    // The control that had the focus may be gone with its tab, and B would then close the whole plugin.
    takeFocus(tabButtons.current[next]);
  };
  const page = useRef<HTMLDivElement>(null);
  const heldScroll = useRef(0);
  const stopScrolling = () => window.clearTimeout(heldScroll.current);
  useEffect(() => stopScrolling, []);
  const scrollWhileHeld = (direction: 1 | -1, pause = FIRST_SCROLL_PAUSE_MS) => {
    stopScrolling();
    if (!scrollPage(page.current, direction)) return;
    heldScroll.current = window.setTimeout(() => scrollWhileHeld(direction, NEXT_SCROLL_PAUSE_MS), pause);
  };
  const onButtonDown = ({ detail: { button, is_repeat } }: GamepadEvent) => {
    if (is_repeat) return;
    if (button === GamepadButton.BUMPER_LEFT) switchTab(-1);
    else if (button === GamepadButton.BUMPER_RIGHT) switchTab(1);
    else if (button === GamepadButton.TRIGGER_LEFT) scrollWhileHeld(-1);
    else if (button === GamepadButton.TRIGGER_RIGHT) scrollWhileHeld(1);
  };

  return (
    <Focusable ref={page} className="aar-page" onGamepadBlur={stopScrolling} onButtonDown={onButtonDown} onButtonUp={stopScrolling}>
      <PanelSection>
        <PanelSectionRow>
          {/* Steam's navigation only reaches its own components, not plain HTML buttons. */}
          <ButtonRow gap="8px">
            {tabs.map((t, index) => (
              <DialogButton
                key={t.id}
                ref={(button: HTMLElement | null) => { tabButtons.current[index] = button; }}
                aria-pressed={tab === t.id}
                onClick={() => openTab(t.id)}
                style={{
                  flex: "1 1 auto",
                  width: "auto",
                  minWidth: 0,
                  minHeight: "36px",
                  overflowWrap: "anywhere",
                  padding: "0 4px",
                  fontSize: "0.9em",
                  // An underline marks the open tab; a background colour would hide Steam's focus highlight.
                  boxShadow: tab === t.id ? "inset 0 -3px 0 #1a9fff" : "none",
                }}
              >
                {t.label}
              </DialogButton>
            ))}
          </ButtonRow>
        </PanelSectionRow>
        {offlineMode && (
          <PanelSectionRow>
            <Info role="status">
              🛡️ {t("Offline mode: no internet connections")}
            </Info>
          </PanelSectionRow>
        )}
      </PanelSection>
      {/* Steam's navigation ignores display: none, so the hidden tab's buttons must be taken out of it. */}
      <Focusable
        style={{ display: tab === "games" ? "block" : "none" }}
        {...{ childFocusDisabled: tab !== "games" }}
      >
        <GamesTab hiddenRevision={hiddenRevision} scanRequest={scanRequest} checkingCatalog={checkingCatalog} onOnline={() => setDataRevision((revision) => revision + 1)} />
      </Focusable>
      {tab === "mods" && (
        <ModsTab onDataChanged={onDataChanged} />
      )}
      {tab === "settings" && (
        <SettingsTab onDataChanged={onDataChanged} onHiddenChanged={() => setHiddenRevision((revision) => revision + 1)} />
      )}
      {/* Last: the desktop app's stylesheet finds the tab bar as the first child. */}
      <UiStyle />
    </Focusable>
  );
}

export default definePlugin(() => ({
  name: PLUGIN_NAME,
  titleView: (
    <div className={staticClasses.Title}>
      {PLUGIN_NAME} <span style={{ fontSize: "0.7em", opacity: 0.7 }}>{PLUGIN_VERSION}</span>
    </div>
  ),
  content: <Content />,
  icon: <span aria-hidden="true">AR</span>,
}));
