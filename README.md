# Embervale Teleport — map based teleport for Enshrouded

Choose a point on the world map to teleport there.

## One ZIP for standalone and Kiln

Download **Embervale-Teleport-1.1.16.zip** from [Releases](https://github.com/Greeneye0/embervale-teleport-enshrouded/releases/latest). Kiln is optional. Choose one method.

**Standalone** — Close the game and copy `dbgcore.dll` and the `greeneye` folder beside `enshrouded.exe`. On Linux or Steam Deck, follow `LINUX.txt`.

**Kiln** — Close the game. In your Kiln profile, choose **Add Mod** and select the unopened ZIP. Keep the Greeneye entry enabled to run the mod. Enable **Embervale Teleport - Optional Kiln Settings** to use Kiln’s controls, or turn off just that entry for the original controls. Kiln includes the Greeneye runtime by default. If you disabled it, include it again in the runtime installer. Launch through Kiln and enter a world before checking or changing settings. The main menu may show defaults until the first sync.

### Switching from standalone to Kiln

1. Close Enshrouded. Leave the `greeneye` folder in place so the mod can keep using your settings and player data.
2. On Windows, if you're moving all your Greeneye mods to Kiln, move the standalone Greeneye loader (`dbgcore.dll`) out of the game folder. If another mod still needs it, leave it in place and check that mod's instructions before switching.
3. Follow the Kiln steps above.

**Already using Kiln?** Import the updated ZIP into the same profile with **Add Mod**. Keep Greeneye enabled. Your Kiln settings entry can stay off if you prefer the original controls.

Open the world map, hold **Shift** and hold the **left mouse button** on a spot for one second. The map closes and you travel there with the game's own teleport animation, landing on the ground at that spot.

- Uses the game's native travel action, not a position hack.
- Lands on the terrain surface, and waits for unloaded terrain instead of guessing the height.
- On a map pin (a vault, a cave, a chest, a collectible), lands at the pin itself, on the floor at its height.
- A ring around the cursor fills while you hold. Let go early, press Esc or right-click to cancel.
- Controller: pan the map with the left stick so the spot is in the middle, then hold **LT + RT** together for one second (`Travel` under `[Keys]` in the ini picks another, for example `Shift+Mouse1, Pad:RS+X`).
- Single player, self-hosted and dedicated servers (the server needs the mod too).
- Notices in all 15 languages the game supports, following the game's language setting (English, French, Italian, German, Spanish, Japanese, Korean, Polish, Portuguese (Brazil), Russian, Simplified Chinese, Traditional Chinese, Turkish, Ukrainian and Thai). The texts are in `src/strings.h`.

Download and install instructions: see the Nexus Mods page. The player-facing readme is [dist/README.txt](dist/README.txt).

## Settings

`greeneye\map-teleport\map-teleport.ini`. Each setting is documented in the file. Restart the game or server after changing it.

## Building

Needs Visual Studio 2022 Build Tools (x64).

```
build.bat          -> bin\loader\map-teleport.dll (map-teleport.ini built in, written on first start), mod.json
tools\tests.bat    -> simulations plus signature checks (needs the game and server installed, and Python with pefile)
```

The mod runs through the Greeneye Loader (API 2, `src/greeneye.h`). All hooks go through the loader, which chains onto other mods' hooks instead of overwriting them. Every detour holds a `greeneye::Lease`, so the mod can be hot reloaded while idle.

Every game function is found by byte signature (`host->find`); if any binding is missing the mod installs nothing. Builds other than the ones it was tested on (PE timestamp and image size) are logged as untested and run when the signatures match.

`docs/` has the design notes and the gameplay test plan written during development.

## License

MIT, see [LICENSE](LICENSE). Made with the help of AI (Claude by Anthropic).

## Building the optional controls

Run `kiln/build.ps1` with the .NET SDK and Kiln installed to build the optional controls. The standalone build needs neither.
