# mod-coa-journey

A lasting record of what happens between a real player and the bots, and between real players: who they talked
to, who they grouped with and for how long, and what they did together. A journey addon (and later a site page) will show it back to the
player. Plan: `plans/interaction-log.PLAN.md` in emeria/coa-home-server.

Off by default: set `Journey.Enable = 1` in `mod_coa_journey.conf`.

## What it records

| Kind | What | Who takes part |
|---|---|---|
| 1 | Whisper | Sender and receiver |
| 2 | Say or yell | Speaker, and real players in range |
| 3 | Party line | The speaker's party (its subgroup in a raid) |
| 4 | Raid line | The raid |
| 5 | Guild line | Speaker and online real players in the guild |
| 10 | Grouped | Members whose time together in a group reached 2 minutes, written when one of them leaves |
| 11 | Group made by the dungeon finder (`ref` = LFG dungeon) | The new group |
| 12 | Boss killed (`ref` = DungeonEncounter id) | Everyone in the instance |
| 13 | Dungeon cleared (`ref` = LFG dungeon) | Everyone in the instance |
| 14 | Quest turned in (`ref` = quest id) | Group members who turned it in within 60 seconds of the first |
| 20 | Trade, both sides gave something (`value` = copper) | Both |
| 21 | Gift, one side gave (`value` = copper) | Giver and receiver |
| 22 | Duel (`value` 1 won, 2 fled; a cancelled duel is not recorded) | Winner and loser |
| 23 | Resurrected, by a spell the dead player accepted | Caster and target |
| 30 | Joined a guild (`ref` = guild id) | The member and the guild master |
| 31 | Left a guild (`value` 1 = removed) | The member, whoever removed them, the guild master |
| 32 | Guild rank change (`value` = new rank) | The officer, the member, the guild master |

Each happening is one event, however many people took part. Boss kills and dungeon clears come from the
encounter credit (`OnAfterUpdateEncounterState`), once per instance; guild events from the guild event log, so a
disband does not add a row per member.

An event is kept only when a real player takes part. Bots listed in `playerbots_permanent_bots` (read at startup
from the playerbots database named in `PlayerbotsDatabaseInfo`) also keep their group time, boss kills, dungeon
clears, duels and guild events with other bots, never their chat, quests or trades. A character who is offline
when a guild event names them (often the guild master) counts as a bot when their account is in
`playerbots_account_type`. Addon messages and channels are not recorded. The words of a whisper between two real players are
kept only with `Journey.Chat.PlayerWhisperText = 1`.

Bot party, raid and guild lines reach the module through the core hook `PlayerbotScript::OnPlayerbotChat`,
called by mod-playerbots and mod-pbc. Trades come through `PlayerScript::OnPlayerTradeComplete`, and the caster of
a resurrection from `Player::GetResurrectRequestGuid`, both added to the core for this module.

## Tables

In the characters database (`data/sql/updates/pending_db_characters/rev_20261201_00_journey_tables.sql`):

- `journey_event`: one row per happening. `keep = 1` marks the first event between two people, the first
  dungeon cleared together, and every trade, gift, duel, resurrection, guild join and guild leave.
- `journey_party`: one row per person in an event, with their name and level at the time.
- `journey_pair`: running totals per pair (`chat_lines`, `group_minutes`, `dungeons`, `bosses`, `quests`,
  `trades`, `duels_won`, `duels_lost`, `helped`, `helped_by`), one row for each real player (or permanent bot)
  facing each person they met. Gifts and resurrections count as help.

Hooks only queue events; every 10 seconds (or at 200 queued) one transaction writes them. The log line
`Journey since start` (every 10 minutes, logger `module.journey`) gives the counts per kind; each flush logs its
own counts at debug level.
