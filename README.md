# FakeRanks - Reveal All (Linux)

Linux x86_64 fork of [Cruze03/FakeRanks-RevealAll](https://github.com/Cruze03/FakeRanks-RevealAll), for Metamod:Source **2.0 prereleases**.

This plugin sends `CCSUsrMsg_ServerRankRevealAll` to the player opening the scoreboard. It displays ranks assigned by another plugin; it does not fetch real matchmaking ranks or assign ranks itself.

## Change in 1.1.8-14201

Targets CS2 1.42.0.1. The engine added a virtual method
before `ISource2Server::GameFrame`. The current KHook registration uses the
updated header, and the Linux test checks hook and network interface indices.
The SDK pin preserves the working network ABI. The build applies only the
[upstream ISource2Server update](https://github.com/alliedmodders/s2sdk/commit/64de8f6101e0697d935ff607b2da4e7dd3bc94c7).

TAB polling keeps its 12-tick interval. Each poll resolves a player's pawn
once, accumulates recipients in a single pass, and reuses the cached network
descriptor. A held press stays pending if message registration or allocation
fails. A new controller in the same slot starts with fresh TAB state. The
automatic path requires the relevant schema fields to be available.

In addition to the existing counters, `fakeranks_status` shows schema
readiness, polls, message posts and allocation failures. Counters describe
server-side activity.

## Change in 1.1.7-14197

Ports the native module to CS2 1.41.9.7's network-message ABI using the pinned
`s2sdk` revision in `engine-build.json`. Message handles are plain 40-byte records;
old virtual calls can hang or crash the engine. A compile-time ABI guard rejects
old SDK headers. Server interfaces, schema field names and tier0 source paths
are updated, and the SDK now supplies the entity-system accessor. Existing TAB
polling, deferred lookup, recipient filtering and hook teardown are preserved.

Linux engine checks cover clean startup, late load, map transition, unload/reload
and posting ID 350 to connected bots. Posting a message does not prove that a
human client rendered its ranks; use the validation steps below for that check.

## Change in 1.1.6

Restores upstream's TAB polling cadence (`tickcount % 12 == 0`). Messages are still sent only on an observed press, not repeatedly while TAB is held. Hook lifecycle fixes and deferred message lookup from 1.1.5 are retained. Brief presses or releases between polls can be missed, as in upstream.

## Fix in 1.1.5

Version 1.1.4 incorrectly treated a missing user-message descriptor during `Load()` as proof that the message was unavailable. The engine's registry may not be populated at this stage. Version 1.1.5 loads normally and resolves the message on a running map, retries once per second, and clears the cached descriptor on map changes. Lookup uses ID `350` first and `ServerRankRevealAll` by name as a fallback, validating the returned name before sending.

Server-console diagnostics:

- `fakeranks_status`: reports whether the engine context/message is ready, lookup attempts, frame callbacks, observed TAB edges and posted recipient count.
- `fakeranks_reveal <slot>`: manually posts the reveal message to one connected player (zero-based slot), bypassing TAB detection. This does not assign ranks or prove the client rendered them.

If the message remains `waiting` after a map is running, collect `fakeranks_status`, `version` and `meta version`. If manual reveal works but TAB does not, investigate button/pawn state rather than replacing the rank-setting plugin. These commands are restricted to the server console/RCON.

## Fix in 1.1.4

Upstream commit `ab9cda8` switched to KHook but only constructed the virtual hooks. Neither `KHook::Virtual::Add()` nor an equivalent registration was called. Consequently `GameFrame` and `StartupServer` never reached the plugin.

- Attach hooks after the engine interfaces are acquired; detach them on unload.
- Read scoreboard state every frame instead of every twelfth tick, so short observed presses are not discarded by polling.
- Reset button history on map shutdown/start, unavailable players, and pause/resume.
- Guard against a missing message descriptor (the premature load-time check was corrected in 1.1.5).
- Count all recipient slots rather than only the first 64 bits; mark the message as having no predicted player.

The scoreboard mask remains `1ULL << 33`. Entity fields are resolved by name through the game's schema system, rather than fixed pawn/button offsets. The Linux `GameEntitySystem` service offset remains **80**, matching [CounterStrikeSharp gamedata](https://github.com/roflmuffin/CounterStrikeSharp/blob/751eb0c8c0f83b566fb4de869c1a6fffdb7a008c/configs/addons/counterstrikesharp/gamedata/gamedata.json#L229). No new byte signatures were needed for this fix. The [signature tracker](https://github.com/ianlucas/cs2-signatures) was checked; the current [CS2 SDK site](https://www.cs2-sdk.com/) dump is Windows (build 14183), so its addresses are not used as Linux offsets.

## Install

Download a `FakeRanks-RevealAll-<version>-linux.tar.gz` from [Releases](https://github.com/koiie111/FakeRanks-RevealAll/releases) and extract it into `game/csgo/`. The package layout matches upstream:

```text
addons/metamod/fakeranks.vdf
addons/fakeranks/bin/linuxsteamrt64/fakeranks.so
```

Use Metamod 2.0 matching the release notes or newer, and a separate plugin that assigns scoreboard ranks. Restart the server and check `meta list` / `meta info fakeranks`.

## Automatic builds

[GitHub Actions](https://github.com/koiie111/FakeRanks-RevealAll/actions) builds on pushes to `main`, `v*` tags, pull requests, and manual dispatch. Only Linux x86_64 is built, using Steam Runtime Sniper and Clang 16.

Every six hours, the workflow checks the newest published Metamod **2.0 prerelease**. It checks out that exact release tag, builds against the pinned `s2sdk` revision and current manifests, and publishes a prerelease archive. The automatic tag includes the plugin commit and Metamod version. A scheduled run skips a combination with an existing archive; a failed build is retried on the next run. Pull requests produce artifacts without publishing releases. `build-info.txt` records all dependency commits separately from the installation archive.

External repository releases cannot directly trigger this repository's workflow, so detection uses polling and may be delayed by GitHub's scheduler. On a new fork, enable Actions. GitHub may disable scheduled workflows in public repositories after 60 days without repository activity; re-enable the workflow if that occurs.

## Build locally

Clone the plugin and these sibling directories: `mmsource-2.0` (the desired 2.0 release tag, recursive submodules), `hl2sdk-cs2` (`alliedmodders/s2sdk` at `81020d1a26b9d4321b9f030c96929ec18e8c0cff`), `hl2sdk-manifests`, and `ambuild`. Install AMBuild with `python3 setup.py install`. In a Steam Runtime Sniper SDK container with Clang 16:

```sh
git -C ../hl2sdk-cs2 apply --unidiff-zero "$(pwd)/sdk/cs2-14201-gameframe.patch"
export CC=clang-16 CXX=clang++-16
mkdir build && cd build
python3 ../configure.py --enable-optimize --symbol-files --targets x86_64 --sdks cs2 --hl2sdk-manifests /absolute/path/to/hl2sdk-manifests
ambuild
```

The installation files are in `build/package/`.

## Validation

The Linux workflow checks the hook indices with the pinned SDK. It also runs tests for deferred lookup, scoreboard state and the real KHook header using a mock host dispatcher. A successful build is not an in-game test. Validate on a CS2 server with a connected client and a rank-setting plugin:

1. Open/close TAB repeatedly, including brief presses. Only the requesting client should receive the reveal message.
2. Check living players, dead players and spectators with a valid controlled pawn.
3. Change map, reconnect, pause/unpause, and unload/reload the plugin; TAB should still work, with no stale callbacks or crashes.
4. Check logs for schema lookup failures after future CS2 updates. The fixed service offset and SDK interfaces can still require updates even when automatic compilation succeeds.

Original code credits: Cruze and Pisex (LR-FakeRanks / ServerPlayersListFix); included SDK helpers are derived from CS2Fixes. GPL-3.0.
