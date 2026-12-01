#include "Bag.h"
#include "CharacterCache.h"
#include "Chat.h"
#include "ChatCommand.h"
#include "CommandScript.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "Mail.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ScriptMgr.h"
#include <string>
#include <vector>

using namespace Acore::ChatCommands;

namespace
{
    constexpr uint8 CoaBankBagSlots = BANK_SLOT_BAG_END - BANK_SLOT_BAG_START;
    constexpr uint8 CarriedBagSlots = INVENTORY_SLOT_BAG_END - INVENTORY_SLOT_BAG_START;

    uint32 Extras(ItemTemplate const& bag)
    {
        uint32 extras = bag.StatsCount;
        for (auto const& spell : bag.Spells)
            if (spell.SpellId)
                ++extras;
        return extras;
    }

    bool Usable(ItemTemplate const& bag, uint8 level, uint32 count)
    {
        if (bag.Class != ITEM_CLASS_CONTAINER || bag.SubClass != ITEM_SUBCLASS_CONTAINER || !bag.ContainerSlots)
            return false;
        if (bag.HasFlag(ITEM_FLAG_DEPRECATED) || bag.HasFlag(ITEM_FLAG_UNIQUE_EQUIPPABLE) || bag.ItemLimitCategory)
            return false;
        if (bag.MaxCount > 0 && uint32(bag.MaxCount) < count)
            return false;
        if (bag.RequiredLevel > level || bag.RequiredSkill || bag.RequiredSpell || bag.RequiredHonorRank
            || bag.RequiredCityRank || bag.RequiredReputationFaction || bag.Map || bag.Area || bag.HolidayId)
            return false;
        return bag.AllowableClass == CLASSMASK_ALL_PLAYABLE && bag.AllowableRace == 0xFFFFFFFFu;
    }

    ItemTemplate const* LargestBag(uint8 level, uint32 count)
    {
        ItemTemplate const* best = nullptr;
        for (auto const& [entry, bag] : *sObjectMgr->GetItemTemplateStore())
        {
            if (!Usable(bag, level, count))
                continue;
            if (!best || bag.ContainerSlots > best->ContainerSlots
                || (bag.ContainerSlots == best->ContainerSlots
                    && (Extras(bag) < Extras(*best) || (Extras(bag) == Extras(*best) && entry < best->ItemId))))
                best = &bag;
        }
        return best;
    }

    void SendItems(CharacterDatabaseTransaction trans, Player* online, ObjectGuid::LowType guid, std::vector<Item*> const& items,
        std::string const& subject, std::string const& text)
    {
        for (size_t start = 0; start < items.size(); start += MAX_MAIL_ITEMS)
        {
            MailDraft draft(subject, text);
            for (size_t i = start; i < items.size() && i < start + MAX_MAIL_ITEMS; ++i)
            {
                items[i]->SaveToDB(trans);
                draft.AddItem(items[i]);
            }
            draft.SendMailTo(trans, MailReceiver(online, guid), MailSender(MAIL_NORMAL, guid, MAIL_STATIONERY_GM));
        }
    }

    Item* TakeOut(Player* player, CharacterDatabaseTransaction trans, uint8 bag, uint8 slot)
    {
        Item* item = player->GetItemByPos(bag, slot);
        if (!item)
            return nullptr;
        player->MoveItemFromInventory(bag, slot, true);
        item->DeleteFromInventoryDB(trans);
        if (item->GetState() == ITEM_UNCHANGED)
            item->FSetState(ITEM_CHANGED);
        return item;
    }

    struct Outcome
    {
        uint32 placed = 0;
        uint32 mailedNew = 0;
        uint32 oldBags = 0;
    };

    void FillSlot(Player* player, CharacterDatabaseTransaction trans, ItemTemplate const& best, uint8 slot, bool bank,
        Outcome& outcome, std::vector<Item*>& oldItems, std::vector<Item*>& newBags)
    {
        if (Item* current = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
        {
            Bag* currentBag = current->ToBag();
            if (currentBag && currentBag->GetBagSize() >= best.ContainerSlots)
                return;
            if (currentBag)
                for (uint32 i = 0; i < currentBag->GetBagSize(); ++i)
                    if (Item* inner = TakeOut(player, trans, slot, uint8(i)))
                        oldItems.push_back(inner);
            oldItems.push_back(TakeOut(player, trans, INVENTORY_SLOT_BAG_0, slot));
            ++outcome.oldBags;
        }

        if (bank)
        {
            if (Item* bag = Item::CreateItem(best.ItemId, 1, player))
            {
                ItemPosCountVec dest;
                if (player->CanBankItem(INVENTORY_SLOT_BAG_0, slot, dest, bag, false) == EQUIP_ERR_OK)
                {
                    player->BankItem(dest, bag, true);
                    ++outcome.placed;
                }
                else
                {
                    newBags.push_back(bag);
                    ++outcome.mailedNew;
                }
            }
            return;
        }

        uint16 dest = 0;
        if (player->CanEquipNewItem(slot, dest, best.ItemId, false) == EQUIP_ERR_OK && player->EquipNewItem(dest, best.ItemId, true))
            ++outcome.placed;
        else if (Item* bag = Item::CreateItem(best.ItemId, 1, player))
        {
            newBags.push_back(bag);
            ++outcome.mailedNew;
        }
    }

    std::string BagText(uint32 count, ItemTemplate const& bag)
    {
        return Acore::StringFormat("{} x {} ({} slots)", count, bag.Name1, bag.ContainerSlots);
    }
}

class CoAMaxBagsCommands final : public CommandScript
{
public:
    CoAMaxBagsCommands() : CommandScript("CoAMaxBagsCommands") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable coaTable =
        {
            { "bags",      HandleBags,      SEC_GAMEMASTER, Console::Yes },
            { "bankslots", HandleBankSlots, SEC_GAMEMASTER, Console::Yes },
        };
        static ChatCommandTable commandTable =
        {
            { "coa", coaTable },
        };
        return commandTable;
    }

