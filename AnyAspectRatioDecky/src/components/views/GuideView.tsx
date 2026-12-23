import ReactMarkdown from "react-markdown";
import { t } from "../../i18n";
import { DESKTOP_ACTIONS } from "../../services/platform";
import {
  ANDROID_ENVIRONMENT, ANDROID_SCREEN_SIZE, DESKTOP_EDIT, DESKTOP_GAMES, PLUGIN_EDIT, PLUGIN_EXCLUDED, PLUGIN_GAMES,
} from "./guideImages";

type Block = { heading: string; text?: string[]; code?: string; image?: string };
export type Guide = { id: string; title: string; blocks: Block[] };

const LAUNCH_OPTION = 'WINEDLLOVERRIDES="dinput8=n,b" %command%';

type Screens = { games: string; edit: string; excluded?: string };

const shared = (screens: Screens): Block[] => [
  {
    heading: t("Find a game"),
    text: [t("Type part of its name into **Filter games by name**. The button next to it switches between 🕒 newest installed first and **A-Z**.")],
    image: screens.games,
  },
  {
    heading: t("Change the settings"),
    text: [
      t("Press **Edit** on a game and select a line to change it. The grey lines explain each setting."),
      t("To change the screen shape for every game, set the resolution in **Settings**."),
    ],
    image: screens.edit,
  },
  {
    heading: t("Turn a mod off"),
    text: [t("Turn **Apply** off. The mod files and anything AnyAspectRatio set are removed, and the game is back to how it was.")],
  },
  {
    heading: t("Leave some games alone"),
    text: [t("Press **Excluded games** and switch on the games AnyAspectRatio should never touch. Mods for games with online play start excluded; switch them off there to use them offline.")],
    image: screens.excluded,
  },
  {
    heading: t("New mods and updates"),
    text: [t("Opening AnyAspectRatio or its **Games** tab gets new mods and updates by itself.")],
  },
];

const deckyGuide = (): Guide => ({
  id: "decky",
  title: t("Steam Deck plugin"),
  blocks: [
    {
      heading: t("Turn on a mod"),
      text: [
        t("Turn on **Apply** for a game on the **Games** tab. AnyAspectRatio copies the mod files and sets the launch option in Steam."),
        t("Start the game and set its resolution to your screen's (1280x800 on the Steam Deck)."),
      ],
    },
    ...shared({ games: PLUGIN_GAMES, edit: PLUGIN_EDIT, excluded: PLUGIN_EXCLUDED }),
    {
      heading: t("A yellow message on a game"),
      text: [t("**Native Linux build detected:** in Steam, open the game's **Properties > Compatibility**, choose a Proton version, then open the **Games** tab again.")],
    },
  ],
});

const desktopGuide = (): Guide => ({
  id: "desktop",
  title: t("Desktop app"),
  blocks: [
    {
      heading: t("Turn on a mod"),
      text: [
        t("Turn on **Apply** for a game on the **Games** tab, then start the game and set its resolution to your screen's."),
        t("**Linux:** start each game once in Steam before turning on **Apply**."),
        t("**Mac:** games in CrossOver, CrossOver Preview, Whisky or Steam with NotProton all work."),
        t("**Native Linux and Mac games:** the app adds their launch option in Steam. That needs Steam closed, so the app asks first."),
      ],
    },
    ...shared({ games: DESKTOP_GAMES, edit: DESKTOP_EDIT }),
    {
      heading: t("Games outside Steam"),
      text: [t("Add their folder under **Settings > Game folders**.")],
    },
  ],
});

const manualGuide = (): Guide => ({
  id: "manual",
  title: t("Manual install"),
  blocks: [
    {
      heading: t("1. Download the mod"),
      text: [t("On GitHub, open **TLin-Y/SteamAnyAspectRatioMods**, find your game in the game list, click its version number, then the download button.")],
    },
    {
      heading: t("2. Open the game's folder"),
      text: [t("In Steam, right-click the game and choose **Manage > Browse local files**. The game's `.exe` is in this folder.")],
    },
    {
      heading: t("3. Copy the mod files"),
      text: [t("Extract all files from the zip into that folder, right next to the game's `.exe`. If a mod uses a subfolder, its ReadMe says so.")],
    },
    {
      heading: t("4. Steam Deck and Linux only"),
      text: [t("Open the game's **Properties > General > Launch Options** and paste the line from the mod's ReadMe. For most mods it is:")],
      code: LAUNCH_OPTION,
    },
    {
      heading: t("5. Play"),
      text: [t("Start the game and set its resolution to your screen's.")],
    },
    {
      heading: t("Change the screen shape"),
      text: [t("Open the mod's `.ini` file with a text editor and change `Width` and `Height` to your screen's resolution. Lines starting with `;` explain each setting.")],
    },
    {
      heading: t("Remove the mod"),
      text: [t("Delete the copied files and, on Steam Deck and Linux, clear the launch option.")],
    },
  ],
});

const androidGuide = (): Guide => ({
  id: "android",
  title: "Android",
  blocks: [
    {
      heading: t("1. Copy the files"),
      text: [t("In an app such as Winlator, extract all files of the mod's zip into the game's folder, right next to the game's `.exe`.")],
    },
    {
      heading: t("2. Set the screen size"),
      text: [t("In the container settings (**Edit Container**), set **Screen Size** to **Custom** with your screen's resolution, for example 1280 x 960.")],
      image: ANDROID_SCREEN_SIZE,
    },
    {
      heading: t("3. Add one environment variable"),
      text: [t("Under **Environment Variables**, add **WINEDLLOVERRIDES** with the value from the mod's ReadMe. For most mods it is:")],
      code: "dinput8=n,b",
      image: ANDROID_ENVIRONMENT,
    },
    {
      heading: t("4. Play"),
      text: [
        t("Save with the check mark, start the game and set its resolution to the same size."),
        t("To change the shape later, edit `Width` and `Height` in the mod's `.ini` file."),
      ],
    },
    {
      heading: t("Remove the mod"),
      text: [t("Delete the mod files and the environment variable.")],
    },
  ],
});

/** The guides for the tool in use: the Decky plugin, or the desktop app. */
export const guides = (): Guide[] =>
  DESKTOP_ACTIONS ? [desktopGuide(), manualGuide()] : [deckyGuide(), manualGuide(), androidGuide()];

export function GuideView({ guide }: { guide: Guide }) {
  return (
    <div className="aar-scroll-pane aar-readme" style={{ overflowWrap: "anywhere", width: "100%" }}>
      <strong>{guide.title}</strong>
      {guide.blocks.map((block) => (
        <div key={block.heading} style={{ marginTop: "0.8em" }}>
          <div style={{ fontWeight: "bold" }}>{block.heading}</div>
          {block.text?.map((paragraph) => <ReactMarkdown key={paragraph}>{paragraph}</ReactMarkdown>)}
          {block.code && <pre style={{ whiteSpace: "pre-wrap", overflowWrap: "anywhere" }}><code>{block.code}</code></pre>}
          {block.image && <img src={block.image} alt={block.heading} style={{ maxWidth: "100%", height: "auto" }} />}
        </div>
      ))}
    </div>
  );
}
