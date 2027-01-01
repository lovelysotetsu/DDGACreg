# DDGACreg reference repository audit — 2027-01-01

## Scope and privacy

Reviewed the files in the private `DDGACreg-Reference` repository, including the current `DDGACreg.log` and `content.sqlite`. The current `config.ini` has NESYS tracing enabled and contains a card identifier; keep this repository private. No card identifier, player name, or other player-identifying value is reproduced here.

The nested `TG4AC-Win64-Shipping.zip` was extracted through a repository Actions workflow into a temporary analysis artifact. The executable was inspected as a 64-bit Windows PE, including its string tables and HTTP/Meister-related symbols. This was static inspection, not a full decompilation.

The repository's `version.dll` and `ddgac-content.exe` are byte-for-byte identical to the artifacts from DDGACreg Actions run `52673241788` (commit `c3dc556e7b4c733b4212e3030c3fb52f7d6222a8`). They are therefore the run-#30 binaries.

## Mission catalog findings

- `MissionData.json` contains 405 rows; the runtime log shows `GetMission` has 106 built-in rows and `GetNormalMission` has 143 after the DLL appends 37 Debug rows.
- `NormalMissionRegisterData.json` contains the same 106 IDs as the current `kNormalMissionNumbers` array.
- The current DLL hook appends Debug rows, but it does not append the separate selectable route-interval entries.
- Cross-checking `MissionData`, `SelectableRandomMissionData`, `DailyMissionRegisterData`, `StationIntervalData` and `DiagramData` identifies 194 candidate selectable route-interval entries after excluding Debug, Daily and the 12 random-variant child IDs:
  - 2-section: 71
  - 3-section: 89
  - 4-section: 15
  - 5-section: 6
  - 6-section: 13
- All 194 candidates have corresponding station-interval and diagram data.
- The current manifest lists additional OutGame menu tables that are not in this reference repository. The exact menu-registration path must be checked against those assets before changing the DLL's mission-list builder.

## Difficulty availability

The 405-entry catalog has per-mission difficulty masks derived from `DiagramData`. Among the 366 playable catalog missions, the distribution is:

- Easy only: 53
- Normal only: 19
- Hard only: 7
- Easy/Normal/Hard: 25
- Easy/Normal/Hard/Professional: 262

The current server previously emitted all four difficulties for every mission and seeded difficulty 0 for every mission. This can advertise a difficulty for which the game has no diagram data. The source update in this commit adds the per-mission masks, seeds the lowest supported difficulty, filters unsupported rows, and only unlocks the next supported difficulty.

## Unlock persistence

The current config snapshot has `UnlockAll=1`. In `RecordFinishedMission`, the prior code saved a result and then returned early when `options.unlockAll` was true, preventing a successful clear from persisting the next difficulty. This is inconsistent with the desired behavior when UnlockAll is later disabled. The source update removes that early return: UnlockAll controls visibility, not progression persistence.

## Current database and Real Mode evidence

The current database has 366 difficulty-0 rows and 8 additional higher-difficulty rows. There are no successful Professional clears in this snapshot. The latest Professional attempt is grade D and has `clear_count=0`. Therefore this database cannot demonstrate a successful GO clear or prove a Real Mode unlock failure. The server's Real Mode list remains gated on a successful Professional clear.

## GMP evidence

The log contains `gamestart`, `gameresult` and `gametotalresult`; it does not contain a `startplaying` request. The stored `gametotalresult` response contains non-zero `operation_reward` values, and the database records a corresponding GMP award. The UI still displaying zero is therefore not explained by a zero server reward. The exact client-side consumer of `ResultGmpData` remains under investigation; no speculative GMP response change is included in this commit.

## Meister rank evidence

The server currently derives `meister_rank` from `total_meister_point` using six local thresholds and sends `condition_1` through `condition_5` as zero. The game's `MeisterRankData` contains 15 rank-condition rows using rank/stop conditions. These are not yet reconciled; the rank-number implementation should not be treated as authentic until the relevant player-rank structure and source tables are understood.

## Missing DataTables identified by the game manifest

The repository manifest shows these relevant assets exist in the game package but are not yet in the reference repository:

- Mission selection: `LineSelectList.uasset`, `SectionSelect_YMT.uasset`, `MissionCategoryScrollTextDataTable.uasset`, `SectionSelectReleaseDialogMessageDataTable.uasset`, `SectionSelect_SectionRouteTextureDataTable.uasset`, `missionLineNameTable.uasset`, `BeginnerMissionListTable.uasset`.
- Difficulty/Real Mode UI: `DifficultySelectDialogMessageDataTable.uasset`, `RealModeButtonDialogMessage.uasset`, `RealModeDialogText.uasset`.
- Score/clear/rank: `RankRateData.uasset`, `RankRateData_DelayTime.uasset`, `ClearRateData.uasset`, `AchievementRateData.uasset`, `GameStatJudgeParameter.uasset`, `TotalResultDriverRankDataTable.uasset`.
- Player rank/badges: `BadgeData.uasset`, `WappenData.uasset`, `WappenSetData.uasset`.
- Route/station mapping: `StationData.uasset`, `StationRouteDataBase.uasset`, `TrainLineDataBase.uasset`, `ScoreRankDatabase.uasset`.

The simplest next upload is a ZIP of the entire `TG4AC/Content/DataTables/` folder, without reorganizing or renaming anything. The files can then be filtered and indexed here.

## Status

This commit contains server-side difficulty-availability and UnlockAll persistence corrections plus catalog-generation support. It does not yet claim to fix the 194-entry client mission-list display, GMP UI, or Meister-rank display. PR #1 remains open and unmerged.
