# Republic Search

[Читать по-русски](README.ru.md)

Press **Ctrl+F** in a republic to search its buildings and vehicles. Type any part of a name, stock model, or building type. Searching for `const` finds a construction office called **Party's best builders**. Use **Buildings** or **Vehicles** to narrow the results.

Click a result or press **Enter** to center the camera on it. Use **Up** and **Down** to select a row, **Page Up** and **Page Down** for more results, and **Esc** to close.

The index copies names from the live map when the search opens. It refreshes when the object lists change and periodically while open to pick up renames. Typing searches the cached, case-folded names, with exact names and name prefixes ahead of type matches. The game owns camera movement and supplies the canvas, parchment and fonts.

## Build and install

Requires the 64-bit Steam game **1.2.0.9**, TesmioLoader **0.4.6**, and Panel Foundry **0.4.4**. Build with Python 3, pefile, Capstone, Clang, and LLVM.

Subscribe to the mod and its dependencies, then enable them in TesmioLauncher. When [Republic UI](https://steamcommunity.com/sharedfiles/filedetails/?id=3851990205) is active, Republic Search draws as a native Republic UI overlay window. [Republic Search](https://steamcommunity.com/sharedfiles/filedetails/?id=3848820609) · [Republic UI](https://steamcommunity.com/sharedfiles/filedetails/?id=3851990205) · [Panel Foundry](https://steamcommunity.com/sharedfiles/filedetails/?id=3848398706) · [TesmioLoader](https://steamcommunity.com/sharedfiles/filedetails/?id=3773169177)

Put a Panel Foundry checkout containing `engine/c3d_abi.h` next to Republic Search or set `PANEL_FOUNDRY_DIR` to that checkout.

```sh
./build.sh /path/to/SovietRepublic
```

Copy `build/republic_search.dll` and Panel Foundry's `build/wrsr_gui.dll` into the game's `tesmioloader/plugins/` directory. Enable Republic Search in TesmioLauncher, then launch the game.

Licensed under [GPL-3.0](LICENSE).
