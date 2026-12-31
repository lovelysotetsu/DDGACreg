# MissionData JSON inspection — 2026-12-31

## Input
User-provided export of the primary game asset:
`DDGO/TG4AC/Content/DataTables/GameData/MissionData.json`.

The export is a UAssetAPI JSON document for `/Game/DataTables/GameData/MissionData`.
It contains one DataTable export and 405 rows. Row names are unique and the
`MissionNumber` values are also unique.

## Exact row counts
- Total rows: 405.
- `isNormalMode=true`: 109.
- `isNormalMode=false`: 296.
- `MissionCategory::Debug`: 37.
- Non-debug rows: 368.
- Non-debug rows with mission number >= 10000: 366.
- `PlayMode::PlayMode_Normal`: 404; `PlayMode::PlayMode_Delay`: 1.
- `VisibleDebugSelect=true`: 391; false: 14.
- All rows have `OpenState::Normal`; all have `bNeedsMissionTicket=false`.

## Important category finding
The 37 Debug rows are not the only rows with `isNormalMode=false`.
There are 259 non-debug rows with `isNormalMode=false`, including the
regular interval categories:
- Ymt/Ymtc/Chs/Hns/Kht/Mng/Okj/Sob two-section and three-section categories;
- Ymt/Ymtc/Hns/Kht six-section categories;
- Chs/Sob/Mng four-section categories;
- Okj five-section category;
- daily two-section categories.

Conversely, many rows with `isNormalMode=true` are Trial/Beginner categories.
Therefore, it is incorrect to equate `isNormalMode=false` with Debug, and
it is also unsafe to append every false row to the normal-mode table.
The boolean must be interpreted together with MissionCategory, PlayMode,
SectionCount, MissionLineType, and the registration/selection DataTables.

## Cross-check with current fork source
`server/src/game_catalog.h` contains:
- `kGameMissionNumbers`: the broad mission-number catalog, including Debug.
- `kDebugMissionNumbers`: 37 Debug IDs.
- `kNormalMissionNumbers`: 106 IDs used by the currently documented line-screen
  built-in table and starter progression.

The JSON confirms that Debug is a distinct 37-row category, but the existence
of 259 non-debug false rows means the current code's special handling of only
the Debug IDs cannot by itself explain or repair the complete normal/interval
mission registration behavior.

The current DLL comments describe `GetNormalMission` as reading a 106-row
table and `ApplyMissionData` as replacing it with the server-supplied table.
The existing hook preserves the built-in table when the incoming count is
zero and has special append/reclassification handling for Debug rows. That
is not yet a demonstrated solution for registering all regular interval
missions.

## Next required evidence before changing the mission-table hook
Export the following primary TG4AC assets to JSON:
1. `NormalMissionRegisterData.uasset`
2. `MissionCategorySectionNumDataTable.uasset`
3. `StationIntervalData.uasset`
4. `TrialMissionData.uasset`

These should reveal how regular interval missions are registered, grouped by
line/category/section count, and linked to station intervals. Do not mix in
same-named assets from `DGOREPR/TG4AC`.

## Other project tracks
- GMP: previous DB inspection showed a non-zero reward object in the saved
  `response_gametotalresult`, while the game UI displayed 0. This points to a
  client request/response parsing or UI update issue that still needs a
  captured wire response plus client-side trace. Do not claim fixed from a
  successful server build.
- Difficulty/Real Mode: the server stores per-card mission/difficulty rows and
  Real Mode is queried separately with difficulty -1. Persistent unlock
  behavior still requires a new swipe/relogin test and a captured request/response.
- Preserve the existing SQLite database and card/player data. Do not reset or
  replace the database during tests.

## Build status at inspection time
GitHub Actions run 31 for commit
`0f493d2c615c72a71240db0c35c11d446b1cd067` completed successfully.
The Windows job configured, built, packaged, and uploaded the artifact
`DDGACreg-windows` (1,160,977 bytes; SHA-256 digest reported by GitHub:
`a32e5492d3b2ba9c990c2bd78c252a8c696160754936f14fac19734575c87aa6`).
This commit only added analysis documentation; it did not change the DLL or
server behavior. The successful artifact therefore does not represent a new
mission-list fix. PR #1 remains open and unmerged.
