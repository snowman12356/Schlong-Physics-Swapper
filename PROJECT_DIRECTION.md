# Schlong Physics Swapper - project direction

This file is the permanent high-level direction for SPS. Read it before planning
or implementing project changes. Detailed implementation plans belong in the
`docs` directory and must remain consistent with this direction.

## Permanent update rule

Update this file after every change to the mod. Changes to native or Papyrus
code, configuration, compatibility components, tests, build/package tooling or
user-visible behaviour must update the status and open items below in the same
working change whenever practical. Git history, `docs/` and the Obsidian vault
(`D:\SecondBrain`, project note `Projects/Schlong Physics Swapper`) are the
implementation record; this file is the accurate high-level view of where SPS
stands and what comes next. Keep it compact: record the current state and the
reasons behind decisions, not build hashes of superseded builds. The full
pre-compaction history is `out/backups/PROJECT_DIRECTION-before-compact-20261116.md`.

## Purpose

SPS is a dependable physics-management system for the player and selected NPCs.
It coordinates SMP (flaccid) and CBPC (erect) for the six shaft bones without
requiring users to repair the state manually.

## Priorities

1. **Player reliability first.** Loading a game, changing arousal, equipping or
   removing armour, entering or leaving scenes, and external physics resets must
   leave the player in the correct state.
2. **Maintainable architecture.** Keep settings, decisions, runtime adapters,
   arousal, scenes, position, recovery, diagnostics and MCM presentation
   separated. New fixes should not destabilise unrelated systems.
3. **Runtime compatibility.** Preserve Skyrim SE, AE and VR support through
   CommonLibSSE-NG (pinned `alandtse/CommonLibSSE-NG` v15.4.0 or newer; see
   `docs/DEVELOPMENT.md`).
4. **Managed NPC support after the player is stable.** Users select NPCs and add
   or remove them from SPS management (capacity 1; 8 with the "Allow up to 8" toggle). Managed NPCs get SPS
   switching, transitions, scene handling, positioning and bounded recovery.
   Unmanaged NPCs keep standard SOS/arousal-mod behaviour.
5. **Low overhead.** Prefer events, bounded queues and strict managed-actor
   limits over world scanning or heavy polling.
6. **Cooperative compatibility.** Take ownership only when needed; coexist with
   supported arousal, scene and physics mods. HDT-SMP Flex is not planned.

## Non-negotiable compatibility rules

- Preserve existing settings, INI keys, defaults and saved values.
- Preserve save compatibility and existing working player behaviour.
- Do not reintroduce the abandoned experimental semi-state.
- Keep DLL and Papyrus bridge files version-matched in every test package.
- Do not modify an installed Skyrim mod, publish a release, or push public
  changes unless the user explicitly requests it. The user rejected changes to
  other mods (including an FSMP patch); all work is SPS and its test mod only.
- The user's private `D:\Modding\mods\SOFTBODY True Soft Shaft - SPS` XMLs are
  theirs; edit only when asked, always with a backup under `out/backups`.

## Current status (2026-12-22)

Build hashes, install records and older status are in git history, the vault dev logs and
`out/backups/worktree-before-audit-cleanup-*/`.

- **Branch:** `codex/codebase-rework`. 2.3.0.9 (2026-12-22) is released on GitHub and `main`; the owner uploads Nexus.
  It carries the basic NPC limit 16, handoff and recovery fixes, the after-load CBPC release (bridge v13), realistic
  timing and the audit cleanup below. The owner reported having tested most of it (cases not recorded). The later
  notes in this section that say "not checked in game" date from before that report. Seen once on 2026-12-22 and not
  explained: `SMP resumed ownership of 6/6 managed bones while CBPC was selected` (SPS reasserted it).
- **Audit cleanup (2026-12-21, owner approved):** dead bridge paths removed (player preparations 2 and 7, NPC
  preparation 1, four unused pose-angle natives, the unused position argument, the second identity resolver).
  Bridges: FSMP v13, SexLab v10, position v8, pose v2; DLL and PEX must be installed together. No co-save or INI
  key change. "Restore recommended" and missing INI keys now give 8 s rise and fall, like the packaged INI; a
  test keeps the two equal. The two unshipped SOFTBODY presets and five finished docs were deleted.
  Installed in the test mod 23:17 (17 files hash-verified, DLL `D278C9AB...B7C3`, backup
  `out/backups/testmod-before-audit-cleanup-20261221-231705`); tests and package guards pass; not checked in game.
