# Frozen Lakes

Frozen Lakes adds seasonal, walkable ice to 20 lakes and ponds across Skyrim, Dayspring Canyon and Solstheim. Ice forms along the banks first. You can break it with a heavy strike, melt a hole with fire or weaken it with shock magic.

[Download Frozen Lakes on Nexus Mods](https://www.nexusmods.com/skyrimspecialedition/mods/202714) · [Installation](distribution/Installation.txt) · [Supported runtimes](Compatibility.txt) · [Lake coverage](Coverage.txt)

## Build from source

The [source-1.0.6](https://github.com/Darkwolf-Studio/Frozen-Lakes/tree/source-1.0.6) tag matches the Nexus source download for **desktop 1.0.5** and **VR patch 1.0.6**. Skyrim VR uses the main file's data with the VR DLL.

For desktop 1.0.4 and VR patch 1.0.5, use [source-1.0.5](https://github.com/Darkwolf-Studio/Frozen-Lakes/tree/source-1.0.5).

For desktop 1.0.3 and VR patch 1.0.4, use [source-1.0.4](https://github.com/Darkwolf-Studio/Frozen-Lakes/tree/source-1.0.4).

1. [Generate the lake data](Assets-Build.txt) from your own Skyrim installation.
2. [Compile the SKSE plugin](runtime/README.txt) on Windows. The build script runs the native tests with CTest.
3. [Package the release](Read%20Me.txt) outside the checkout.

To change a shoreline or add a lake, start with the [map tools](maps/README.txt). The [dependency list](licenses/Native%20dependency%20sources.txt) gives the SDK versions for each build.

## Contributing

Fork the repository, branch from `main` and open a pull request for each change you want to test independently. Include the Skyrim version, the test location and what you observed. For changes to ice or pathfinding, mention what happens at open water and after a reload.

## Credits and licenses

Frozen Lakes by Ckw25 and [Izzydoingit](https://www.nexusmods.com/profile/Izzydoingit).

The native code is licensed under [GPL v3](LICENSE.txt). The [original Ice NG mesh](Ice%20NG%20mesh%20notice.txt) has separate terms. The [ice and snow textures](assets/materials/Credits.txt) are CC0. See [third-party notices](Third-party%20notices.txt) for additional credits and licenses.
