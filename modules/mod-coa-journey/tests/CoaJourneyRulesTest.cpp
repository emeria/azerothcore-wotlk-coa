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

    PairDelta const* PairOf(Event const& event, uint32_t owner, uint32_t other)
    {
        for (PairDelta const& pair : event.pairs)
            if (event.people[pair.owner].guid == owner && event.people[pair.other].guid == other)
                return &pair;
        return nullptr;
    }

    Event Completion(uint32_t questId, int64_t at, Person person)
    {
        Event event;
        event.at = at;
        event.kind = KindQuest;
        event.ref = questId;
        event.zoneId = 12;
        event.people.push_back(std::move(person));
        return event;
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
    EXPECT_EQ(KindLfgGroup, 11);
    EXPECT_EQ(KindBossKilled, 12);
    EXPECT_EQ(KindDungeonCleared, 13);
    EXPECT_EQ(KindQuest, 14);
    EXPECT_EQ(KindTrade, 20);
    EXPECT_EQ(KindGift, 21);
    EXPECT_EQ(KindDuel, 22);
    EXPECT_EQ(KindResurrected, 23);
    EXPECT_EQ(KindGuildJoined, 30);
    EXPECT_EQ(KindGuildLeft, 31);
    EXPECT_EQ(KindGuildRank, 32);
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

TEST(CoaJourney, ABossKillIsOneEventWithABossForEachOwnerPair)
{
    Event const event = Together(KindBossKilled, { Real(1), Bot(2), Bot(3), Real(1) }, 100, 1107, 0, true);

    EXPECT_EQ(event.people.size(), 3u);
    EXPECT_EQ(event.ref, 1107u);
    EXPECT_FALSE(event.keep);
    ASSERT_EQ(event.pairs.size(), 2u);
    for (PairDelta const& pair : event.pairs)
    {
        EXPECT_EQ(event.people[pair.owner].guid, 1u);
        EXPECT_EQ(pair.bosses, 1u);
        EXPECT_EQ(pair.dungeons, 0u);
    }
    EXPECT_TRUE(ShouldRecord(event, true));
}

TEST(CoaJourney, OnlyADungeonClearLooksForTheFirstClearTogether)
{
    EXPECT_STREQ(FirstTogetherColumn(KindDungeonCleared), "dungeons");
    EXPECT_EQ(FirstTogetherColumn(KindBossKilled), nullptr);

    Event const cleared = Together(KindDungeonCleared, { Real(1), Bot(2) }, 100, 36, 0, true);
    ASSERT_NE(PairOf(cleared, 1, 2), nullptr);
    EXPECT_EQ(PairOf(cleared, 1, 2)->dungeons, 1u);
}

TEST(CoaJourney, PermanentBotsKeepGroupWorkButNotTradesOrQuests)
{
    Person const leader = Bot(1, RoleTookPart, true);
    EXPECT_TRUE(ShouldRecord(Together(KindBossKilled, { leader, Bot(2) }, 0, 0, 0, true), true));
    EXPECT_TRUE(ShouldRecord(Together(KindGuildJoined, { Bot(2, RoleDidIt), leader }, 0, 0, 0, true), true));
    EXPECT_FALSE(ShouldRecord(Together(KindQuest, { leader, Bot(2) }, 0, 0, 0, true), true));
    EXPECT_FALSE(ShouldRecord(Together(KindLfgGroup, { leader, Bot(2) }, 0, 0, 0, true), true));
    EXPECT_FALSE(ShouldRecord(Together(KindBossKilled, { Bot(3), Bot(2) }, 0, 0, 0, true), true));
}

TEST(CoaJourney, AOneSidedTradeIsAGiftThatHelps)
{
    std::optional<Event> const gift = TradeEvent({ Real(1), 5000, 0 }, { Bot(2), 0, 0 }, 100, true);

    ASSERT_TRUE(gift);
    EXPECT_EQ(gift->kind, KindGift);
    EXPECT_EQ(gift->value, 5000u);
    EXPECT_TRUE(gift->keep);
    ASSERT_EQ(gift->pairs.size(), 1u);
    EXPECT_EQ(PairOf(*gift, 1, 2)->helped, 1u);
    EXPECT_EQ(PairOf(*gift, 1, 2)->trades, 1u);

    std::optional<Event> const received = TradeEvent({ Real(1), 0, 0 }, { Real(2), 0, 3 }, 100, true);
    ASSERT_TRUE(received);
    EXPECT_EQ(received->people[0].guid, 2u);
    EXPECT_EQ(PairOf(*received, 1, 2)->helpedBy, 1u);
    EXPECT_EQ(PairOf(*received, 2, 1)->helped, 1u);
}

TEST(CoaJourney, ATwoSidedTradeIsATradeAndAnEmptyOneIsNothing)
{
    std::optional<Event> const trade = TradeEvent({ Real(1), 100, 1 }, { Real(2), 50, 0 }, 100, true);

    ASSERT_TRUE(trade);
    EXPECT_EQ(trade->kind, KindTrade);
    EXPECT_EQ(trade->value, 150u);
    EXPECT_EQ(PairOf(*trade, 1, 2)->trades, 1u);
    EXPECT_EQ(PairOf(*trade, 1, 2)->helped, 0u);
    EXPECT_EQ(PairOf(*trade, 2, 1)->trades, 1u);

    EXPECT_FALSE(TradeEvent({ Real(1), 0, 0 }, { Real(2), 0, 0 }, 100, true));
}

TEST(CoaJourney, ADuelCountsAWinAndALossButACancelIsNothing)
{
    std::optional<Event> const duel = DuelEvent(Bot(2), Real(1), DuelEndFled, 100, true);

    ASSERT_TRUE(duel);
    EXPECT_EQ(duel->kind, KindDuel);
    EXPECT_EQ(duel->value, uint32_t(DuelEndFled));
    EXPECT_TRUE(duel->keep);
    ASSERT_EQ(duel->pairs.size(), 1u);
    EXPECT_EQ(PairOf(*duel, 1, 2)->duelsLost, 1u);
    EXPECT_EQ(PairOf(*duel, 1, 2)->duelsWon, 0u);

    std::optional<Event> const both = DuelEvent(Real(1), Real(2), DuelEndWon, 100, true);
    ASSERT_TRUE(both);
    EXPECT_EQ(PairOf(*both, 1, 2)->duelsWon, 1u);
    EXPECT_EQ(PairOf(*both, 2, 1)->duelsLost, 1u);

    EXPECT_FALSE(DuelEvent(Real(1), Real(2), DuelEndInterrupted, 100, true));
}

TEST(CoaJourney, AResurrectionHelpsTheTarget)
{
    Event const event = Together(KindResurrected, { Bot(2, RoleDidIt), Real(1, RoleTarget) }, 100, 0, 0, true);

    EXPECT_TRUE(event.keep);
    ASSERT_EQ(event.pairs.size(), 1u);
    EXPECT_EQ(PairOf(event, 1, 2)->helpedBy, 1u);
    EXPECT_EQ(PairOf(event, 1, 2)->helped, 0u);
}

TEST(CoaJourney, GuildLogTypesMapToKinds)
{
    EXPECT_EQ(GuildKind(GuildLogJoin), KindGuildJoined);
    EXPECT_EQ(GuildKind(GuildLogLeave), KindGuildLeft);
    EXPECT_EQ(GuildKind(GuildLogUninvite), KindGuildLeft);
    EXPECT_EQ(GuildKind(GuildLogPromote), KindGuildRank);
    EXPECT_EQ(GuildKind(GuildLogDemote), KindGuildRank);
    EXPECT_EQ(GuildKind(1), 0);

    EXPECT_TRUE(Together(KindGuildLeft, { Real(1, RoleDidIt), Bot(2) }, 0, 0, 0, true).keep);
    EXPECT_FALSE(Together(KindGuildRank, { Real(1, RoleDidIt), Bot(2) }, 0, 0, 0, true).keep);
}

TEST(CoaJourney, AGroupTurningInAQuestWithinAMinuteIsOneEvent)
{
    std::vector<QuestWindow> windows;
    AddQuestCompletion(windows, 7, Completion(500, 100, Real(1)));
    AddQuestCompletion(windows, 7, Completion(500, 130, Bot(2)));
    AddQuestCompletion(windows, 7, Completion(500, 160, Bot(3)));
    AddQuestCompletion(windows, 8, Completion(500, 120, Real(4)));
    AddQuestCompletion(windows, 7, Completion(501, 120, Bot(5)));

    EXPECT_TRUE(CloseQuestWindows(windows, 150, false, true).empty());
    EXPECT_EQ(windows.size(), 3u);

    std::vector<Event> const closed = CloseQuestWindows(windows, 161, false, true);
    ASSERT_EQ(closed.size(), 1u);
    EXPECT_EQ(closed[0].kind, KindQuest);
    EXPECT_EQ(closed[0].ref, 500u);
    EXPECT_EQ(closed[0].at, 100);
    EXPECT_EQ(closed[0].zoneId, 12);
    EXPECT_EQ(closed[0].people.size(), 3u);
    EXPECT_EQ(PairOf(closed[0], 1, 3)->quests, 1u);
    EXPECT_EQ(windows.size(), 2u);

    EXPECT_TRUE(CloseQuestWindows(windows, 0, true, true).empty());
    EXPECT_TRUE(windows.empty());
}

TEST(CoaJourney, ALateTurnInStartsItsOwnWindow)
{
    std::vector<QuestWindow> windows;
    AddQuestCompletion(windows, 7, Completion(500, 100, Real(1)));
    AddQuestCompletion(windows, 7, Completion(500, 161, Bot(2)));
    AddQuestCompletion(windows, 7, Completion(500, 170, Real(3)));

    std::vector<Event> const closed = CloseQuestWindows(windows, 0, true, true);
    ASSERT_EQ(closed.size(), 1u);
    EXPECT_EQ(closed[0].people.size(), 2u);
    EXPECT_EQ(closed[0].at, 161);
}

namespace
{
    void AddLine(std::vector<ChatLine>& lines, uint64_t eventId, std::vector<Person> const& people)
    {
        for (Person const& person : people)
            lines.push_back({ eventId, 1, 12, person });
    }

    Event const* DayBetween(std::vector<Event> const& days, uint32_t a, uint32_t b)
    {
        for (Event const& day : days)
            if (day.people.size() == 2 && ((day.people[0].guid == a && day.people[1].guid == b) ||
                (day.people[0].guid == b && day.people[1].guid == a)))
                return &day;
        return nullptr;
    }
}

TEST(CoaJourney, ChatLinesFoldIntoOneChatDayPerPair)
{
    std::vector<ChatLine> lines;
    AddLine(lines, 10, { Real(1, RoleDidIt), Bot(2, RoleTarget) });
    AddLine(lines, 11, { Bot(2, RoleDidIt), Real(1, RoleTarget) });
    AddLine(lines, 12, { Real(1, RoleDidIt), Bot(2), Bot(3), Real(4) });
    AddLine(lines, 13, { Bot(3, RoleDidIt), Bot(2), Real(1) });

    std::vector<Event> const days = FoldChatDay(lines, 86400);

    Event const* withTwo = DayBetween(days, 1, 2);
    ASSERT_NE(withTwo, nullptr);
    EXPECT_EQ(withTwo->kind, KindChatDay);
    EXPECT_EQ(withTwo->value, 3u);
    EXPECT_EQ(withTwo->at, 86400);
    EXPECT_FALSE(withTwo->text);
    EXPECT_FALSE(withTwo->keep);
    EXPECT_TRUE(withTwo->pairs.empty());
    EXPECT_EQ(withTwo->people[0].role, RoleTookPart);
    EXPECT_EQ(withTwo->people[1].role, RoleTookPart);

    ASSERT_NE(DayBetween(days, 1, 3), nullptr);
    EXPECT_EQ(DayBetween(days, 1, 3)->value, 2u);
    ASSERT_NE(DayBetween(days, 1, 4), nullptr);
    EXPECT_EQ(DayBetween(days, 1, 4)->value, 1u);

    EXPECT_EQ(DayBetween(days, 2, 3), nullptr);
    EXPECT_EQ(DayBetween(days, 2, 4), nullptr);
    EXPECT_EQ(DayBetween(days, 3, 4), nullptr);
    EXPECT_EQ(days.size(), 3u);
}

TEST(CoaJourney, AChatLineWithoutPeopleFoldsIntoNothing)
{
    std::vector<ChatLine> lines;
    lines.push_back({ 20, 0, 0, std::nullopt });
    AddLine(lines, 21, { Real(1, RoleDidIt), Real(5, RoleTarget) });

    std::vector<Event> const days = FoldChatDay(lines, 0);
    ASSERT_EQ(days.size(), 1u);
    EXPECT_EQ(days[0].value, 1u);
    EXPECT_EQ(days[0].zoneId, 12u);
}

TEST(CoaJourney, AChatDayKeepsTheLatestNameAndLevel)
{
    std::vector<ChatLine> lines;
    Person early = Bot(2, RoleTarget);
    early.level = 14;
    Person late = Bot(2, RoleTarget);
    late.level = 15;
    late.name = "Grimtusk";
    AddLine(lines, 30, { Real(1, RoleDidIt), early });
    AddLine(lines, 31, { Real(1, RoleDidIt), late });

    std::vector<Event> const days = FoldChatDay(lines, 0);
    ASSERT_EQ(days.size(), 1u);
    EXPECT_EQ(days[0].people[1].level, 15u);
    EXPECT_EQ(days[0].people[1].name, "Grimtusk");
}

TEST(CoaJourney, APausedSpeakerDropsTheChatLine)
{
    Event event = ChatEvent(KindParty, { Real(1, RoleDidIt), Bot(2), Real(3) });
    EXPECT_FALSE(RemovePeople(event, { 1 }, true));
}

TEST(CoaJourney, APausedListenerLeavesTheLineWithoutThem)
{
    Event event = ChatEvent(KindParty, { Real(1, RoleDidIt), Bot(2), Real(3) });
    ASSERT_TRUE(RemovePeople(event, { 3 }, true));
    ASSERT_EQ(event.people.size(), 2u);
    for (PairDelta const& pair : event.pairs)
    {
        EXPECT_NE(event.people[pair.owner].guid, 3u);
        EXPECT_NE(event.people[pair.other].guid, 3u);
        EXPECT_LT(pair.owner, event.people.size());
        EXPECT_LT(pair.other, event.people.size());
    }
    EXPECT_NE(PairOf(event, 1, 2), nullptr);
}

TEST(CoaJourney, APausedPlayerLeavesNoTwoPersonEvent)
{
    std::optional<Event> duel = DuelEvent(Real(1), Bot(2), DuelEndWon, 0, true);
    ASSERT_TRUE(duel);
    EXPECT_FALSE(RemovePeople(*duel, { 1 }, true));

    Event group = Together(KindBossKilled, { Real(1), Bot(2), Bot(3) }, 0, 0, 0, true);
    EXPECT_FALSE(RemovePeople(group, { 1 }, true));
}

TEST(CoaJourney, NobodyPausedLeavesTheEventAsItWas)
{
    Event event = Together(KindBossKilled, { Real(1), Bot(2), Real(3) }, 0, 0, 0, true);
    std::size_t const pairs = event.pairs.size();
    EXPECT_TRUE(RemovePeople(event, {}, true));
    EXPECT_TRUE(RemovePeople(event, { 9 }, true));
    EXPECT_EQ(event.people.size(), 3u);
    EXPECT_EQ(event.pairs.size(), pairs);
}

TEST(CoaJourney, ThePruneRunsOnceADayFromFiveInTheMorning)
{
    EXPECT_FALSE(IsPruneDue(4, 2026335, 2026334));
    EXPECT_TRUE(IsPruneDue(5, 2026335, 2026334));
    EXPECT_FALSE(IsPruneDue(6, 2026335, 2026335));
    EXPECT_TRUE(IsPruneDue(23, 2026335, 0));
}

TEST(CoaJourney, IdListsSplitIntoBatches)
{
    std::vector<uint64_t> ids;
    for (uint64_t id = 1; id <= 7; ++id)
        ids.push_back(id);

    std::vector<std::string> const lists = IdLists(ids, 3);
    ASSERT_EQ(lists.size(), 3u);
    EXPECT_EQ(lists[0], "1,2,3");
    EXPECT_EQ(lists[2], "7");
    EXPECT_TRUE(IdLists({}, 3).empty());
}
