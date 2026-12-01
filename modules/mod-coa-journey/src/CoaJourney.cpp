#include "CoaJourneyRules.h"
#include "Config.h"
#include "DatabaseEnv.h"
#include "GameTime.h"
#include "Group.h"
#include "GroupReference.h"
#include "GroupScript.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerScript.h"
#include "ScriptMgr.h"
#include "StringFormat.h"
#include "World.h"
#include "WorldSession.h"
#include "WorldScript.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <mutex>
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
    };

    Settings settings;
    std::unordered_set<uint32> permanentBots;

    std::mutex queueLock;
    std::vector<Event> queue;

    std::mutex onlineLock;
    std::unordered_set<uint32> onlinePlayers;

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

    void Locate(Event& event, Player* player)
    {
        event.mapId = static_cast<uint16>(player->GetMapId());
        event.zoneId = static_cast<uint16>(player->GetZoneId());
        event.instanceId = player->GetInstanceId();
    }

    void Enqueue(Event&& event)
    {
        std::lock_guard<std::mutex> guard(queueLock);
        queue.push_back(std::move(event));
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

    void AppendEvent(CharacterDatabaseTransaction& trans, Event const& event)
    {
        trans->Append(Acore::StringFormat("INSERT INTO `journey_event` (`at`, `kind`, `map_id`, `zone_id`, "
            "`instance_id`, `ref`, `value`, `text`, `keep`) VALUES (FROM_UNIXTIME({}), {}, {}, {}, {}, {}, {}, {}, 0)",
            event.at, event.kind, event.mapId, event.zoneId, event.instanceId, event.ref, event.value,
            event.text ? Quoted(*event.text) : std::string("NULL")));

        std::string party;
        for (Person const& person : event.people)
        {
            party += party.empty() ? "" : ", ";
            party += Acore::StringFormat("(LAST_INSERT_ID(), {}, {}, {}, {}, {})", person.guid, person.role,
                person.isBot ? 1 : 0, Quoted(person.name), person.level);
        }
        trans->Append("INSERT INTO `journey_party` (`event_id`, `guid`, `role`, `is_bot`, `name`, `level`) VALUES " +
            party);

        std::string unmet;
        std::string pairs;
        for (PairDelta const& pair : event.pairs)
        {
            Person const& owner = event.people[pair.owner];
            Person const& other = event.people[pair.other];
            unmet += unmet.empty() ? "" : " OR ";
            unmet += Acore::StringFormat("NOT EXISTS (SELECT 1 FROM `journey_pair` WHERE `guid` = {} AND "
                "`other_guid` = {})", owner.guid, other.guid);
            pairs += pairs.empty() ? "" : ", ";
            pairs += Acore::StringFormat("({}, {}, {}, FROM_UNIXTIME({}), FROM_UNIXTIME({}), {}, {}, {})", owner.guid,
                other.guid, Quoted(other.name), event.at, event.at, event.zoneId, pair.chatLines, pair.groupMinutes);
        }

        trans->Append("UPDATE `journey_event` SET `keep` = 1 WHERE `id` = LAST_INSERT_ID() AND (" + unmet + ")");
        trans->Append("INSERT INTO `journey_pair` (`guid`, `other_guid`, `other_name`, `first_at`, `last_at`, "
            "`first_zone_id`, `chat_lines`, `group_minutes`) VALUES " + pairs + " ON DUPLICATE KEY UPDATE "
            "`other_name` = VALUES(`other_name`), `last_at` = VALUES(`last_at`), "
            "`chat_lines` = `chat_lines` + VALUES(`chat_lines`), "
            "`group_minutes` = `group_minutes` + VALUES(`group_minutes`)");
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

    void LoadPermanentBots()
    {
        permanentBots.clear();
        if (!settings.enabled || !settings.permanent)
            return;

        std::string const schema = PlayerbotsSchema();
        if (schema.empty())
        {
            LOG_INFO("module.journey", "Journey: no PlayerbotsDatabaseInfo, no permanent bots");
            return;
        }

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
        }

        void OnStartup() override
        {
            LoadPermanentBots();
        }

        void OnUpdate(uint32 diff) override
        {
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
                Flush(false);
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
            EndAllSpans();
            Flush(true);
        }

    private:
        static constexpr uint32 ReportIntervalMs = 10 * 60 * 1000;
        uint32 _sinceFlush = 0;
        uint32 _sinceReport = 0;
    };

    class CoaJourneyPlayer : public PlayerScript
    {
    public:
        CoaJourneyPlayer() : PlayerScript("CoaJourneyPlayer", { PLAYERHOOK_ON_LOGIN, PLAYERHOOK_ON_LOGOUT,
            PLAYERHOOK_ON_AFTER_CHAT, PLAYERHOOK_ON_AFTER_PRIVATE_CHAT, PLAYERHOOK_ON_AFTER_GROUP_CHAT,
            PLAYERHOOK_ON_AFTER_GUILD_CHAT }) { }

        void OnPlayerLogin(Player* player) override
        {
            if (!settings.enabled)
                return;

            if (player->GetSession() && !player->GetSession()->IsBot())
            {
                std::lock_guard<std::mutex> guard(onlineLock);
                onlinePlayers.insert(player->GetGUID().GetCounter());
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
    new CoaJourneyPlayerbot();
}
