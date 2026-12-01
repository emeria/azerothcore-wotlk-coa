# mod-coa-journey

A lasting record of what happens between a real player and the bots, and between real players: who they talked
to, who they grouped with and for how long. A journey addon (and later a site page) will show it back to the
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

An event is kept only when a real player takes part. Bots listed in `playerbots_permanent_bots` (read at startup
from the playerbots database named in `PlayerbotsDatabaseInfo`) also keep their group time with other bots, never
their chat. Addon messages and channels are not recorded. The words of a whisper between two real players are
kept only with `Journey.Chat.PlayerWhisperText = 1`.

Bot party, raid and guild lines reach the module through the core hook `PlayerbotScript::OnPlayerbotChat`,
called by mod-playerbots and mod-pbc.

## Tables

In the characters database (`data/sql/db-characters`):

- `journey_event`: one row per happening. `keep = 1` marks the first event between two people.
- `journey_party`: one row per person in an event, with their name and level at the time.
- `journey_pair`: running totals per pair (`chat_lines`, `group_minutes`), one row for each real player (or
  permanent bot) facing each person they met.

Hooks only queue events; every 10 seconds (or at 200 queued) one transaction writes them. The log line
`Journey since start` (every 10 minutes, logger `module.journey`) gives the counts per kind; each flush logs its
own counts at debug level.
