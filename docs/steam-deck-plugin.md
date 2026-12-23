# How to use the Steam Deck plugin

The AnyAspectRatio plugin finds your games, installs their mods and sets everything up with one tap. It works on the Steam Deck, any PC with SteamOS, and DroidDeck, including games on the microSD card.

Not installed yet? Follow the [install steps](../AnyAspectRatioDecky/README.md#install) first.

## Turn on a mod

1. Press the **…** button, open the plug icon, then **AnyAspectRatio**.
2. Your supported games appear by themselves.
3. Turn on **Apply** for a game.

![The game list in the plugin](./images/plugin-games.jpg)

That's all. The plugin copies the mod files and sets the launch option in Steam. Start the game and set the in-game resolution to your screen's (1280x800 on the Steam Deck).

## Find a game

- Type part of its name into **Filter games by name**.
- The button next to it changes the order: 🕒 shows the newest installed games first, **A-Z** sorts them by name.

## Change the settings

Press **Edit** on a game to see its settings. Select a line to change it, then press **OK**. It's saved at once.

The blue lines (like `[UI]`) are section names, and the grey lines explain the settings.

![Editing a mod's settings](./images/plugin-edit.jpg)

To change the screen shape for every game, open **Settings** and set the resolution there.

## Turn a mod off

Turn **Apply** off. The plugin removes the mod files and the launch option. The game is back to how it was.

## Leave some games alone

Press **Excluded games** above the list and switch on the games the plugin should never touch. They disappear from the list.

Mods for games with online play (such as Elden Ring) start excluded. Switch them off in this list if you want to use them offline.

![Choosing excluded games](./images/plugin-excluded.jpg)

## New mods and updates

When you open the plugin (or its **Games** tab), it gets new mods and updates and checks your games by itself. You'll see a short yellow bar while it works.

## A yellow message on a game

**Native Linux build detected** means the game runs its Linux version, but the mod is for the Windows version. In Steam, open the game's **Properties > Compatibility**, choose a Proton version, then open the **Games** tab again.
