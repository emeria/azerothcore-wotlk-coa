#include "CoaJourneyProtocol.h"
#include <gtest/gtest.h>

using namespace CoaJourney;

namespace
{
    EventRow Line(uint64_t id, std::optional<std::string> text)
    {
        EventRow row;
        row.id = id;
        row.at = 1764590400;
        row.kind = 3;
        row.zone = 12;
        row.text = std::move(text);
        row.people = { { 42, "Emeria", 8, 20, 1 }, { 7, "Grimtusk", 1, 18, 0 } };
        return row;
    }
}

TEST(CoaJourneyProtocol, OnlyJrnyAddonMessagesAreRequests)
{
    EXPECT_EQ(RequestBody("JRNY\tP 0"), std::optional<std::string_view>("P 0"));
    EXPECT_FALSE(RequestBody("JRNYX\tP 0"));
    EXPECT_FALSE(RequestBody("JRNY P 0"));
    EXPECT_FALSE(RequestBody("COACrows\tP 0"));
    EXPECT_FALSE(RequestBody("JRNY"));
}

TEST(CoaJourneyProtocol, RequestsParse)
{
    std::optional<Request> pairs = ParseRequest("P 2");
    ASSERT_TRUE(pairs);
    EXPECT_EQ(pairs->kind, RequestKind::Pairs);
    EXPECT_EQ(pairs->page, 2u);
    EXPECT_EQ(pairs->since, 0);

    std::optional<Request> since = ParseRequest("P 0 1764590400");
    ASSERT_TRUE(since);
    EXPECT_EQ(since->since, 1764590400);

    std::optional<Request> events = ParseRequest("E 7 1");
    ASSERT_TRUE(events);
    EXPECT_EQ(events->kind, RequestKind::Events);
    EXPECT_EQ(events->other, 7u);
    EXPECT_EQ(events->page, 1u);

    std::optional<Request> recent = ParseRequest("R 0");
    ASSERT_TRUE(recent);
    EXPECT_EQ(recent->kind, RequestKind::Recent);
}

TEST(CoaJourneyProtocol, MalformedRequestsAreRefused)
{
    for (std::string_view bad : { "", "P", "P -1", "P x", "P 1 2 3", "P 0 -5", "E 0 0", "E 7", "R", "R 1 2",
        "X 0", "PP 0", "P  0", "P 0 ", "P 10000", "P 99999999999", "E 7 1;DROP" })
        EXPECT_FALSE(ParseRequest(bad)) << bad;
}

TEST(CoaJourneyProtocol, EveryQueryIsScopedToTheSender)
{
    std::string const pairs = RequestQuery(42, *ParseRequest("P 1 1764590400"));
    EXPECT_NE(pairs.find("WHERE `guid` = 42 AND `last_at` >= FROM_UNIXTIME(1764590400)"), std::string::npos);
    EXPECT_NE(pairs.find("LIMIT 26 OFFSET 25"), std::string::npos);

    std::string const recent = RequestQuery(42, *ParseRequest("R 0"));
    EXPECT_NE(recent.find("WHERE me.`guid` = 42 "), std::string::npos);
    EXPECT_NE(recent.find("LIMIT 26 OFFSET 0) page"), std::string::npos);

    std::string const events = RequestQuery(42, *ParseRequest("E 7 2"));
    EXPECT_NE(events.find("WHERE me.`guid` = 42 "), std::string::npos);
    EXPECT_NE(events.find("o.`guid` = 7 "), std::string::npos);
    EXPECT_NE(events.find("LIMIT 26 OFFSET 50) page"), std::string::npos);
}

TEST(CoaJourneyProtocol, NoQueryReadsWhetherSomeoneIsABot)
{
    for (std::string_view request : { "P 0", "P 0 5", "E 7 0", "R 0" })
        EXPECT_EQ(RequestQuery(42, *ParseRequest(request)).find("is_bot"), std::string::npos) << request;
}