    static bool HandleBags(ChatHandler* handler, Optional<PlayerIdentifier> target, Optional<EXACT_SEQUENCE("bank")> bank)
    {
        if (!target)
            target = PlayerIdentifier::FromTargetOrSelf(handler);
        if (!target)
        {
            handler->SendErrorMessage("No player (name one, target someone or run it yourself).");
            return false;
        }

        uint32 const count = CarriedBagSlots + (bank ? CoaBankBagSlots : 0);
        ObjectGuid::LowType const guid = target->GetGUID().GetCounter();
        Player* player = target->GetConnectedPlayer();

        uint8 level = 0;
        if (player)
            level = player->GetLevel();
        else if (CharacterCacheEntry const* entry = sCharacterCache->GetCharacterCacheByGuid(target->GetGUID()))
            level = entry->Level;
        else
        {
            handler->SendErrorMessage("No character named {}.", target->GetName());
            return false;
        }

        ItemTemplate const* best = LargestBag(level, count);
        if (!best)
        {
            handler->SendErrorMessage("No bag on this server that {} can use.", target->GetName());
            return false;
        }

        CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();

        if (!player)
        {
            std::vector<Item*> bags;
            for (uint32 i = 0; i < count; ++i)
                if (Item* bag = Item::CreateItem(best->ItemId, 1, nullptr))
                    bags.push_back(bag);
            SendItems(trans, nullptr, guid, bags, "Your new bags", "A game master sent you these bags.");
            if (bank)
                trans->Append("UPDATE characters SET bankSlots = {} WHERE guid = {}", CoaBankBagSlots, guid);
            CharacterDatabase.CommitTransaction(trans);
            handler->PSendSysMessage("{} is offline: mailed {}{}.", target->GetName(), BagText(uint32(bags.size()), *best),
                bank ? "; all bank slots open" : "");
            return true;
        }

        Outcome carried, banked;
        std::vector<Item*> oldItems, newBags;
        for (uint8 slot = INVENTORY_SLOT_BAG_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
            FillSlot(player, trans, *best, slot, false, carried, oldItems, newBags);
        if (bank)
        {
            player->SetBankBagSlotCount(CoaBankBagSlots);
            for (uint8 slot = BANK_SLOT_BAG_START; slot < BANK_SLOT_BAG_END; ++slot)
                FillSlot(player, trans, *best, slot, true, banked, oldItems, newBags);
        }

        SendItems(trans, player, guid, oldItems, "Your old bags", "Your old bags and what they held, swapped for bigger ones.");
        SendItems(trans, player, guid, newBags, "Your new bags", "These bags did not fit in a bag slot.");
        player->SaveInventoryAndGoldToDB(trans);
        CharacterDatabase.CommitTransaction(trans);

        uint32 const oldBags = carried.oldBags + banked.oldBags;
        std::string message = Acore::StringFormat("Gave {} {}", target->GetName(), BagText(carried.placed, *best));
        if (bank)
            message += Acore::StringFormat(", {} in the bank", banked.placed);
        message += Acore::StringFormat("; {} old bag{} mailed", oldBags, oldBags == 1 ? "" : "s");
        if (uint32 mailed = carried.mailedNew + banked.mailedNew)
            message += Acore::StringFormat("; {} new bag{} mailed (no room)", mailed, mailed == 1 ? "" : "s");
        handler->PSendSysMessage("{}.", message);
        return true;
    }

    static bool HandleBankSlots(ChatHandler* handler, Optional<PlayerIdentifier> target)
    {
        if (!target)
            target = PlayerIdentifier::FromTargetOrSelf(handler);
        if (!target)
        {
            handler->SendErrorMessage("No player (name one, target someone or run it yourself).");
            return false;
        }

        if (Player* player = target->GetConnectedPlayer())
        {
            player->SetBankBagSlotCount(CoaBankBagSlots);
            handler->PSendSysMessage("Opened all {} bank bag slots for {}.", CoaBankBagSlots, target->GetName());
            return true;
        }

        CharacterDatabase.Execute("UPDATE characters SET bankSlots = {} WHERE guid = {}", CoaBankBagSlots, target->GetGUID().GetCounter());
        handler->PSendSysMessage("Opened all {} bank bag slots for {} (offline, shows at next login).", CoaBankBagSlots, target->GetName());
        return true;
    }
};

void AddSC_CoAMaxBags()
{
    new CoAMaxBagsCommands();
}
