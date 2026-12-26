# How to use a mod by hand

This guide adds a mod to a game yourself, without any app. It takes about five minutes.

If you have a Steam Deck or a computer, the [Steam Deck plugin](./steam-deck-plugin.md) or the [desktop app](./desktop-app.md) does all of this for you.

## 1. Download the mod

1. Open the [game list](../README.md#game-mods) and find your game.
2. In the **Version** column, click the version number (for example `v1.0.0`).
3. GitHub shows the file. Click the **download** button (the arrow pointing down, at the top right of the file).

You now have a `.zip` file, for example `Monster-Hunter-Rise-v1.3.2.zip`.

## 2. Open the game's folder

The game's folder is where the game is installed on your computer.

1. In Steam, right-click the game in your library.
2. Choose **Manage**, then **Browse local files**.

A folder window opens. You should see the game's `.exe` file in it (for example `MonsterHunterRise.exe`).

> Some games keep their `.exe` in a subfolder. The mod's ReadMe (inside the zip) says where the files go.

## 3. Copy the mod files into the game folder

1. Open the zip you downloaded (double-click it).
2. Select all the files inside it.
3. Copy them into the game folder from step 2, right next to the game's `.exe`.

If your computer asks to replace files, choose **Replace**.

## 4. Only on Steam Deck and Linux: add one launch option

On **Windows** you can skip this step: start the game and you're done.

On **Steam Deck, SteamOS and Linux**, Steam runs Windows games through Proton, and Proton needs to be told to load the mod:

1. In Steam, right-click the game and choose **Properties**.
2. Under **General**, find **Launch Options**.
3. Paste the line from the mod's ReadMe. For most mods it is:

   ```
   WINEDLLOVERRIDES="dinput8=n,b" %command%
   ```

   Copy it exactly as the ReadMe shows it. Some mods use another name instead of `dinput8` (for example `winmm` or `dxgi`).

4. Close the window. Steam saves it by itself.

## 5. Play

Start the game. Set the in-game resolution to your screen's resolution (for example 1280x800 on the Steam Deck). The picture now fills the screen.

## Change the screen shape (optional)

Most mods come with a settings file ending in `.ini` (for example `MHRiseFix.ini`), next to the other mod files.

1. Open it with a text editor (Notepad on Windows, TextEdit on Mac, or Kate on the Steam Deck's desktop).
2. Change `Width` and `Height` to your screen's resolution, for example:

   ```
   Width = 2560
   Height = 1080
   ```

3. Save the file and restart the game.

The lines starting with `;` explain each setting. You can leave everything else as it is.

## Use it with other mods (optional)

- **Other ASI mods:** one ASI loader loads every `.asi` in the game folder. Keep a single loader DLL (for example `dinput8.dll`) and add the other mods' `.asi` and `.ini` files beside it.
- **Other proxy DLLs** (ReShade `dxgi.dll`, a mod using `winmm.dll`, ...): on Steam Deck and Linux, list every proxy DLL in the launch option, for example `WINEDLLOVERRIDES="dinput8,winmm,dxgi=n,b" %command%`.

## Remove the mod

1. Delete the files you copied in step 3 from the game folder.
2. On Steam Deck and Linux, clear the launch option from step 4.

The game is back to how it was.