- **Legacy OSL option is 2.9.0 only.** OSL's source shows SOS control moved into its DLL in 2.9.2 (commit
  `6e46ca3`), not 2.9.3 as earlier SPS releases said; 2.9.2's MCM also calls a function the override lacks.
- **Shaft log caveat:** `Shaft sample` lines written before 2026-12-21 read `node->local`, which FSMP 4.1.1 never
  writes for a shaft bone, so they show the animation clip, not SMP. Angles quoted from them (open item 1) need
  re-checking with new samples, which log the visible rotation plus `clip=`.
- **Soft Body Physics (SBP, Nexus 200564) and "floppy while hard"** (2026-12-16, unresolved):
  owner report: with SBP 0.89.18 the shaft stayed floppy while hard. Session 2026-12-15 22:22 (SPS
  2.3.0.5): all 17 SMP proofs 0/6 and every SMP-off step found 0 dynamic bones; the capture of
  2026-11-26 on the same setup read 6/6. Best explanation, not proven: FSMP's actor calls (first
  matching skeleton, then `break`) land on another player skeleton, so SMP never lets go. SBP
  backs off while anything else moves the shaft and returns after 10 s of stillness; while backed off
  it writes nothing. Its part in the lost proof is unknown. Built: SBP detection (Help, support
  report), `SmpSilent` after three empty read-backs in a row, then (only with SBP) no more futile SMP
  resets and no SOSFlaccid; new SPS-024 warning when FSMP ignores the shaft. This does NOT fix the
  floppy erect state. Deciding test: `smp off` in the console while hard (stiff = SMP is the cause;
  `smp on` restores it). If SMP: `DynamicHDT.SwapPhysicsFile` searches every player skeleton
  and is the candidate fix. Vault: `Debugging/SPS Floppy While Hard With Soft Body Physics`.
- **Classic SexLab minimal path** (not tested with a real install): SPS targets
  SexLab P+. The original SexLab Framework 1.6x (eeveelo/SexLab) lacks `GetThreadID`,
  `IsInteractionRegistered`, `HasActiveInteractionAny`, `TreatAsFuta`, `ClearForcedSex` and
  `SexLabRegistry` (checked in its sources). `SexLabClassicLoaded()` (SexLab.esm without
  `SexlabRegistry.pex`) now makes SPS follow scene start/end through the existing
  `ReadActorSceneState`, skip role queries (PPA role if installed, then the unknown-role setting), skip SexLab sex reads and
  refuse futa writes. `SexLabUnknownRole=3` (default) keeps the current engine, or CBPC on classic SexLab.
- **Rules from recent fixes:** never declare an optional mod's script type in a bridge that is
  called without that mod (2.3.0.3 crash). The TNG and SOS angle go native first
  (`NotifyAnimationGraph`), Papyrus only as fallback (2.3.0.2).
- **Not verified in game:** managed NPC support beyond the Cicero loop report, male futa,
  API V3-V6 reads, the soft recovery coordinator and everything after 2.3.0.8.

## Open items

