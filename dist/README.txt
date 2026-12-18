EMBERVALE TELEPORT - MAP BASED TELEPORT  -  Enshrouded mod, version 1.1.18
==========================================================================

Open the world map, hold Shift and hold the left mouse button on any spot for one second.
The map closes and you travel there with the game's own teleport animation, landing on
the ground at that spot. Hold on a map pin (a vault, a cave, a chest, a collectible) to land
at the pin itself, on the floor at its height.


INSTALL
-------
1. Close Enshrouded.
2. In Steam: right-click Enshrouded > Manage > Browse local files.
   This opens the game folder (the one with enshrouded.exe), usually
   C:\Program Files (x86)\Steam\steamapps\common\Enshrouded
3. Copy everything from this zip into that folder, keeping the folders:
       dbgcore.dll                              next to enshrouded.exe
       greeneye\map-teleport\map-teleport.dll
       greeneye\map-teleport\mod.json
4. Start the game, open the map, hold Shift and hold the left mouse button on a spot.

Single player and hosting your own game: that's all. Your game is the host.


DEDICATED SERVER
----------------
The mod has to be on the server AND on the game of every player who wants to teleport.
1. Stop the server.
2. Open the server folder, the one with enshrouded_server.exe. In Steam: Library > Tools >
   Enshrouded Dedicated Server > right-click > Manage > Browse local files. With SteamCMD
   it's the folder you installed to; with a rented server, use the host's file manager/FTP.
3. Copy everything from this zip into that folder, the same way as for the game:
       dbgcore.dll                              next to enshrouded_server.exe
       greeneye\map-teleport\...
4. Start the server.
5. Check it loaded: greeneye\loader.log in the server folder should contain
   "Embervale Teleport 1.1.18: server companion loaded".
Players: each player installs the mod on their own game as above. Players without the mod
can still join and play; they just can't teleport, and see nothing from the mod.
Settings: the server's own map-teleport.ini decides how teleports behave for everyone on
that server; each player's own ini only decides whether their notices are shown.
Rented servers: the host must let you add files next to enshrouded_server.exe. Tested on
a Windows server. Linux/Wine hosting: see greeneye\linux\LINUX.txt (not tested by us).

Vortex: "Mod Manager Download" works with Vortex's Enshrouded extension 0.4.1 or newer, which
puts the Greeneye Loader in place for you (game only; a dedicated server is installed by hand).

Linux (Steam Deck, Proton, Wine): after copying the files,
1. rename dbgcore.dll to dinput8.dll (Wine never loads the name dbgcore.dll), and
2. in Steam, right-click Enshrouded > Properties > Launch Options and enter
       WINEDLLOVERRIDES="dinput8=n,b" %command%
greeneye\linux\LINUX.txt has the full guide: Lutris, plain Wine, dedicated servers, and what
to do when another mod already uses dinput8.dll.


USE
---
- Shift + hold left mouse on the world map for one second. A ring around the cursor fills
  up while you hold.
- Let go early, press Esc or right-click to cancel. Moving the mouse while holding keeps
  the spot you first clicked.
- With a controller: pan the map so the spot is in the middle (left stick), then hold LT + RT
  together for one second. The ring fills in the middle of the map; let go early to cancel.
  Travel under [Keys] in the ini picks another.
- If the land at the destination isn't loaded yet, the mod waits for it, so you never
  land inside a hill or in the air.
- Short notices ("Teleporting in 3...") tell you what is happening, in the game's language:
  English, French, Italian, German, Spanish, Japanese, Korean, Polish,
  Portuguese (Brazil), Russian, Simplified and Traditional Chinese, Turkish, Ukrainian
  and Thai. Change the game's language and the notices follow.


SETTINGS
--------
greeneye\map-teleport\map-teleport.ini, made on the first start. Every setting is explained in the file itself.
Restart the game (or the server) after changing it. For example:
    [Teleport] DeluxeTeleports = false   true: arrive high above the spot and glide down
    [Messages] ShowBanners = True        False: hide the mod's notices
    [Messages] Language = auto           or en, de, fr, ja, zh-hans...: the notices' language


UNINSTALL
---------
Delete greeneye\map-teleport. If no other mod is left in the greeneye folder, delete
dbgcore.dll and the greeneye folder too.


GOOD TO KNOW
------------
- Single player, hosting your own game, and dedicated servers (install it on the server
  too). Players without the mod can play on the same server and notice nothing.
- On a server without the mod, map teleport is simply unavailable: Shift + hold tells you
  so, and nothing shows up in chat.
- dbgcore.dll is the Greeneye Loader: it loads the mods in the greeneye folder (Find,
  Quick Deposit, Continue and others share it) and forwards everything else to Windows'
  own dbgcore.dll.
- Works next to other mods. Where another mod (for example Creative Mode) hooks the same
  game function, Embervale Teleport chains onto its hook instead of replacing it.
- Works in the shroud, while falling and under water, where the game's own fast travel
  is blocked.
- Made for the current game version. Each time it starts, the mod looks up what it needs
  in the game. If a game update changes something, only the parts that need it switch off
  (loader.log says which) instead of risking a crash; the rest keeps working.
- greeneye\map-teleport\map-teleport-history.txt is the mod's own small record. Leave it.
- If something goes wrong, greeneye\loader.log says what the mod did (its lines start with
  "Map Teleport:"). Please post it with a bug report, from the server folder too if you
  play on a dedicated server.


CHANGES
-------
1.1.18
- Kiln no longer warns about a clash when this mod and another Greeneye mod change the same game function: the Greeneye loader runs both. Needs Kiln 0.2.0-dev.33.15 or newer.

