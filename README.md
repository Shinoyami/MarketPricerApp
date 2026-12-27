# Market Pricer

Prices for Path of Exile 2 items, drawn over the game: inventory, stash, your merchant tabs, Ritual window and the ground. One program, nothing to install. It is the standalone version of the [Market Pricer plugin](https://github.com/Shinoyami/MarketPricer).

**[Download MarketPricer.exe](https://github.com/Shinoyami/MarketPricerApp/releases/latest/download/MarketPricer.exe)** (Windows 10 or 11)

> **Risk:** the program reads the game's memory. It never writes to it and presses no keys, but the game's rules do not allow such programs. Using it can cost you your account.

## Start

1. If you use PoE Fixer, turn its Market Pricer off: two copies share one search limit on the trade site.
2. Run the game in English, windowed or windowed fullscreen, and start `MarketPricer.exe`.
3. **Insert** opens the window and sends it to the tray, in the game and in the window itself. Another key can be chosen on the Overview page. The icon next to the clock does the same.
4. Once: hover at least three items with different item levels, one of them corrupted, and press Ctrl+C on each. Until then white items are not searched, and other items are searched without their item level.

Currency and unidentified uniques are priced at once from poe.ninja. The currency pictures come from the game's own server, once. Everything else is searched on the trade site when you ask for it, one item at a time.

Starting another copy of the program, for example a newer one, closes the copy that runs and takes its place. Settings are kept in `%LOCALAPPDATA%\Market Pricer`.

## Price check window

Hover an item, or select it with the controller, in an open inventory, stash, shop or merchant tab and press **Ctrl + E**. A window opens with the item's modifiers: tick the ones that matter, set the lowest and highest numbers, choose how many of them an item must have, and press Search. Its empty prefixes and suffixes and its rune sockets have rows too; the empty ones are ticked at first, and when nobody sells one with them, the window searches once more without them and says so. It shows what sellers ask, the cheapest first, and can open the same search on the trade site. Esc closes it.

The shortcut is on the Prices page, in the Market tab. Only one program can use a shortcut: if PoE Fixer has the same one, change it in one of them.

## Instant price check

Hover an item and press **F5** (with a controller: select it and press the **left stick in**, L3), or press the **Instant price check** button above the backpack and rest the cursor on an item. It is searched with all its modifiers, before everything else that waits. An item that has a price already is searched again. Unique jewels that grant passives, such as Pale Sovereign's Demand, Flesh Crucible or From Nothing, are searched by those passives only, not by their numbers. If the trade site gives no price, a short message says why.

The key and the controller buttons are in the Market tab. The game gets them too, so choose some it does not use. The controller needs to be one that Windows sees as an Xbox controller.

## Price check inventory

Press **Price check inventory** above the backpack, or **F9**: every item the price list does not know is searched, one after the other, but no waystones. You can close the inventory right after, the search goes on.

## Scan the stash

Items in the stash are not searched by themselves. Press **Search this tab** above the open tab, or **F6**, for the open one (also a merchant or guild tab), and **Search all tabs**, or **F7**, for all of them: every item without a listed price is searched, but no waystones, and the prices are kept. The game loads a tab only when it is opened, so after F7 open your other tabs: each joins until you close the stash. Scanning again searches what is new and what is older than 6 hours.

## Updates

The program looks for a new version here on GitHub, tells you, and puts it in place while the game is not running or when you press Update. The switch is on the Overview page. After a game patch prices can be wrong or missing until there is a new version.

## Not there yet

- With a controller, the inventory, the stash and the shops can count as one window.

## Build

Needs Visual Studio with C++, and Python with Pillow. Clone the [plugin](https://github.com/Shinoyami/MarketPricer), clone this repository into it as `client`, and unpack a plugin release somewhere. In `client`:

```
python pack.py <release>\Plugins\MarketPricer <objects folder>
build.cmd <output folder> <objects folder>
```

The parts made by others are listed in [THIRD_PARTY.txt](THIRD_PARTY.txt).