1. **Shaft regrowth after full flaccid (back, owner report 2026-11-25).** *2026-12-21: the bone angles below are
   the animation clip's, not SMP's (see the shaft log caveat above), so they do not show what SMP did.* In the
   2026-11-25 19:27-20:27 log every rest rebuild that started from the hanging
   pose (19:50:09, 19:58:37, 20:10:53, 20:19:50) sampled Gen01 15.2, Gen02 4.8,
   Gen06 5.1 deg at +0.8 s and settled at Gen01 20.1, Gen02 9.7, Gen06 0.2 deg by
   +9.8 s (scale 1.00); rebuilds that started already settled did not move. Shaft
   joints have zero linear limits, so the bones cannot stretch: the "longer" look
   is the shaft swinging out and straightening, a mesh morph, or both. Two
   candidates, neither proven: (a) the SOSFlaccid resting clip that SPS sends right
   after the rebuild (built from SOSBend-9) moves the kinematic GenBase the chain
   hangs from; (b) SPS Arousal Morphs started "Progressive growth (arousal 22.2,
   target 4%)" in the same second as the 19:58 fall. The override XML was changed
   again after that log (backups `trueshaft-before-ballsmp-20261125-215858`,
   `trueshaft-before-shaftgravity-20261125-220739`), so the current file is untested
   for this. The 2026-11-25 diagnostics build logs `Player resting pose sent:
   SOSFlaccid`, a `span=` (Gen01-Gen06 distance) on every shaft sample, and samples
   for 15 s after the console closes (to compare a manual `smp reset`). Next test:
   one fall with Arousal Morphs off. Earlier history (reported fixed 2026-11-22,
   cause not recorded): The shaft grows a few seconds
   after full flaccid and needs a manual FSMP reset. Ruled out: SPS code and
   Papyrus (silent after the reset), SOS Grower (uninstalled), mesh rebuild
   events. Shaft-bone logging showed Gen01 settling from the animated hanging
   pose (about -38 deg) to a fixed +20.1 deg over about 6 s after every reset;
   that is SMP settling to the XML's own rest and is **by design** (Gen01
   limits x -0.92/-0.36, equilibrium -0.68 is the anti-clip fix against the
   balls; do not change it for regrowth. An attempt on 2026-11-16 removed the
   anti-clip and was reverted; backups `out/backups/gen01-*-20261116`). Leading
   unconfirmed suspect: SPS Arousal Morphs length morph retriggering while
   arousal hovers 17-24 after a scene (`StartGrowingArousal=20` in
   `SPSArousalMorphs.ini`, source `D:\Modding\codex\SPS_RetractableAnatomy`).
   The user skipped the addon-off test and declined both fixes (raise the
   threshold, hysteresis in code). Do nothing on this unless asked. Vault note:
   `Debugging/SPS Shaft Regrowth After Reset`.
2. **Player owner handoff re-triggering.** `Player mesh changed` reconnects have two cases: (a) outside a scene,
   bursts only while SPS Arousal Morphs was on (correlation, mechanism unproven); (b) during a scene, repeated
   reconnects tied to SOFTBODY's scene reloads, addon off, not investigated. Owner decision for (a): known
   issue. FSMP builds a joint's zero from the pose at build time (`calcFrame` with `m_currentTransform`), so every
   reset re-bakes the rest frame.
3. **NPC verification.** Test one and two managed NPCs in game: handoff, ramp,
   scene angle, soft pose hold, hysteresis. The Cicero `SOSBend-9`/`SOSBend4`
   loop was reported sorted by the user on 2026-11-23 on the 2026-11-22 scene
   check build (user report; the cause was not confirmed from the log). Split
   player and NPC physics gates is deferred until the gate-waiting cause is
   known.
4. **Gate checks still unrecorded.** Fresh-load automatic six-bone detection
   without Repair, OSL query without the access violation, OSL MCM, TNG
   `Debug.SendAnimationEvent` errors, SOS AE bend crash, save/load boundaries,
   SOFTBODY scene transitions in each owner, the non-ASCII log path case, and
   other arousal providers and runtimes (SE/AE/VR).
5. **Predator SMP Head / HIMBO lip-throat report (unresolved).** Reporter's
   setup: 1.6.1170, 3BA, SOFTBODY, OStim, HIMBO, TNG. The zero shaft
   collision-margin multipliers in the SPS profiles plausibly reject some
   contacts. An XML-only margin test exists (`out/compatibility/predator-head-test-1`,
   ZIP `CA3F3CB8...`) and gave only partial improvement; the reporter's own
   working XMLs are still outstanding. The SOFTBODY PPA patch v3.0 supplies no
   dynamic shaft chain, so it must not replace SPS profiles. See
   `docs/PREDATOR_HIMBO_COMPATIBILITY_2026-09-14.md`.
6. **FOMOD SOFTBODY option.** The package ships one SOFTBODY preset, "Use my SOFTBODY physics" (owner decision
   2026-11-26), built from the owner's working override. Tuned on one large mesh: check on a normal mesh.
7. **Menu framework hygiene.** `CMakeLists.txt` fetches the menu example from a
   moving `master` (pinned locally by the `.sps-deps` override).

## Architecture and behaviour (current)

- **Ownership:** `SPS_FSMPBridge.SetPlayerOwnerV3(token, useCBPC, preparation,
  softBend)` runs one guarded transaction (reset, final ownership). Preparation: 0 ordinary, 1 full reset (`ResetPhysics(full)`
  plus barrier, then SMP on), 3 SMP-off only, 6 clean soft rest
  bake (SMP off on the six bones, resting clip, 0.9 s, `ResetPhysics` + barrier, SMP on). 2, 4, 5 and 7 are
  removed. `SetActorOwnerV3` keeps preparation 5 (reset only) for managed NPCs. Every
  reset-barrier wait is bounded (10 s). Bridge version 13. The
  DLL and PEX must stay paired (package guards pair the PEX hash).
