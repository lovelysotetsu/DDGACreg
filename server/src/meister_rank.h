#pragma once

// Mirrors TG4AC/Content/DataTables/MeisterRank/MeisterRankData.
// The row for the current rank contains the conditions required to promote
// to the next (numerically lower) rank.
enum class MeisterRankCondition : int {
    None = 0,
    RankC,
    RankB,
    RankA,
    RankS,
    NearStop,
    PerfectStop
};

constexpr MeisterRankCondition kMeisterRankConditions[16][5] = {
    {MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None},
    {MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None},
    {MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::PerfectStop},
    {MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::NearStop},
    {MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::None},
    {MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::RankA, MeisterRankCondition::None},
    {MeisterRankCondition::RankS, MeisterRankCondition::RankS, MeisterRankCondition::RankA, MeisterRankCondition::RankA, MeisterRankCondition::None},
    {MeisterRankCondition::RankS, MeisterRankCondition::RankA, MeisterRankCondition::RankA, MeisterRankCondition::None, MeisterRankCondition::None},
    {MeisterRankCondition::RankA, MeisterRankCondition::RankA, MeisterRankCondition::RankA, MeisterRankCondition::None, MeisterRankCondition::None},
    {MeisterRankCondition::RankA, MeisterRankCondition::RankA, MeisterRankCondition::RankB, MeisterRankCondition::None, MeisterRankCondition::None},
    {MeisterRankCondition::RankA, MeisterRankCondition::RankB, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None},
    {MeisterRankCondition::RankB, MeisterRankCondition::RankB, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None},
    {MeisterRankCondition::RankB, MeisterRankCondition::RankC, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None},
    {MeisterRankCondition::RankC, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None},
    {MeisterRankCondition::RankC, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None},
    {MeisterRankCondition::RankC, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None, MeisterRankCondition::None}
};

struct MeisterRankState {
    int rank = 15;
    int condition[5] = {0, 0, 0, 0, 0};
    int nearStop = 0;
    int perfectStop = 0;
    long long lastPlaylogId = 0;
};

inline int MeisterConditionGrade(MeisterRankCondition condition)
{
    switch (condition) {
    case MeisterRankCondition::RankC: return 1;
    case MeisterRankCondition::RankB: return 2;
    case MeisterRankCondition::RankA: return 3;
    case MeisterRankCondition::RankS: return 4;
    default: return 0;
    }
}

inline void ApplyMeisterRankResult(
    MeisterRankState& state, int grade, bool cleared,
    bool nearStop, bool perfectStop, bool perfectDouble, long long playlogId)
{
    if (state.rank < 1 || state.rank > 15)
        state.rank = 15;
    if (nearStop || perfectStop || perfectDouble)
        state.nearStop = 1;
    if (perfectStop || perfectDouble)
        state.perfectStop = 1;
    if (state.rank == 1)
        return;

    const MeisterRankCondition* required = kMeisterRankConditions[state.rank];
    for (int i = 0; i < 5; ++i) {
        if (required[i] == MeisterRankCondition::NearStop && state.nearStop)
            state.condition[i] = 1;
        else if (required[i] == MeisterRankCondition::PerfectStop && state.perfectStop)
            state.condition[i] = 1;
    }
    if (cleared) {
        for (int i = 0; i < 5; ++i) {
            const int threshold = MeisterConditionGrade(required[i]);
            if (threshold > 0 && !state.condition[i] && grade >= threshold) {
                state.condition[i] = 1;
                break;
            }
        }
    }
    bool complete = true;
    for (int i = 0; i < 5; ++i) {
        if (required[i] != MeisterRankCondition::None && !state.condition[i]) {
            complete = false;
            break;
        }
    }
    if (complete) {
        --state.rank;
        for (int i = 0; i < 5; ++i)
            state.condition[i] = 0;
        if (state.rank > 1) {
            const MeisterRankCondition* nextRequired = kMeisterRankConditions[state.rank];
            for (int i = 0; i < 5; ++i) {
                if (nextRequired[i] == MeisterRankCondition::NearStop && state.nearStop)
                    state.condition[i] = 1;
                else if (nextRequired[i] == MeisterRankCondition::PerfectStop && state.perfectStop)
                    state.condition[i] = 1;
            }
        }
    }
    if (playlogId > state.lastPlaylogId)
        state.lastPlaylogId = playlogId;
}
