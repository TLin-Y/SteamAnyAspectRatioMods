// The one place for how the plugin looks: the views take no sizes or colours of their own.
import { DialogButton, Focusable, PanelSection, PanelSectionRow } from "@decky/ui";
import { useEffect, useRef } from "react";
import type { CSSProperties, ReactNode } from "react";
import { t } from "../../i18n";
import { takeFocus } from "../../services/focus";
import { ALERT_RED, APPLIED_BLUE, HIGHLIGHT_YELLOW, MUTED_GRAY, ON_WHITE } from "../../services/formatters";

// "plaintext": an Arabic text runs from right to left, also with numbers and names in it. It still starts at the left like
// everything else in Steam's panel.
const SMALL_TEXT = { unicodeBidi: "plaintext", textAlign: "left", fontSize: "12px", lineHeight: 1.35, overflowWrap: "anywhere" } as const;
const NAME_TEXT = { unicodeBidi: "plaintext", textAlign: "left", fontSize: "14px", lineHeight: 1.25, overflowWrap: "anywhere" } as const;
const HEADING_TEXT = { fontSize: "13px", lineHeight: 1.3, fontWeight: "bold", textTransform: "uppercase", overflowWrap: "anywhere" } as const;
/**
 * What a game, a folder or a mod calls itself can be any length: it ends in "..." after some lines, and the page or
 * dialog behind it shows it in full. Our own words are never shortened, their controls grow instead.
 */
const clamp = (lines: number) => ({ display: "-webkit-box", WebkitBoxOrient: "vertical", WebkitLineClamp: lines, overflow: "hidden" }) as const;
export const Clamp = ({ lines = 1, children }: { lines?: number; children: ReactNode }) => <span style={{ ...clamp(lines), minWidth: 0 }}>{children}</span>;

/** A search and its buttons are as large as the bars of the groups below them. */
const LARGE = { minHeight: "34px", fontSize: "14px" } as const;
/** Never narrower than its longest word. */
const BUTTON = { ...SMALL_TEXT, textAlign: "center", overflowWrap: "break-word", minWidth: "min-content", minHeight: "28px", padding: "2px 6px" } as const;

/**
 * Colours of buttons go through .aar-tone: an inline colour would hide Steam's focus highlight.
 * Steam sizes its dropdown itself, .aar-dropdown gives it the look of the other input boxes.
 */
export const UiStyle = () => (
  <style>{`
    .aar-tone:not(.gpfocus):not(:hover) { color: var(--aar-text) !important; background: var(--aar-fill) !important; }
    .aar-scroll-pane { width: 100%; font-size: 13px; line-height: 1.4; overflow-wrap: anywhere; }
    .aar-scroll-pane :is(h1, h2, h3) { margin: 10px 0 4px; font-size: 14px; line-height: 1.25; }
    .aar-scroll-pane :is(p, li) { unicode-bidi: plaintext; }
    .aar-scroll-pane h1 { font-size: 16px; }
    .aar-dropdown :is(button, select) { font-size: 12px !important; min-height: 28px !important; padding: 4px 10px !important; border: 1px solid rgba(255, 255, 255, 0.2) !important; }
  `}</style>
);
const tone = (text: string, fill: string) => ({ "--aar-text": text, "--aar-fill": fill }) as CSSProperties;
const MAIN_TONE = { ...tone("#ffffff", "rgba(26, 159, 255, 0.35)"), fontWeight: "bold" } as const;
const TONES = {
  main: { ...MAIN_TONE, minHeight: "34px", fontSize: "13px" },
  danger: tone("#ff8080", "rgba(255, 77, 77, 0.14)"),
} as const;

/** `opens` names the page or dialog behind the button: the button gets the focus back when that closes. */
type ButtonProps = { children: ReactNode; disabled?: boolean; onClick: () => void; opens?: string };

/** What the user opened on the way to here, by the `opens` of each button. */
let opened: string[] = [];
export const forgetOpened = () => { opened = []; };

const PlainButton = ({ opens, onClick, ...look }: ButtonProps & { "aria-label"?: string; "aria-current"?: "page"; className?: string; style: CSSProperties }) => {
  const button = useRef<HTMLDivElement & HTMLButtonElement>(null);
  useEffect(() => {
    if (!opens || !opened.includes(opens)) return;
    opened = opened.slice(0, opened.indexOf(opens));
    takeFocus(button.current);
  }, []);
  const press = () => {
    if (opens) opened = [...opened.filter((page) => page !== opens), opens];
    return onClick();
  };
  return <DialogButton ref={button} onClick={press} {...look} />;
};

