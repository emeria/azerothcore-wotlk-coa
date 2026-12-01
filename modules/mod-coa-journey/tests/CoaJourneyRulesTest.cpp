#include "CoaJourneyRules.h"
#include <gtest/gtest.h>

using namespace CoaJourney;

namespace
{
    Person Real(uint32_t guid, uint8_t role = RoleTookPart)
    {
        Person person;
        person.guid = guid;
        person.name = "Player" + std::to_string(guid);
        person.level = 20;
        person.role = role;
        return person;
    }

    Person Bot(uint32_t guid, uint8_t role = RoleTookPart, bool permanent = false)
    {
        Person person = Real(guid, role);
        person.name = "Bot" + std::to_string(guid);
        person.isBot = true;
        person.permanent = permanent;
        return person;
    }

    Event ChatEvent(uint8_t kind, std::vector<Person> people, bool permanentEnabled = true)
    {
        Event event;
        event.kind = kind;
        event.people = Distinct(std::move(people));
        event.pairs = ChatPairs(event.people, permanentEnabled);
        return event;
    }

    SpanMember Member(Person person, int64_t joinedAt)
    {
        return { std::move(person), joinedAt };
    }

    uint32_t MinutesBetween(Event const& event, uint32_t owner, uint32_t other)
    {
        for (PairDelta const& pair : event.pairs)
            if (event.people[pair.owner].guid == owner && event.people[pair.other].guid == other)
                return pair.groupMinutes;
        return 0;
    }
}

TEST(CoaJourney, KindNumbersMatchThePlan)
{
    EXPECT_EQ(KindWhisper, 1);
    EXPECT_EQ(KindSay, 2);
    EXPECT_EQ(KindParty, 3);
    EXPECT_EQ(KindRaid, 4);
    EXPECT_EQ(KindGuildChat, 5);
    EXPECT_EQ(KindGrouped, 10);
}

TEST(CoaJourney, ChatIsRecordedOnlyWithARealPlayer)
{
    EXPECT_TRUE(ShouldRecord(ChatEvent(KindParty, { Bot(1, RoleDidIt), Real(2), Bot(3) }), true));
    EXPECT_TRUE(ShouldRecord(ChatEvent(KindWhisper, { Real(1, RoleDidIt), Real(2, RoleTarget) }), true));
    EXPECT_FALSE(ShouldRecord(ChatEvent(KindParty, { Bot(1, RoleDidIt), Bot(2), Bot(3) }), true));
    EXPECT_FALSE(ShouldRecord(ChatEvent(KindGuildChat, { Bot(1, RoleDidIt, true), Bot(2, RoleTookPart, true) }), true));
    EXPECT_FALSE(ShouldRecord(ChatEvent(KindSay, { Real(1, RoleDidIt) }), true));
}

TEST(CoaJourney, ChatPairsJoinTheSpeakerToEachOwner)
{
    Event const event = ChatEvent(KindParty, { Bot(1, RoleDidIt), Real(2), Bot(3), Real(4) });

    ASSERT_EQ(event.pairs.size(), 2u);
    for (PairDelta const& pair : event.pairs)
    {
        EXPECT_FALSE(event.people[pair.owner].isBot);
        EXPECT_EQ(event.people[pair.other].guid, 1u);
        EXPECT_EQ(pair.chatLines, 1u);
        EXPECT_EQ(pair.groupMinutes, 0u);
    }
}

TEST(CoaJourney, ARealSpeakerPairsWithEveryoneWhoHeard)
{
    Event const event = ChatEvent(KindParty, { Real(1, RoleDidIt), Bot(2), Real(3) });

    ASSERT_EQ(event.pairs.size(), 3u);
    EXPECT_EQ(event.people[event.pairs[0].owner].guid, 1u);
    EXPECT_EQ(event.people[event.pairs[0].other].guid, 2u);
    EXPECT_EQ(event.people[event.pairs[1].owner].guid, 1u);
    EXPECT_EQ(event.people[event.pairs[1].other].guid, 3u);
    EXPECT_EQ(event.people[event.pairs[2].owner].guid, 3u);
    EXPECT_EQ(event.people[event.pairs[2].other].guid, 1u);
}

TEST(CoaJourney, DistinctDropsRepeatsAndEmptyGuids)
{
    std::vector<Person> const people = Distinct({ Real(1, RoleDidIt), Real(1), Bot(2), Bot(0) });

    ASSERT_EQ(people.size(), 2u);
    EXPECT_EQ(people[0].role, RoleDidIt);
    EXPECT_EQ(people[1].guid, 2u);
}

