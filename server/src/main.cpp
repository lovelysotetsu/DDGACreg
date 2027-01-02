#include "content_db.h"
#include "game_catalog.h"
#include "json_scan.h"
#include "meister_rank.h"

#include <winsock2.h>
#include <algorithm>
#include <ws2tcpip.h>

#include <windows.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace {

constexpr int kDefaultPort = 8750;
constexpr const char* kApiMarker = "/ahac-api/tg4gs/gs";
const std::string kResultLine = "1\n";
// Result 0: the server has no data for the command. The game treats the
// request as failed and keeps its own data.
const std::string kDeclinedResultLine = "0\n";
// EDifficultyType: Easy, Normal, Hard, Professional.
constexpr int kDifficultyCount = 4;
// Meister points granted by [Content] UnlockAll; the shop sells for them.
constexpr int kUnlockedMeisterPoint = 99999;

struct ServerOptions {
    // [Content] UnlockAll=1 releases all missions and real mode.
    bool unlockAll = false;
    // GMP top-up is independent; disabled by default.
    bool meisterPointTopUp = false;
};

struct BaseUrl {
    std::string host = "127.0.0.1";
    int port = kDefaultPort;
    bool loopback = true;
};

struct Fields {
    int64_t playerId = 0;
    bool hasPlayerId = false;
    int64_t playlogId = 0;
    int creditNum = 0;
    bool hasCredit = false;
    int serviceCredit = 0;
    bool hasService = false;
    int missionId = 0;
    int trainLine = 0;
    bool hasTrainLine = false;
    int difficulty = 0;
    int offset = 0;
    int count = 0;
    bool hasCount = false;
    int lineupId = 0;
    bool hasLineup = false;
    int num = 0;
    bool hasNum = false;
    int webPointDelta = 0;
    bool hasWebPoint = false;
    bool wappenReset = false;
    bool hasWappenReset = false;
    bool changeCustomize = false;
    bool hasChangeCustomize = false;
    std::string card;
    std::string body;
};

std::wstring ExeDirectory()
{
    wchar_t path[MAX_PATH];
    const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH)
        return L".";
    std::wstring dir(path, len);
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return L".";
    dir.resize(slash);
    return dir;
}

std::wstring ParentDir(std::wstring dir)
{
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/'))
        dir.pop_back();
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return L"";
    dir.resize(slash);
    return dir;
}

bool FileExists(const std::wstring& path)
{
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring FindConfigIni()
{
    std::wstring dir = ExeDirectory();
    for (int i = 0; i < 8 && !dir.empty(); ++i) {
        const std::wstring candidate = dir + L"\\config.ini";
        if (FileExists(candidate))
            return candidate;
        dir = ParentDir(dir);
    }
    return L"";
}

std::wstring FindDatabasePath()
{
    std::wstring dir = ExeDirectory();
    for (int i = 0; i < 8 && !dir.empty(); ++i) {
        if (FileExists(dir + L"\\server\\CMakeLists.txt"))
            return dir + L"\\server\\data\\content.sqlite";
        dir = ParentDir(dir);
    }
    return ExeDirectory() + L"\\data\\content.sqlite";
}

std::string ReadFileBytes(const std::wstring& path)
{
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file)
        return {};
    std::string data;
    char buf[1024];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof(buf), file)) > 0)
        data.append(buf, n);
    fclose(file);
    if (data.size() >= 3 && static_cast<unsigned char>(data[0]) == 0xEF)
        data.erase(0, 3);
    return data;
}

std::string Trim(std::string text)
{
    size_t begin = 0;
    while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r'))
        ++begin;
    size_t end = text.size();
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r'))
        --end;
    return text.substr(begin, end - begin);
}

std::string ReadContentSetting(const std::string& key, const std::string& defaultValue)
{
    const std::wstring path = FindConfigIni();
    const std::string text = path.empty() ? std::string() : ReadFileBytes(path);
    bool inContent = false;
    size_t i = 0;
    while (i < text.size()) {
        size_t end = text.find('\n', i);
        if (end == std::string::npos)
            end = text.size();
        std::string line = Trim(text.substr(i, end - i));
        i = end + 1;
        if (line.empty() || line[0] == ';' || line[0] == '#')
            continue;
        if (line.front() == '[' && line.back() == ']') {
            inContent = line == "[Content]";
            continue;
        }
        if (!inContent)
            continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        if (Trim(line.substr(0, eq)) == key)
            return Trim(line.substr(eq + 1));
    }
    return defaultValue;
}

bool IsLoopbackHost(const std::string& host)
{
    return host == "127.0.0.1" || host == "localhost" || host == "::1";
}

BaseUrl ParseBaseUrl(const std::string& raw)
{
    BaseUrl parsed;
    std::string url = Trim(raw);
    if (url.empty())
        return parsed;
    const size_t scheme = url.find("://");
    std::string rest = scheme == std::string::npos ? url : url.substr(scheme + 3);
    const size_t slash = rest.find('/');
    if (slash != std::string::npos)
        rest.resize(slash);
    if (!rest.empty() && rest.front() == '[') {
        const size_t bracket = rest.find(']');
        parsed.host = bracket == std::string::npos ? rest : rest.substr(1, bracket - 1);
        if (bracket != std::string::npos && bracket + 2 < rest.size() && rest[bracket + 1] == ':')
            parsed.port = std::atoi(rest.c_str() + bracket + 2);
    } else {
        const size_t colon = rest.rfind(':');
        if (colon != std::string::npos && rest.find(':') == colon) {
            parsed.host = rest.substr(0, colon);
            parsed.port = std::atoi(rest.c_str() + colon + 1);
        } else {
            parsed.host = rest;
        }
    }
    if (parsed.host.empty())
        parsed.host = "127.0.0.1";
    if (parsed.port <= 0 || parsed.port > 65535)
        parsed.port = kDefaultPort;
    for (char& c : parsed.host) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    parsed.loopback = IsLoopbackHost(parsed.host);
    return parsed;
}