/** A button over the full width. `main` is the one thing most people open the page for, `danger` deletes something. */
export const Button = ({ children, kind, ...press }: ButtonProps & { kind?: keyof typeof TONES }) => (
  <PlainButton
    className={kind && "aar-tone"}
    style={{ ...BUTTON, width: "100%", margin: "3px 0", ...(kind && TONES[kind]) }}
    {...press}
  >
    {children}
  </PlainButton>
);

/**
 * A button beside others in a ButtonRow. They share the width equally, `fit` is only as wide as its text.
 * With `selected` they are the tabs of a page: longer texts get more width, and the open one is marked.
 */
export const SmallButton = ({ children, fit = false, large = false, selected, label, ...press }: ButtonProps & {
  fit?: boolean; large?: boolean; selected?: boolean; label?: string;
}) => {
  const width = fit ? { flex: "0 0 auto", width: "auto", padding: "2px 10px" } : { flex: selected === undefined ? "1 1 0" : "1 1 auto" };
  return (
    <PlainButton
      aria-label={label}
      aria-current={selected ? "page" : undefined}
      className={selected ? "aar-tone" : undefined}
      style={{ ...BUTTON, ...(large && LARGE), ...(selected && MAIN_TONE), ...width }}
      {...press}
    >
      {children}
    </PlainButton>
  );
};

/** An input box: a button that shows a value and opens a dialog to type another one. While `empty` it shows a grey hint. */
export const InputBox = ({ children, empty, large, ...press }: ButtonProps & { empty?: boolean; large?: boolean }) => (
  <PlainButton
    style={{
      ...BUTTON, ...(large && LARGE), minWidth: 0, flex: 1, width: "100%", margin: "2px 0", display: "flex", alignItems: "center", gap: "8px", padding: "4px 10px", textAlign: "left",
      whiteSpace: "pre-wrap", border: "1px solid rgba(255, 255, 255, 0.2)", borderRadius: "4px", ...(empty && { color: MUTED_GRAY }), ...(press.disabled && { opacity: 0.45 }),
    }}
    {...press}
  >
    {children}
  </PlainButton>
);

export const InputRow = ({ label, children }: { label: ReactNode; children: ReactNode }) => (
  <div style={{ display: "flex", alignItems: "center", gap: "8px", width: "100%" }}>
    <span style={{ ...SMALL_TEXT, flex: 1, minWidth: 0, color: ON_WHITE }}>{label}</span>
    <div style={{ flex: "0 0 45%", minWidth: 0, display: "flex" }}>{children}</div>
  </div>
);

const BAR = {
  ...BUTTON, width: "100%", margin: "3px 0", minHeight: LARGE.minHeight, padding: "4px 10px", display: "flex", alignItems: "center", gap: "8px", textAlign: "left",
} as const;

/** One look for on and off, for authors, mods and games: a light box with bright text, a dark one with grey text.
 * A game's card is large, where the same grey looks brighter than on a row, so its box is darker. */
const LEVELS = { on: { text: ON_WHITE, row: 0.15, card: 0.055 }, off: { text: MUTED_GRAY, row: 0.06, card: 0.015 } };
const level = (on: boolean) => LEVELS[on ? "on" : "off"];
const rowFill = (on: boolean) => `rgba(255, 255, 255, ${level(on).row})`;
/** The background under a page's boxes and groups. */
const BLOCK_FILL = "rgba(255, 255, 255, 0.03)";

/** A row that opens a page: its name, and what is behind it on the right. Dimmed while nothing behind it is on. */
export const PageButton = ({ name, on, children, onClick }: ButtonProps & { name: string; on: boolean }) => (
  <PlainButton
    opens={name}
    className="aar-tone"
    style={{ ...BAR, ...tone(level(on).text, rowFill(on)) }}
    onClick={onClick}
  >
    <span style={{ ...NAME_TEXT, flex: 1 }}>{name}</span>
    <span>{children} ›</span>
  </PlainButton>
);

