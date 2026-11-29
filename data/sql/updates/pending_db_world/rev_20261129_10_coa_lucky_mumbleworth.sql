-- Lucky Mumbleworth, Purveyor of Pocket Luck (emeria/coa-home-server#99).
--
-- A kobold convenience vendor beside the bank in each main city: Stormwind, Ironforge, Darnassus, Exodar,
-- Orgrimmar, Undercity, Thunder Bluff and Silvermoon. Friendly to both factions.
--
-- Shop: healing and mana potions, a few elixirs and flasks, bandages, food and drink, buff scrolls and
-- class reagents, unlimited stock at their normal prices. Only items that exist in item_template are listed.
--
-- Auras, 5 gold each, from gossip (SmartAI, the player casts it on themself, triggered):
--   Bloodletting V (83253)          +15% experience from kills
--   The Hunt V (83258)               +10% experience from quests
--   The Spirit of Sharing (61865)    +10% reputation, 2 hours
-- The core runs SmartAI's gossip event before it checks the fee, so a player with under 5 gold still gets
-- the aura and pays nothing. Accepted for a friends' server.
--
-- Each spawn stands 5 yards in front of a banker, facing the same way, worked out from that banker's row
-- when this file runs.
-- Ids 9190000 to 9190099 are reserved for this (creature_template, creature, gossip_menu, npc_text).
-- Safe to run again: it only touches those ids.

START TRANSACTION;

SET @ENTRY := 9190000;
SET @MENU  := 9190000;
SET @TEXT  := 9190000;
SET @GUID  := 9190000;
SET @FEE   := 50000;

DELETE FROM `creature` WHERE `guid` BETWEEN @GUID AND @GUID + 99;
DELETE FROM `creature_template_model` WHERE `CreatureID` = @ENTRY;
DELETE FROM `creature_template` WHERE `entry` = @ENTRY;
DELETE FROM `npc_vendor` WHERE `entry` = @ENTRY;
DELETE FROM `gossip_menu` WHERE `MenuID` = @MENU;
DELETE FROM `gossip_menu_option` WHERE `MenuID` = @MENU;
DELETE FROM `npc_text` WHERE `ID` = @TEXT;
DELETE FROM `smart_scripts` WHERE `entryorguid` = @ENTRY AND `source_type` = 0;

-- npcflag 129 = gossip + vendor; faction 35 = friendly to all; unit_flags 768 = immune to players and NPCs.
INSERT INTO `creature_template`
    (`entry`, `name`, `subname`, `gossip_menu_id`, `minlevel`, `maxlevel`, `exp`, `faction`, `npcflag`,
     `speed_walk`, `speed_run`, `unit_class`, `unit_flags`, `type`, `AIName`, `HealthModifier`, `RegenHealth`,
     `flags_extra`, `VerifiedBuild`)
VALUES
    (@ENTRY, 'Lucky Mumbleworth', 'Purveyor of Pocket Luck', @MENU, 80, 80, 2, 35, 129,
     1, 1.14286, 1, 768, 7, 'SmartAI', 1, 1,
     2, 0);

-- Display 373: the Kobold Miner, candle hat and all.
INSERT INTO `creature_template_model` (`CreatureID`, `Idx`, `CreatureDisplayID`, `DisplayScale`, `Probability`, `VerifiedBuild`)
VALUES (@ENTRY, 0, 373, 1, 1, 0);

INSERT INTO `creature`
    (`guid`, `id`, `map`, `zoneId`, `areaId`, `spawnMask`, `phaseMask`, `equipment_id`, `position_x`, `position_y`,
     `position_z`, `orientation`, `spawntimesecs`, `wander_distance`, `currentwaypoint`, `curhealth`, `curmana`,
     `MovementType`, `npcflag`, `unit_flags`, `dynamicflags`, `ScriptName`, `VerifiedBuild`, `Comment`)
SELECT @GUID + s.`n`, @ENTRY, b.`map`, 0, 0, 1, 1, 0,
       b.`position_x` + 5 * COS(b.`orientation`), b.`position_y` + 5 * SIN(b.`orientation`),
       b.`position_z`, b.`orientation`, 300, 0, 0, 1, 0,
       0, 0, 0, 0, '', 0, CONCAT('Lucky Mumbleworth, ', s.`city`)
FROM (
          SELECT 0 AS `n`, 79678 AS `banker`, 'Stormwind' AS `city`
    UNION SELECT 1, 111,   'Ironforge'
    UNION SELECT 2, 46223, 'Darnassus'
    UNION SELECT 3, 82944, 'Exodar'
    UNION SELECT 4, 4653,  'Orgrimmar'
    UNION SELECT 5, 38402, 'Undercity'
    UNION SELECT 6, 26560, 'Thunder Bluff'
    UNION SELECT 7, 63364, 'Silvermoon'
) AS s
JOIN `creature` b ON b.`guid` = s.`banker`;

INSERT INTO `npc_text` (`ID`, `text0_0`, `text0_1`, `BroadcastTextID0`, `lang0`, `Probability0`, `VerifiedBuild`)
VALUES (@TEXT,
    'Psst. You want luck? Mumbleworth got luck. Pockets full of it.$B$BPotions, bread, bandages, shiny scrolls. And for five gold, Mumbleworth lights you a lucky candle.$B$BYou no take candle. Candle stays with Mumbleworth.',
    'Psst. You want luck? Mumbleworth got luck. Pockets full of it.$B$BPotions, bread, bandages, shiny scrolls. And for five gold, Mumbleworth lights you a lucky candle.$B$BYou no take candle. Candle stays with Mumbleworth.',
    0, 0, 1, 0);

INSERT INTO `gossip_menu` (`MenuID`, `TextID`) VALUES (@MENU, @TEXT);

-- OptionType 3 = vendor, 1 = gossip. OptionIcon 1 = bag, 0 = chat.
INSERT INTO `gossip_menu_option`
    (`MenuID`, `OptionID`, `OptionIcon`, `OptionText`, `OptionBroadcastTextID`, `OptionType`, `OptionNpcFlag`,
     `ActionMenuID`, `ActionPoiID`, `BoxCoded`, `BoxMoney`, `BoxText`, `BoxBroadcastTextID`, `VerifiedBuild`)
VALUES
    (@MENU, 0, 1, 'Show me what is in your pockets.', 0, 3, 128, 0, 0, 0, 0, '', 0, 0),
    (@MENU, 1, 0, 'Light the candle of Bloodletting. (+15% experience from kills)', 0, 1, 1, 0, 0, 0, @FEE,
     'Mumbleworth wants five gold for the Bloodletting candle. You pay?', 0, 0),
    (@MENU, 2, 0, 'Light the candle of the Hunt. (+10% experience from quests)', 0, 1, 1, 0, 0, 0, @FEE,
     'Mumbleworth wants five gold for the Hunt candle. You pay?', 0, 0),
    (@MENU, 3, 0, 'Light the candle of Sharing. (+10% reputation for 2 hours)', 0, 1, 1, 0, 0, 0, @FEE,
     'Mumbleworth wants five gold for the Sharing candle. You pay?', 0, 0);

-- Event 62 = gossip option picked (menu, option). Action 134 = the invoker casts the spell (flag 2: triggered),
-- target 7 = the invoker. Action 72 closes the window.
INSERT INTO `smart_scripts`
    (`entryorguid`, `source_type`, `id`, `link`, `event_type`, `event_phase_mask`, `event_chance`, `event_flags`,
     `event_param1`, `event_param2`, `event_param3`, `event_param4`, `event_param5`, `event_param6`,
     `action_type`, `action_param1`, `action_param2`, `action_param3`, `action_param4`, `action_param5`, `action_param6`,
     `target_type`, `target_param1`, `target_param2`, `target_param3`, `target_param4`,
     `target_x`, `target_y`, `target_z`, `target_o`, `comment`)
VALUES
    (@ENTRY, 0, 0, 0, 62, 0, 100, 0, @MENU, 1, 0, 0, 0, 0, 134, 83253, 2, 0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 'Lucky Mumbleworth - Bloodletting V'),
    (@ENTRY, 0, 1, 0, 62, 0, 100, 0, @MENU, 1, 0, 0, 0, 0, 72, 0, 0, 0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 'Lucky Mumbleworth - close'),
    (@ENTRY, 0, 2, 0, 62, 0, 100, 0, @MENU, 2, 0, 0, 0, 0, 134, 83258, 2, 0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 'Lucky Mumbleworth - The Hunt V'),
    (@ENTRY, 0, 3, 0, 62, 0, 100, 0, @MENU, 2, 0, 0, 0, 0, 72, 0, 0, 0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 'Lucky Mumbleworth - close'),
    (@ENTRY, 0, 4, 0, 62, 0, 100, 0, @MENU, 3, 0, 0, 0, 0, 134, 61865, 2, 0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 'Lucky Mumbleworth - The Spirit of Sharing'),
    (@ENTRY, 0, 5, 0, 62, 0, 100, 0, @MENU, 3, 0, 0, 0, 0, 72, 0, 0, 0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 'Lucky Mumbleworth - close');

-- The shop. Slot order follows the list; items missing from item_template are skipped.
INSERT INTO `npc_vendor` (`entry`, `slot`, `item`, `maxcount`, `incrtime`, `ExtendedCost`, `VerifiedBuild`)
SELECT @ENTRY, l.`slot`, l.`item`, 0, 0, 0, 0
FROM (
    -- Healing potions
              SELECT  1 AS `slot`, 118 AS `item`
    UNION ALL SELECT  2, 858   UNION ALL SELECT  3, 929   UNION ALL SELECT  4, 1710
    UNION ALL SELECT  5, 3928  UNION ALL SELECT  6, 13446 UNION ALL SELECT  7, 22829 UNION ALL SELECT  8, 33447
    -- Mana potions
    UNION ALL SELECT  9, 2455  UNION ALL SELECT 10, 3385  UNION ALL SELECT 11, 3827  UNION ALL SELECT 12, 6149
    UNION ALL SELECT 13, 13443 UNION ALL SELECT 14, 13444 UNION ALL SELECT 15, 22832 UNION ALL SELECT 16, 33448
    -- Elixirs and flasks
    UNION ALL SELECT 17, 2454  UNION ALL SELECT 18, 2457  UNION ALL SELECT 19, 8949  UNION ALL SELECT 20, 9187
    UNION ALL SELECT 21, 13510 UNION ALL SELECT 22, 13511 UNION ALL SELECT 23, 13512 UNION ALL SELECT 24, 46376
    UNION ALL SELECT 25, 46377 UNION ALL SELECT 26, 46378 UNION ALL SELECT 27, 46379
    -- Bandages
    UNION ALL SELECT 28, 1251  UNION ALL SELECT 29, 2581  UNION ALL SELECT 30, 3530  UNION ALL SELECT 31, 3531
    UNION ALL SELECT 32, 6450  UNION ALL SELECT 33, 6451  UNION ALL SELECT 34, 8544  UNION ALL SELECT 35, 8545
    UNION ALL SELECT 36, 14529 UNION ALL SELECT 37, 14530 UNION ALL SELECT 38, 21990 UNION ALL SELECT 39, 21991
    UNION ALL SELECT 40, 34721 UNION ALL SELECT 41, 34722
    -- Food
    UNION ALL SELECT 42, 4540  UNION ALL SELECT 43, 4541  UNION ALL SELECT 44, 4542  UNION ALL SELECT 45, 4544
    UNION ALL SELECT 46, 4601  UNION ALL SELECT 47, 8950  UNION ALL SELECT 48, 29451 UNION ALL SELECT 49, 33449
    -- Drink
    UNION ALL SELECT 50, 159   UNION ALL SELECT 51, 1179  UNION ALL SELECT 52, 1205  UNION ALL SELECT 53, 1708
    UNION ALL SELECT 54, 1645  UNION ALL SELECT 55, 8766  UNION ALL SELECT 56, 28399 UNION ALL SELECT 57, 27860
    UNION ALL SELECT 58, 33444 UNION ALL SELECT 59, 33445
    -- Scrolls: Stamina, Intellect, Spirit, Strength, Agility, Protection
    UNION ALL SELECT 60, 1180  UNION ALL SELECT 61, 1711  UNION ALL SELECT 62, 4422  UNION ALL SELECT 63, 10307
    UNION ALL SELECT 64, 27502 UNION ALL SELECT 65, 33461 UNION ALL SELECT 66, 37093 UNION ALL SELECT 67, 37094
    UNION ALL SELECT 68, 955   UNION ALL SELECT 69, 2290  UNION ALL SELECT 70, 4419  UNION ALL SELECT 71, 10308
    UNION ALL SELECT 72, 27499 UNION ALL SELECT 73, 33458 UNION ALL SELECT 74, 37091 UNION ALL SELECT 75, 37092
    UNION ALL SELECT 76, 1181  UNION ALL SELECT 77, 1712  UNION ALL SELECT 78, 4424  UNION ALL SELECT 79, 10306
    UNION ALL SELECT 80, 27501 UNION ALL SELECT 81, 33460 UNION ALL SELECT 82, 37097 UNION ALL SELECT 83, 37098
    UNION ALL SELECT 84, 954   UNION ALL SELECT 85, 2289  UNION ALL SELECT 86, 4426  UNION ALL SELECT 87, 10310
    UNION ALL SELECT 88, 27503 UNION ALL SELECT 89, 33462
    UNION ALL SELECT 90, 3012  UNION ALL SELECT 91, 1477  UNION ALL SELECT 92, 4425  UNION ALL SELECT 93, 10309
    UNION ALL SELECT 94, 27498 UNION ALL SELECT 95, 33457
    UNION ALL SELECT 96, 3013  UNION ALL SELECT 97, 1478  UNION ALL SELECT 98, 4421  UNION ALL SELECT 99, 10305
    UNION ALL SELECT 100, 27500 UNION ALL SELECT 101, 33459
    -- Class reagents
    UNION ALL SELECT 102, 17020 UNION ALL SELECT 103, 17031 UNION ALL SELECT 104, 17032 UNION ALL SELECT 105, 17030
    UNION ALL SELECT 106, 17033 UNION ALL SELECT 107, 21177 UNION ALL SELECT 108, 17028 UNION ALL SELECT 109, 17029
    UNION ALL SELECT 110, 17026 UNION ALL SELECT 111, 44614 UNION ALL SELECT 112, 5565  UNION ALL SELECT 113, 16583
    UNION ALL SELECT 114, 37201 UNION ALL SELECT 115, 5175  UNION ALL SELECT 116, 5176  UNION ALL SELECT 117, 5177
    UNION ALL SELECT 118, 5178
) AS l
JOIN `item_template` i ON i.`entry` = l.`item`;

COMMIT;
