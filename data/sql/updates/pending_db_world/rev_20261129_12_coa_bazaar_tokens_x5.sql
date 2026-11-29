-- Bazaar Tokens (item 975001) from quests: five times the amount (emeria/coa-home-server#121).
--
-- The 44 quests that pay Bazaar Tokens (the call board quests, levels 60 to 70) paid 30, 40 or 50. They now pay
-- 150, 200 or 250. Each statement sets the new amount for a fixed list of quests, so running the file again
-- changes nothing. To go back, set the amounts to 30, 40 and 50 for the same lists.
--
-- A Callboard Contract's price in tokens is worked out from the quest's token reward
-- (CoA.CallboardContracts.TokenCostMultiplier), so those prices go up five times as well.
--
-- The other sources are settings in coa.conf, changed on the live server the same day:
-- Bloodforged.BazaarTokens.* and CrowsCache.BazaarTokens.

START TRANSACTION;

SET @TOKEN := 975001;
-- Was 30.
UPDATE `quest_template` SET `RewardAmount2` = 150 WHERE `RewardItem2` = @TOKEN AND `ID` IN (
    26035, 26053, 81244, 1005092, 1005124, 1005170, 1005259, 1005301, 1005468, 1005474, 1005647, 1005660,
    1005664, 1007453, 1007496, 1038797, 1038884);

-- Was 40.
UPDATE `quest_template` SET `RewardAmount2` = 200 WHERE `RewardItem2` = @TOKEN AND `ID` IN (
    17838, 17926, 18017, 18018, 18019, 18030, 18044, 18045, 18046, 18054, 18055, 18056,
    18089, 18090, 18091, 18105, 18106, 18110, 18111, 80651, 81260);

-- Was 50.
UPDATE `quest_template` SET `RewardAmount2` = 250 WHERE `RewardItem2` = @TOKEN AND `ID` IN (
    18034, 18036, 18104, 18109);

-- Was 30.
UPDATE `quest_template` SET `RewardAmount3` = 150 WHERE `RewardItem3` = @TOKEN AND `ID` IN (
    81245, 81246);

COMMIT;