/** Points to the name while the group is folded, and down to its content while it is open. */
const FoldIcon = ({ open }: { open: boolean }) => (
  <svg width="12" height="12" viewBox="0 0 12 12" aria-hidden="true" style={{ flex: "0 0 auto", transform: open ? "rotate(90deg)" : undefined }}>
    <path d="M4 1.5 8.5 6 4 10.5" fill="none" stroke="currentColor" strokeWidth="2.2" strokeLinecap="round" strokeLinejoin="round" />
  </svg>
);

export type GroupBarProps = { name: string; count: ReactNode; /** The title in yellow: its games have something new. */ highlight?: boolean; open: boolean; onToggle: () => void };

/** The bar that folds a group. `bold` when it is the title of its block. */
export const GroupBar = ({ name, count, highlight, open, onToggle, bold = false, style }: GroupBarProps & { bold?: boolean; style?: CSSProperties }) => (
  <DialogButton
    className="aar-tone"
    aria-expanded={open}
    style={{ ...BAR, ...tone(highlight ? HIGHLIGHT_YELLOW : ON_WHITE, "rgba(184, 188, 191, 0.25)"), ...style }}
    onClick={onToggle}
  >
    <FoldIcon open={open} />
    <span style={{ ...NAME_TEXT, flex: 1, fontWeight: bold ? "bold" : "normal" }}>{name}</span>
    <span>{count}</span>
  </DialogButton>
);

export const Divider = () => (
  <PanelSectionRow>
    <div style={{ margin: "4px -14px 14px", borderTop: "2px solid rgba(255, 255, 255, 0.25)" }} />
  </PanelSectionRow>
);

/** What stands above the groups, as wide as they are, with a gap before what follows. */
export const Wide = ({ children }: { children: ReactNode }) => (
  <PanelSectionRow><div style={{ margin: "0 -14px 10px" }}>{children}</div></PanelSectionRow>
);

/** A bar and what it opens on one background: a deeper shade, so the cards on it stand out. */
export const Group = ({ children, ...bar }: GroupBarProps & { children: ReactNode }) => (
  <div
    className="aar-group"
    style={{ background: BLOCK_FILL, margin: "0 -14px 6px", padding: "0 14px", borderRadius: "6px", overflow: "hidden" }}
  >
    <PanelSectionRow>
      <GroupBar {...bar} bold style={{ margin: `0 -14px ${bar.open ? 6 : 0}px`, width: "calc(100% + 28px)" }} />
    </PanelSectionRow>
    {bar.open && children}
  </div>
);

/**
 * Controls side by side. Steam's navigation moves left/right only inside a Focusable, and its buttons
 * are at least 160px wide unless they have a minWidth, or two of them overflow the 300px panel.
 * All are as tall as the one with the longest text.
 */
export function ButtonRow({ children, wrap = false, gap = "6px", className, style }: {
  children: ReactNode; wrap?: boolean; gap?: string; className?: string; style?: CSSProperties;
}) {
  return (
    <Focusable
      flow-children={wrap ? "grid" : "row"}
      className={className}
      style={{ display: "flex", flexWrap: wrap ? "wrap" : "nowrap", alignItems: "stretch", gap, width: "100%", ...style }}
    >
      {children}
    </Focusable>
  );
}

/** A page opened from a tab. It starts on its first button, and B on the gamepad goes back to the tab, where Steam would close the whole plugin. */
export const SubPage = ({ onBack, children }: { onBack: () => void; children: ReactNode }) => {
  const page = useRef<HTMLDivElement>(null);
  useEffect(() => {
    // Steam drops the focus when the pressed button goes away, and B then closes the whole plugin.
    const { body, activeElement } = page.current?.ownerDocument ?? {};
    if (activeElement === body) takeFocus(page.current?.querySelector("button"));
  }, []);
  return <Focusable ref={page} onCancelButton={onBack}>{children}</Focusable>;
};

/** "37/145": the sentence is two lines long in many languages, so it is only for screen readers. */
export const AppliedCount = ({ applied, total }: { applied: number; total: number }) => (
  <span aria-label={t("{applied} of {total} mods applied", { applied, total })}>
    {applied ? <strong style={{ color: APPLIED_BLUE }}>{applied}</strong> : 0}/{total}
  </span>
);

export const Heading = ({ children, count }: { children: ReactNode; count?: ReactNode }) => (
  <div style={{ ...HEADING_TEXT, color: "#b8bcbf", padding: "6px 0 2px", display: "flex", justifyContent: "space-between", gap: "8px" }}>
    <span>{children}</span>
    {count !== undefined && <span style={{ ...SMALL_TEXT, flex: "0 0 auto", fontWeight: "normal" }}>{count}</span>}
  </div>
);

