# How to use the mods on Android

On Android, Windows games run in an app such as Winlator. The mod works there too: copy its files into the game folder and set one setting.

![Ninja Gaiden Sigma 2 at 4:3 on a Retroid Pocket Nova](./images/android-result.jpg)

> **DroidDeck** runs the real Steam on Android. If you use it, install the AnyAspectRatio plugin and follow the [Steam Deck plugin guide](./steam-deck-plugin.md) instead.

## 1. Download the mod

1. On your Android device, open the [game list](../README.md#game-mods) and find your game.
2. In the **Version** column, tap the version number, then the **download** button.

## 2. Copy the files into the game folder

1. Open the zip (your file manager can do it) and extract all the files.
2. Copy them into the game's folder, right next to the game's `.exe`.

In Winlator, the game folder is the one you picked when you added the game. If you're not sure, open the game's shortcut settings: its path ends with the `.exe`, and the files go into that folder.

## 3. Set the screen size

Open the container's settings (**Edit Container**) and set **Screen Size** to **Custom** with your screen's resolution. For example 1280 x 960 on a Retroid Pocket Nova:

![Screen Size set to Custom 1280 x 960](./images/android-screen-size.jpg)

## 4. Add one environment variable

Still in the container settings, open **Environment Variables** and add:

| Name | Value |
|---|---|
| `WINEDLLOVERRIDES` | `dinput8=n,b` |

Use the value from the mod's ReadMe. For most mods it is `dinput8=n,b`; some use another name instead of `dinput8` (for example `winmm=n,b`).

![The WINEDLLOVERRIDES environment variable](./images/android-environment.jpg)

Save the settings with the check mark.

## 5. Play

Start the game and set its resolution to your screen's (the same as in step 3).

To use another screen shape, open the mod's `.ini` file with a text editor and change `Width` and `Height` to the same numbers as the screen size.

## Turn the mod off

Delete the mod files from the game folder and remove the environment variable.
