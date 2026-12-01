#ifndef MOD_COA_JOURNEY_RULES_H
#define MOD_COA_JOURNEY_RULES_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace CoaJourney
{
    enum Kind : uint8_t
    {
        KindWhisper = 1,
        KindSay = 2,
        KindParty = 3,
        KindRaid = 4,
        KindGuildChat = 5,
        KindGrouped = 10,
        KindLfgGroup = 11,
        KindBossKilled = 12,
        KindDungeonCleared = 13,
        KindQuest = 14,
        KindTrade = 20,
        KindGift = 21,
        KindDuel = 22,
        KindResurrected = 23,
        KindGuildJoined = 30,
        KindGuildLeft = 31,
        KindGuildRank = 32,
        KindChatDay = 40,
    };

    enum DuelEnd : uint8_t
    {
        DuelEndInterrupted = 0,
        DuelEndWon = 1,
        DuelEndFled = 2,
    };

    enum GuildLog : uint8_t
    {
        GuildLogJoin = 2,
        GuildLogPromote = 3,
        GuildLogDemote = 4,
        GuildLogUninvite = 5,
        GuildLogLeave = 6,
    };

    enum Role : uint8_t
    {
        RoleTookPart = 0,
        RoleDidIt = 1,
        RoleTarget = 2,
    };

    constexpr int64_t GroupedMinimumSeconds = 120;
    constexpr int64_t QuestWindowSeconds = 60;
    constexpr uint32_t FlushIntervalMs = 10000;
    constexpr std::size_t FlushQueueSize = 200;
    constexpr std::size_t TextMaxBytes = 255;
    constexpr std::size_t PruneBatchSize = 5000;
    constexpr int PruneHour = 5;

    struct Person
    {
        uint32_t guid = 0;
        std::string name;
        uint8_t level = 0;
        bool isBot = false;
        bool permanent = false;
        uint8_t role = RoleTookPart;
    };

    struct PairDelta
    {
        std::size_t owner = 0;
        std::size_t other = 0;
        uint32_t chatLines = 0;
        uint32_t groupMinutes = 0;
        uint32_t dungeons = 0;
        uint32_t bosses = 0;
        uint32_t quests = 0;
        uint32_t trades = 0;
        uint32_t duelsWon = 0;
        uint32_t duelsLost = 0;
        uint32_t helped = 0;
        uint32_t helpedBy = 0;
    };

    struct Event
    {
        int64_t at = 0;
        uint8_t kind = 0;
        uint16_t mapId = 0;
        uint16_t zoneId = 0;
        uint32_t instanceId = 0;
        uint32_t ref = 0;
        uint32_t value = 0;
        std::optional<std::string> text;
        bool keep = false;
        std::vector<Person> people;
        std::vector<PairDelta> pairs;
    };

    struct SpanMember
    {
        Person person;
        int64_t joinedAt = 0;
    };

    struct QuestWindow
    {
        uint32_t groupId = 0;
        Event event;
    };

    struct TradeSide
    {
        Person person;
        uint32_t money = 0;
        uint8_t items = 0;
    };

    struct ChatLine
    {
        uint64_t eventId = 0;
        uint16_t mapId = 0;
        uint16_t zoneId = 0;
        std::optional<Person> person;
    };

    inline bool IsChat(uint8_t kind)
    {
        return kind >= KindWhisper && kind <= KindGuildChat;
    }

    inline bool IsOwner(Person const& person, bool permanentEnabled)
    {
        return !person.isBot || (permanentEnabled && person.permanent);
    }

    inline bool KeptBetweenPermanentBots(uint8_t kind)
    {
        switch (kind)
        {
            case KindGrouped:
            case KindBossKilled:
            case KindDungeonCleared:
            case KindDuel:
            case KindGuildJoined:
            case KindGuildLeft:
            case KindGuildRank:
                return true;
            default:
                return false;
        }
    }

    inline bool AlwaysKept(uint8_t kind)
    {
        switch (kind)
        {
            case KindTrade:
            case KindGift:
            case KindDuel:
            case KindResurrected:
            case KindGuildJoined:
            case KindGuildLeft:
                return true;
            default:
                return false;
        }
    }

    inline char const* FirstTogetherColumn(uint8_t kind)
    {
        return kind == KindDungeonCleared ? "dungeons" : nullptr;
    }

    inline bool ShouldRecord(Event const& event, bool permanentEnabled)
    {
        if (event.people.size() < 2 || event.pairs.empty())
            return false;

        bool const realPlayer = std::any_of(event.people.begin(), event.people.end(),
            [](Person const& person) { return !person.isBot; });
        if (realPlayer)
            return true;

        if (!KeptBetweenPermanentBots(event.kind) || !permanentEnabled)
            return false;

        return std::any_of(event.people.begin(), event.people.end(),
            [](Person const& person) { return person.permanent; });
    }

    inline bool KeepsText(uint8_t kind, std::vector<Person> const& people, bool playerWhisperText)
    {
        if (kind != KindWhisper || playerWhisperText)
            return true;

        return std::any_of(people.begin(), people.end(), [](Person const& person) { return person.isBot; });
    }

    inline std::string TruncateUtf8(std::string text, std::size_t maxBytes)
    {
        if (text.size() <= maxBytes)
            return text;

        std::size_t cut = maxBytes;
        while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
            --cut;

        text.resize(cut);
        return text;
    }

    inline std::vector<Person> Distinct(std::vector<Person> people)
    {
        std::vector<Person> result;
        for (Person& person : people)
        {
            bool const seen = std::any_of(result.begin(), result.end(),
                [&person](Person const& kept) { return kept.guid == person.guid; });
            if (!seen && person.guid)
                result.push_back(std::move(person));
        }

        return result;
    }

    inline std::vector<PairDelta> ChatPairs(std::vector<Person> const& people, bool permanentEnabled)
    {
        std::vector<PairDelta> pairs;
        for (std::size_t owner = 0; owner < people.size(); ++owner)
        {
            if (!IsOwner(people[owner], permanentEnabled))
                continue;

            for (std::size_t other = 0; other < people.size(); ++other)
            {
                if (other == owner)
                    continue;

                if (people[owner].role != RoleDidIt && people[other].role != RoleDidIt)
                    continue;

                pairs.push_back({ owner, other, 1, 0 });
            }
        }

        return pairs;
    }

    inline PairDelta TogetherDelta(Event const& event, std::size_t owner, std::size_t other)
    {
        PairDelta delta{ owner, other };
        uint8_t const ownerRole = event.people[owner].role;
        uint8_t const otherRole = event.people[other].role;
        uint32_t const gave = ownerRole == RoleDidIt && otherRole == RoleTarget ? 1 : 0;
        uint32_t const received = ownerRole == RoleTarget && otherRole == RoleDidIt ? 1 : 0;

        switch (event.kind)
        {
            case KindBossKilled:
                delta.bosses = 1;
                break;
            case KindDungeonCleared:
                delta.dungeons = 1;
                break;
            case KindQuest:
                delta.quests = 1;
                break;
            case KindTrade:
                delta.trades = 1;
                break;
            case KindGift:
                delta.trades = 1;
                delta.helped = gave;
                delta.helpedBy = received;
                break;
            case KindResurrected:
                delta.helped = gave;
                delta.helpedBy = received;
                break;
            case KindDuel:
                delta.duelsWon = gave;
                delta.duelsLost = received;
                break;
            default:
                break;
        }

        return delta;
    }

    inline Event Together(uint8_t kind, std::vector<Person> people, int64_t at, uint32_t ref, uint32_t value,
        bool permanentEnabled)
    {
        Event event;
        event.at = at;
        event.kind = kind;
        event.ref = ref;
        event.value = value;
        event.keep = AlwaysKept(kind);
        event.people = Distinct(std::move(people));

        for (std::size_t owner = 0; owner < event.people.size(); ++owner)
        {
            if (!IsOwner(event.people[owner], permanentEnabled))
                continue;

            for (std::size_t other = 0; other < event.people.size(); ++other)
                if (other != owner)
                    event.pairs.push_back(TogetherDelta(event, owner, other));
        }

        return event;
    }

    inline std::optional<Event> TradeEvent(TradeSide first, TradeSide second, int64_t at, bool permanentEnabled)
    {
        bool const firstGave = first.money || first.items;
        bool const secondGave = second.money || second.items;
        if (!firstGave && !secondGave)
            return std::nullopt;

        if (firstGave && secondGave)
        {
            first.person.role = RoleTookPart;
            second.person.role = RoleTookPart;
            return Together(KindTrade, { first.person, second.person }, at, 0, first.money + second.money,
                permanentEnabled);
        }

        TradeSide& giver = firstGave ? first : second;
        TradeSide& receiver = firstGave ? second : first;
        giver.person.role = RoleDidIt;
        receiver.person.role = RoleTarget;
        return Together(KindGift, { giver.person, receiver.person }, at, 0, giver.money, permanentEnabled);
    }

    inline std::optional<Event> DuelEvent(Person winner, Person loser, uint8_t end, int64_t at, bool permanentEnabled)
    {
        if (end == DuelEndInterrupted)
            return std::nullopt;

        winner.role = RoleDidIt;
        loser.role = RoleTarget;
        return Together(KindDuel, { winner, loser }, at, 0, end, permanentEnabled);
    }

    inline uint8_t GuildKind(uint8_t logType)
    {
        switch (logType)
        {
            case GuildLogJoin:
                return KindGuildJoined;
            case GuildLogLeave:
            case GuildLogUninvite:
                return KindGuildLeft;
            case GuildLogPromote:
            case GuildLogDemote:
                return KindGuildRank;
            default:
                return 0;
        }
    }

    inline void AddQuestCompletion(std::vector<QuestWindow>& windows, uint32_t groupId, Event completion)
    {
        for (QuestWindow& window : windows)
        {
            if (window.groupId == groupId && window.event.ref == completion.ref &&
                completion.at - window.event.at <= QuestWindowSeconds)
            {
                window.event.people.insert(window.event.people.end(), completion.people.begin(),
                    completion.people.end());
                return;
            }
        }

        windows.push_back({ groupId, std::move(completion) });
    }

    inline std::vector<Event> CloseQuestWindows(std::vector<QuestWindow>& windows, int64_t now, bool all,
        bool permanentEnabled)
    {
        std::vector<Event> closed;
        for (auto window = windows.begin(); window != windows.end();)
        {
            if (!all && now - window->event.at <= QuestWindowSeconds)
            {
                ++window;
                continue;
            }

            Event const& open = window->event;
            Event event = Together(KindQuest, open.people, open.at, open.ref, 0, permanentEnabled);
            event.mapId = open.mapId;
            event.zoneId = open.zoneId;
            event.instanceId = open.instanceId;
            if (ShouldRecord(event, permanentEnabled))
                closed.push_back(std::move(event));

            window = windows.erase(window);
        }

        return closed;
    }

    inline std::optional<Event> EndSpans(std::vector<SpanMember> const& leavers, std::vector<SpanMember> const& stayers,
        int64_t now, bool permanentEnabled)
    {
        std::vector<SpanMember> members = leavers;
        members.insert(members.end(), stayers.begin(), stayers.end());

        struct Overlap
        {
            std::size_t a;
            std::size_t b;
            uint32_t minutes;
        };

        std::vector<Overlap> overlaps;
        for (std::size_t a = 0; a < leavers.size(); ++a)
        {
            for (std::size_t b = a + 1; b < members.size(); ++b)
            {
                int64_t const seconds = now - std::max(members[a].joinedAt, members[b].joinedAt);
                if (seconds < GroupedMinimumSeconds)
                    continue;

                bool const ownerA = IsOwner(members[a].person, permanentEnabled);
                bool const ownerB = IsOwner(members[b].person, permanentEnabled);
                if (!ownerA && !ownerB)
                    continue;

                overlaps.push_back({ a, b, static_cast<uint32_t>(seconds / 60) });
            }
        }

        if (overlaps.empty())
            return std::nullopt;

        Event event;
        event.at = now;
        event.kind = KindGrouped;

        std::vector<std::size_t> slot(members.size(), members.size());
        auto place = [&](std::size_t index)
        {
            if (slot[index] == members.size())
            {
                slot[index] = event.people.size();
                event.people.push_back(members[index].person);
                event.people.back().role = RoleTookPart;
            }

            return slot[index];
        };

        for (Overlap const& overlap : overlaps)
        {
            std::size_t const a = place(overlap.a);
            std::size_t const b = place(overlap.b);
            event.value = std::max(event.value, overlap.minutes);

            if (IsOwner(members[overlap.a].person, permanentEnabled))
                event.pairs.push_back({ a, b, 0, overlap.minutes });
            if (IsOwner(members[overlap.b].person, permanentEnabled))
                event.pairs.push_back({ b, a, 0, overlap.minutes });
        }

        return event;
    }

    inline bool RemovePeople(Event& event, std::unordered_set<uint32_t> const& removed, bool permanentEnabled)
    {
        if (removed.empty())
            return true;

        std::size_t const gone = event.people.size();
        std::vector<std::size_t> slot(event.people.size(), gone);
        std::vector<Person> kept;
        for (std::size_t index = 0; index < event.people.size(); ++index)
        {
            Person const& person = event.people[index];
            if (!removed.count(person.guid))
            {
                slot[index] = kept.size();
                kept.push_back(person);
            }
            else if (IsChat(event.kind) && person.role == RoleDidIt)
                return false;
        }

        if (kept.size() == event.people.size())
            return true;

        std::vector<PairDelta> pairs;
        for (PairDelta pair : event.pairs)
        {
            if (slot[pair.owner] == gone || slot[pair.other] == gone)
                continue;

            pair.owner = slot[pair.owner];
            pair.other = slot[pair.other];
            pairs.push_back(pair);
        }

        event.people = std::move(kept);
        event.pairs = std::move(pairs);
        return ShouldRecord(event, permanentEnabled);
    }

    inline bool IsPruneDue(int localHour, int32_t localDay, int32_t lastPrunedDay)
    {
        return localHour >= PruneHour && localDay != lastPrunedDay;
    }

    inline std::vector<Event> FoldChatDay(std::vector<ChatLine> const& lines, int64_t dayStart)
    {
        struct Fold
        {
            Person low;
            Person high;
            uint16_t mapId = 0;
            uint16_t zoneId = 0;
            uint32_t lines = 0;
        };

        std::map<std::pair<uint32_t, uint32_t>, Fold> folds;
        auto foldLine = [&folds](std::vector<Person> const& people, uint16_t mapId, uint16_t zoneId)
        {
            for (std::size_t a = 0; a < people.size(); ++a)
            {
                for (std::size_t b = a + 1; b < people.size(); ++b)
                {
                    Person const& first = people[a];
                    Person const& second = people[b];
                    bool const spoken = first.role == RoleDidIt || second.role == RoleDidIt;
                    bool const withPlayer = !first.isBot || !second.isBot;
                    if (!spoken || !withPlayer || first.guid == second.guid)
                        continue;

                    bool const firstLow = first.guid < second.guid;
                    Fold& fold = folds[{ firstLow ? first.guid : second.guid, firstLow ? second.guid : first.guid }];
                    fold.low = firstLow ? first : second;
                    fold.high = firstLow ? second : first;
                    fold.mapId = mapId;
                    fold.zoneId = zoneId;
                    ++fold.lines;
                }
            }
        };

        std::vector<Person> people;
        for (std::size_t index = 0; index < lines.size(); ++index)
        {
            if (lines[index].person)
                people.push_back(*lines[index].person);

            bool const lastOfEvent = index + 1 == lines.size() || lines[index + 1].eventId != lines[index].eventId;
            if (!lastOfEvent)
                continue;

            foldLine(people, lines[index].mapId, lines[index].zoneId);
            people.clear();
        }

        std::vector<Event> days;
        for (auto& [key, fold] : folds)
        {
            Event day;
            day.at = dayStart;
            day.kind = KindChatDay;
            day.mapId = fold.mapId;
            day.zoneId = fold.zoneId;
            day.value = fold.lines;
            fold.low.role = RoleTookPart;
            fold.high.role = RoleTookPart;
            day.people = { fold.low, fold.high };
            days.push_back(std::move(day));
        }

        return days;
    }

    inline std::vector<std::string> IdLists(std::vector<uint64_t> const& ids, std::size_t batchSize)
    {
        std::vector<std::string> lists;
        for (std::size_t start = 0; start < ids.size(); start += batchSize)
        {
            std::string list;
            std::size_t const end = std::min(ids.size(), start + batchSize);
            for (std::size_t index = start; index < end; ++index)
                list += (list.empty() ? "" : ",") + std::to_string(ids[index]);
            lists.push_back(std::move(list));
        }

        return lists;
    }
}

#endif