std::string UrlDecode(const std::string& text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '+' ) {
            out.push_back(' ');
        } else if (text[i] == '%' && i + 2 < text.size()) {
            auto hex = [](char c) {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hex(text[i + 1]);
            const int lo = hex(text[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
            } else {
                out.push_back(text[i]);
            }
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

void ApplyField(Fields& fields, const std::string& key, const JsonField& value)
{
    if (!value.present)
        return;
    if (key == "player_id") {
        fields.hasPlayerId = true;
        fields.playerId = static_cast<int64_t>(value.number);
    } else if (key == "playlog_id") {
        fields.playlogId = static_cast<int64_t>(value.number);
    } else if (key == "credit_num") {
        fields.hasCredit = true;
        fields.creditNum = static_cast<int>(value.number);
    } else if (key == "service_credit_num") {
        fields.hasService = true;
        fields.serviceCredit = static_cast<int>(value.number);
    } else if (key == "mission_id") {
        fields.missionId = JsonInt(value, 0);
    } else if (key == "train_line") {
        fields.hasTrainLine = true;
        fields.trainLine = JsonInt(value, 0);
    } else if (key == "difficulty") {
        fields.difficulty = JsonInt(value, 0);
    } else if (key == "offset") {
        fields.offset = JsonInt(value, 0);
    } else if (key == "count") {
        fields.hasCount = true;
        fields.count = JsonInt(value, 0);
    } else if (key == "lineup_id") {
        fields.hasLineup = true;
        fields.lineupId = JsonInt(value, 0);
    } else if (key == "num") {
        fields.hasNum = true;
        fields.num = JsonInt(value, 0);
    } else if (key == "web_point") {
        fields.hasWebPoint = true;
        fields.webPointDelta = JsonInt(value, 0);
    } else if (key == "wappen_reset") {
        fields.hasWappenReset = true;
        fields.wappenReset = JsonBool(value, false);
    } else if (key == "change_customize") {
        fields.hasChangeCustomize = true;
        fields.changeCustomize = JsonBool(value, false);
    } else if (key == "card" || key == "card_code" || key == "cardid" || key == "card_id" || key == "raw"
               || key == "access_code" || key == "nesica_id") {
        if (value.isString)
            fields.card = value.text;
        else if (value.number != 0)
            fields.card = std::to_string(static_cast<int64_t>(value.number));
    }
}

Fields ParseFields(const std::string& body)
{
    Fields fields;
    fields.body = body;
    size_t i = 0;
    JsonSkipWs(body, i);
    if (i < body.size() && body[i] == '{') {
        const char* keys[] = {
            "player_id", "playlog_id", "credit_num", "service_credit_num", "mission_id", "train_line", "difficulty",
            "offset", "count", "lineup_id", "num", "item_category", "web_point", "wappen_reset",
            "change_customize", "card", "card_code", "cardid", "card_id", "raw", "access_code", "nesica_id"
        };
        for (const char* key : keys)
            ApplyField(fields, key, JsonLookup(body, key));
        return fields;
    }
    size_t cursor = 0;
    while (cursor < body.size()) {
        size_t amp = body.find('&', cursor);
        if (amp == std::string::npos)
            amp = body.size();
        const std::string pair = body.substr(cursor, amp - cursor);
        cursor = amp + 1;
        const size_t eq = pair.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = UrlDecode(pair.substr(0, eq));
        const std::string text = UrlDecode(pair.substr(eq + 1));
        JsonField value;
        value.present = true;
        value.isString = true;
        value.text = text;
        char* end = nullptr;
        value.number = std::strtod(text.c_str(), &end);
        ApplyField(fields, key, value);
    }
    return fields;
}

std::string FmtNum(double value)
{
    char buf[64];
    snprintf(buf, sizeof(buf), "%.6g", value);
    return buf;
}

std::string TitleObject(const PlayerRow& player)
{
    // type, rank, and train_line are stored by the game as (json - 1).
    // category, year, and id are stored as-is.
    return std::string("{\"id\":") + std::to_string(player.titleId)
        + ",\"type\":" + std::to_string(player.titleType + 1)
        + ",\"category\":" + std::to_string(player.titleCategory)
        + ",\"rank\":" + std::to_string(player.titleRank + 1)
        + ",\"train_line\":" + std::to_string(player.titleTrainLine + 1)
        + ",\"name\":\"" + JsonEscape(player.titleName)
        + "\",\"ruby\":\"" + JsonEscape(player.titleRuby)
        + "\",\"description\":\"" + JsonEscape(player.titleDescription)
        + "\",\"year\":" + std::to_string(player.titleYear) + "}";
}

std::string SoundObject(const PlayerRow& player)
{
    return std::string("{\"bgm_volume\":") + FmtNum(player.bgmVolume)
        + ",\"driver_volume\":" + FmtNum(player.driverVolume)
        + ",\"conductor_volume\":" + FmtNum(player.conductorVolume)
        + ",\"inside_volume\":" + FmtNum(player.insideVolume)
        + ",\"companion_volume\":" + FmtNum(player.companionVolume) + "}";
}

std::string CountArray(const std::vector<ItemCount>& items)
{
    std::string body = "[";
    for (size_t n = 0; n < items.size(); ++n) {
        if (n)
            body += ',';
        body += std::string("{\"id\":") + std::to_string(items[n].itemId)
            + ",\"num\":" + std::to_string(items[n].num) + "}";
    }
    body += ']';
    return body;
}

std::string BadgeArray(const std::vector<BadgeEquip>& items)
{
    std::string body = "[";
    for (size_t n = 0; n < items.size(); ++n) {
        if (n)
            body += ',';
        body += std::string("{\"id\":") + std::to_string(items[n].itemId)
            + ",\"position\":" + std::to_string(items[n].position) + "}";
    }
    body += ']';
    return body;
}

std::string WappenArray(const std::vector<WappenEquip>& items)
{
    std::string body = "[";
    for (size_t n = 0; n < items.size(); ++n) {
        if (n)
            body += ',';
        body += std::string("{\"id\":") + std::to_string(items[n].itemId)
            + ",\"size_type\":" + std::to_string(items[n].sizeType)
            + ",\"position_x\":" + std::to_string(items[n].positionX)
            + ",\"position_y\":" + std::to_string(items[n].positionY) + "}";
    }
    body += ']';
    return body;
}

std::string TimsArray(const std::vector<TimsItem>& items)
{
    std::string body = "[";
    for (size_t n = 0; n < items.size(); ++n) {
        if (n)
            body += ',';
        const TimsItem& item = items[n];
        body += std::string("{\"id\":") + std::to_string(item.id)
            + ",\"train_id\":" + std::to_string(item.trainId)
            + ",\"custom_id\":" + std::to_string(item.customId)
            + ",\"name\":\"" + JsonEscape(item.name)
            + "\",\"description\":\"" + JsonEscape(item.description) + "\"}";
    }
    body += ']';
    return body;
}

std::string ShopCategoryObject(const std::vector<ShopLine>& lines, const char* category)
{
    std::string body = "{";
    bool first = true;
    for (const ShopLine& line : lines) {
        if (line.category != category)
            continue;
        if (!first)
            body += ',';
        first = false;
        body += std::string("\"") + std::to_string(line.lineupId) + "\":{\"id\":" + std::to_string(line.itemId)
            + ",\"price\":" + std::to_string(line.price)
            + ",\"status\":" + std::to_string(line.status)
            + ",\"buyable\":" + (line.buyable ? "true" : "false") + "}";
    }
    body += '}';
    return body;
}

std::vector<BadgeEquip> ParseBadges(const std::string& body)
{
    std::vector<BadgeEquip> badges;
    std::string raw;
    if (!JsonExtract(body, "badge", raw))
        return badges;
    for (const std::string& element : JsonElements(raw)) {
        BadgeEquip badge;
        badge.itemId = JsonInt(JsonLookup(element, "id"), 0);
        badge.position = JsonInt(JsonLookup(element, "position"), 0);
        badges.push_back(badge);
    }
    return badges;
}

std::vector<WappenEquip> ParseWappens(const std::string& body)
{
    std::vector<WappenEquip> wappens;
    std::string raw;
    if (!JsonExtract(body, "wappen", raw))
        return wappens;
    for (const std::string& element : JsonElements(raw)) {
        WappenEquip wappen;
        wappen.itemId = JsonInt(JsonLookup(element, "id"), 0);
        wappen.sizeType = JsonInt(JsonLookup(element, "size_type"), 1);
        wappen.positionX = JsonInt(JsonLookup(element, "position_x"), 0);
        wappen.positionY = JsonInt(JsonLookup(element, "position_y"), 0);
        if (wappen.itemId > 0)
            wappens.push_back(wappen);
    }
    return wappens;
}

SoundConfig ParseSound(const std::string& body, bool& present)
{
    SoundConfig sound;
    present = false;
    std::string raw;
    if (!JsonExtract(body, "sound_config", raw))
        return sound;
    present = true;
    const JsonField bgm = JsonLookup(raw, "bgm_volume");
    const JsonField driver = JsonLookup(raw, "driver_volume");
    const JsonField conductor = JsonLookup(raw, "conductor_volume");
    const JsonField inside = JsonLookup(raw, "inside_volume");
    const JsonField companion = JsonLookup(raw, "companion_volume");
    if (bgm.present)
        sound.bgm = bgm.number;
    if (driver.present)
        sound.driver = driver.number;
    if (conductor.present)
        sound.conductor = conductor.number;
    if (inside.present)
        sound.inside = inside.number;
    if (companion.present)
        sound.companion = companion.number;
    return sound;
}

int ResultGrade(const Fields& fields);
bool IsMissionClear(const Fields& fields, int difficulty);
void ResultStopFlags(const Fields& fields, bool& nearStop, bool& perfectStop, bool& perfectDouble);
std::string MeisterObject(const PlayerRow& player);

std::string PlayerJson(ContentDb& db, const PlayerRow& player, bool exist, const std::string& extraFields = {})
{
    if (!exist || !player.found)
        return "{\"exist\":false}";
    std::string config = "{}";
    if (!player.configJson.empty()) {
        size_t begin = 0;
        JsonSkipWs(player.configJson, begin);
        size_t end = player.configJson.size();
        while (end > begin && (player.configJson[end - 1] == ' ' || player.configJson[end - 1] == '\t'
                               || player.configJson[end - 1] == '\r' || player.configJson[end - 1] == '\n'))
            --end;
        if (begin < end && player.configJson[begin] == '{' && player.configJson[end - 1] == '}')
            config = player.configJson.substr(begin, end - begin);
    }
    // sub_140213E60 reads exist, player_id, player_name, tims, and title.
    // sub_140214460 reads the point fields, information, sound_config, and the item lists.
    return std::string("{\"exist\":true,\"player_id\":") + std::to_string(player.id)
        + ",\"player_name\":\"" + JsonEscape(player.name) + "\""
        + ",\"credit_num\":" + std::to_string(player.credit)
        + ",\"service_credit_num\":" + std::to_string(player.serviceCredit)
        + ",\"need_credit\":1,\"category_id\":0,\"web_point\":" + std::to_string(player.webPoint)
        + ",\"total_web_point\":" + std::to_string(player.totalWebPoint)
        + ",\"meister_point\":" + std::to_string(player.meisterPoint)
        + ",\"total_meister_point\":" + std::to_string(player.totalMeisterPoint)
        + ",\"meister_rank\":" + std::to_string(player.meisterRank)
        + ",\"meister\":" + MeisterObject(player)
        + ",\"latest_login_at\":\"" + JsonEscape(player.latestLoginAt) + "\""
        + ",\"web_point_limit\":99999,\"game_version\":\"5.80.02\""
        + ",\"playlog_id\":" + std::to_string(player.playlogId)
        + ",\"exp_mileage\":" + std::to_string(player.mileage)
        + ",\"information\":{\"name\":\"" + JsonEscape(player.name)
        + "\",\"rank\":0,\"mileage\":" + std::to_string(player.mileage)
        + ",\"change_customize\":" + (player.changeCustomize ? "true" : "false")
        + ",\"registered_web\":" + (player.registeredWeb ? "true" : "false") + "}"
        + ",\"sound_config\":" + SoundObject(player)
        + ",\"tims\":" + TimsArray(db.Tims(player.id))
        + ",\"title\":" + TitleObject(player)
        + ",\"badge_list\":" + CountArray(db.Owned(player.id, "badge"))
        + ",\"badge\":" + BadgeArray(db.Badges(player.id))
        + ",\"wappen_list\":" + CountArray(db.Owned(player.id, "wappen"))
        + ",\"wappen\":" + WappenArray(db.Wappens(player.id))
        + ",\"mission_ticket\":" + CountArray(db.Owned(player.id, "mission_ticket"))
        + ",\"config\":" + config + extraFields + "}";
}

// The full MissionData catalog contains normal interval missions outside the
// 106-row line-name table. Exclude debug-only rows and non-line utility IDs;
// keep the complete route mission set for card availability and score restore.
bool IsPlayableCatalogMission(int mission)
{
    return mission >= 10000 && !std::binary_search(
        std::begin(kDebugMissionNumbers), std::end(kDebugMissionNumbers), mission);
}

// Login (sub_140211750) reads player_id, playable_mission (sub_140231590, one
// array per released mission and difficulty: mission number, difficulty + 1,
// play count, clear count, rank + 1, total score, near stop, perfect stop,
// perfect double) and playable_realmode (sub_1402306A0, mission numbers).
// NativePlayerDataObject.GetPlayableMission gates every mission on these.
std::string UnlockedMissionFields(const std::vector<MissionRow>& savedRows)
{
    std::string playable = "[";
    std::string realmode = "[";
    for (const int mission : kGameMissionNumbers) {
        if (!IsPlayableCatalogMission(mission))
            continue;
        const std::string number = std::to_string(mission);
        for (int difficulty = 0; difficulty < kDifficultyCount; ++difficulty) {
            if (!MissionSupportsDifficulty(mission, difficulty))
                continue;
            const MissionRow* saved = nullptr;
            for (const MissionRow& row : savedRows) {
                if (row.mission == mission && row.difficulty == difficulty) {
                    saved = &row;
                    break;
                }
            }
            if (playable.size() > 1)
                playable += ',';
            // The game wire format numbers difficulty from 1 and stores the
            // score/progress fields after it. Preserve results even when all
            // missions are released by UnlockAll.
            playable += "[" + number + "," + std::to_string(difficulty + 1) + ","
                + std::to_string(saved ? saved->playCount : 0) + ","
                + std::to_string(saved ? saved->clearCount : 0) + ","
                + std::to_string(saved ? saved->rank : 1) + ","
                + std::to_string(saved ? saved->totalScore : 0) + ","
                + std::to_string(saved ? saved->nearStop : 0) + ","
                + std::to_string(saved ? saved->perfectStop : 0) + ","
                + std::to_string(saved ? saved->perfectDouble : 0) + "]";
        }
        if (MissionSupportsDifficulty(mission, kDifficultyCount - 1)) {
            if (realmode.size() > 1)
                realmode += ',';
            realmode += number;
        }
    }
    return ",\"playable_mission\":" + playable + "],\"playable_realmode\":" + realmode + "]";
}

// MissionNumber / 10000 is the train line; the numbers below 10000 belong to
// line 1. Same rule as the catalog generator and the DLL starter list.
int LineOfMission(int mission)
{
    const int prefix = mission / 10000;
    return prefix == 0 ? 1 : prefix;
}

bool CatalogContains(int mission)
{
    return std::binary_search(
        std::begin(kGameMissionNumbers), std::end(kGameMissionNumbers), mission);
}

// The next mission on the same line, in the order the line screen lists them.
int NextMissionOnLine(int mission)
{
    const int line = LineOfMission(mission);
    bool seen = false;
    for (const int candidate : kGameMissionNumbers) {
        if (!IsPlayableCatalogMission(candidate))
            continue;
        if (seen) {
            if (LineOfMission(candidate) != line)
                return 0;
            return candidate;
        }
        if (candidate == mission)
            seen = true;
    }
    return 0;
}

// Same arrays as UnlockedMissionFields, but only what the card has earned.
std::string MissionFields(const std::vector<MissionRow>& rows)
{
    std::string playable = "[";
    std::string realmode = "[";
    int lastRealMode = 0;
    for (const MissionRow& row : rows) {
        if (!MissionSupportsDifficulty(row.mission, row.difficulty))
            continue;
        if (playable.size() > 1)
            playable += ',';
        playable += "[" + std::to_string(row.mission) + "," + std::to_string(row.difficulty + 1) + ","
            + std::to_string(row.playCount) + "," + std::to_string(row.clearCount) + ","
            + std::to_string(row.rank) + "," + std::to_string(row.totalScore) + ","
            + std::to_string(row.nearStop) + "," + std::to_string(row.perfectStop) + ","
            + std::to_string(row.perfectDouble) + "]";
        // Real mode opens only after a clear on Professional/GO (difficulty 3),
        // and only for missions whose DiagramData actually contains that mode.
        if (row.clearCount > 0 && row.difficulty >= 3
            && MissionSupportsDifficulty(row.mission, kDifficultyCount - 1)
            && row.mission != lastRealMode) {
            if (realmode.size() > 1)
                realmode += ',';
            realmode += std::to_string(row.mission);
            lastRealMode = row.mission;
        }
    }
    return ",\"playable_mission\":" + playable + "],\"playable_realmode\":" + realmode + "]";
}

// gameresult and gamemissionresult carry the mission, the difficulty and the
// score blocks. Anything missing stays zero so a partial body still records.
int GradeIndex(double score, double maximum, bool delayMode = false)
{
    if (maximum <= 0.0 || score <= 0.0) return 0;
    const double ratio = score / maximum;
    // RankRateData: C=40%, B=70%, A=85%, S=95%, SS=100%.
    // RankRateData_DelayTime has separate thresholds and no SS tier.
    if (delayMode) {
        if (ratio >= 0.90) return 4;
        if (ratio >= 0.80) return 3;
        if (ratio >= 0.60) return 2;
        if (ratio >= 0.35) return 1;
        return 0;
    }
    if (ratio >= 1.0) return 5;
    if (ratio >= 0.95) return 4;
    if (ratio >= 0.85) return 3;
    if (ratio >= 0.70) return 2;
    if (ratio >= 0.40) return 1;
    return 0;
}

int NormalizeDifficulty(int difficulty)
{
    return (difficulty >= 1 && difficulty <= kDifficultyCount)
        ? difficulty - 1 : difficulty;
}

double MissionClearRate(int mission, int difficulty)
{
    // MissionClearData contains explicit overrides for tutorial mission 1.
    if (mission == 1 && difficulty >= 0 && difficulty <= 2)
        return 0.25;
    static const double rates[] = {0.40, 0.70, 0.85, 0.95};
    return (difficulty >= 0 && difficulty < kDifficultyCount) ? rates[difficulty] : 1.0;
}

bool IsMissionClear(const Fields& fields, int difficulty)
{
    std::string score, maximum;
    if (!JsonExtract(fields.body, "score", score) ||
        !JsonExtract(fields.body, "max_score", maximum))
        return false;
    const double total = static_cast<double>(JsonInt(JsonLookup(score, "Total"), 0));
    const double maxTotal = static_cast<double>(JsonInt(JsonLookup(maximum, "Total"), 0));
    if (maxTotal <= 0.0 || total <= 0.0)
        return false;
    const int localDifficulty = difficulty >= 0 ? difficulty : NormalizeDifficulty(fields.difficulty);
    return total / maxTotal >= MissionClearRate(fields.missionId, localDifficulty);
}

bool IsMissionClear(const Fields& fields)
{
    return IsMissionClear(fields, NormalizeDifficulty(fields.difficulty));
}

void ResultStopFlags(const Fields& fields, bool& nearStop, bool& perfectStop, bool& perfectDouble)
{
    nearStop = false;
    perfectStop = false;
    perfectDouble = false;
    std::string stats;
    if (!JsonExtract(fields.body, "stat_data", stats))
        return;
    nearStop = JsonInt(JsonLookup(stats, "near_stop"), 0) != 0;
    perfectStop = JsonInt(JsonLookup(stats, "perfect_stop"), 0) != 0;
    perfectDouble = JsonInt(JsonLookup(stats, "perfect_double"), 0) != 0;
}

std::string MeisterObject(const PlayerRow& player)
{
    return std::string("{\"meister_rank\":") + std::to_string(player.meisterRank)
        + ",\"wappen\":[],\"limited_open\":[],\"event\":[]"
        + ",\"condition_1\":" + std::to_string(player.meisterCondition1)
        + ",\"condition_2\":" + std::to_string(player.meisterCondition2)
        + ",\"condition_3\":" + std::to_string(player.meisterCondition3)
        + ",\"condition_4\":" + std::to_string(player.meisterCondition4)
        + ",\"condition_5\":" + std::to_string(player.meisterCondition5) + "}";
}

const char* GradeName(int grade)
{
    static const char* names[] = {"D", "C", "B", "A", "S", "SS"};
    return names[grade < 0 ? 0 : (grade > 5 ? 5 : grade)];
}

int MeisterReward(const Fields& fields)
{
    static const int base[] = {5, 10, 20, 35, 60, 100};
    const int grade = ResultGrade(fields);
    std::string stats;
    int bonus = (fields.difficulty > 0 ? fields.difficulty * 5 : 0);
    if (JsonExtract(fields.body, "stat_data", stats)) {
        if (JsonInt(JsonLookup(stats, "perfect_stop"), 0)) bonus += 5;
        if (JsonInt(JsonLookup(stats, "perfect_double"), 0)) bonus += 10;
    }
    return base[grade] + bonus;
}

int ResultGrade(const Fields& fields)
{
    std::string score, maximum;
    if (!JsonExtract(fields.body, "score", score) ||
        !JsonExtract(fields.body, "max_score", maximum))
        return 0;
    return GradeIndex(JsonInt(JsonLookup(score, "Total"), 0),
                      JsonInt(JsonLookup(maximum, "Total"), 0),
                      fields.missionId == 3);
}

std::string ResultRankJson(const Fields& fields, bool mission)
{
    std::string score, maximum;
    JsonExtract(fields.body, "score", score);
    JsonExtract(fields.body, "max_score", maximum);
    const char* keys[] = {"StopPoint", "ArrivalTime", "SafetyOperation",
                          "SpeedRegulation", "TechnicalSkill"};
    std::string out = "{";
    for (int i = 0; i < 5; ++i) {
        if (i) out += ',';
        const int grade = GradeIndex(JsonInt(JsonLookup(score, keys[i]), 0),
                                     JsonInt(JsonLookup(maximum, keys[i]), 0),
                                     fields.missionId == 3);
        out += std::string("\"") + keys[i] + "\":\"" + GradeName(grade) + "\"";
    }
    if (mission)
        out += ",\"DelayRecoveryTime\":\"D\"";
    const int total = GradeIndex(JsonInt(JsonLookup(score, "Total"), 0),
                                 JsonInt(JsonLookup(maximum, "Total"), 0),
                                 fields.missionId == 3);
    out += std::string(",\"Total\":\"") + GradeName(total) + "\"}";
    return out;
}

MissionRow MissionResultFromBody(const Fields& fields)
{
    MissionRow row;
    row.mission = fields.missionId;
    row.difficulty = fields.difficulty;
    row.rank = ResultGrade(fields) + 1;
    std::string block;
    if (JsonExtract(fields.body, "score", block))
        row.totalScore = JsonInt(JsonLookup(block, "Total"), 0);
    if (JsonExtract(fields.body, "stat_data", block)) {
        row.nearStop = JsonInt(JsonLookup(block, "near_stop"), 0) ? 1 : 0;
        row.perfectStop = JsonInt(JsonLookup(block, "perfect_stop"), 0) ? 1 : 0;
        row.perfectDouble = JsonInt(JsonLookup(block, "perfect_double"), 0) ? 1 : 0;
    }
    return row;
}

struct UnlockOutcome {
    bool openHigh = false;
    bool clMission = false;
};

// The arcade rule: a clear opens the next difficulty of the mission just
// driven and the next mission on the same line. Both are stored on the card,
// so the next login hands out exactly those rows.
UnlockOutcome RecordFinishedMission(ContentDb& db, const Fields& fields, const ServerOptions& options)
{
    UnlockOutcome outcome;
    if (fields.playerId <= 0 || fields.missionId <= 0 || fields.difficulty < 0)
        return outcome;

    // The cabinet sends difficulty as 1..4. SQLite and the player profile
    // store it as 0..3. Normalize BEFORE looking up an existing row; the old
    // adjacent-row fallback could silently write a score into the next
    // difficulty (e.g. wire difficulty 1 was matched to stored difficulty 2).
    const int difficulty = (fields.difficulty >= 1 && fields.difficulty <= kDifficultyCount)
        ? fields.difficulty - 1 : fields.difficulty;
    const std::vector<MissionRow> rows = db.Missions(fields.playerId);
    const bool lineWasReleased = options.unlockAll || std::any_of(
        rows.begin(), rows.end(), [&](const MissionRow& row) {
            return LineOfMission(row.mission) == LineOfMission(fields.missionId);
        });
    const bool matched = difficulty >= 0 && difficulty < kDifficultyCount
        && CatalogContains(fields.missionId)
        && MissionSupportsDifficulty(fields.missionId, difficulty)
        && lineWasReleased;
    // Never create progress for an unknown mission or a line that was not
    // released on this card.
    if (!matched)
        return outcome;

    MissionRow result = MissionResultFromBody(fields);
    result.difficulty = difficulty;
    // Only C or better advances the card. D still records the play and score.
    const bool cleared = IsMissionClear(fields, difficulty);
    db.RecordMissionResult(fields.playerId, result, cleared);
    // UnlockAll controls visibility, not persistence. A successful clear must
    // still save the next supported difficulty so progress survives when
    // UnlockAll is later disabled.
    if (!cleared)
        return outcome;

    const int nextDifficulty = NextSupportedDifficulty(fields.missionId, difficulty);
    if (nextDifficulty >= 0)
        outcome.openHigh = db.UnlockMission(fields.playerId, fields.missionId, nextDifficulty);

    const int next = NextMissionOnLine(fields.missionId);
    if (next > 0) {
        bool added = db.UnlockMission(fields.playerId, next, 0);
        if (difficulty > 0)
            added = db.UnlockMission(fields.playerId, next, difficulty) || added;
        outcome.clMission = added;
    }
    return outcome;
}

std::string RankingJson(const std::vector<RankRow>& rows, bool includeReward)
{
    int64_t startAt = 1767225600000LL;
    int64_t endAt = 1798675200000LL;
    int64_t updateAt = startAt;
    if (!rows.empty()) {
        startAt = rows.front().startAt;
        endAt = rows.front().endAt;
        updateAt = rows.front().updateAt;
    }
    // start_at / end_at / update_at are strings. Ranking entry numbers are JSON numbers.
    // rank, title_type, title_rarity, title_train_line, and mode are adjusted by the client.
    std::string body = std::string("{\"start_at\":\"") + std::to_string(startAt)
        + "\",\"end_at\":\"" + std::to_string(endAt)
        + "\",\"update_at\":\"" + std::to_string(updateAt) + "\",\"ranking\":[";
    for (size_t n = 0; n < rows.size(); ++n) {
        const RankRow& row = rows[n];
        if (n)
            body += ',';
        const int wireRank = row.rank > 0 ? row.rank - 1 : 0;
        body += std::string("{\"rank\":") + std::to_string(wireRank)
            + ",\"player_id\":" + std::to_string(row.playerId)
            + ",\"name\":\"" + JsonEscape(row.name) + "\""
            + ",\"title_name\":\"" + JsonEscape(row.titleName) + "\""
            + ",\"title_type\":" + std::to_string(row.titleType + 1)
            + ",\"title_category\":" + std::to_string(row.titleCategory)
            + ",\"title_rarity\":" + std::to_string(row.titleRarity + 1)
            + ",\"title_train_line\":" + std::to_string(row.titleTrainLine + 1)
            + ",\"title_ruby\":\"" + JsonEscape(row.titleRuby) + "\""
            + ",\"title_year\":" + std::to_string(row.titleYear)
            + ",\"mode\":" + std::to_string(row.mode + 1)
            + ",\"value\":" + std::to_string(row.value)
            + ",\"store_name\":\"" + JsonEscape(row.storeName) + "\"}";
    }
    body += ']';
    if (includeReward)
        body += ",\"ranking_reward\":[]";
    body += '}';
    return body;
}

std::string InitJson()
{
    return "{\"game_version\":\"5.80.02\",\"web_point_limit\":99999,"
           "\"rank_border\":{\"D\":0,\"C\":100,\"B\":500,\"A\":1000,\"S\":5000,\"SS\":10000}}";
}

std::string Lower(std::string text)
{
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

std::string CommandFromPath(const std::string& path)
{
    const size_t marker = path.find(kApiMarker);
    if (marker == std::string::npos)
        return {};
    std::string rest = path.substr(marker + std::strlen(kApiMarker));
    const size_t query = rest.find('?');
    if (query != std::string::npos)
        rest.resize(query);
    while (!rest.empty() && rest.front() == '/')
        rest.erase(rest.begin());
    while (!rest.empty() && rest.back() == '/')
        rest.pop_back();
    const size_t slash = rest.find('/');
    if (slash != std::string::npos)
        rest.resize(slash);
    return Lower(rest);
}

bool UnderApi(const std::string& path)
{
    return path.find(kApiMarker) != std::string::npos;
}

std::string InventoryJson(ContentDb& db, const PlayerRow& player)
{
    return std::string("{\"meister_point\":") + std::to_string(player.meisterPoint)
        + ",\"badge_list\":" + CountArray(db.Owned(player.id, "badge"))
        + ",\"wappen_list\":" + CountArray(db.Owned(player.id, "wappen"))
        + ",\"mission_ticket\":" + CountArray(db.Owned(player.id, "mission_ticket")) + "}";
}

bool IsRegisterableCard(const std::string& code)
{
    if (code.size() != 16)
        return false;
    if (code.compare(0, 3, "707") != 0 && code.compare(0, 3, "709") != 0)
        return false;
    for (char ch : code) {
        const bool digit = ch >= '0' && ch <= '9';
        const bool upper = ch >= 'A' && ch <= 'Z';
        if (!digit && !upper)
            return false;
    }
    return true;
}

bool IsRawCommand(const std::string& command)
{
    return command == "getpicture" || command == "getpicturelist" || command == "postpicture"
        || command == "discontinuation";
}

const char* kRunRank =
    "{\"StopPoint\":\"A\",\"ArrivalTime\":\"A\",\"SafetyOperation\":\"A\","
    "\"SpeedRegulation\":\"A\",\"TechnicalSkill\":\"A\",\"Total\":\"A\"}";

const char* kMissionRank =
    "{\"StopPoint\":\"A\",\"ArrivalTime\":\"A\",\"SafetyOperation\":\"A\","
    "\"SpeedRegulation\":\"A\",\"TechnicalSkill\":\"A\",\"DelayRecoveryTime\":\"A\",\"Total\":\"A\"}";

const char* kMissionClear =
    "{\"StopPoint\":false,\"ArrivalTime\":false,\"SafetyOperation\":false,"
    "\"SpeedRegulation\":false,\"TechnicalSkill\":false,\"DelayRecoveryTime\":false,\"Total\":false}";

std::string GameResultJson(const Fields& fields)
{
    const bool cleared = IsMissionClear(fields);
    return std::string("{\"rank\":") + ResultRankJson(fields, false)
        + ",\"clear_flag\":" + (cleared ? "true}" : "false}");
}

std::string MissionResultJson(const Fields& fields, bool openHigh, bool clMission)
{
    return std::string("{\"rank\":") + ResultRankJson(fields, true) + ",\"clear\":" + kMissionClear
        + ",\"open_high\":" + (openHigh ? "true" : "false")
        + ",\"cl_mission\":" + (clMission ? "true" : "false") + "}";
}

std::string OperationRewardJson(const Fields& fields, int totalMeisterPoint)
{
    // UHttp_TotalResult::StateCompleted reads these exact snake_case keys
    // from inside operation_reward. The previous camelCase-only object was
    // silently ignored by the cabinet's JSON parser, leaving every GMP row
    // at its default zero value.
    static const int base[] = {5, 10, 20, 35, 60, 100};
    const int grade = ResultGrade(fields);
    const int clearGmp = base[grade];
    // TotalGmp is the reward for this play, not the player's lifetime total.
    // MeisterReward includes the supported performance bonuses.
    const int total = MeisterReward(fields);
    const int difficultyBonus = total - clearGmp;
    return std::string("{\"star\":0")
        + ",\"stop_point\":0"
        + ",\"arrival_time\":0"
        + ",\"ecological_drive\":0"
        + ",\"near_stop\":0"
        + ",\"perfect_stop\":0"
        + ",\"perfect_double\":0"
        + ",\"update_high_score\":0"
        + ",\"clear\":" + std::to_string(clearGmp)
        + ",\"ratio\":1.0"
        + ",\"total_meister_point\":" + std::to_string(totalMeisterPoint)
        // Keep the earlier diagnostic fields as harmless compatibility data.
        + ",\"ATotalGmp\":" + std::to_string(total)
        + ",\"DifficultyBonus\":" + std::to_string(difficultyBonus)
        + ",\"ClearGmp\":" + std::to_string(clearGmp)
        + ",\"HighScoreUpdatedGmp\":0"
        + ",\"PerfectDoubleGmp\":0"
        + ",\"PerfectStopGmp\":0"
        + ",\"NearStopGmp\":0"
        + ",\"EcologicalDriveGmp\":0"
        + ",\"ArrivalTimeGmp\":0"
        + ",\"StopPointGmp\":0"
        + ",\"TotalStarGmp\":0}";
}

std::string GameTotalJson(ContentDb& db, const Fields& fields, int previousMeisterRank)
{
    // The total-result parser consumes operation_reward (ResultGmpData),
    // cumulative GMP and the current Meister state. Keep these in one response
    // so the in-game result panel and rank UI refresh without a new card swipe.
    const PlayerRow player = db.PlayerById(fields.playerId);
    const bool cleared = IsMissionClear(fields);
    const int meisterRank = player.meisterRank;
    return std::string("{\"rank\":") + ResultRankJson(fields, false)
        + ",\"clear_flag\":" + (cleared ? "true" : "false")
        + ",\"high_score\":false,\"realmode\":false,\"change_title\":false"
        + ",\"driver_rank\":0,\"exp_mileage\":" + std::to_string(player.mileage)
        + ",\"operation_reward\":" + OperationRewardJson(fields, MeisterReward(fields))
        + ",\"meister_point\":" + std::to_string(player.meisterPoint)
        + ",\"total_meister_point\":" + std::to_string(player.totalMeisterPoint)
        + ",\"prev_meister_rank\":" + std::to_string(previousMeisterRank)
        + ",\"meister_rank\":" + std::to_string(meisterRank)
        + ",\"meister\":" + MeisterObject(player)
        + ",\"meister_rankup_reward\":[]"
        + ",\"meister_rank_up\":" + (meisterRank < previousMeisterRank ? "true}" : "false}");
}

std::string StartPlayingJson(ContentDb& db, int64_t playerId)
{
    const PlayerRow player = db.PlayerById(playerId);
    return std::string("{\"prev_meister_rank\":") + std::to_string(player.meisterRank)
        + ",\"operation_reward\":{\"star\":0,\"stop_point\":0,\"arrival_time\":0,"
        + "\"ecological_drive\":0,\"near_stop\":0,\"perfect_stop\":0,\"perfect_double\":0,"
        + "\"update_high_score\":0,\"clear\":0,\"ratio\":1.0,"
        + "\"total_meister_point\":" + std::to_string(player.totalMeisterPoint)
        + ",\"ATotalGmp\":0,\"DifficultyBonus\":0,\"ClearGmp\":0,"
        + "\"HighScoreUpdatedGmp\":0,\"PerfectDoubleGmp\":0,\"PerfectStopGmp\":0,"
        + "\"NearStopGmp\":0,\"EcologicalDriveGmp\":0,\"ArrivalTimeGmp\":0,"
        + "\"StopPointGmp\":0,\"TotalStarGmp\":0}"
        + ",\"meister_point\":" + std::to_string(player.meisterPoint)
        + ",\"total_meister_point\":" + std::to_string(player.totalMeisterPoint)
        + ",\"meister_rank\":" + std::to_string(player.meisterRank)
        + ",\"meister\":" + MeisterObject(player)
        + ",\"meister_rankup_reward\":[]"
        + ",\"meister_rank_up\":false}";
}

std::string RawOrResult(ContentDb& db, int64_t playerId, const std::string& command)
{
    const std::string stored = db.LoadCommandBody(playerId, command);
    size_t begin = 0;
    JsonSkipWs(stored, begin);
    if (begin < stored.size() && (stored[begin] == '{' || stored[begin] == '['))
        return stored;
    return "{\"result\":1}";
}

std::string Dispatch(ContentDb& db, const std::string& command, const Fields& fields, const ServerOptions& options)
{
    if (command == "ping")
        return "{\"result\":1}";
    if (command == "init")
        return InitJson();
    if (command.empty() || command == "login" || command == "relogin" || command == "logout") {
        if (command == "login" || command == "relogin") {
            if (fields.hasChangeCustomize)
                db.SetCustomizeFlag(fields.playerId, fields.changeCustomize);
            db.TouchLogin(fields.playerId);
            if (options.unlockAll) {
                if (options.meisterPointTopUp)
                    db.TopUpMeisterPoint(fields.playerId, kUnlockedMeisterPoint);
                return PlayerJson(db, db.PlayerById(fields.playerId), true, UnlockedMissionFields(db.Missions(fields.playerId)));
            }
            // A card with no missions yet starts on the beginner set.
            db.SeedStarterMissions(fields.playerId);
            return PlayerJson(db, db.PlayerById(fields.playerId), true,
                              MissionFields(db.Missions(fields.playerId)));
        }
        return PlayerJson(db, db.PlayerById(fields.playerId), true);
    }
    if (command == "mission") {
        // The cabinet's built-in MissionData already contains the full line
        // catalog and its localized station strings. Return a successful,
        // deliberately empty overlay: version.dll's ApplyMissionData hook
        // ignores an incoming zero-row table and preserves those built-in
        // rows. Declining the request makes the card's mission refresh fail;

        return "{\"mission_value\":[]}";
    }
    if (command == "machineunlock") {
        // CardUpdateType 40 (machine_unlock). The game marks the cabinet
        // unlocked when the request does not fail (sub_140211B20).
        return "{\"result\":1}";
    }
    if (command == "addcredit" || command == "insertcredit") {
        const int creditDelta = fields.hasCredit ? fields.creditNum : 0;
        const int serviceDelta = fields.hasService ? fields.serviceCredit : 0;
        return PlayerJson(db, db.AddCredit(fields.playerId, creditDelta, serviceDelta, fields.card), true);
    }
    if (command == "purchasepoint") {
        const int delta = fields.hasWebPoint ? fields.webPointDelta : 0;
        const PlayerRow player = db.PurchasePoint(fields.playerId, delta);
        return std::string("{\"web_point\":") + std::to_string(player.webPoint)
            + ",\"total_web_point\":" + std::to_string(player.totalWebPoint) + "}";
    }
    if (command == "shopinitialize") {
        const std::vector<ShopLine> lines = db.Shop();
        return std::string("{\"badge\":") + ShopCategoryObject(lines, "badge")
            + ",\"wappen\":" + ShopCategoryObject(lines, "wappen")
            + ",\"mission_ticket\":" + ShopCategoryObject(lines, "mission_ticket") + "}";
    }
    if (command == "iteminitialize") {
        // ApplyWappenData / ApplyWappenSetData (sub_1402000F0) merge entries over
        // the game's own tables, so empty lists keep the game's names and texts.
        return "{\"mission_ticket\":[],\"wappen\":[],\"wappen_set\":[]}";
    }
    if (command == "purchaseshopitem") {
        bool bought = false;
        const int num = fields.hasNum ? fields.num : 1;
        const PlayerRow player = db.PurchaseItem(fields.playerId, fields.lineupId, num, bought);
        (void)bought;
        return InventoryJson(db, player);
    }
    if (command == "playerbadge") {
        std::string badgeRaw;
        const bool hasBadge = JsonExtract(fields.body, "badge", badgeRaw);
        db.SetBadges(fields.playerId, ParseBadges(fields.body), hasBadge, fields.wappenReset);
        const PlayerRow player = db.PlayerById(fields.playerId);
        return std::string("{\"badge\":") + BadgeArray(db.Badges(player.id))
            + ",\"wappen\":" + WappenArray(db.Wappens(player.id)) + "}";
    }
    if (command == "playerwappen") {
        std::string raw;
        if (JsonExtract(fields.body, "wappen", raw))
            db.SetWappens(fields.playerId, ParseWappens(fields.body));
        const PlayerRow player = db.PlayerById(fields.playerId);
        return std::string("{\"wappen\":") + WappenArray(db.Wappens(player.id)) + "}";
    }
    if (command == "config") {
        bool present = false;
        const SoundConfig sound = ParseSound(fields.body, present);
        if (present)
            db.SetSound(fields.playerId, sound);
        const PlayerRow player = db.PlayerById(fields.playerId);
        return std::string("{\"sound_config\":") + SoundObject(player) + "}";
    }
    if (command == "startplaying" || command == "start_playing") {
        const std::string response = StartPlayingJson(db, fields.playerId);
        db.SaveCommandBody(fields.playerId, "response_startplaying", response);
        return response;
    }
    if (command == "gamestart")
        return PlayerJson(db, db.GameStart(fields.playerId), true);
    if (command == "gameresult" || command == "gameover" || command == "result") {
        // gameresult is a per-stage payload. The task score shown in the
        // mission menu is the final aggregate from gametotalresult; recording
        // this stage subtotal here caused the stored score to disagree with
        // the total shown at settlement.
        db.ApplyProgress(fields.playerId, fields.body);
        db.SaveCommandBody(fields.playerId, command, fields.body);
        if (command == "gameresult")
            return GameResultJson(fields);
        return PlayerJson(db, db.PlayerById(fields.playerId), true);
    }
    if (command == "gametotalresult" || command == "totalresult") {
        const PlayerRow before = db.PlayerById(fields.playerId);
        const int previousRank = before.meisterRank;
        if (command == "gametotalresult")
            RecordFinishedMission(db, fields, options);
        db.ApplyProgress(fields.playerId, fields.body);
        if (command == "gametotalresult") {
            // Some client builds omit playlog_id from the settlement body.
            // GameStart has already advanced the persisted playlog id, so use
            // that stable per-run id as the idempotency key in that case.
            const int64_t awardPlaylogId = fields.playlogId > 0
                ? fields.playlogId : before.playlogId;
            bool nearStop = false, perfectStop = false, perfectDouble = false;
            ResultStopFlags(fields, nearStop, perfectStop, perfectDouble);
            db.AwardMeisterPoints(fields.playerId, awardPlaylogId, MeisterReward(fields),
                                  ResultGrade(fields), IsMissionClear(fields),
                                  nearStop, perfectStop, perfectDouble);
        }
        db.SaveCommandBody(fields.playerId, command, fields.body);
        if (command == "gametotalresult") {
            const std::string response = GameTotalJson(db, fields, previousRank);
            // Preserve the exact wire response in SQLite so a later diagnostic
            // upload can distinguish server generation from client parsing.
            db.SaveCommandBody(fields.playerId, "response_gametotalresult", response);
            return response;
        }
        return PlayerJson(db, db.PlayerById(fields.playerId), true);
    }
    if (command == "playend") {
        db.ApplyProgress(fields.playerId, fields.body);
        db.SaveCommandBody(fields.playerId, command, fields.body);
        return "{\"voice\":0,\"priority\":0}";
    }
    if (command == "gamemissionresult") {
        const UnlockOutcome outcome = RecordFinishedMission(db, fields, options);
        db.ApplyProgress(fields.playerId, fields.body);
        db.SaveCommandBody(fields.playerId, command, fields.body);
        return MissionResultJson(fields, outcome.openHigh, outcome.clMission);
    }
    if (command == "getmissionranking" || command == "ranking" || command == "getstoremileageranking"
        || command == "ranking_reward") {
        const int count = fields.hasCount ? fields.count : (command == "getstoremileageranking" ? 20 : 0);
        return RankingJson(db.Leaderboard(command, fields.offset, count), command == "ranking_reward");
    }
    if (command == "selectcard" || command == "select_card" || command == "cardselect"
        || command == "card_select") {
        // A new 16-character 707/709 code is registered here. Other unknown codes stay exist:false.
        const PlayerRow player = db.SelectCard(fields.card, IsRegisterableCard(fields.card));
        return PlayerJson(db, player, player.found);
    }
    if (command == "registercard" || command == "register_card" || command == "cardregister"
        || command == "reissuecard" || command == "cardunlock") {
        // NESYS CARD_INSERT carries the new player's document next to card_id.
        const PlayerRow player = db.SelectCard(fields.card.empty() ? "0123456789ABCDEF" : fields.card, true);
        if (player.found)
            db.ApplyProgress(player.id, fields.body);
        return PlayerJson(db, db.PlayerById(player.id), player.found);
    }
    if (command == "photo" || command.rfind("photo", 0) == 0)
        return "{\"result\":1}";
    if (IsRawCommand(command)) {
        db.ApplyProgress(fields.playerId, fields.body);
        if (!fields.body.empty() && fields.body.find('{') != std::string::npos)
            db.SaveCommandBody(fields.playerId, command, fields.body);
        return RawOrResult(db, fields.playerId, command);
    }
    // Confirmed commands are handled above. Anything else under the API prefix
    // still returns an object so the client does not treat the route as a 404.
    return "{\"result\":1}";
}

// NESYS card requests name the card, not the player. Commands that act on a
// player without naming one use the player that owns that card.
void ResolveCardPlayer(ContentDb& db, Fields& fields)
{
    if (fields.hasPlayerId || fields.card.empty())
        return;
    const PlayerRow player = db.SelectCard(fields.card, false);
    if (!player.found)
        return;
    fields.playerId = player.id;
    fields.hasPlayerId = true;
}

bool SendAll(SOCKET socket, const char* data, int size)
{
    int sent = 0;
    while (sent < size) {
        const int n = send(socket, data + sent, size - sent, 0);
        if (n <= 0)
            return false;
        sent += n;
    }
    return true;
}

void Reply(SOCKET socket, int status, const char* reason, const std::string& body)
{
    const std::string head = std::string("HTTP/1.1 ") + std::to_string(status) + " " + reason
        + "\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: "
        + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    SendAll(socket, head.data(), static_cast<int>(head.size()));
}

bool RecvRequest(SOCKET socket, std::string& method, std::string& path, std::string& body)
{
    std::string data;
    char buf[4096];
    while (data.find("\r\n\r\n") == std::string::npos) {
        if (data.size() > 65536)
            return false;
        const int n = recv(socket, buf, sizeof(buf), 0);
        if (n <= 0)
            return false;
        data.append(buf, n);
    }
    const size_t headerEnd = data.find("\r\n\r\n");
    const std::string head = data.substr(0, headerEnd);
    body = data.substr(headerEnd + 4);
    const size_t lineEnd = head.find("\r\n");
    const std::string requestLine = head.substr(0, lineEnd);
    const size_t sp1 = requestLine.find(' ');
    const size_t sp2 = requestLine.find(' ', sp1 == std::string::npos ? 0 : sp1 + 1);
    if (sp1 == std::string::npos || sp2 == std::string::npos)
        return false;
    method = requestLine.substr(0, sp1);
    path = requestLine.substr(sp1 + 1, sp2 - sp1 - 1);

    int contentLength = 0;
    size_t scan = 0;
    while (scan < head.size()) {
        size_t end = head.find("\r\n", scan);
        if (end == std::string::npos)
            end = head.size();
        const std::string line = head.substr(scan, end - scan);
        scan = end + 2;
        const std::string lower = Lower(line);
        const std::string prefix = "content-length:";
        if (lower.rfind(prefix, 0) == 0)
            contentLength = std::atoi(Trim(line.substr(prefix.size())).c_str());
    }
    if (contentLength < 0)
        contentLength = 0;
    if (contentLength > 1024 * 1024)
        contentLength = 1024 * 1024;
    while (static_cast<int>(body.size()) < contentLength) {
        const int n = recv(socket, buf, sizeof(buf), 0);
        if (n <= 0)
            break;
        body.append(buf, n);
    }
    if (static_cast<int>(body.size()) > contentLength)
        body.resize(static_cast<size_t>(contentLength));
    return true;
}

int Serve(ContentDb& db, int port, const ServerOptions& options)
{
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) {
        std::cerr << "socket() failed\n";
        return 1;
    }
    BOOL exclusive = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::cerr << "bind 127.0.0.1:" << port << " failed\n";
        closesocket(listener);
        return 1;
    }
    sockaddr_in bound{};
    int boundLen = sizeof(bound);
    if (getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &boundLen) != 0
        || bound.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
        std::cerr << "Refusing non-loopback content bind\n";
        closesocket(listener);
        return 1;
    }
    if (listen(listener, 8) != 0) {
        std::cerr << "listen failed\n";
        closesocket(listener);
        return 1;
    }
    std::cout << "ddgac-content listening on 127.0.0.1:" << port << "\n" << std::flush;

    for (;;) {
        SOCKET client = accept(listener, nullptr, nullptr);
        if (client == INVALID_SOCKET)
            continue;
        DWORD timeout = 5000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        std::string method;
        std::string path;
        std::string body;
        if (!RecvRequest(client, method, path, body)) {
            closesocket(client);
            continue;
        }
        const size_t query = path.find('?');
        const std::string pathOnly = query == std::string::npos ? path : path.substr(0, query);
        if (!UnderApi(pathOnly)) {
            Reply(client, 404, "Not Found", "{\"result\":0}");
            std::cout << method << " " << pathOnly << " 404\n" << std::flush;
            closesocket(client);
            continue;
        }
        const std::string command = CommandFromPath(pathOnly);
        // The game reads the first body line as the result code (1 is success,
        // sub_140239800) and parses the JSON after it.
        Fields fields = ParseFields(body);
        ResolveCardPlayer(db, fields);
        try {
            Reply(client, 200, "OK", kResultLine + Dispatch(db, command, fields, options));
            std::cout << method << " " << pathOnly << " 200\n" << std::flush;
        } catch (const std::exception& error) {
            Reply(client, 200, "OK", kDeclinedResultLine + "{\"result\":0}");
            std::cerr << method << " " << pathOnly << " rejected: " << error.what() << "\n" << std::flush;
        }
        closesocket(client);
    }
    return 0;
}

} // namespace

int main()
{
    const BaseUrl base = ParseBaseUrl(ReadContentSetting("BaseUrl", "http://127.0.0.1:8750"));
    ServerOptions options;
    options.unlockAll = ReadContentSetting("UnlockAll", "0") == "1";
    options.meisterPointTopUp = ReadContentSetting("MeisterPointTopUp", "0") == "1";
    if (!base.loopback) {
        std::cerr << "Refusing non-loopback content bind (" << base.host << ")\n";
        return 1;
    }

    const std::wstring dbPath = FindDatabasePath();
    std::error_code mkdirError;
    std::filesystem::create_directories(std::filesystem::path(dbPath).parent_path(), mkdirError);
    if (mkdirError) {
        std::cerr << "Could not create the database directory\n";
        return 1;
    }

    ContentDb db;
    if (!db.Open(dbPath)) {
        std::cerr << "Could not open the content database\n";
        return 1;
    }
    std::wcout << L"database " << dbPath << L"\n";
    if (options.unlockAll)
        std::cout << "UnlockAll: every mission, difficulty and real mode is released at login\n";

    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "WSAStartup failed\n";
        return 1;
    }
    const int rc = Serve(db, base.port, options);
    WSACleanup();
    return rc;
}
