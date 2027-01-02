# MissionData asset inspection — 2026-12-30

## Archive inventory

The supplied `MISSIONDATA.zip` contains 4,525 entries (about 292 MB uncompressed).
It includes two different game-data trees:

- `TG4AC/Content/DataTables/GameData/MissionData.uasset` — 425,063 bytes. This is the primary candidate for the current TG4AC 5.80.02 executable.
- `DGOREPR/TG4AC/Content/DataTables/GameData/MissionData.uasset` — 159,643 bytes. This is a separate, smaller/older data set and must not be mixed into the current catalog without version verification.

The archive contains 614 zero-byte entries, but the primary TG4AC MissionData asset and the relevant supporting tables below are non-empty. There are no `.uexp` or `.ubulk` files in this archive. The MissionData package itself is present; however, a complete field-level export has not yet been obtained.

## Primary TG4AC assets present

| Asset | Size |
|---|---:|
| GameData/MissionData.uasset | 425,063 |
| GameData/StationIntervalData.uasset | 398,697 |
| GameData/TrialMissionData.uasset | 14,833 |
| GameData/MissionClearData.uasset | 3,323 |
| GameData/NormalMissionRegisterData.uasset | 6,807 |
| GameData/DifficultyDataBase.uasset | 1,571 |
| GameData/MissionStatJudgeParam.uasset | 7,793 |
| OutGame/MainMenu/MissionSelect/MissionCategorySectionNumDataTable.uasset | 1,586 |

The archive therefore contains more than MissionData alone: it also contains useful interval, trial, clear-condition, difficulty, and mission-category assets.

## Confirmed MissionData findings

The primary TG4AC MissionData package contains these field/name-map identifiers:

- `MissionNumber`
- `MissionCategory`
- `MissionLineType`
- `TrainLineType`
- `SectionCount`
- `isNormalMode`
- `VisibleDebugSelect`
- `bNeedsMissionTicket`
- `EGamePlayMode::PlayMode_Normal`

The package exposes 55 distinct `EMissionCategory` enum names. These include normal section categories across multiple lines, including two-, three-, four-, five-, and six-section categories. Examples include `Chs_FourSection`, `Okj_FiveSection`, `Hns_SixSection`, `Ymt_TwoSection`, and `Ymt_ThreeSection`.

There are 374 distinct five-digit mission-number strings in the primary package. The repository's current `kGameMissionNumbers` catalog has 405 entries (including short debug/utility IDs), and its debug list has 37 entries. This is consistent with the previously extracted catalog scale, but string-table presence alone does not prove each row's field values or whether it should enter the normal-mode station list.

## Implication for the missing small-section missions

The game data does contain the category definitions for small-section missions. This makes a missing source-data explanation unlikely.

The next critical distinction is the per-row value of `isNormalMode`, together with `MissionCategory`, `SectionCount`, `MissionLineType`, and `TrainLineType`. The current DLL's normal-mode table is read by `GetNormalMission` / `GetNormalMissionByCondition`; the current hook code principally appends the 37 debug IDs and does not yet demonstrate that every intended normal-mode row from MissionData is inserted into that table.

Do not append every catalog ID indiscriminately. The row's original game struct must be obtained from the game's own DataTable/SetMission path so station text, route, line type, category, and other fields remain valid. Debug, tutorial, daily, trial, and non-normal-mode rows must not be accidentally presented as ordinary interval missions.

## Required next extraction

Export the primary `TG4AC/Content/DataTables/GameData/MissionData.uasset` to JSON with UAssetGUI using the UE 4.15 schema, as already described in `server/tools/extract_catalog.py`. Also export the supporting tables listed above, especially `StationIntervalData`, `NormalMissionRegisterData`, `TrialMissionData`, and `MissionClearData`.

The MissionData JSON is needed to produce a validated per-row report:
- mission number
- mission category
- section count
- line type / train line type
- `isNormalMode`
- debug visibility / ticket requirement

Only after this report is available should the DLL insertion strategy be changed. In particular, preserve the native row data and append only rows proven to belong in the normal-mode task selector.

## GMP / GO / Real Mode status

This asset archive is primarily useful for the mission-list and mission-classification work. It does not by itself resolve the GMP client parsing issue or the persistence rules for GO and Real Mode. Those remain separate workstreams:
- GMP: trace the client-side `SetReqResultGmpParam` / `GetResultGmpData` path against the non-zero server settlement response.
- GO: verify the game's actual clear threshold and the mapping from wire difficulty 1..4 to stored difficulty 0..3.
- Real Mode: verify the native unlock predicate and the login `playable_realmode` payload, rather than assuming it follows automatically from ordinary GO unlock.

No game code or player database has been modified by this analysis.
