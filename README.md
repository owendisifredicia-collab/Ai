# SA Living World

Native AML plugin for GTA San Andreas Android v2.10 (ARM64).

The initial implementation focuses on safe, local ambient behaviour:
- native pedestrian wandering with periodic activity rotation;
- paired pedestrian conversations using GTA's native chat task;
- sitting only when a real map seat/step/park attractor is found;
- time-of-day activity weighting;
- bounded scans and managed-ped counts;
- no teleportation, forced animation dictionaries, or NPC spawning;
- peds outside the nearby simulation radius are never modified.

## Build

GitHub Actions builds `libSALivingWorld.so` for `arm64-v8a` and packages the plugin with its default INI.

## Install

1. Put `libSALivingWorld.so` in the AML `mods` directory.
2. Put `SA_Living_World.ini` in `<AndroidDataPath>/ModConfigs/`.
3. Start the game. A runtime log is written beside the INI.

## Important scope note

The design intentionally leaves combat, mission-controlled peds, vehicle drivers, and peds already executing non-interruptible tasks to the vanilla game. This project does not use an external LLM to control pedestrians.