- **Timeouts (2026-11-25):** a stack that was queued but never entered is retired after
  5 s (player; 15 s for the first work after a load) or 10 s (NPC) and cannot enter afterwards; a stack that has entered is left
  to finish up to 30 s, because a cancel between engine calls could leave the shaft half
  handed over. NPC ownership tokens stay valid for those 30 s and are revoked on expiry.
- **Proof follow-up (2026-11-25):** an SMP handoff with proof below 6/6 gets at most two
  plain re-checks through the soft coordinator (no reset), then SPS-022; a clean rest
  rebuild needs 6/6 dynamic at its SMP-off step (unless the previous bake aborted) and
  6/6 after, else at most two more rebuilds. Reason: FSMP's actor calls can land on the
  first-person skeleton (see Compatibility facts).
- **Supersession:** a new opposite-owner decision marks the in-flight
  transaction superseded, invalidates uncertain ownership and cancels its token;
  the slot and lease are kept until the stack returns (or times out). A stale
  callback cannot commit ownership or run recovery. Queued manual tests keep
  priority over arousal polling and are withdrawn by scene/API/disable control.
- **Proof:** after an SMP enable the bridge calls `TogglePhysics(..., true)` a
  second time; FSMP reports each bone's dynamic state sampled before the call and
  leaves dynamic bones unchanged, so `SMP proof: N/N` is real proof of SMP. The
  opposite direction is unprovable (CBPC `StopPhysics` returns nothing, false
  entries are ambiguous), so SPS never claims CBPC release. The SMP-off
  maintenance probe runs only while policy wants CBPC and the owner is CBPC; a
  dynamic bone there is real drift.
- **Soft recovery coordinator:**
  while the player is soft, every recovery trigger (fall to soft, scene end, soft confirmation,
  external SMP reset, mesh or outfit change, game load, post-switch check, manual repair or soft
  test) posts a request to `RunSoftRecoveryCoordinator`, which runs last in each tick. A rebuild
  (clean rest bake, `OwnershipPurpose::bakeSoft`, bridge preparation 6) waits until no SexLab
  (override on, state valid) or OStim scene is active and PPA has let go for 2 s, and no trigger
  arrived for 1.5 s (at most 10 s after the scene was over); manual repair and the soft test skip
  the scene wait. A plain ownership check (confirmSoft) may run during a scene after the quiet
  period. One transaction per round; a bake also covers pending checks. Preparation 6: CBPC
  StopPhysics on the six bones, SMP off (kinematic), the soft stage clip (always a bend stage,
  SOSBend-9 for an unconfigured rest, because SOSFlaccid shows a raised pose on kinematic bones),
  0.9 s, full `ResetPhysics` + barrier (FSMP rebuilds new dynamic bodies from that pose), 0.4 s,
  proof sample. An unconfigured SOS rest then gets SOSFlaccid natively once SMP owns the bones.
  Failed bakes retry at most twice (count decays after 2 min); three synchronous dispatch
- **Angle:** timed ramp, one SOS event per visible stage, 18 even steps over the
  19 bound positions so Rise/Fall time are exact -9 to 9 travel times (15 s cap
  matches the 30 s setting clamp). `SOSBend-9` is the lowest stage; it primes
  every SMP-to-CBPC switch before a rise, and a fall holds CBPC until it is
  sent. The soft resting pose is `SOSFlaccid`, sent only when SMP owns the
  bones (it shows raised under CBPC or kinematic bones); a configured
  FlaccidBend is unchanged. If a snap returns at the end of a fall or the start
  of a rise, revert only the `flaccid=true` condition in `ApplyPosition`.
  Method combo: "Choose automatically" writes 2; the experimental pose angle
  (3) is a separate choice because the graph overwrites it.