type BoxProps = { background: string; side: number; gap: number; children: ReactNode };

/** It reaches into the panel's side margins, so texts keep their width; the hidden overflow keeps Steam's focus highlight inside. */
const Box = ({ background, side, gap, children }: BoxProps) => (
  <div className="aar-section" style={{ margin: `0 ${side}px ${gap}px`, padding: "0 8px 10px", borderRadius: "6px", overflow: "hidden", background }}>{children}</div>
);

export const Card = ({ on = false, children }: { on?: boolean; children: ReactNode }) => (
  <Box background={`rgba(255, 255, 255, ${level(on).card})`} side={-10} gap={6}>{children}</Box>
);

export const Section = ({ title, count, help, children }: { title?: string; count?: ReactNode; help?: ReactNode; children: ReactNode }) => (
  <PanelSection>
    {/* Steam leaves 24px between two PanelSections. */}
    <Box background={BLOCK_FILL} side={-14} gap={-14}>
      {title && <PanelSectionRow><Heading count={count}>{title}</Heading></PanelSectionRow>}
      {children}
      {help && <PanelSectionRow><Info>{help}</Info></PanelSectionRow>}
    </Box>
  </PanelSection>
);

export const ModRow = ({ name, details, on }: { name: string; details: string; on: boolean }) => (
  <div style={{
    display: "flex", alignItems: "baseline", justifyContent: "space-between", gap: "8px", padding: "5px 10px", marginBottom: "3px", borderRadius: "2px",
    background: rowFill(on),
  }}>
    <span style={{ ...SMALL_TEXT, fontSize: "13px", ...clamp(2), color: level(on).text }}>{name}</span>
    <span style={{ ...SMALL_TEXT, flex: "0 0 auto", color: MUTED_GRAY }}>{details}</span>
  </div>
);

/** The name of a game: bright while its mod is on, dimmed while it is off. Bold only as the title of a page, on a card the group's title is. */
export const Name = ({ children, on = true, title = false }: { children: ReactNode; on?: boolean; title?: boolean }) => (
  <strong style={{ ...NAME_TEXT, ...(title ? { display: "block" } : clamp(2)), fontWeight: title ? "bold" : "normal", color: level(on).text }}>{children}</strong>
);

export const Label = ({ children }: { children: ReactNode }) => <span style={{ ...NAME_TEXT, color: ON_WHITE }}>{children}</span>;

/** critical can do harm or cannot be installed, a warning needs the user or is in progress, info is nice to know. */
export const LEVEL_COLORS = { critical: ALERT_RED, warning: HIGHLIGHT_YELLOW, text: ON_WHITE, info: MUTED_GRAY };
export type Level = keyof typeof LEVEL_COLORS;

export const Info = ({ children, level = "info", role }: { children: ReactNode; level?: Level; role?: "status" | "alert" }) => (
  <div role={role} style={{ ...SMALL_TEXT, width: "100%", padding: "2px 0", whiteSpace: "pre-wrap", color: LEVEL_COLORS[level] }}>{children}</div>
);

/** What a control did or found, right below it. What it is for goes into `help` of its Section. */
export const Status = ({ children, level = "text" }: { children: ReactNode; level?: Level }) => (
  children ? <PanelSectionRow><Info role="status" level={level}>{children}</Info></PanelSectionRow> : null
);

/** Shows one of its children and keeps the room of the tallest, so nothing below moves when another one is shown. */
export const Steady = ({ shown, children }: { shown: number; children: ReactNode[] }) => (
  <div style={{ display: "grid", width: "100%" }}>
    {children.map((child, index) => (
      <div key={index} style={{ gridArea: "1 / 1", visibility: index === shown ? "visible" : "hidden" }}>{child}</div>
    ))}
  </div>
);

/** An entry of a list with the one thing that can be done to it. */
export const ItemRow = ({ children, action, disabled, onClick }: ButtonProps & { action: string }) => (
  <PanelSectionRow>
    <ButtonRow style={{ alignItems: "center" }}>
      <div style={{ flex: 1, minWidth: 0 }}><Info level="text"><Clamp lines={2}>{children}</Clamp></Info></div>
      <SmallButton fit disabled={disabled} onClick={onClick}>{action}</SmallButton>
    </ButtonRow>
  </PanelSectionRow>
);