1.1.17
- Map pins that float a little above their ground, such as some Hollow Halls entrances, are now valid landing spots: the check for the floor under a pin now reaches 7.5 m down instead of 2 m (still under the height where fall damage starts).
- Optional Kiln settings: pictures for Enabled and Show banners.

1.1.16
- Sturdier against game updates. The mod, in the game and on a dedicated server, now looks up
  what it needs in the game each time it starts. If a game update changes something, only the
  parts that need it switch off and the rest keeps working: for example, you still teleport,
  just without the notices. Before, one change switched off the whole mod.
  greeneye\loader.log says what was switched off (the lines start with "Map Teleport:").
  On a dedicated server, update the server's copy too.
- With The Worst Map Mod, a hold on a chest lands you about 2 m from it instead of 3 m or more.
  On a dedicated server the server needs 1.1.16 too; an older server keeps the old distance.

1.1.14
- Works with the Enshrouded update of December 1, 2026.
- On The Worst Map Mod's dungeon maps (vaults, spires, caves, Hollow Halls), a hold lands you
  on the floor the map shows under that spot, not on the ground above the dungeon. When the
  map shows every floor at once and there is no floor under the spot, no teleport starts.
  Needs The Worst Map Mod 1.3.59 or newer; on a dedicated server the server needs Embervale
  Teleport 1.1.14 too (an older server shows a notice instead of teleporting).
- A hold on a teleport pad or a Return Beacon on a dungeon map lands you beside it, not on it.
- The notices name the pin you hold on, and the dungeon when you aim into one from outside
  ("Wooden Chest in Hydrodame").
- Your grave counts as a pin on the dungeon maps too.
- In The Worst Map Mod's 3D dungeon view, a hold that points at nothing starts no teleport.
- map-teleport.ini is no longer in the zip: the mod writes it with the defaults on its first
  start, so an update keeps your settings.
- Canceling a Shift-hold (Esc, the right button, or the pointer leaving the window) no longer
  lets the left click through to the map while you still hold it.
- A Travel or Cancel key set to modifiers alone (like Shift) never worked; it is now refused
  with a line in loader.log, and the default keys are used.
- An old [Controller] Button= line with one button now moves to LT+RT, with a line in
  loader.log (one button is also a game control). Button=Off still turns the controller off.
- Comes with Greeneye Loader 1.2.5: installs with Vortex (Enshrouded extension 0.4.1 or newer)
  and runs on Linux (Steam Deck, Proton) as dinput8.dll: see greeneye\linux\LINUX.txt. Nothing
  changes on Windows.

1.1.13
- Hold on a map pin (a vault, a cave, a chest, a collectible) and you land at the pin itself,
  on the floor at its height, instead of on the ground above it. A pin inside rock, like a
  fossil in a cave wall, lands you on the floor beside it. On a dedicated server the server
  needs 1.1.13 too; with The Worst Map Mod, it needs 1.3.53 or newer.
- Keyboard hotkeys stay off while you type in The Worst Map Mod's Settings search.

1.1.12
- Polished the wording and timing of some teleport notices.

1.1.11
- The controller hold on the map is now LT + RT together for one second, instead of Y: Y is
  also the game's Fast Travel to last visited Altar. An ini still on Button=Y moves over by
  itself. Tested with an emulated controller, not yet on a real pad.
- Keys and buttons are now rebound under [Keys] in the ini: Travel and Cancel, for example
  Shift+Mouse1, Pad:RS+X.

1.1.10
- Greeneye Loader 1.2.2: logs are written in the background, so a slow drive can't stall the
  game through them. This may help the freezes HadToRegister reported.

1.1.9
- Confirmed on the 4 November 2026 game patch (game build 1287369). 1.1.8 should keep
  working too.
- Language: Russian and Ukrainian can no longer be mistaken for each other.

1.1.8
- Controller support: pan the map with the left stick so the spot is in the middle,
  then hold Y for one second. [Controller] Button in the ini picks another button,
  or Off.

1.1.7
- Updated for the 2 November 2026 game patch (game build 1283531). After the
  patch 1.1.6 switched itself off ("host bindings unavailable; disabled" in
  greeneye\loader.log), so map teleport did nothing. On a dedicated server,
  update the server's copy too.
- Fixed: with the game in Russian, notices could come out in Ukrainian,
  depending on the form of the game's word for "Legendary". Russian and
  Ukrainian are now told apart reliably.

1.1.6
- Fixed: jumping or dodging out of the teleport cast left map teleport stuck on
  "A teleport is already in progress." The teleport is now released after a few
  seconds with a "Teleport cancelled." notice, in every language.

1.1.5
- Fixed: on a dedicated server with text chat turned off, map teleport didn't work
  ("host did not answer" in the log). The mod's hidden messages now get through
  either way; player chat stays off. Thanks to Slayheim for the logs.

1.1.4
- Fixed: a teleport onto a narrow, deep pit (such as a shaft in a ruin) landed you
  at its bottom. It now lands you on the ground around the pit, where the map
  shows it.

1.1.3
- Map teleport now works in the shroud, while falling and under water, where the
  game's own fast travel is blocked. It plays the usual teleport animation.
- Fixed: a teleport could land you above the world's height limit, and the game
  then sent you back to your respawn altar. The ground height is now read twice
  before use, and a reading above the limit is checked again from just below it.

1.1.2
- Runs on other builds of the game too (after a game patch, or copies whose exe
  differs from Steam's) when it recognises the game code; before, it switched
  itself off on any build but the current Steam one.

1.1.1
- Fixed: after leaving a server or world and joining another, map teleport could
  wrongly say the new server does not run Embervale Teleport.

1.1.0
- Notices in all 15 languages Enshrouded supports, following the game's language.
- [Messages] Language in the ini picks one language instead.

1.0.0
- First release.