- **Managed NPCs** (`src/runtime/ManagedNpcRuntime.cpp`): registry capacity 1 (8 with `ManagedNPCUpToEight`),
  one driver per actor, the shared Papyrus gate allows one handoff at a time.
  Per-NPC options saved by base record in
  `Data/SKSE/Plugins/SchlongPhysicsSwapper_NPCs.ini` (Erect at 60, Erect angle
  14, Rise with arousal off, Rise 3 s, Fall 5 s; fixed hysteresis 5, start
  arousal 20). Angle latches erect at `>= threshold` and drops at `< threshold - 5`.
  Rise/fall ramp follows the player's design, an NPC fall holds CBPC until the
  lowest stage (15 s cap), soft pose is held with `SOSFlaccid` after each SMP
  ownership change or finished scene, angle state is cleared while a scene is
  active. Ownership requests are released in the completion callback and
  completion runs as an SKSE task. Not replicated for NPCs: the
  `FlaccidAngleControl`, random erections, SexLab/OStim role angles, pose-angle
  method. Managed NPC state changes are logged (throttled to 10 s for repeats).
- **Basic (unmanaged) NPCs** follow OSL 2.9.3's SOS mapping (commit `b1f85b6`):
  `int(arousal)/4 - 14`, below -9 `SOSFlaccid`, cap `SOSBend9`, skipped in scenes,
  never repeated. Up to 16 nearby adult humanoids with a Gen01 node, 32 handles
  inspected per second, one actor serviced per 250 ms (two above eight), default off, requires
  confirmation that OSL's own SOS control is disabled. Basic NPCs only receive SOS
  events, never a physics switch.
- **NPC gate:** `playerBusy` for NPC work excludes animating/relaxing (they do not
  hold the Papyrus gate); the reason is logged as `NPC work is waiting for the
  player: <reason>`.
- **Public API:** V1 ownership requests, V2 arousal and threshold read-back,
  V3 `GetActorArousal` and `IsActorInScene` (NPC scene state from a probe cache,
  up to 32 actors, about 1 s refresh). `IsActorSupported` stays player-only.
  V4 scene role, rise hold and events; V5 NPC state and role; V6 `GetActorSchlong`.
  ABI frozen in `tests/SPSAPIContractTests.cpp` (V3 sizeof 104, V4 144, V5 176). Docs
  `docs/MOD_AUTHOR_API.md`.
- **SexLab futa:** per-actor "Make futa in SexLab" / "Undo futa" using P+
  `TreatAsFuta` / `ClearForcedSex` for the player and managed NPCs (any actor
  SexLab lists as sex 0 or 1 with an SOS schlong). SPS's first co-save record
  (`SPSW` / `FUTA` v1, up to 256 form IDs, remapped on load, cleared on revert)
  re-applies it at most every 10 s per actor. `SPS_IdentityBridge` (identity reads)
  and `SPS_SexLabBridge` (futa writes) resolve the actor through the native
  `ResolveIdentityActor` (FE/FF FormIDs work). Ignored
  by older SPS and dropped if SPS is removed.
- **OSL arousal test sliders** (player and each basic/managed NPC) write real OSL
  values through `OSLArousedNative.SetArousal(Actor, Float)` and wait until the
  Journal/MCM closes. OSL `GetArousal` decays a set value toward a baseline
  unless `SetActorArousalLocked(actor, true)` is applied after setting it; the
  revert is not fixed (epsilon and the installed commit unverified).
- **Scene roles:** every valid SexLab result is honoured (including a temporary
  unknown); PPA is used only when the SexLab role query is unavailable. SOFTBODY
  3.37.2 reload events are recovered automatically by reasserting the already
  selected owner when `HDT SMP Object - Simple.esp` is loaded. Disabling SPS
  waits for the in-flight transaction and restores plain SMP.
- **Logging:** `SchlongPhysicsSwapper.log` is opened with a wide-path stream and
  CommonLib's logger is disabled (non-ASCII Documents paths crashed startup).
  The experimental pose-angle map is locked and its natives queue bone writes on
  the game thread. FSMP versions and legacy file checks are cached.
- **Release gating:** CMake and tools: `pwsh ./tools/Build-Release.ps1` (output
  redirected to a file; PowerShell 7 only; piping to `Select-Object -First N`
  kills the build), `tools/Test-ReleasePackage.ps1`, `tools/New-ReleasePackage.ps1`.
  Optional pex audit/diff/info with `D:\Modding\codex-references\tools\skqe-pex\pex.exe`
  on copies only (documented in `docs/DEVELOPMENT.md`; compiled PEX headers carry
  the user/computer name `joel`). `pex audit` on the six bridge PEX copies: 0
  findings, 55 functions.

