# Frozen Lakes 1.1.0

Frozen Lakes adds seasonal, walkable ice to 20 lakes and ponds across Skyrim, Dayspring Canyon and Solstheim. Ice forms along the banks first. You can break it with a heavy strike, melt a hole with fire or weaken it with shock magic.

[Download Frozen Lakes on Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/202714) · [Installation](distribution/Installation.txt) · [Supported runtimes](Compatibility.txt) · [Lake coverage](Coverage.txt)

## What's new

NPCs on desktop can find walking routes across solid ice and around openings. NPCs and creatures can also break the ice under their weight. Adjust `DangerPercent` in `FrozenLakes.ini` to change that risk for everyone, including the player.

With vanilla lighting or ENB, clear ice can reveal the lake bed. Snow blends into the bank, and a refrozen hole leaves a darker patch for up to 48 game hours. If Community Shaders or Open Shaders is loaded, that framework handles the lighting.

For [Skyrim VR](VR%20installation.txt), install the **1.1.0 main file** and let the **1.1.0 VR patch** overwrite its DLL. The experimental VR build uses the shared lake data and weight rules. The new NPC routes and the bundled desktop ice shader are desktop features.

## Build from source

1. [Generate the lake data](Assets-Build.txt) from your own Skyrim installation.
2. [Compile the SKSE plugin](runtime/README.txt) on Windows. The build script runs the native tests with CTest.
3. [Package the release](Read%20Me.txt) outside the checkout.

To change a shoreline or add a lake, start with the [map tools](maps/README.txt). The [dependency list](licenses/Native%20dependency%20sources.txt) gives the SDK versions for each build.

Earlier source tags cover [desktop 1.0.5 and VR 1.0.6](https://github.com/Darkwolf-Studio/Frozen-Lakes/tree/source-1.0.6), [desktop 1.0.4 and VR 1.0.5](https://github.com/Darkwolf-Studio/Frozen-Lakes/tree/source-1.0.5) and [desktop 1.0.3 and VR 1.0.4](https://github.com/Darkwolf-Studio/Frozen-Lakes/tree/source-1.0.4).

## Contributing

Fork the repository, branch from `main` and open a pull request for each change you want to test independently. Include the Skyrim version, the test location and what you observed. For changes to ice or pathfinding, mention what happens at open water and after a reload.

## Credits and licenses

Frozen Lakes by Ckw25 and [Izzydoingit](https://www.nexusmods.com/profile/Izzydoingit).

The native code is licensed under [GPL v3](LICENSE.txt). The [original Ice NG mesh](Ice%20NG%20mesh%20notice.txt) has separate terms. The [ambientCG and Poly Haven source materials](assets/materials/Credits.txt) are CC0. See [third-party notices](Third-party%20notices.txt) for the Frozen Water credits and dependency licenses.
