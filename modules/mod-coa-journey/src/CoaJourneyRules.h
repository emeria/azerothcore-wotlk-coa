#ifndef MOD_COA_JOURNEY_RULES_H
#define MOD_COA_JOURNEY_RULES_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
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
    };

    enum Role : uint8_t
    {
        RoleTookPart = 0,
        RoleDidIt = 1,
        RoleTarget = 2,
    };

    constexpr int64_t GroupedMinimumSeconds = 120;
    constexpr uint32_t FlushIntervalMs = 10000;
    constexpr std::size_t FlushQueueSize = 200;
    constexpr std::size_t TextMaxBytes = 255;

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
        std::vector<Person> people;
        std::vector<PairDelta> pairs;
    };

    struct SpanMember
    {
        Person person;
        int64_t joinedAt = 0;
    };

    inline bool IsChat(uint8_t kind)
    {
        return kind >= KindWhisper && kind <= KindGuildChat;
    }

    inline bool IsOwner(Person const& person, bool permanentEnabled)
    {
        return !person.isBot || (permanentEnabled && person.permanent);
    }

    inline bool ShouldRecord(Event const& event, bool permanentEnabled)
    {
        if (event.people.size() < 2 || event.pairs.empty())
            return false;

        bool const realPlayer = std::any_of(event.people.begin(), event.people.end(),
            [](Person const& person) { return !person.isBot; });
        if (realPlayer)
            return true;

        if (IsChat(event.kind) || !permanentEnabled)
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
}

#endif
