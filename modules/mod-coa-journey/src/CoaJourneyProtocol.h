#ifndef MOD_COA_JOURNEY_PROTOCOL_H
#define MOD_COA_JOURNEY_PROTOCOL_H

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace CoaJourney
{
    constexpr std::string_view AddonPrefix = "JRNY";
    constexpr std::size_t AddonMessageMaxBytes = 249;
    constexpr std::size_t AddonBodyMaxBytes = AddonMessageMaxBytes - AddonPrefix.size() - 1;
    constexpr uint32_t PageSize = 25;
    constexpr uint32_t PageLimit = 10000;
    constexpr uint32_t SendIntervalMs = 100;
    constexpr char RecordSeparator = ';';

    enum class RequestKind : char
    {
        Pairs = 'P',
        Events = 'E',
        Recent = 'R',
    };

    struct Request
    {
        RequestKind kind = RequestKind::Pairs;
        uint32_t page = 0;
        uint32_t other = 0;
        int64_t since = 0;
    };

    struct PairRow
    {
        uint32_t other = 0;
        std::string name;
        uint8_t classId = 0;
        int64_t firstAt = 0;
        int64_t lastAt = 0;
        uint32_t firstZone = 0;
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

    struct PartyRow
    {
        uint32_t guid = 0;
        std::string name;
        uint8_t classId = 0;
        uint8_t level = 0;
        uint8_t role = 0;
    };

    struct EventRow
    {
        uint64_t id = 0;
        int64_t at = 0;
        uint8_t kind = 0;
        uint32_t zone = 0;
        uint32_t ref = 0;
        uint32_t value = 0;
        std::optional<std::string> text;
        std::vector<PartyRow> people;
    };

    inline std::vector<std::string_view> SplitWords(std::string_view text)
    {
        std::vector<std::string_view> words;
        if (text.empty())
            return words;

        while (true)
        {
            std::size_t const space = text.find(' ');
            words.push_back(text.substr(0, space));
            if (space == std::string_view::npos)
                return words;
            text.remove_prefix(space + 1);
        }
    }

    template <class Number>
    std::optional<Number> ParseNumber(std::string_view word)
    {
        Number number = 0;
        if (word.empty() || word.front() == '-' || word.front() == '+')
            return std::nullopt;

        auto const [end, error] = std::from_chars(word.data(), word.data() + word.size(), number);
        if (error != std::errc() || end != word.data() + word.size())
            return std::nullopt;

        return number;
    }

    inline std::optional<std::string_view> RequestBody(std::string_view message)
    {
        if (message.size() <= AddonPrefix.size() || message.substr(0, AddonPrefix.size()) != AddonPrefix ||
            message[AddonPrefix.size()] != '\t')
            return std::nullopt;

        return message.substr(AddonPrefix.size() + 1);
    }

    inline std::optional<Request> ParseRequest(std::string_view body)
    {
        std::vector<std::string_view> const words = SplitWords(body);
        if (words.empty() || words.front().size() != 1)
            return std::nullopt;

        Request request;
        std::optional<uint32_t> page;
        switch (words.front().front())
        {
            case 'P':
            {
                if (words.size() != 2 && words.size() != 3)
                    return std::nullopt;
                request.kind = RequestKind::Pairs;
                page = ParseNumber<uint32_t>(words[1]);
                if (words.size() == 3)
                {
                    std::optional<int64_t> const since = ParseNumber<int64_t>(words[2]);
                    if (!since)
                        return std::nullopt;
                    request.since = *since;
                }
                break;
            }
            case 'E':
            {
                if (words.size() != 3)
                    return std::nullopt;
                std::optional<uint32_t> const other = ParseNumber<uint32_t>(words[1]);
                if (!other || !*other)
                    return std::nullopt;
                request.kind = RequestKind::Events;
                request.other = *other;
                page = ParseNumber<uint32_t>(words[2]);
                break;
            }
            case 'R':
            {
                if (words.size() != 2)
                    return std::nullopt;
                request.kind = RequestKind::Recent;
                page = ParseNumber<uint32_t>(words[1]);
                break;
            }
            default:
                return std::nullopt;
        }

        if (!page || *page >= PageLimit)
            return std::nullopt;

        request.page = *page;
        return request;
    }

    inline std::string PageClause(uint32_t page)
    {
        return " LIMIT " + std::to_string(PageSize + 1) + " OFFSET " + std::to_string(uint64_t(page) * PageSize);
    }

    inline std::string PairsQuery(uint32_t self, Request const& request)
    {
        std::string query = "SELECT `other_guid`, `other_name`, CAST(UNIX_TIMESTAMP(`first_at`) AS SIGNED), "
            "CAST(UNIX_TIMESTAMP(`last_at`) AS SIGNED), `first_zone_id`, `chat_lines`, `group_minutes`, `dungeons`, "
            "`bosses`, `quests`, `trades`, `duels_won`, `duels_lost`, `helped`, `helped_by` FROM `journey_pair` "
            "WHERE `guid` = " + std::to_string(self);
        if (request.since > 0)
            query += " AND `last_at` >= FROM_UNIXTIME(" + std::to_string(request.since) + ")";
        return query + " ORDER BY `last_at` DESC, `other_guid`" + PageClause(request.page);
    }

    inline std::string EventsQuery(uint32_t self, Request const& request)
    {
        std::string withOther;
        if (request.kind == RequestKind::Events)
            withOther = "JOIN `journey_party` o ON o.`event_id` = me.`event_id` AND o.`guid` = " +
                std::to_string(request.other) + " ";

        return "SELECT e.`id`, CAST(UNIX_TIMESTAMP(e.`at`) AS SIGNED), e.`kind`, e.`zone_id`, e.`ref`, e.`value`, "
            "e.`text`, p.`guid`, p.`role`, p.`name`, p.`level` FROM (SELECT me.`event_id` FROM `journey_party` me " +
            withOther + "JOIN `journey_event` x ON x.`id` = me.`event_id` WHERE me.`guid` = " + std::to_string(self) +
            " ORDER BY x.`at` DESC, x.`id` DESC" + PageClause(request.page) + ") page "
            "JOIN `journey_event` e ON e.`id` = page.`event_id` JOIN `journey_party` p ON p.`event_id` = e.`id` "
            "ORDER BY e.`at` DESC, e.`id` DESC, p.`guid`";
    }

    inline std::string RequestQuery(uint32_t self, Request const& request)
    {
        return request.kind == RequestKind::Pairs ? PairsQuery(self, request) : EventsQuery(self, request);
    }

    inline std::string EscapeCharacter(char c)
    {
        switch (c)
        {
            case '%':
                return "%25";
            case ';':
                return "%3B";
            case '\t':
                return "%09";
            case '\n':
                return "%0A";
            case '\r':
                return "%0D";
            default:
                return std::string(1, c);
        }
    }

    inline std::string Escape(std::string_view text)
    {
        std::string escaped;
        for (char c : text)
            escaped += EscapeCharacter(c);
        return escaped;
    }

    template <class... Fields>
    std::string Record(char type, Fields const&... fields)
    {
        std::string record(1, type);
        auto append = [&record](auto const& field)
        {
            record += ' ';
            if constexpr (std::is_convertible_v<decltype(field), std::string_view>)
                record += field;
            else
                record += std::to_string(field);
        };
        (append(fields), ...);
        return record;
    }

    inline std::string PairRecord(PairRow const& row)
    {
        return Record('p', row.other, Escape(row.name), uint32_t(row.classId), row.firstAt, row.lastAt,
            row.firstZone, row.chatLines, row.groupMinutes, row.dungeons, row.bosses, row.quests, row.trades,
            row.duelsWon, row.duelsLost, row.helped, row.helpedBy);
    }

    inline std::size_t Utf8Length(std::string_view text, std::size_t at)
    {
        unsigned char const lead = static_cast<unsigned char>(text[at]);
        std::size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 :
            (lead >> 3) == 0x1E ? 4 : 1;
        return std::min(length, text.size() - at);
    }

    inline std::vector<std::string> TextRecords(uint64_t eventId, std::string_view text, std::size_t budget)
    {
        std::string const head = Record('t', eventId) + " ";
        std::vector<std::string> records;
        std::string chunk;
        for (std::size_t at = 0; at < text.size();)
        {
            std::size_t const length = Utf8Length(text, at);
            std::string piece;
            for (char c : text.substr(at, length))
                piece += EscapeCharacter(c);

            if (!chunk.empty() && head.size() + chunk.size() + piece.size() > budget)
            {
                records.push_back(head + chunk);
                chunk.clear();
            }

            chunk += piece;
            at += length;
        }

        if (!chunk.empty())
            records.push_back(head + chunk);
        return records;
    }

    inline std::vector<std::string> EventRecords(EventRow const& row, std::size_t budget = AddonBodyMaxBytes)
    {
        std::vector<std::string> records{ Record('e', row.id, row.at, uint32_t(row.kind), row.zone, row.ref,
            row.value) };
        if (row.text && !row.text->empty())
            for (std::string& text : TextRecords(row.id, *row.text, budget))
                records.push_back(std::move(text));
        for (PartyRow const& person : row.people)
            records.push_back(Record('w', row.id, person.guid, Escape(person.name), uint32_t(person.classId),
                uint32_t(person.level), uint32_t(person.role)));
        return records;
    }

    inline std::string DoneRecord(Request const& request, std::size_t count, bool more)
    {
        return Record('d', std::string(1, static_cast<char>(request.kind)), request.page, count, more ? 1u : 0u);
    }

    inline std::string ErrorRecord(std::string_view reason)
    {
        return Record('x', reason);
    }

    inline std::vector<std::string> Pack(std::vector<std::string> const& records,
        std::size_t budget = AddonBodyMaxBytes)
    {
        std::vector<std::string> messages;
        std::string message;
        for (std::string const& record : records)
        {
            if (!message.empty() && message.size() + 1 + record.size() > budget)
            {
                messages.push_back(std::move(message));
                message.clear();
            }

            if (!message.empty())
                message += RecordSeparator;
            message += record;
        }

        if (!message.empty())
            messages.push_back(std::move(message));
        return messages;
    }

    inline std::string AddonMessage(std::string_view body)
    {
        return std::string(AddonPrefix) + "\t" + std::string(body);
    }

    struct Pacer
    {
        bool sent = false;
        uint32_t lastMs = 0;

        bool Ready(uint32_t nowMs) const
        {
            return !sent || nowMs - lastMs >= SendIntervalMs;
        }

        void Sent(uint32_t nowMs)
        {
            sent = true;
            lastMs = nowMs;
        }
    };
}

#endif
