# SA Living World

A native AML plugin for GTA San Andreas Android v2.10 ARM64.

## Ambient behaviour

The plugin uses the game's own pedestrian task system and map attractors:
- **Walk / roam:** native pedestrian path-wandering task.
- **Socialize:** two nearby idle pedestrians can start a paired native conversation.
- **Shop-like stops:** valid map ATM and pizza attractors can be used where the map provides them.
- **Rest:** native seat, step and daytime park attractors.
- **Pause / shelter / browse:** native stop, shelter and look-at attractors.
- **Population density:** a mild configurable increase uses the game's own pedestrian population multiplier (default 1.10; clamped 0.70-1.20) rather than manually spawning peds.
- **Daily rhythm:** activity chances vary by in-game hour; native attractor logic also handles its own time restrictions.
- **Traffic:** existing vehicle drivers and passengers are deliberately left to vanilla AI.

## Safety and performance

- Only nearby, alive, on-foot pedestrians whose active task is an idle stand/pause task are eligible.
- Combat, fleeing, police, mission/script-controlled, active wandering and vehicle tasks are not replaced.
- No teleportation, forced animation dictionaries, or direct position writes. Population density is delegated to the native game population manager; no custom ped spawner is used.
- Scans are bounded by radius, entity capacity, scan interval, and maximum new actions per scan.
- Ambient peds outside the active radius are not modified.
- Activities use native GTA tasks; unavailable map attractors simply fail the attempt and fall back to native wandering.

## Build

GitHub Actions builds `libSALivingWorld.so` for `arm64-v8a` and packages it with the INI.

## Install

1. Copy `libSALivingWorld.so` into AML's `mods` directory.
2. Copy `SA_Living_World.ini` into `<AndroidDataPath>/ModConfigs/`.
3. Launch the game. Runtime diagnostics are written to `SA_Living_World.log` beside the INI.

## Configuration

See [configs/SA_Living_World.ini](configs/SA_Living_World.ini). Changes are reloaded while playing.

## Credits

Uses Android Mod Loader's public AML PSDK and the public AML interface definitions from DimNih's PACK-Realism-GTASA-AML repository. Their respective licenses are included during the build.