#include "CharacterCache.h"
#include "Chat.h"
#include "CommandScript.h"
#include "CoaJourneyProtocol.h"
#include "CoaJourneyRules.h"
#include "Config.h"
#include "DatabaseEnv.h"
#include "GameTime.h"
#include "GlobalScript.h"
#include "Group.h"
#include "GroupReference.h"
#include "GroupScript.h"
#include "Guild.h"
#include "GuildScript.h"
#include "LFGMgr.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerScript.h"
#include "QueryCallback.h"
#include "QuestDef.h"
#include "ScriptMgr.h"
#include "StringFormat.h"
#include "Timer.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "WorldScript.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace
{
    using namespace CoaJourney;

    struct Settings
    {
        bool enabled = false;
        bool chat = true;
        bool playerWhisperText = false;
        bool permanent = true;
        uint32 chatDaysKept = 90;
        uint32 eventsDaysKept = 365;
    };

    Settings settings;
    std::unordered_set<uint32> permanentBots;

    std::mutex botAccountLock;
    std::unordered_set<uint32> botAccounts;

    std::mutex questLock;
    std::vector<QuestWindow> questWindows;

    std::mutex queueLock;
    std::vector<Event> queue;

    std::mutex onlineLock;
    std::unordered_set<uint32> onlinePlayers;

    std::mutex pausedLock;
    std::unordered_set<uint32> pausedPlayers;

    std::mutex spanLock;
    std::unordered_map<uint32, std::unordered_map<uint32, SpanMember>> spans;

    std::array<uint64, 256> totalEvents{};
    uint64 totalPartyRows = 0;
    uint64 totalPairRows = 0;

    int64 Now()
    {
        return GameTime::GetGameTime().count();
    }

    Person PersonOf(Player* player, uint8 role = RoleTookPart)
    {
        Person person;
        person.guid = player->GetGUID().GetCounter();
        person.name = player->GetName();
        person.level = player->GetLevel();
        person.isBot = player->GetSession() && player->GetSession()->IsBot();
        person.permanent = person.isBot && permanentBots.count(person.guid);
        person.role = role;
        return person;
    }

    std::optional<Person> PersonByGuid(uint32 low, uint8 role = RoleTookPart)
    {
        if (!low)
            return std::nullopt;

        ObjectGuid const guid = ObjectGuid::Create<HighGuid::Player>(low);
        if (Player* player = ObjectAccessor::FindConnectedPlayer(guid))
            return PersonOf(player, role);

        CharacterCacheEntry const* cached = sCharacterCache->GetCharacterCacheByGuid(guid);
        if (!cached)
            return std::nullopt;

        Person person;
        person.guid = low;
        person.name = cached->Name;
        person.level = cached->Level;
        {
            std::lock_guard<std::mutex> guard(botAccountLock);
            person.isBot = botAccounts.count(cached->AccountId) > 0;
        }
        person.permanent = person.isBot && permanentBots.count(low);
        person.role = role;
        return person;
    }

    void Locate(Event& event, Player* player)
    {
        event.mapId = static_cast<uint16>(player->GetMapId());
        event.zoneId = static_cast<uint16>(player->GetZoneId());
        event.instanceId = player->GetInstanceId();
    }

    void Enqueue(Event&& event)
    {
        {
            std::lock_guard<std::mutex> guard(pausedLock);
            if (!RemovePeople(event, pausedPlayers, settings.permanent))
                return;
        }

        std::lock_guard<std::mutex> guard(queueLock);
        queue.push_back(std::move(event));
    }

    void DropFromQueue(uint32 low)
    {
        std::unordered_set<uint32> const removed{ low };
        std::lock_guard<std::mutex> guard(queueLock);
        std::vector<Event> kept;
        for (Event& event : queue)
            if (RemovePeople(event, removed, settings.permanent))
                kept.push_back(std::move(event));
        queue.swap(kept);
    }

    void EnqueueIfShared(Event&& event)
    {
        if (ShouldRecord(event, settings.permanent))
            Enqueue(std::move(event));
    }

    std::vector<Person> PeopleOnMap(Map* map)
    {
        std::vector<Person> people;
        for (MapReference const& ref : map->GetPlayers())
            if (Player* player = ref.GetSource())
                if (player->IsInWorld())
                    people.push_back(PersonOf(player));
        return people;
    }

    void LocateOnMap(Event& event, Map* map)
    {
        event.mapId = static_cast<uint16>(map->GetId());
        event.instanceId = map->GetInstanceId();
        for (MapReference const& ref : map->GetPlayers())
        {
            if (Player* player = ref.GetSource())
            {
                event.zoneId = static_cast<uint16>(player->GetZoneId());
                break;
            }
        }
    }

    uint32 EncounterId(DungeonEncounterList const* encounters, EncounterCreditType type, uint32 creditEntry)
    {
        if (!encounters)
            return 0;

        for (DungeonEncounter const* encounter : *encounters)
            if (encounter->creditType == type && encounter->creditEntry == creditEntry && encounter->dbcEntry)
                return encounter->dbcEntry->id;

        return 0;
    }

    void RecordQuest(Player* player, Quest const* quest)
    {
        Group* group = player->GetGroup();
        if (!settings.enabled || !quest || !group)
            return;

        Event completion;
        completion.at = Now();
        completion.kind = KindQuest;
        completion.ref = quest->GetQuestId();
        completion.people.push_back(PersonOf(player));
        Locate(completion, player);

        std::lock_guard<std::mutex> guard(questLock);
        AddQuestCompletion(questWindows, group->GetGUID().GetCounter(), std::move(completion));
    }

    void CloseQuests(bool all)
    {
        std::vector<Event> closed;
        {
            std::lock_guard<std::mutex> guard(questLock);
            closed = CloseQuestWindows(questWindows, Now(), all, settings.permanent);
        }

        for (Event& event : closed)
            Enqueue(std::move(event));
    }

    void RecordGuildEvent(Guild* guild, uint8 logType, uint32 actorLow, uint32 targetLow, uint8 newRank)
    {
        uint8 const kind = GuildKind(logType);
        if (!settings.enabled || !guild || !kind)
            return;

        std::vector<Person> people;
        Player* actor = ObjectAccessor::FindConnectedPlayer(ObjectGuid::Create<HighGuid::Player>(actorLow));
        if (std::optional<Person> person = PersonByGuid(actorLow, RoleDidIt))
            people.push_back(*person);
        if (logType != GuildLogJoin && logType != GuildLogLeave)
            if (std::optional<Person> person = PersonByGuid(targetLow, RoleTarget))
                people.push_back(*person);
        if (std::optional<Person> master = PersonByGuid(guild->GetLeaderGUID().GetCounter()))
            people.push_back(*master);

        uint32 const value = logType == GuildLogUninvite ? 1 : (kind == KindGuildRank ? newRank : 0);
        Event event = Together(kind, std::move(people), Now(), guild->GetId(), value, settings.permanent);
        if (actor)
            Locate(event, actor);
        EnqueueIfShared(std::move(event));
    }

    void RecordChat(Player* speaker, uint8 kind, std::string const& msg, std::vector<Player*> const& others)
    {
        std::vector<Person> people{ PersonOf(speaker, RoleDidIt) };
        for (Player* other : others)
            if (other && other != speaker)
                people.push_back(PersonOf(other, kind == KindWhisper ? RoleTarget : RoleTookPart));

        Event event;
        event.at = Now();
        event.kind = kind;
        event.people = Distinct(std::move(people));
        event.pairs = ChatPairs(event.people, settings.permanent);
        if (!ShouldRecord(event, settings.permanent))
            return;

        if (KeepsText(kind, event.people, settings.playerWhisperText))
            event.text = TruncateUtf8(msg, TextMaxBytes);

        Locate(event, speaker);
        Enqueue(std::move(event));
    }

    bool ChatOn(Player* speaker, uint32 language)
    {
        return settings.enabled && settings.chat && speaker && language != LANG_ADDON;
    }

    std::vector<Player*> PlayersInRange(Player* speaker, float range)
    {
        std::vector<Player*> heard;
        Map* map = speaker->GetMap();
        if (!map)
            return heard;

        for (MapReference const& ref : map->GetPlayers())
        {
            Player* player = ref.GetSource();
            if (player && player != speaker && player->GetSession() && !player->GetSession()->IsBot() &&
                player->IsInWorld() && speaker->IsWithinDistInMap(player, range))
                heard.push_back(player);
        }

        return heard;
    }

    std::vector<Player*> GroupListeners(Player* speaker, Group* group, bool subGroupOnly)
    {
        std::vector<Player*> members;
        if (!group)
            return members;

        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
        {
            Player* member = itr->GetSource();
            if (!member || member == speaker)
                continue;
            if (subGroupOnly && !group->SameSubGroup(speaker, member))
                continue;
            members.push_back(member);
        }

        return members;
    }

    std::vector<Player*> GuildListeners(Player* speaker, uint32 guildId)
    {
        std::vector<uint32> online;
        {
            std::lock_guard<std::mutex> guard(onlineLock);
            online.assign(onlinePlayers.begin(), onlinePlayers.end());
        }

        std::vector<Player*> listeners;
        for (uint32 low : online)
        {
            Player* player = ObjectAccessor::FindConnectedPlayer(ObjectGuid::Create<HighGuid::Player>(low));
            if (player && player != speaker && player->GetGuildId() == guildId)
                listeners.push_back(player);
        }

        return listeners;
    }

    void RecordGroupChat(Player* speaker, uint32 type, std::string const& msg, Group* group)
    {
        if (!group)
            return;

        switch (type)
        {
            case CHAT_MSG_PARTY:
            case CHAT_MSG_PARTY_LEADER:
                RecordChat(speaker, KindParty, msg, GroupListeners(speaker, group, group->isRaidGroup()));
                break;
            case CHAT_MSG_RAID:
            case CHAT_MSG_RAID_LEADER:
            case CHAT_MSG_RAID_WARNING:
                RecordChat(speaker, KindRaid, msg, GroupListeners(speaker, group, false));
                break;
            default:
                break;
        }
    }

    void RecordGuildChat(Player* speaker, uint32 type, std::string const& msg)
    {
        if (type == CHAT_MSG_GUILD && speaker->GetGuildId())
            RecordChat(speaker, KindGuildChat, msg, GuildListeners(speaker, speaker->GetGuildId()));
    }

    void StartSpan(Group* group, Player* player)
    {
        if (!settings.enabled || !group || !player)
            return;

        SpanMember member{ PersonOf(player), Now() };
        std::lock_guard<std::mutex> guard(spanLock);
        spans[group->GetGUID().GetCounter()].try_emplace(member.person.guid, std::move(member));
    }

    void FinishSpans(std::vector<SpanMember> const& leavers, std::vector<SpanMember> const& stayers)
    {
        if (leavers.empty())
            return;

        std::optional<Event> event = EndSpans(leavers, stayers, Now(), settings.permanent);
        if (!event || !ShouldRecord(*event, settings.permanent))
            return;

        for (SpanMember const& leaver : leavers)
        {
            if (Player* player = ObjectAccessor::FindConnectedPlayer(ObjectGuid::Create<HighGuid::Player>(
                    leaver.person.guid)))
            {
                Locate(*event, player);
                break;
            }
        }

        Enqueue(std::move(*event));
    }

    void EndGroupSpans(uint32 groupLow, std::unordered_set<uint32> const& leaving, bool everyone)
    {
        std::vector<SpanMember> leavers;
        std::vector<SpanMember> stayers;
        {
            std::lock_guard<std::mutex> guard(spanLock);
            auto group = spans.find(groupLow);
            if (group == spans.end())
                return;

            for (auto member = group->second.begin(); member != group->second.end();)
            {
                if (everyone || leaving.count(member->first))
                {
                    leavers.push_back(std::move(member->second));
                    member = group->second.erase(member);
                }
                else
                {
                    stayers.push_back(member->second);
                    ++member;
                }
            }

            if (group->second.empty())
                spans.erase(group);
        }

        FinishSpans(leavers, stayers);
    }

    void EndMemberSpans(uint32 memberLow)
    {
        std::vector<uint32> groups;
        {
            std::lock_guard<std::mutex> guard(spanLock);
            for (auto const& [groupLow, members] : spans)
                if (members.count(memberLow))
                    groups.push_back(groupLow);
        }

        for (uint32 groupLow : groups)
            EndGroupSpans(groupLow, { memberLow }, false);
    }

    void EndAllSpans()
    {
        std::vector<uint32> groups;
        {
            std::lock_guard<std::mutex> guard(spanLock);
            for (auto const& [groupLow, members] : spans)
                groups.push_back(groupLow);
        }

        for (uint32 groupLow : groups)
            EndGroupSpans(groupLow, {}, true);
    }

    std::string Quoted(std::string text)
    {
        CharacterDatabase.EscapeString(text);
        return "'" + text + "'";
    }

    void AppendEventRows(CharacterDatabaseTransaction& trans, Event const& event)
    {
        trans->Append(Acore::StringFormat("INSERT INTO `journey_event` (`at`, `kind`, `map_id`, `zone_id`, "
            "`instance_id`, `ref`, `value`, `text`, `keep`) VALUES (FROM_UNIXTIME({}), {}, {}, {}, {}, {}, {}, {}, {})",
            event.at, event.kind, event.mapId, event.zoneId, event.instanceId, event.ref, event.value,
            event.text ? Quoted(*event.text) : std::string("NULL"), event.keep ? 1 : 0));

        std::string party;
        for (Person const& person : event.people)
        {
            party += party.empty() ? "" : ", ";
            party += Acore::StringFormat("(LAST_INSERT_ID(), {}, {}, {}, {}, {})", person.guid, person.role,
                person.isBot ? 1 : 0, Quoted(person.name), person.level);
        }
        trans->Append("INSERT INTO `journey_party` (`event_id`, `guid`, `role`, `is_bot`, `name`, `level`) VALUES " +
            party);
    }

    void AppendEvent(CharacterDatabaseTransaction& trans, Event const& event)
    {
        AppendEventRows(trans, event);

        char const* firstColumn = FirstTogetherColumn(event.kind);
        std::string const firstTogether = firstColumn ? Acore::StringFormat(" AND `{}` > 0", firstColumn) : "";
        std::string unmet;
        std::string pairs;
        for (PairDelta const& pair : event.pairs)
        {
            Person const& owner = event.people[pair.owner];
            Person const& other = event.people[pair.other];
            unmet += unmet.empty() ? "" : " OR ";
            unmet += Acore::StringFormat("NOT EXISTS (SELECT 1 FROM `journey_pair` WHERE `guid` = {} AND "
                "`other_guid` = {}{})", owner.guid, other.guid, firstTogether);
            pairs += pairs.empty() ? "" : ", ";
            pairs += Acore::StringFormat("({}, {}, {}, FROM_UNIXTIME({}), FROM_UNIXTIME({}), {}, {}, {}, {}, {}, {}, "
                "{}, {}, {}, {}, {})", owner.guid, other.guid, Quoted(other.name), event.at, event.at, event.zoneId,
                pair.chatLines, pair.groupMinutes, pair.dungeons, pair.bosses, pair.quests, pair.trades,
                pair.duelsWon, pair.duelsLost, pair.helped, pair.helpedBy);
        }

        if (!event.keep)
            trans->Append("UPDATE `journey_event` SET `keep` = 1 WHERE `id` = LAST_INSERT_ID() AND (" + unmet + ")");
        trans->Append("INSERT INTO `journey_pair` (`guid`, `other_guid`, `other_name`, `first_at`, `last_at`, "
            "`first_zone_id`, `chat_lines`, `group_minutes`, `dungeons`, `bosses`, `quests`, `trades`, "
            "`duels_won`, `duels_lost`, `helped`, `helped_by`) VALUES " + pairs + " ON DUPLICATE KEY UPDATE "
            "`other_name` = VALUES(`other_name`), `last_at` = VALUES(`last_at`), "
            "`chat_lines` = `chat_lines` + VALUES(`chat_lines`), "
            "`group_minutes` = `group_minutes` + VALUES(`group_minutes`), "
            "`dungeons` = `dungeons` + VALUES(`dungeons`), `bosses` = `bosses` + VALUES(`bosses`), "
            "`quests` = `quests` + VALUES(`quests`), `trades` = `trades` + VALUES(`trades`), "
            "`duels_won` = `duels_won` + VALUES(`duels_won`), `duels_lost` = `duels_lost` + VALUES(`duels_lost`), "
            "`helped` = `helped` + VALUES(`helped`), `helped_by` = `helped_by` + VALUES(`helped_by`)");
    }

    std::string KindCounts(std::array<uint64, 256> const& counts)
    {
        std::string text;
        for (std::size_t kind = 0; kind < counts.size(); ++kind)
            if (counts[kind])
                text += Acore::StringFormat("{}{}={}", text.empty() ? "" : " ", kind, counts[kind]);
        return text.empty() ? "none" : text;
    }

    void Flush(bool direct)
    {
        std::vector<Event> batch;
        {
            std::lock_guard<std::mutex> guard(queueLock);
            batch.swap(queue);
        }

        if (batch.empty())
            return;

        std::array<uint64, 256> kinds{};
        uint64 partyRows = 0;
        uint64 pairRows = 0;
        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        for (Event const& event : batch)
        {
            AppendEvent(trans, event);
            ++kinds[event.kind];
            partyRows += event.people.size();
            pairRows += event.pairs.size();
        }

        if (direct)
            CharacterDatabase.DirectCommitTransaction(trans);
        else
            CharacterDatabase.CommitTransaction(trans);

        for (std::size_t kind = 0; kind < kinds.size(); ++kind)
            totalEvents[kind] += kinds[kind];
        totalPartyRows += partyRows;
        totalPairRows += pairRows;

        LOG_DEBUG("module.journey", "Journey flush: {} events ({}), {} party rows, {} pair updates", batch.size(),
            KindCounts(kinds), partyRows, pairRows);
    }

    std::string PlayerbotsSchema()
    {
        std::string const info = sConfigMgr->GetOption<std::string>("PlayerbotsDatabaseInfo", "", false);
        std::vector<std::string> fields;
        std::size_t start = 0;
        while (true)
        {
            std::size_t const end = info.find(';', start);
            fields.push_back(info.substr(start, end == std::string::npos ? std::string::npos : end - start));
            if (end == std::string::npos)
                break;
            start = end + 1;
        }

        if (fields.size() < 5)
            return {};

        std::string const& schema = fields[4];
        bool const plain = !schema.empty() && std::all_of(schema.begin(), schema.end(),
            [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '$'; });
        return plain ? schema : std::string();
    }

    bool PlayerbotsTableExists(std::string const& schema, std::string const& table)
    {
        return CharacterDatabase.Query("SELECT 1 FROM `information_schema`.`tables` WHERE `table_schema` = '{}' AND "
            "`table_name` = '{}'", schema, table) != nullptr;
    }

    void LoadBotAccounts(std::string const& schema)
    {
        if (!PlayerbotsTableExists(schema, "playerbots_account_type"))
            return;

        QueryResult result = CharacterDatabase.Query("SELECT `account_id` FROM `{}`.`playerbots_account_type` WHERE "
            "`account_type` <> 0", schema);
        if (!result)
            return;

        std::lock_guard<std::mutex> guard(botAccountLock);
        do
        {
            botAccounts.insert(result->Fetch()[0].Get<uint32>());
        } while (result->NextRow());
    }

    void LoadPermanentBots()
    {
        permanentBots.clear();
        if (!settings.enabled)
            return;

        std::string const schema = PlayerbotsSchema();
        if (schema.empty())
        {
            LOG_INFO("module.journey", "Journey: no PlayerbotsDatabaseInfo, no permanent bots");
            return;
        }

        LoadBotAccounts(schema);
        if (!settings.permanent)
            return;

        if (!CharacterDatabase.Query("SELECT 1 FROM `information_schema`.`tables` WHERE `table_schema` = '{}' AND "
            "`table_name` = 'playerbots_permanent_bots'", schema))
        {
            LOG_INFO("module.journey", "Journey: {}.playerbots_permanent_bots is missing, no permanent bots", schema);
            return;
        }

        if (QueryResult result = CharacterDatabase.Query("SELECT `guid` FROM `{}`.`playerbots_permanent_bots`", schema))
        {
            do
            {
                permanentBots.insert(result->Fetch()[0].Get<uint32>());
            } while (result->NextRow());
        }

        LOG_INFO("module.journey", "Journey: {} permanent bots", permanentBots.size());
    }

    void LoadPaused()
    {
        std::lock_guard<std::mutex> guard(pausedLock);
        pausedPlayers.clear();
        if (QueryResult result = CharacterDatabase.Query("SELECT `guid` FROM `journey_paused`"))
        {
            do
            {
                pausedPlayers.insert(result->Fetch()[0].Get<uint32>());
            } while (result->NextRow());
        }
    }

    bool SetPaused(uint32 low, bool paused)
    {
        bool changed = false;
        {
            std::lock_guard<std::mutex> guard(pausedLock);
            changed = paused ? pausedPlayers.insert(low).second : pausedPlayers.erase(low) > 0;
        }

        if (changed && paused)
            CharacterDatabase.Execute("INSERT IGNORE INTO `journey_paused` (`guid`, `paused_at`) VALUES ({}, NOW())",
                low);
        else if (changed)
            CharacterDatabase.Execute("DELETE FROM `journey_paused` WHERE `guid` = {}", low);

        return changed;
    }

    enum class JobKind
    {
        Prune,
        Forget,
        Deleted,
    };

    struct Job
    {
        JobKind kind = JobKind::Prune;
        uint32 guid = 0;
        bool botAccount = false;
        uint32 chatDaysKept = 0;
        uint32 eventsDaysKept = 0;
    };

    std::mutex jobLock;
    std::condition_variable jobReady;
    std::deque<Job> jobs;
    std::atomic<bool> workerStopping{ false };
    std::thread worker;

    constexpr uint32 FirstChatKind = KindWhisper;
    constexpr uint32 LastChatKind = KindGuildChat;

    void Submit(Job job)
    {
        {
            std::lock_guard<std::mutex> guard(jobLock);
            jobs.push_back(job);
        }
        jobReady.notify_one();
    }

    void SubmitPrune()
    {
        Job job;
        job.kind = JobKind::Prune;
        job.chatDaysKept = settings.chatDaysKept;
        job.eventsDaysKept = settings.eventsDaysKept;
        Submit(job);
    }

    std::vector<uint64> IdsOf(QueryResult result)
    {
        std::vector<uint64> ids;
        if (!result)
            return ids;

        do
        {
            ids.push_back(result->Fetch()[0].Get<uint64>());
        } while (result->NextRow());
        return ids;
    }

    template <class Apply>
    uint64 InBatches(std::string const& select, Apply apply)
    {
        uint64 total = 0;
        uint64 lastFirst = 0;
        while (!workerStopping)
        {
            std::vector<uint64> const ids = IdsOf(CharacterDatabase.Query(select));
            if (ids.empty())
                break;

            if (ids.front() == lastFirst)
            {
                LOG_ERROR("module.journey", "Journey: rows from {} were not changed, stopping this pass", lastFirst);
                break;
            }

            lastFirst = ids.front();
            apply(ids);
            total += ids.size();
            if (ids.size() < PruneBatchSize)
                break;
        }

        return total;
    }

    void DeleteEvents(std::vector<uint64> const& ids)
    {
        for (std::string const& list : IdLists(ids, PruneBatchSize))
        {
            CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
            trans->Append("DELETE FROM `journey_party` WHERE `event_id` IN (" + list + ")");
            trans->Append("DELETE FROM `journey_event` WHERE `id` IN (" + list + ")");
            CharacterDatabase.DirectCommitTransaction(trans);
        }
    }

    std::optional<int64> OldestChatDay(uint32 daysKept)
    {
        QueryResult result = CharacterDatabase.Query("SELECT CAST(UNIX_TIMESTAMP(DATE(MIN(`at`))) AS SIGNED) "
            "FROM `journey_event` WHERE `kind` BETWEEN {} AND {} AND `keep` = 0 AND "
            "`at` < CURDATE() - INTERVAL {} DAY", FirstChatKind, LastChatKind, daysKept);
        if (!result || result->Fetch()[0].IsNull())
            return std::nullopt;

        return result->Fetch()[0].Get<int64>();
    }

    uint64 FoldDay(int64 dayStart)
    {
        QueryResult result = CharacterDatabase.Query("SELECT e.`id`, e.`map_id`, e.`zone_id`, p.`guid`, p.`role`, "
            "p.`is_bot`, p.`name`, p.`level` FROM `journey_event` e "
            "LEFT JOIN `journey_party` p ON p.`event_id` = e.`id` "
            "WHERE e.`kind` BETWEEN {} AND {} AND e.`keep` = 0 AND e.`at` >= FROM_UNIXTIME({}) AND "
            "e.`at` < FROM_UNIXTIME({}) + INTERVAL 1 DAY ORDER BY e.`id`", FirstChatKind, LastChatKind, dayStart,
            dayStart);
        if (!result)
            return 0;

        std::vector<ChatLine> lines;
        std::vector<uint64> ids;
        do
        {
            Field* fields = result->Fetch();
            ChatLine line;
            line.eventId = fields[0].Get<uint64>();
            line.mapId = fields[1].Get<uint16>();
            line.zoneId = fields[2].Get<uint16>();
            if (!fields[3].IsNull())
            {
                Person person;
                person.guid = fields[3].Get<uint32>();
                person.role = fields[4].Get<uint8>();
                person.isBot = fields[5].Get<uint8>() != 0;
                person.name = fields[6].Get<std::string>();
                person.level = fields[7].Get<uint8>();
                line.person = std::move(person);
            }

            if (ids.empty() || ids.back() != line.eventId)
                ids.push_back(line.eventId);
            lines.push_back(std::move(line));
        } while (result->NextRow());

        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
        for (Event const& day : FoldChatDay(lines, dayStart))
            AppendEventRows(trans, day);
        for (std::string const& list : IdLists(ids, PruneBatchSize))
        {
            trans->Append("DELETE FROM `journey_party` WHERE `event_id` IN (" + list + ")");
            trans->Append("DELETE FROM `journey_event` WHERE `id` IN (" + list + ")");
        }
        CharacterDatabase.DirectCommitTransaction(trans);
        return ids.size();
    }

    uint64 FoldOldChat(uint32 daysKept)
    {
        uint64 folded = 0;
        std::optional<int64> previous;
        while (!workerStopping)
        {
            std::optional<int64> const day = OldestChatDay(daysKept);
            if (!day)
                break;

            if (previous == day)
            {
                LOG_ERROR("module.journey", "Journey: chat of day {} was not folded, stopping this pass", *day);
                break;
            }

            previous = day;
            folded += FoldDay(*day);
        }

        return folded;
    }

    void Prune(Job const& job)
    {
        uint64 deleted = 0;
        uint64 folded = 0;
        uint64 cleared = 0;
        if (job.eventsDaysKept)
        {
            deleted = InBatches(Acore::StringFormat("SELECT `id` FROM `journey_event` WHERE `keep` = 0 AND "
                "`at` < CURDATE() - INTERVAL {} DAY ORDER BY `id` LIMIT {}", job.eventsDaysKept, PruneBatchSize),
                DeleteEvents);
        }

        if (job.chatDaysKept)
        {
            folded = FoldOldChat(job.chatDaysKept);
            cleared = InBatches(Acore::StringFormat("SELECT `id` FROM `journey_event` WHERE `kind` BETWEEN {} AND {} "
                "AND `keep` = 1 AND `text` IS NOT NULL AND `at` < CURDATE() - INTERVAL {} DAY ORDER BY `id` LIMIT {}",
                FirstChatKind, LastChatKind, job.chatDaysKept, PruneBatchSize), [](std::vector<uint64> const& ids)
                {
                    for (std::string const& list : IdLists(ids, PruneBatchSize))
                        CharacterDatabase.DirectExecute("UPDATE `journey_event` SET `text` = NULL WHERE `id` IN (" +
                            list + ")");
                });
        }

        LOG_INFO("module.journey", "Journey prune: {} old events deleted, {} chat lines folded into chat days, "
            "{} kept lines lost their text", deleted, folded, cleared);
    }

    void Forget(uint32 low)
    {
        uint64 const events = InBatches(Acore::StringFormat("SELECT `event_id` FROM `journey_party` WHERE `guid` = {} "
            "ORDER BY `event_id` LIMIT {}", low, PruneBatchSize), [low](std::vector<uint64> const& ids)
            {
                for (std::string const& list : IdLists(ids, PruneBatchSize))
                {
                    CharacterDatabase.DirectExecute("DELETE FROM `journey_party` WHERE `guid` = " +
                        std::to_string(low) + " AND `event_id` IN (" + list + ")");
                    DeleteEvents(IdsOf(CharacterDatabase.Query("SELECT e.`id` FROM `journey_event` e WHERE "
                        "e.`id` IN (" + list + ") AND NOT EXISTS (SELECT 1 FROM `journey_party` p "
                        "WHERE p.`event_id` = e.`id` AND p.`is_bot` = 0)")));
                }
            });

        CharacterDatabase.DirectExecute("DELETE FROM `journey_pair` WHERE `guid` = {}", low);
        LOG_INFO("module.journey", "Journey: forgot character {} ({} events it was in)", low, events);
    }

    void ForgetDeleted(Job const& job)
    {
        if (job.botAccount)
            return;

        if (CharacterDatabase.Query("SELECT 1 FROM `journey_party` WHERE `guid` = {} AND `is_bot` = 1 LIMIT 1",
                job.guid))
            return;

        Forget(job.guid);
    }

    void WorkerLoop()
    {
        while (true)
        {
            Job job;
            {
                std::unique_lock<std::mutex> lock(jobLock);
                jobReady.wait(lock, [] { return workerStopping || !jobs.empty(); });
                if (workerStopping)
                    return;

                job = jobs.front();
                jobs.pop_front();
            }

            switch (job.kind)
            {
                case JobKind::Prune:
                    Prune(job);
                    break;
                case JobKind::Forget:
                    Forget(job.guid);
                    break;
                case JobKind::Deleted:
                    ForgetDeleted(job);
                    break;
            }
        }
    }

    void StartWorker()
    {
        if (!worker.joinable())
            worker = std::thread(WorkerLoop);
    }

    void StopWorker()
    {
        {
            std::lock_guard<std::mutex> guard(jobLock);
            workerStopping = true;
        }
        jobReady.notify_all();
        if (worker.joinable())
            worker.join();
    }

    int32 LocalDay(std::tm const& local)
    {
        return (local.tm_year + 1900) * 1000 + local.tm_yday;
    }

    struct AddonReader
    {
        bool querying = false;
        std::deque<std::string> outbox;
        Pacer pacer;
    };

    struct AddonQuery
    {
        uint32 guid = 0;
        Request request;
    };

    std::mutex addonLock;
    std::unordered_map<uint32, AddonReader> addonReaders;
    std::vector<AddonQuery> addonQueries;
    QueryCallbackProcessor addonCallbacks;

    void QueueRecords(AddonReader& reader, std::vector<std::string> const& records)
    {
        for (std::string& message : Pack(records))
            reader.outbox.push_back(std::move(message));
    }

    bool ReadAddonRequest(Player* player, std::string const& message)
    {
        std::optional<std::string_view> const body = RequestBody(message);
        if (!body)
            return false;

        std::optional<Request> const request = ParseRequest(*body);
        uint32 const low = player->GetGUID().GetCounter();
        std::lock_guard<std::mutex> guard(addonLock);
        AddonReader& reader = addonReaders[low];
        if (!settings.enabled)
            QueueRecords(reader, { ErrorRecord("off") });
        else if (!request)
            QueueRecords(reader, { ErrorRecord("bad") });
        else if (reader.querying)
            QueueRecords(reader, { ErrorRecord("busy") });
        else
        {
            reader.querying = true;
            reader.outbox.clear();
            addonQueries.push_back({ low, *request });
        }

        return true;
    }

    uint8 ClassOf(uint32 low)
    {
        CharacterCacheEntry const* cached = sCharacterCache->GetCharacterCacheByGuid(
            ObjectGuid::Create<HighGuid::Player>(low));
        return cached ? cached->Class : 0;
    }

    std::vector<std::string> PairAnswer(Request const& request, QueryResult result)
    {
        std::vector<std::string> records;
        std::size_t rows = 0;
        if (result)
        {
            do
            {
                if (++rows > PageSize)
                    break;

                Field* fields = result->Fetch();
                PairRow row;
                row.other = fields[0].Get<uint32>();
                row.name = fields[1].Get<std::string>();
                row.classId = ClassOf(row.other);
                row.firstAt = fields[2].Get<int64>();
                row.lastAt = fields[3].Get<int64>();
                row.firstZone = fields[4].Get<uint16>();
                row.chatLines = fields[5].Get<uint32>();
                row.groupMinutes = fields[6].Get<uint32>();
                row.dungeons = fields[7].Get<uint16>();
                row.bosses = fields[8].Get<uint16>();
                row.quests = fields[9].Get<uint16>();
                row.trades = fields[10].Get<uint16>();
                row.duelsWon = fields[11].Get<uint16>();
                row.duelsLost = fields[12].Get<uint16>();
                row.helped = fields[13].Get<uint16>();
                row.helpedBy = fields[14].Get<uint16>();
                records.push_back(PairRecord(row));
            } while (result->NextRow());
        }

        records.push_back(DoneRecord(request, std::min<std::size_t>(rows, PageSize), rows > PageSize));
        return records;
    }

    std::vector<std::string> EventAnswer(Request const& request, QueryResult result)
    {
        std::vector<EventRow> events;
        bool more = false;
        if (result)
        {
            do
            {
                Field* fields = result->Fetch();
                uint64 const id = fields[0].Get<uint64>();
                if (events.empty() || events.back().id != id)
                {
                    if (events.size() == PageSize)
                    {
                        more = true;
                        break;
                    }

                    EventRow row;
                    row.id = id;
                    row.at = fields[1].Get<int64>();
                    row.kind = fields[2].Get<uint8>();
                    row.zone = fields[3].Get<uint16>();
                    row.ref = fields[4].Get<uint32>();
                    row.value = fields[5].Get<uint32>();
                    if (!fields[6].IsNull())
                        row.text = fields[6].Get<std::string>();
                    events.push_back(std::move(row));
                }

                PartyRow person;
                person.guid = fields[7].Get<uint32>();
                person.role = fields[8].Get<uint8>();
                person.name = fields[9].Get<std::string>();
                person.level = fields[10].Get<uint8>();
                person.classId = ClassOf(person.guid);
                events.back().people.push_back(std::move(person));
            } while (result->NextRow());
        }

        std::vector<std::string> records;
        for (EventRow const& event : events)
            for (std::string& record : EventRecords(event))
                records.push_back(std::move(record));
        records.push_back(DoneRecord(request, events.size(), more));
        return records;
    }

    void AnswerAddonQuery(AddonQuery const& query, QueryResult result)
    {
        std::vector<std::string> const records = query.request.kind == RequestKind::Pairs ?
            PairAnswer(query.request, result) : EventAnswer(query.request, result);

        std::lock_guard<std::mutex> guard(addonLock);
        auto reader = addonReaders.find(query.guid);
        if (reader == addonReaders.end())
            return;

        reader->second.querying = false;
        QueueRecords(reader->second, records);
    }

    void StartAddonQueries()
    {
        std::vector<AddonQuery> queries;
        {
            std::lock_guard<std::mutex> guard(addonLock);
            queries.swap(addonQueries);
        }

        for (AddonQuery const& query : queries)
            addonCallbacks.AddCallback(CharacterDatabase.AsyncQuery(RequestQuery(query.guid, query.request))
                .WithCallback([query](QueryResult result) { AnswerAddonQuery(query, result); }));
    }

    void SendAddonMessages()
    {
        uint32 const now = getMSTime();
        std::vector<std::pair<uint32, std::string>> due;
        {
            std::lock_guard<std::mutex> guard(addonLock);
            for (auto& [low, reader] : addonReaders)
            {
                if (reader.outbox.empty() || !reader.pacer.Ready(now))
                    continue;

                due.emplace_back(low, std::move(reader.outbox.front()));
                reader.outbox.pop_front();
                reader.pacer.Sent(now);
            }
        }

        for (auto const& [low, body] : due)
        {
            Player* player = ObjectAccessor::FindConnectedPlayer(ObjectGuid::Create<HighGuid::Player>(low));
            if (!player)
                continue;

            WorldPacket packet;
            ChatHandler::BuildChatPacket(packet, CHAT_MSG_WHISPER, LANG_ADDON, player, player, AddonMessage(body));
            player->SendDirectMessage(&packet);
        }
    }

    void ServeAddonReaders()
    {
        StartAddonQueries();
        addonCallbacks.ProcessReadyCallbacks();
        SendAddonMessages();
    }

    void ForgetAddonReader(uint32 low)
    {
        std::lock_guard<std::mutex> guard(addonLock);
        addonReaders.erase(low);
    }

    class CoaJourneyWorld : public WorldScript
    {
    public:
        CoaJourneyWorld() : WorldScript("CoaJourneyWorld", { WORLDHOOK_ON_AFTER_CONFIG_LOAD, WORLDHOOK_ON_STARTUP,
            WORLDHOOK_ON_UPDATE, WORLDHOOK_ON_SHUTDOWN }) { }

        void OnAfterConfigLoad(bool /*reload*/) override
        {
            settings.enabled = sConfigMgr->GetOption<bool>("Journey.Enable", false);
            settings.chat = sConfigMgr->GetOption<bool>("Journey.Chat.Enable", true);
            settings.playerWhisperText = sConfigMgr->GetOption<bool>("Journey.Chat.PlayerWhisperText", false);
            settings.permanent = sConfigMgr->GetOption<bool>("Journey.Permanent.Enable", true);
            settings.chatDaysKept = sConfigMgr->GetOption<uint32>("Journey.Chat.DaysKept", 90);
            settings.eventsDaysKept = sConfigMgr->GetOption<uint32>("Journey.Events.DaysKept", 365);
        }

        void OnStartup() override
        {
            LoadPermanentBots();
            LoadPaused();
            StartWorker();
        }

        void OnUpdate(uint32 diff) override
        {
            ServeAddonReaders();
            _sinceFlush += diff;
            _sinceReport += diff;

            bool full = false;
            {
                std::lock_guard<std::mutex> guard(queueLock);
                full = queue.size() >= FlushQueueSize;
            }

            if (full || _sinceFlush >= FlushIntervalMs)
            {
                _sinceFlush = 0;
                CloseQuests(false);
                Flush(false);
                PruneIfDue();
            }

            if (_sinceReport >= ReportIntervalMs)
            {
                _sinceReport = 0;
                if (settings.enabled)
                    LOG_INFO("module.journey", "Journey since start: events {}, {} party rows, {} pair updates",
                        KindCounts(totalEvents), totalPartyRows, totalPairRows);
            }
        }

        void OnShutdown() override
        {
            StopWorker();
            EndAllSpans();
            CloseQuests(true);
            Flush(true);
        }

    private:
        void PruneIfDue()
        {
            if (!settings.chatDaysKept && !settings.eventsDaysKept)
                return;

            std::tm const local = Acore::Time::TimeBreakdown(Now());
            if (!IsPruneDue(local.tm_hour, LocalDay(local), _lastPrunedDay))
                return;

            _lastPrunedDay = LocalDay(local);
            SubmitPrune();
        }

        static constexpr uint32 ReportIntervalMs = 10 * 60 * 1000;
        uint32 _sinceFlush = 0;
        uint32 _sinceReport = 0;
        int32 _lastPrunedDay = 0;
    };

    class CoaJourneyPlayer : public PlayerScript
    {
    public:
        CoaJourneyPlayer() : PlayerScript("CoaJourneyPlayer", { PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_LOGOUT,
            PLAYERHOOK_ON_AFTER_CHAT, PLAYERHOOK_ON_AFTER_PRIVATE_CHAT, PLAYERHOOK_ON_AFTER_GROUP_CHAT,
            PLAYERHOOK_ON_AFTER_GUILD_CHAT, PLAYERHOOK_ON_PLAYER_COMPLETE_QUEST, PLAYERHOOK_ON_DUEL_END,
            PLAYERHOOK_ON_PLAYER_RESURRECT, PLAYERHOOK_ON_TRADE_COMPLETE, PLAYERHOOK_ON_DELETE_FROM_DB,
            PLAYERHOOK_CAN_PLAYER_USE_PRIVATE_CHAT }) { }

        bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 language, std::string& msg,
            Player* receiver) override
        {
            if (type != CHAT_MSG_WHISPER || language != LANG_ADDON || receiver != player || !player->GetSession() ||
                player->GetSession()->IsBot())
                return true;

            return !ReadAddonRequest(player, msg);
        }

        void OnPlayerDeleteFromDB(CharacterDatabaseTransaction trans, uint32 low) override
        {
            trans->Append("DELETE FROM `journey_paused` WHERE `guid` = {}", low);
            {
                std::lock_guard<std::mutex> guard(pausedLock);
                pausedPlayers.erase(low);
            }

            Job job;
            job.kind = JobKind::Deleted;
            job.guid = low;
            if (CharacterCacheEntry const* cached = sCharacterCache->GetCharacterCacheByGuid(
                    ObjectGuid::Create<HighGuid::Player>(low)))
            {
                std::lock_guard<std::mutex> guard(botAccountLock);
                job.botAccount = botAccounts.count(cached->AccountId) > 0;
            }

            if (!job.botAccount)
                DropFromQueue(low);
            Submit(job);
        }

        void OnPlayerLogin(Player* player) override
        {
            if (!settings.enabled)
                return;

            if (player->GetSession() && !player->GetSession()->IsBot())
            {
                std::lock_guard<std::mutex> guard(onlineLock);
                onlinePlayers.insert(player->GetGUID().GetCounter());
            }
            else if (player->GetSession())
            {
                std::lock_guard<std::mutex> guard(botAccountLock);
                botAccounts.insert(player->GetSession()->GetAccountId());
            }

            StartSpan(player->GetGroup(), player);
        }

        void OnPlayerLogout(Player* player) override
        {
            uint32 const low = player->GetGUID().GetCounter();
            {
                std::lock_guard<std::mutex> guard(onlineLock);
                onlinePlayers.erase(low);
            }

            ForgetAddonReader(low);
            EndMemberSpans(low);
        }

        void OnPlayerAfterChat(Player* player, uint32 type, uint32 language, std::string const& msg) override
        {
            if (!ChatOn(player, language))
                return;

            if (type == CHAT_MSG_SAY)
                RecordChat(player, KindSay, msg, PlayersInRange(player, sWorld->getFloatConfig(CONFIG_LISTEN_RANGE_SAY)));
            else if (type == CHAT_MSG_YELL)
                RecordChat(player, KindSay, msg, PlayersInRange(player, sWorld->getFloatConfig(CONFIG_LISTEN_RANGE_YELL)));
        }

        void OnPlayerAfterChat(Player* player, uint32 type, uint32 language, std::string const& msg,
            Player* receiver) override
        {
            if (ChatOn(player, language) && type == CHAT_MSG_WHISPER && receiver && receiver != player)
                RecordChat(player, KindWhisper, msg, { receiver });
        }

        void OnPlayerAfterChat(Player* player, uint32 type, uint32 language, std::string const& msg,
            Group* group) override
        {
            if (ChatOn(player, language))
                RecordGroupChat(player, type, msg, group);
        }

        void OnPlayerAfterChat(Player* player, uint32 type, uint32 language, std::string const& msg,
            Guild* /*guild*/) override
        {
            if (ChatOn(player, language))
                RecordGuildChat(player, type, msg);
        }

        void OnPlayerCompleteQuest(Player* player, Quest const* quest) override
        {
            RecordQuest(player, quest);
        }

        void OnPlayerDuelEnd(Player* winner, Player* loser, DuelCompleteType type) override
        {
            if (!settings.enabled || !winner || !loser)
                return;

            if (std::optional<Event> event = DuelEvent(PersonOf(winner), PersonOf(loser), static_cast<uint8>(type),
                Now(), settings.permanent))
            {
                Locate(*event, loser);
                EnqueueIfShared(std::move(*event));
            }
        }

        void OnPlayerResurrect(Player* player, float restorePercent, bool& applySickness) override
        {
            if (!settings.enabled || restorePercent != 0.0f || applySickness)
                return;

            ObjectGuid const caster = player->GetResurrectRequestGuid();
            if (!caster.IsPlayer() || caster == player->GetGUID())
                return;

            std::optional<Person> healer = PersonByGuid(caster.GetCounter(), RoleDidIt);
            if (!healer)
                return;

            Event event = Together(KindResurrected, { *healer, PersonOf(player, RoleTarget) }, Now(), 0, 0,
                settings.permanent);
            Locate(event, player);
            EnqueueIfShared(std::move(event));
        }

        void OnPlayerTradeComplete(Player* player, Player* trader, uint32 playerMoney, uint32 traderMoney,
            uint8 playerItems, uint8 traderItems) override
        {
            if (!settings.enabled || !player || !trader)
                return;

            if (std::optional<Event> event = TradeEvent({ PersonOf(player), playerMoney, playerItems },
                { PersonOf(trader), traderMoney, traderItems }, Now(), settings.permanent))
            {
                Locate(*event, player);
                EnqueueIfShared(std::move(*event));
            }
        }
    };

    class CoaJourneyGroup : public GroupScript
    {
    public:
        CoaJourneyGroup() : GroupScript("CoaJourneyGroup", { GROUPHOOK_ON_ADD_MEMBER, GROUPHOOK_ON_REMOVE_MEMBER,
            GROUPHOOK_ON_DISBAND }) { }

        void OnAddMember(Group* group, ObjectGuid guid) override
        {
            StartSpan(group, ObjectAccessor::FindConnectedPlayer(guid));
        }

        void OnRemoveMember(Group* group, ObjectGuid guid, RemoveMethod /*method*/, ObjectGuid /*kicker*/,
            char const* /*reason*/) override
        {
            EndGroupSpans(group->GetGUID().GetCounter(), { guid.GetCounter() }, false);
        }

        void OnDisband(Group* group) override
        {
            EndGroupSpans(group->GetGUID().GetCounter(), {}, true);
        }
    };

    class CoaJourneyGlobal : public GlobalScript
    {
    public:
        CoaJourneyGlobal() : GlobalScript("CoaJourneyGlobal", { GLOBALHOOK_ON_AFTER_UPDATE_ENCOUNTER_STATE,
            GLOBALHOOK_ON_LFG_PROPOSAL_MADE_GROUP }) { }

        void OnAfterUpdateEncounterState(Map* map, EncounterCreditType type, uint32 creditEntry, Unit* /*source*/,
            Difficulty /*difficulty*/, DungeonEncounterList const* encounters, uint32 dungeonCompleted,
            bool updated) override
        {
            if (!settings.enabled || !map || !updated)
                return;

            std::vector<Person> const people = PeopleOnMap(map);
            Event boss = Together(KindBossKilled, people, Now(), EncounterId(encounters, type, creditEntry), 0,
                settings.permanent);
            LocateOnMap(boss, map);
            EnqueueIfShared(std::move(boss));

            if (!dungeonCompleted)
                return;

            Event cleared = Together(KindDungeonCleared, people, Now(), dungeonCompleted, 0, settings.permanent);
            LocateOnMap(cleared, map);
            EnqueueIfShared(std::move(cleared));
        }

        void OnLfgProposalMadeGroup(lfg::LfgProposal const& proposal, Group* group) override
        {
            if (!settings.enabled || !group)
                return;

            std::vector<Person> people;
            Player* anyone = nullptr;
            for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            {
                if (Player* member = itr->GetSource())
                {
                    people.push_back(PersonOf(member));
                    anyone = anyone ? anyone : member;
                }
            }

            Event event = Together(KindLfgGroup, std::move(people), Now(), proposal.dungeonId, 0, settings.permanent);
            if (anyone)
                Locate(event, anyone);
            EnqueueIfShared(std::move(event));
        }
    };

    class CoaJourneyGuild : public GuildScript
    {
    public:
        CoaJourneyGuild() : GuildScript("CoaJourneyGuild", { GUILDHOOK_ON_EVENT }) { }

        void OnEvent(Guild* guild, uint8 eventType, ObjectGuid::LowType playerGuid1, ObjectGuid::LowType playerGuid2,
            uint8 newRank) override
        {
            RecordGuildEvent(guild, eventType, playerGuid1, playerGuid2, newRank);
        }
    };

    class CoaJourneyCommands : public CommandScript
    {
    public:
        CoaJourneyCommands() : CommandScript("CoaJourneyCommands") { }

        Acore::ChatCommands::ChatCommandTable GetCommands() const override
        {
            using namespace Acore::ChatCommands;
            static ChatCommandTable journeyCommands =
            {
                { "pause", HandlePause, SEC_PLAYER, Console::No },
                { "resume", HandleResume, SEC_PLAYER, Console::No },
                { "forget", HandleForget, SEC_PLAYER, Console::No },
                { "prune", HandlePrune, SEC_ADMINISTRATOR, Console::Yes },
            };
            static ChatCommandTable commands = { { "journey", journeyCommands } };
            return commands;
        }

        static bool HandlePause(ChatHandler* handler)
        {
            uint32 const low = handler->GetSession()->GetPlayer()->GetGUID().GetCounter();
            handler->SendSysMessage(SetPaused(low, true) ?
                "Your journey is paused. Nothing this character does is recorded until you type .journey resume." :
                "Your journey is already paused.");
            return true;
        }

        static bool HandleResume(ChatHandler* handler)
        {
            uint32 const low = handler->GetSession()->GetPlayer()->GetGUID().GetCounter();
            handler->SendSysMessage(SetPaused(low, false) ? "Your journey is recording again." :
                "Your journey was not paused.");
            return true;
        }

        static bool HandleForget(ChatHandler* handler, Optional<std::string> confirm)
        {
            if (!confirm || *confirm != "confirm")
            {
                handler->SendSysMessage("This deletes this character's journey: who you met and what you did together. "
                    "Other people keep their own record of meeting you. Type .journey forget confirm to do it.");
                return true;
            }

            Job job;
            job.kind = JobKind::Forget;
            job.guid = handler->GetSession()->GetPlayer()->GetGUID().GetCounter();
            DropFromQueue(job.guid);
            Submit(job);
            handler->SendSysMessage("Your journey is being deleted. New things you do are still recorded unless you "
                "type .journey pause.");
            return true;
        }

        static bool HandlePrune(ChatHandler* handler)
        {
            SubmitPrune();
            handler->SendSysMessage("Journey prune started. The server log says what it removed.");
            return true;
        }
    };

    class CoaJourneyPlayerbot : public PlayerbotScript
    {
    public:
        CoaJourneyPlayerbot() : PlayerbotScript("CoaJourneyPlayerbot") { }

        void OnPlayerbotChat(Player* bot, uint32 type, std::string const& msg) override
        {
            if (!ChatOn(bot, LANG_UNIVERSAL))
                return;

            if (type == CHAT_MSG_GUILD)
                RecordGuildChat(bot, type, msg);
            else
                RecordGroupChat(bot, type, msg, bot->GetGroup());
        }
    };
}

void AddSC_coa_journey()
{
    new CoaJourneyWorld();
    new CoaJourneyPlayer();
    new CoaJourneyGroup();
    new CoaJourneyGlobal();
    new CoaJourneyGuild();
    new CoaJourneyPlayerbot();
    new CoaJourneyCommands();
}