TEST(CoaJourney, WhisperTextBetweenTwoRealPlayersFollowsTheSetting)
{
    std::vector<Person> const players = { Real(1, RoleDidIt), Real(2, RoleTarget) };
    std::vector<Person> const withBot = { Real(1, RoleDidIt), Bot(2, RoleTarget) };

    EXPECT_FALSE(KeepsText(KindWhisper, players, false));
    EXPECT_TRUE(KeepsText(KindWhisper, players, true));
    EXPECT_TRUE(KeepsText(KindWhisper, withBot, false));
    EXPECT_TRUE(KeepsText(KindParty, players, false));
}

TEST(CoaJourney, TextIsCutOnACharacterBoundary)
{
    EXPECT_EQ(TruncateUtf8("short", TextMaxBytes), "short");
    EXPECT_EQ(TruncateUtf8("abcdef", 4), "abcd");
    EXPECT_EQ(TruncateUtf8("ab\xC3\xA9", 3), "ab");
    EXPECT_EQ(TruncateUtf8("a\xE2\x82\xAC", 3), "a");
    EXPECT_EQ(TruncateUtf8("a\xE2\x82\xAC", 4), "a\xE2\x82\xAC");
}

TEST(CoaJourney, ALeaverGetsTheMinutesItOverlappedEachStayer)
{
    std::optional<Event> const event = EndSpans({ Member(Real(1), 0) },
        { Member(Bot(2), 600), Member(Bot(3), 0) }, 1800, true);

    ASSERT_TRUE(event);
    EXPECT_EQ(event->kind, KindGrouped);
    EXPECT_EQ(event->at, 1800);
    EXPECT_EQ(event->value, 30u);
    ASSERT_EQ(event->people.size(), 3u);
    EXPECT_EQ(MinutesBetween(*event, 1, 2), 20u);
    EXPECT_EQ(MinutesBetween(*event, 1, 3), 30u);
    EXPECT_EQ(event->pairs.size(), 2u);
    EXPECT_TRUE(ShouldRecord(*event, true));
}

TEST(CoaJourney, OverlapsUnderTwoMinutesAreDropped)
{
    EXPECT_FALSE(EndSpans({ Member(Real(1), 0) }, { Member(Bot(2), 1700) }, 1800, true));

    std::optional<Event> const event = EndSpans({ Member(Real(1), 0) },
        { Member(Bot(2), 1700), Member(Bot(3), 1680) }, 1800, true);
    ASSERT_TRUE(event);
    ASSERT_EQ(event->people.size(), 2u);
    EXPECT_EQ(MinutesBetween(*event, 1, 3), 2u);
}

TEST(CoaJourney, ADisbandCountsEveryPairOnce)
{
    std::optional<Event> const event = EndSpans(
        { Member(Real(1), 0), Member(Real(2), 300), Member(Bot(3), 0) }, {}, 1200, true);

    ASSERT_TRUE(event);
    EXPECT_EQ(MinutesBetween(*event, 1, 2), 15u);
    EXPECT_EQ(MinutesBetween(*event, 2, 1), 15u);
    EXPECT_EQ(MinutesBetween(*event, 1, 3), 20u);
    EXPECT_EQ(MinutesBetween(*event, 2, 3), 15u);
    EXPECT_EQ(MinutesBetween(*event, 3, 1), 0u);
    EXPECT_EQ(event->pairs.size(), 4u);
}

TEST(CoaJourney, BotOnlyGroupsNeedAPermanentBot)
{
    EXPECT_FALSE(EndSpans({ Member(Bot(1), 0) }, { Member(Bot(2), 0) }, 1200, true));

    std::optional<Event> const kept = EndSpans({ Member(Bot(1), 0) }, { Member(Bot(2, RoleTookPart, true), 0) },
        1200, true);
    ASSERT_TRUE(kept);
    EXPECT_TRUE(ShouldRecord(*kept, true));
    ASSERT_EQ(kept->pairs.size(), 1u);
    EXPECT_EQ(kept->people[kept->pairs[0].owner].guid, 2u);

    EXPECT_FALSE(EndSpans({ Member(Bot(1), 0) }, { Member(Bot(2, RoleTookPart, true), 0) }, 1200, false));
}