TEST(CoaJourneyProtocol, APairIsOneRecord)
{
    PairRow row;
    row.other = 7;
    row.name = "Grimtusk";
    row.classId = 1;
    row.firstAt = 100;
    row.lastAt = 200;
    row.firstZone = 12;
    row.chatLines = 3;
    row.helpedBy = 2;
    EXPECT_EQ(PairRecord(row), "p 7 Grimtusk 1 100 200 12 3 0 0 0 0 0 0 0 0 2");
}

TEST(CoaJourneyProtocol, AnEventCarriesItsTextAndPeople)
{
    std::vector<std::string> const records = EventRecords(Line(9, "hi; 100%"));
    ASSERT_EQ(records.size(), 4u);
    EXPECT_EQ(records[0], "e 9 1764590400 3 12 0 0");
    EXPECT_EQ(records[1], "t 9 hi%3B 100%25");
    EXPECT_EQ(records[2], "w 9 42 Emeria 8 20 1");
    EXPECT_EQ(records[3], "w 9 7 Grimtusk 1 18 0");
}

TEST(CoaJourneyProtocol, AnEventWithoutTextHasNoTextRecord)
{
    EXPECT_EQ(EventRecords(Line(9, std::nullopt)).size(), 3u);
    EXPECT_EQ(EventRecords(Line(9, "")).size(), 3u);
}

TEST(CoaJourneyProtocol, LongTextSplitsOnCharactersAndJoinsBack)
{
    std::string text;
    for (int i = 0; i < 60; ++i)
        text += "caf\xC3\xA9;";

    std::vector<std::string> const chunks = TextRecords(9, text, 40);
    ASSERT_GT(chunks.size(), 1u);
    std::string joined;
    for (std::string const& chunk : chunks)
    {
        EXPECT_LE(chunk.size(), 40u);
        ASSERT_EQ(chunk.rfind("t 9 ", 0), 0u);
        std::string const body = chunk.substr(4);
        EXPECT_NE(static_cast<unsigned char>(body.front()) & 0xC0, 0x80);
        joined += body;
    }

    std::string expected;
    for (int i = 0; i < 60; ++i)
        expected += "caf\xC3\xA9%3B";
    EXPECT_EQ(joined, expected);
}

TEST(CoaJourneyProtocol, PackedMessagesStayUnderTheLimit)
{
    std::vector<std::string> records;
    for (uint64_t id = 1; id <= 25; ++id)
        for (std::string& record : EventRecords(Line(id, std::string(255, 'a'))))
            records.push_back(std::move(record));
    records.push_back(DoneRecord(*ParseRequest("R 0"), 25, true));

    std::vector<std::string> const messages = Pack(records);
    std::string joined;
    for (std::string const& message : messages)
    {
        EXPECT_LT(AddonMessage(message).size(), 250u);
        joined += (joined.empty() ? "" : ";") + message;
    }

    std::string expected;
    for (std::string const& record : records)
        expected += (expected.empty() ? "" : ";") + record;
    EXPECT_EQ(joined, expected);
    EXPECT_EQ(records.back(), "d R 0 25 1");
}

TEST(CoaJourneyProtocol, SeveralPairsShareAMessage)
{
    PairRow row;
    row.other = 7;
    row.name = "Grimtusk";
    std::vector<std::string> const messages = Pack({ PairRecord(row), PairRecord(row), PairRecord(row),
        PairRecord(row) });
    EXPECT_EQ(messages.size(), 1u);
}

TEST(CoaJourneyProtocol, AtMostTenMessagesASecond)
{
    Pacer pacer;
    uint32_t sent = 0;
    for (uint32_t now = 5000; now < 6000; now += 7)
    {
        if (pacer.Ready(now))
        {
            pacer.Sent(now);
            ++sent;
        }
    }
    EXPECT_LE(sent, 10u);
    EXPECT_GE(sent, 9u);
}

TEST(CoaJourneyProtocol, ThePacerSurvivesTheClockWrapping)
{
    Pacer pacer;
    pacer.Sent(0xFFFFFFF0u);
    EXPECT_FALSE(pacer.Ready(0x00000010u));
    EXPECT_TRUE(pacer.Ready(0x00000060u));
}

TEST(CoaJourneyProtocol, ErrorsAreRecords)
{
    EXPECT_EQ(ErrorRecord("busy"), "x busy");
}
