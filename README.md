# KH2 Gore

A standalone OpenKH / Panacea mod for the Steam version of **Kingdom Hearts II Final Mix**. Enemy HP loss triggers blood spray and textured splatter on nearby floors and walls. A finishing blow on a supported regular enemy can detach a piece and leave a jointed ragdoll. The mod observes the local game and works in single-player.

The current asset catalog covers 105 enemy models and world variants. Bosses can produce blood. Bodies persist for up to ten seconds, and up to 36 surface marks can persist for one minute. A room change clears them. KH2 handles damage, rewards, progression and saves.

## Prepare the OpenKH mod

1. Download **KH2-Gore-Builder.zip** from [Releases](https://github.com/MonkeyStud-lab/KH2-Gore/releases) and extract it. It contains the compiled x64 DLL, the asset builder, and the corresponding source.
2. On a Windows PC with the Steam game installed, use PowerShell 7, Python 3.10 or newer, and the Windows OpenKH tools distribution. The OpenKH Apps directory should contain `OpenKh.Egs.dll` and `resources/kh2idx.txt`.
3. From the extracted folder, install the Python dependencies and run the builder. Replace the two example paths with your own.

```powershell
python -m pip install -r requirements.txt
./Prepare-Mod.ps1 -GameRoot 'D:/SteamLibrary/steamapps/common/KINGDOM HEARTS -HD 1.5+2.5 ReMIX-' -OpenKhApps 'D:/OpenKH/Apps'
```

The builder creates **KH2-Gore-OpenKH.zip** in the current directory. It reads the original KH2 assets from your installation and generates textures, body pieces, and rig data locally. The default blood masks are generated specifically for this mod. For the original Palworld BloodFX look, add `-BloodFXPak 'D:/path/to/BloodFX.pak'` to the same command. This option expects the Hivemind BloodFX asset revision used by the Palworld mod.

4. Import the **generated OpenKH ZIP** in OpenKH Mods Manager for KH2, enable it, build for the PC edition, and launch through your usual Panacea setup. For Steam Deck, transfer that same generated ZIP to your existing OpenKH/Panacea setup under Proton. If you already use a KH2 co-op build with integrated gore, use a separate OpenKH mod profile for this standalone edition. Both replace the global effect pack and use some of the same hooks.

## Settings

The generated mod includes `kh2gore.ini`. Edit its source copy before rebuilding the OpenKH mod, or the copy beside the loaded DLL for the next launch. Under `[gore]`, `1` enables a setting and `0` disables it.

- `GORE` controls all effects.
- `GORE_GROUND` controls floor splashes and defeat pools.
- `GORE_WALL` controls wall splatter.
- `GORE_RAGDOLL` controls defeated-enemy bodies.
- `GORE_DISMEMBER` controls whether a piece can separate from a ragdoll.

## Development and testing

Use an x64 Visual Studio 2022 developer shell with CMake and Ninja:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

When building from source, pass `-Dll ./build/kh2gore.dll` to `Prepare-Mod.ps1`. The native integration checks Steam executable signatures before enabling its hooks. Live appearance and frame pacing on both Windows and Deck are still awaiting gameplay verification.

## Credits and license

The effects and native integration were adapted from the custom gore branch of [TCM-Murray's KH2 co-op project](https://github.com/TCM-Murray/Kingdom-Hearts-II-Coop-Multiplayer). Mod code is licensed under GPL-3.0-or-later. MinHook is included under its [BSD license](vendor/minhook/LICENSE.txt). The optional original BloodFX textures are by Hivemind. OpenKH provides the readers for the locally installed game data. The public builder distributes source and tooling. KH2 models and textures, and the optional BloodFX artwork, are supplied locally by the player.