## Physics profiles and local tuning

- **FOMOD physics choices:** keep the user's own XML, the personal SPS six-bone
  profile, or the combined SPS + SOFTBODY natural-hang profile (Goutou credited; must
  remain free and out of paid compilations).
  The personal profile's collision name was corrected from `scotumcollision` to
  `scrotumcollision`; the test mod uses the combined option, which never had the
  typo, so do not replace it with the personal one. SOFTBODY's stock genital XML
  gives Gen02-Gen06 zero gravity, so the shaft can look rigid even when SMP is
  correctly selected.
- **Private SOFTBODY override** (`D:\Modding\mods\SOFTBODY True Soft Shaft - SPS`,
  above `SOFTBODY Custom Physics - Joel` and base SOFTBODY; it wins
  `MaleGenitals*.xml` over the SPS test mod). It is tuned for the user's large
  shaft mesh. Current intent: balls free-hang (gravity 1.0, angular stiffness
  near 0, linear stiffness GenScrot 290, L/R 250); shaft Gen01 at its original
  anti-clip values; Gen02-06 graduated, looser toward the tip with pitch lower
  limits -0.30..-0.38; the experimental shaft-thigh collision exclusion removal
  is UNVERIFIED (FSMP source copy lacks the pairing code; both shapes are
  per-triangle and may not collide at all). Backups for every step are in
  `out/backups/*-20261114` and `*-20261116`.
- **Balls under SMP:** `CBPCMasterConfig_SOSScroum.txt` in the test mod has the
  `NPC GenitalsScrotum [GenScrot]` line commented out so only SMP drives GenScrot;
  CBPC keeps `GenitalsScrotumLag`. `CBPConfig_ZZZ_SchlongPhysicsSwapper_Scrotum.txt`
  tunes only that lag node. Both are local to the test mod, not shipped; delete to
  revert. SPS owns only the six shaft bones.
- **Gen01 and balls** are coupled: anything that loosens the Gen01 pitch limits
  makes the shaft clip into the balls (no shaft/ball collision exists in the
  mesh). If it clips, raise ball hang or Gen01 stiffness before loosening.

## Compatibility facts

- **FSMP 4.1.1 first-person skeleton:** actor toggle/reset calls can stop at the
  first-person skeleton before reaching the body. *2026-11-25:* the order is not stable:
  FSMP re-sorts skeletons every frame, both player skeletons get distance 0 and tie
  (`ActorManager.cpp` 1056-1058, 475-477), and the sort is not stable, so a call can
  reach either one; upstream master is unchanged. Draft upstream issue (unsent):
  `docs/FSMP_UPSTREAM_REPORT_DRAFT.md`. A manual `smp reset` reloads every skeleton
  and resets every system, so it always reaches the body. An isolated candidate patch
  exists (`out/diagnostics/fsmp-actor-api-20260907`, record in git history)
  but the user rejected modifying other mods; it remains uninstalled.
- **CBPC 1.7.3 Start/StopPhysics** only set a flag in a map keyed by actor FormID and
  node name (`config.cpp` 3421-3435); they never rebind nodes. CBPC clears the whole map
  on every PostLoadGame and when the Main Menu opens, so CBPC runs on the shaft after
  each load until stopped again (SPS releases it on every load, before the first handoff).
  SPS's `ZZZ` CBPC map has no actor condition and CBPC simulates nearby actors, so
  unmanaged NPCs with an SMP schlong probably get both engines on Gen01-06 (not seen in
  game; not changed).
- **FSMP global reset vs actor reset:** the global `smp reset` also resets the
  physics world; the actor API reloads that actor's meshes only. Never assume
  equivalence. The kinematic-settle path (preparation 4) and preparation 5 are
  the SPS attempts to match it.
- **Menu framework 3.23.0:** all 22 functions SPS uses exist; Begin/EndDisabled
  are balanced; no duplicate widget IDs.
- **SKSE Menu / OSL / OStim:** OSL `GetArousalExt` needs a real `RE::Actor*`
  (FormID per docs but pointer in the ABI; an earlier crash). Optional OStim
  stays an experimental, deliberately installed bridge.

## Documents

The user-owned `docs/USEFUL_WEB_LINKS.txt` is tracked; change it only with
the owner's OK (last: the CommonLib link, 2026-12-21).
